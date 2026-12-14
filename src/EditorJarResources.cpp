#include "EditorJarResources.h"
#include "EditorJarResourcesIds.h"
#include "host.h"
#include "j2me_host.h"

#include <commdlg.h>

#include <algorithm>
#include <cwctype>
#include <filesystem>
#include <fstream>
#include <optional>
#include <stdexcept>
#include <string_view>

namespace {

constexpr size_t ResourceLimit=64*1024*1024;
using Entries=std::map<std::string,std::vector<uint8_t>>;

struct DialogState {
    std::vector<std::string> original,visible;
    Entries replacements,additions;
};

std::wstring WideName(std::string_view text) {
    if (text.empty()) return {};
    UINT encoding=CP_UTF8;
    DWORD flags=MB_ERR_INVALID_CHARS;
    auto size=MultiByteToWideChar(encoding,flags,text.data(),static_cast<int>(text.size()),nullptr,0);
    if (!size) {
        encoding=CP_ACP;
        flags=0;
        size=MultiByteToWideChar(encoding,flags,text.data(),static_cast<int>(text.size()),nullptr,0);
    }
    if (!size) return {};
    std::wstring result(size,L'\0');
    MultiByteToWideChar(encoding,flags,text.data(),static_cast<int>(text.size()),result.data(),size);
    return result;
}

std::wstring Field(HWND dialog,int id) {
    const auto window=GetDlgItem(dialog,id);
    std::wstring value(GetWindowTextLengthW(window)+1,L'\0');
    value.resize(GetWindowTextW(window,value.data(),static_cast<int>(value.size())));
    return value;
}

std::wstring Lower(std::wstring text) {
    std::transform(text.begin(),text.end(),text.begin(),[](wchar_t c) { return static_cast<wchar_t>(std::towlower(c)); });
    return text;
}

std::optional<std::string> Selection(HWND dialog,const DialogState& state) {
    const auto selected=SendDlgItemMessageW(dialog,ID_JAR_RESOURCE_LIST,LB_GETCURSEL,0,0);
    if (selected<0 || static_cast<size_t>(selected)>=state.visible.size()) return {};
    return state.visible[selected];
}

void UpdateActions(HWND dialog,const DialogState& state) {
    const bool selected=Selection(dialog,state).has_value();
    EnableWindow(GetDlgItem(dialog,ID_JAR_RESOURCE_EXPORT),selected);
    EnableWindow(GetDlgItem(dialog,ID_JAR_RESOURCE_REPLACE),selected);
    const auto changed=state.additions.size()+state.replacements.size();
    EnableWindow(GetDlgItem(dialog,IDOK),changed!=0);
    const auto status=std::to_wstring(state.visible.size())+L" entries shown. "+std::to_wstring(changed)+L" pending changes.";
    SetDlgItemTextW(dialog,ID_JAR_RESOURCE_STATUS,status.c_str());
}

void Refresh(HWND dialog,DialogState& state,std::string_view select={}) {
    const auto filter=Lower(Field(dialog,ID_JAR_RESOURCE_FILTER));
    const auto list=GetDlgItem(dialog,ID_JAR_RESOURCE_LIST);
    auto names=state.original;
    for (const auto& addition:state.additions) names.push_back(addition.first);
    std::sort(names.begin(),names.end());

    SendMessageW(list,WM_SETREDRAW,FALSE,0);
    SendMessageW(list,LB_RESETCONTENT,0,0);
    state.visible.clear();
    int current=-1;
    const auto dc=GetDC(list);
    const auto font=reinterpret_cast<HFONT>(SendMessageW(list,WM_GETFONT,0,0));
    const auto previous=dc && font ? SelectObject(dc,font) : nullptr;
    LONG width=0;
    for (const auto& name:names) {
        auto label=WideName(name);
        if (Lower(label).find(filter)==std::wstring::npos) continue;
        if (state.additions.count(name)) label+=L"  [new]";
        else if (state.replacements.count(name)) label+=L"  [modified]";
        const auto row=SendMessageW(list,LB_ADDSTRING,0,reinterpret_cast<LPARAM>(label.c_str()));
        if (row<0) break;
        if (select==name) current=static_cast<int>(row);
        if (dc) {
            SIZE extent{};
            if (GetTextExtentPoint32W(dc,label.c_str(),static_cast<int>(label.size()),&extent))
                width=std::max(width,extent.cx);
        }
        state.visible.push_back(name);
    }
    if (previous) SelectObject(dc,previous);
    if (dc) ReleaseDC(list,dc);
    SendMessageW(list,LB_SETHORIZONTALEXTENT,width+16,0);
    if (current<0 && !state.visible.empty()) current=0;
    SendMessageW(list,LB_SETCURSEL,current,0);
    SendMessageW(list,WM_SETREDRAW,TRUE,0);
    InvalidateRect(list,nullptr,TRUE);
    UpdateActions(dialog,state);
}

std::filesystem::path Pick(HWND dialog,const wchar_t* title,bool save,
                           const std::filesystem::path& proposed={},bool jar=false) {
    wchar_t path[32768]{};
    if (wcscpy_s(path,proposed.c_str())) throw std::runtime_error("The proposed file path is too long.");
    OPENFILENAMEW picker{};
    picker.lStructSize=sizeof(picker);
    picker.hwndOwner=dialog;
    picker.lpstrTitle=title;
    picker.lpstrFilter=jar ? L"Java ME archive\0*.jar\0" : L"All files\0*.*\0";
    picker.lpstrDefExt=jar ? L"jar" : nullptr;
    picker.lpstrFile=path;
    picker.nMaxFile=ARRAYSIZE(path);
    picker.Flags=OFN_EXPLORER|OFN_NOCHANGEDIR|OFN_PATHMUSTEXIST|
        (save ? OFN_OVERWRITEPROMPT : OFN_FILEMUSTEXIST);
    if (save ? GetSaveFileNameW(&picker) : GetOpenFileNameW(&picker)) return path;
    if (CommDlgExtendedError()) throw std::runtime_error("Could not open the Windows file picker.");
    return {};
}

std::vector<uint8_t> ReadFile(const std::filesystem::path& path) {
    std::ifstream input(path,std::ios::binary|std::ios::ate);
    const std::streamoff size=input.tellg();
    if (size<0 || static_cast<uint64_t>(size)>ResourceLimit)
        throw std::runtime_error("Choose a readable file up to 64 MiB.");
    std::vector<uint8_t> bytes(static_cast<size_t>(size));
    input.seekg(0);
    if (!bytes.empty() && !input.read(reinterpret_cast<char*>(bytes.data()),static_cast<std::streamsize>(bytes.size())))
        throw std::runtime_error("Could not read the selected replacement file.");
    return bytes;
}

void ExportEntry(HWND dialog,const DialogState& state,const std::string& entry) {
    const auto archive=std::filesystem::path(g_jarPath);
    const auto path=Pick(dialog,L"Export JAR resource",true,archive.parent_path()/std::filesystem::path(WideName(entry)).filename());
    if (path.empty()) return;
    std::error_code error;
    if (std::filesystem::equivalent(path,archive,error))
        throw std::runtime_error("Choose a destination other than the open JAR.");
    std::vector<uint8_t> bytes;
    if (const auto addition=state.additions.find(entry);addition!=state.additions.end()) bytes=addition->second;
    else if (const auto replacement=state.replacements.find(entry);replacement!=state.replacements.end()) bytes=replacement->second;
    else if (!J2meReadRawEntry(entry.c_str(),bytes,ResourceLimit)) {
        const auto message=J2meGetLastError();
        throw std::runtime_error(message ? message : "Could not read the JAR entry.");
    }
    std::ofstream output(path,std::ios::binary|std::ios::trunc);
    if (!output) throw std::runtime_error("Could not create the exported resource file.");
    if (!bytes.empty()) output.write(reinterpret_cast<const char*>(bytes.data()),static_cast<std::streamsize>(bytes.size()));
    output.close();
    if (!output) throw std::runtime_error("Could not write the exported resource file.");
}

void ReplaceEntry(HWND dialog,DialogState& state,const std::string& entry) {
    const auto path=Pick(dialog,L"Choose replacement file",false);
    if (path.empty()) return;
    auto bytes=ReadFile(path);
    if (const auto addition=state.additions.find(entry);addition!=state.additions.end())
        addition->second=std::move(bytes);
    else state.replacements.insert_or_assign(entry,std::move(bytes));
    Refresh(dialog,state,entry);
}

void AddEntry(HWND dialog,DialogState& state) {
    const auto path=Pick(dialog,L"Choose file to add to the JAR",false);
    if (path.empty()) return;
    auto name=Field(dialog,ID_JAR_RESOURCE_ENTRY_NAME);
    if (name.empty()) name=path.filename().wstring();
    if (name.empty() || name==L"." || name==L".." ||
        name.find_first_not_of(L"abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789-.$_")!=name.npos)
        throw std::runtime_error("Use a root-level entry name with ASCII letters, numbers, dashes, dots, dollar signs or underscores.");
    std::string entry;
    entry.reserve(name.size());
    for (const auto letter:name) entry.push_back(static_cast<char>(letter));
    const auto equal=[&](const std::string& existing) { return _stricmp(existing.c_str(),entry.c_str())==0; };
    if (std::any_of(state.original.begin(),state.original.end(),equal) ||
        std::any_of(state.additions.begin(),state.additions.end(),[&](const auto& addition) { return equal(addition.first); }))
        throw std::runtime_error("The JAR already has an entry with that name. Select it and choose Replace.");
    state.additions.emplace(entry,ReadFile(path));
    SetDlgItemTextW(dialog,ID_JAR_RESOURCE_ENTRY_NAME,L"");
    SetDlgItemTextW(dialog,ID_JAR_RESOURCE_FILTER,L"");
    Refresh(dialog,state,entry);
}

bool SaveJar(HWND dialog,const DialogState& state) {
    if (state.replacements.empty() && state.additions.empty()) return false;
    const auto archive=std::filesystem::path(g_jarPath);
    const auto proposed=archive.parent_path()/(archive.stem().wstring()+L"-resources.jar");
    const auto output=Pick(dialog,L"Save JAR with resource changes",true,proposed,true);
    if (output.empty()) return false;
    if (!HostSaveJarEntriesToFile(output.wstring(),state.replacements,state.additions)) {
        const auto message=HostGetLastError();
        throw std::runtime_error(message ? message : "Could not save the modified JAR.");
    }
    return true;
}

INT_PTR CALLBACK ResourcesDialog(HWND dialog,UINT message,WPARAM w,LPARAM l) {
    try {
        if (message==WM_INITDIALOG) {
            auto& state=*reinterpret_cast<DialogState*>(l);
            SetWindowLongPtrW(dialog,DWLP_USER,l);
            SetDlgItemTextW(dialog,ID_JAR_RESOURCE_ARCHIVE,std::filesystem::path(g_jarPath).filename().c_str());
            Refresh(dialog,state);
            return TRUE;
        }
        if (message!=WM_COMMAND) return FALSE;
        auto& state=*reinterpret_cast<DialogState*>(GetWindowLongPtrW(dialog,DWLP_USER));
        switch (LOWORD(w)) {
        case ID_JAR_RESOURCE_FILTER:
            if (HIWORD(w)==EN_CHANGE) Refresh(dialog,state);
            return TRUE;
        case ID_JAR_RESOURCE_LIST:
            if (HIWORD(w)==LBN_SELCHANGE) UpdateActions(dialog,state);
            return TRUE;
        case ID_JAR_RESOURCE_EXPORT:
            if (const auto entry=Selection(dialog,state)) ExportEntry(dialog,state,*entry);
            return TRUE;
        case ID_JAR_RESOURCE_REPLACE:
            if (const auto entry=Selection(dialog,state)) ReplaceEntry(dialog,state,*entry);
            return TRUE;
        case ID_JAR_RESOURCE_ADD:
            AddEntry(dialog,state);
            return TRUE;
        case IDOK:
            if (SaveJar(dialog,state)) EndDialog(dialog,IDOK);
            return TRUE;
        case IDCANCEL:
            EndDialog(dialog,IDCANCEL);
            return TRUE;
        }
    } catch (const std::exception& error) {
        MessageBoxW(dialog,WideName(error.what()).c_str(),L"JAR resources",MB_OK|MB_ICONERROR);
        if (message==WM_INITDIALOG) EndDialog(dialog,IDCANCEL);
        return TRUE;
    }
    return FALSE;
}

}

bool OpenJarResourceEditor(HINSTANCE instance,HWND owner) {
    if (!g_isJarMode) return false;
    DialogState state;
    state.original=J2meArchiveEntries();
    if (state.original.empty()) throw std::runtime_error("The open JAR has no resource entries.");
    const auto result=DialogBoxParamW(instance,MAKEINTRESOURCEW(ID_JAR_RESOURCE_DIALOG),owner,ResourcesDialog,
                                      reinterpret_cast<LPARAM>(&state));
    if (result==-1) throw std::runtime_error("Could not open the JAR resources dialog.");
    return result==IDOK;
}
