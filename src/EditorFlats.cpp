#include "EditorFlats.h"
#include "host.h"
#include "Core.h"

#include <commdlg.h>
#include <stdexcept>

namespace {
std::filesystem::path Path(HWND dialog,int id) {
    HWND field=GetDlgItem(dialog,id);
    const int size=GetWindowTextLengthW(field)+1;
    std::wstring text(size,L'\0');
    text.resize(GetWindowTextW(field,text.data(),size));
    return text;
}

void Browse(HWND dialog,int id,const wchar_t* filter) {
    wchar_t path[32768]{};
    OPENFILENAMEW picker{};
    picker.lStructSize=sizeof(picker);
    picker.hwndOwner=dialog;
    picker.lpstrFilter=filter;
    picker.lpstrFile=path;
    picker.nMaxFile=ARRAYSIZE(path);
    picker.Flags=OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
    if (GetOpenFileNameW(&picker)) SetDlgItemTextW(dialog,id,path);
}

std::filesystem::path Destination(HWND dialog,const std::filesystem::path& source) {
    const auto proposed=std::filesystem::absolute(source.parent_path()/(source.stem().wstring()+L"-textured.jar"));
    wchar_t path[32768];
    if (wcscpy_s(path,proposed.c_str())) throw std::runtime_error("The output path is too long.");
    OPENFILENAMEW picker{};
    picker.lStructSize=sizeof(picker);
    picker.hwndOwner=dialog;
    picker.lpstrFilter=L"Java ME archive\0*.jar\0";
    picker.lpstrDefExt=L"jar";
    picker.lpstrFile=path;
    picker.nMaxFile=ARRAYSIZE(path);
    picker.Flags=OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
    return GetSaveFileNameW(&picker) ? std::filesystem::path(path) : std::filesystem::path{};
}

oe::Bytes Renderer(HINSTANCE instance,oe::Game game) {
    const auto id=game==oe::Game::OE1 ? ID_FLATS_RENDERER_OE1 : ID_FLATS_RENDERER_OE2;
    const auto resource=FindResourceW(instance,MAKEINTRESOURCEW(id),MAKEINTRESOURCEW(10));
    const auto handle=resource ? LoadResource(instance,resource) : nullptr;
    const auto bytes=handle ? static_cast<const uint8_t*>(LockResource(handle)) : nullptr;
    const auto length=resource ? SizeofResource(instance,resource) : 0;
    if (!bytes || !length) throw std::runtime_error("The embedded Java ME floor and ceiling renderer is missing.");
    return {bytes,bytes+length};
}

bool Patch(HWND dialog) {
    oe::Inputs input;
    input.game=Path(dialog,ID_FLATS_JAR);
    input.bar=Path(dialog,ID_FLATS_BAR);
    input.jad=Path(dialog,ID_FLATS_JAD);
    if (input.game.empty() || input.bar.empty()) throw std::runtime_error("Choose the game's JAR and BREW BAR.");
    const auto game=oe::DetectGame(input.game);
    input.output=Destination(dialog,input.game);
    if (input.output.empty()) return false;
    const auto instance=reinterpret_cast<HINSTANCE>(GetWindowLongPtrW(dialog,GWLP_HINSTANCE));
    const auto jad=oe::PatchGame(game,input,Renderer(instance,game));
    const auto message=L"Created "+input.output.filename().wstring()+L" and "+jad.filename().wstring()+L".";
    MessageBoxW(dialog,message.c_str(),L"Textured floors and ceilings",MB_OK | MB_ICONINFORMATION);
    return true;
}

INT_PTR CALLBACK FlatsDialog(HWND dialog,UINT message,WPARAM w,LPARAM) {
    try {
        if (message==WM_INITDIALOG) {
            SetDlgItemTextW(dialog,ID_FLATS_JAR,g_jarPath.c_str());
            return TRUE;
        }
        if (message!=WM_COMMAND) return FALSE;
        switch (LOWORD(w)) {
        case IDCANCEL: EndDialog(dialog,IDCANCEL); return TRUE;
        case IDOK: if (Patch(dialog)) EndDialog(dialog,IDOK); return TRUE;
        case ID_FLATS_BROWSE_JAR: Browse(dialog,ID_FLATS_JAR,L"Java ME archive\0*.jar\0"); return TRUE;
        case ID_FLATS_BROWSE_BAR: Browse(dialog,ID_FLATS_BAR,L"BREW archive\0*.bar\0"); return TRUE;
        case ID_FLATS_BROWSE_JAD: Browse(dialog,ID_FLATS_JAD,L"Java ME descriptor\0*.jad\0"); return TRUE;
        }
    } catch (const std::exception& error) {
        MessageBoxA(dialog,error.what(),"Textured floors and ceilings",MB_OK | MB_ICONERROR);
        return TRUE;
    }
    return FALSE;
}
}

void OpenFlatsPatcher(HINSTANCE instance,HWND owner) {
    if (DialogBoxParamW(instance,MAKEINTRESOURCEW(ID_FLATS_DIALOG),owner,FlatsDialog,0)==-1)
        throw std::runtime_error("Could not open the floor and ceiling patcher.");
}
