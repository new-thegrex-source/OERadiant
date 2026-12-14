#include "EditorWeapons.h"
#include "J2meWeaponExpansion.h"
#include "J2meWeapons.h"
#include "NativeSprites.h"
#include "host.h"
#include "j2me_host.h"

#include <array>
#include <algorithm>
#include <commdlg.h>
#include <filesystem>
#include <stdexcept>

namespace {
using namespace oeedit;

constexpr std::array<int J2meWeaponStats::*,10> Stats={
    &J2meWeaponStats::damageMin,&J2meWeaponStats::damageMax,&J2meWeaponStats::rangeMin,&J2meWeaponStats::rangeMax,
    &J2meWeaponStats::accuracy,&J2meWeaponStats::ammoType,&J2meWeaponStats::ammoCost,&J2meWeaponStats::armorScale,
    &J2meWeaponStats::attackCount,&J2meWeaponStats::attackDelay};

struct State {
    Game game;
    std::string tables;
    unsigned slot{},variant{};
    std::optional<J2meWeaponExpansion> expansion;
};

std::string ReadWeaponTables() {
    std::vector<uint8_t> bytes;
    if (!J2meReadRawEntry("tables.bin",bytes,16*1024*1024))
        throw std::runtime_error("Could not read the weapon tables from this JAR.");
    return {bytes.begin(),bytes.end()};
}

bool Custom(const State& state) { return state.expansion && state.slot>=FirstExtraJ2meWeapon; }

std::wstring Wide(std::string_view text) { return {text.begin(),text.end()}; }

void ShowStatFields(HWND dialog,const J2meWeaponStats& stats) {
    for (size_t i=0;i<Stats.size();++i)
        SetDlgItemInt(dialog,ID_WEAPON_STAT_FIRST+int(i),stats.*Stats[i],TRUE);
}

void ListSlots(HWND dialog,const State& state) {
    SendDlgItemMessageW(dialog,ID_WEAPON_SLOT,CB_RESETCONTENT,0,0);
    const unsigned slots=FirstExtraJ2meWeapon+(state.expansion ? ExtraJ2meWeaponCount : 0);
    for (unsigned slot=0;slot<slots;++slot) {
        auto label=std::to_wstring(slot)+L"  ";
        if (slot<FirstExtraJ2meWeapon) label+=Wide(J2meWeaponName(state.game,slot));
        else {
            const auto& name=(*state.expansion)[slot-FirstExtraJ2meWeapon].name;
            label+=name.empty() ? L"Empty slot" : Wide(name);
        }
        SendDlgItemMessageW(dialog,ID_WEAPON_SLOT,CB_ADDSTRING,0,reinterpret_cast<LPARAM>(label.c_str()));
    }
    SendDlgItemMessageW(dialog,ID_WEAPON_SLOT,CB_SETCURSEL,state.slot,0);
    const bool space=state.expansion && std::any_of(state.expansion->begin(),state.expansion->end(),
        [](const auto& weapon) { return weapon.name.empty(); });
    EnableWindow(GetDlgItem(dialog,ID_WEAPON_NEW),space);
}

void ShowStats(HWND dialog,const State& state) {
    const bool custom=Custom(state);
    for (int id:{ID_WEAPON_CUSTOM_NAME,ID_WEAPON_BASE,ID_WEAPON_NAME_LABEL,ID_WEAPON_BASE_LABEL,ID_WEAPON_COPY_BASE})
        ShowWindow(GetDlgItem(dialog,id),custom ? SW_SHOW : SW_HIDE);
    if (!custom) {
        ShowStatFields(dialog,ReadJ2meWeapon(state.tables,state.game,state.slot,state.variant));
        return;
    }
    const auto& weapon=(*state.expansion)[state.slot-FirstExtraJ2meWeapon];
    SetDlgItemTextW(dialog,ID_WEAPON_CUSTOM_NAME,Wide(weapon.name).c_str());
    SendDlgItemMessageW(dialog,ID_WEAPON_BASE,CB_SETCURSEL,weapon.base,0);
    ShowStatFields(dialog,weapon.stats);
}

void LoadVariants(HWND dialog,State& state) {
    const auto count=Custom(state) ? 1 : J2meWeaponVariants(state.game,state.slot);
    const HWND variants=GetDlgItem(dialog,ID_WEAPON_VARIANT);
    SendMessageW(variants,CB_RESETCONTENT,0,0);
    for (int i=0;i<count;++i) {
        const auto label=std::to_wstring(i);
        SendMessageW(variants,CB_ADDSTRING,0,reinterpret_cast<LPARAM>(label.c_str()));
    }
    state.variant=0;
    SendMessageW(variants,CB_SETCURSEL,0,0);
    EnableWindow(variants,count>1);
}

void StoreStats(HWND dialog,State& state) {
    J2meWeaponStats stats;
    for (size_t i=0;i<Stats.size();++i) {
        BOOL valid=FALSE;
        const auto value=GetDlgItemInt(dialog,ID_WEAPON_STAT_FIRST+int(i),&valid,TRUE);
        if (!valid) throw std::runtime_error("Enter a whole number in each weapon field.");
        stats.*Stats[i]=static_cast<int>(value);
    }
    if (!Custom(state)) {
        state.tables=WriteJ2meWeapon(state.tables,state.game,state.slot,state.variant,stats);
        return;
    }
    wchar_t text[32]{};
    GetDlgItemTextW(dialog,ID_WEAPON_CUSTOM_NAME,text,ARRAYSIZE(text));
    std::wstring_view name(text);
    const auto first=name.find_first_not_of(L' ');
    if (first!=name.npos) name=name.substr(first,name.find_last_not_of(L' ')-first+1);
    else name={};
    const auto base=SendDlgItemMessageW(dialog,ID_WEAPON_BASE,CB_GETCURSEL,0,0);
    auto& weapon=(*state.expansion)[state.slot-FirstExtraJ2meWeapon];
    if (base<0 || base>=FirstExtraJ2meWeapon) throw std::runtime_error("Choose a base weapon.");
    if (name.empty() && !weapon.name.empty()) throw std::runtime_error("Enter a name for the custom weapon.");
    if (std::any_of(name.begin(),name.end(),[](wchar_t c) { return c<32 || c>126; }))
        throw std::runtime_error("Use English letters, digits and basic punctuation in the weapon name.");
    EncodeJ2meWeaponRecord(state.game,stats);
    std::string encoded;
    encoded.reserve(name.size());
    for (wchar_t c:name) encoded.push_back(static_cast<char>(c));
    weapon={std::move(encoded),static_cast<unsigned>(base),stats};
}

bool SaveStats(HWND dialog,State& state) {
    StoreStats(dialog,state);
    auto proposed=std::filesystem::path(g_jarPath);
    proposed.replace_filename(proposed.stem().wstring()+L"-weapons.jar");
    wchar_t path[32768];
    if (wcscpy_s(path,proposed.c_str())) throw std::runtime_error("The output path is too long.");
    OPENFILENAMEW picker{};
    picker.lStructSize=sizeof(picker);
    picker.hwndOwner=dialog;
    picker.lpstrFilter=L"Java ME archive\0*.jar\0";
    picker.lpstrDefExt=L"jar";
    picker.lpstrFile=path;
    picker.nMaxFile=ARRAYSIZE(path);
    picker.Flags=OFN_OVERWRITEPROMPT | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
    if (!GetSaveFileNameW(&picker)) return false;
    std::map<std::string,std::vector<uint8_t>> replacements;
    std::map<std::string,std::vector<uint8_t>> additions;
    replacements["tables.bin"].assign(state.tables.begin(),state.tables.end());
    if (state.expansion && std::any_of(state.expansion->begin(),state.expansion->end(),
            [](const auto& weapon) { return !weapon.name.empty(); }))
        PrepareJ2meWeaponExpansion(*state.expansion,replacements,additions);
    if (!J2meStageEntries(std::move(replacements),std::move(additions)) || !HostSaveJarToFile(path)) {
        const auto error=HostGetLastError();
        throw std::runtime_error(error ? error : "Could not save J2ME weapon stats.");
    }
    return true;
}

INT_PTR CALLBACK WeaponDialog(HWND dialog,UINT message,WPARAM w,LPARAM l) {
    auto* state=reinterpret_cast<State*>(GetWindowLongPtrW(dialog,DWLP_USER));
    try {
        if (message==WM_INITDIALOG) {
            state=reinterpret_cast<State*>(l);
            SetWindowLongPtrW(dialog,DWLP_USER,l);
            for (unsigned slot=0;slot<FirstExtraJ2meWeapon;++slot) {
                const auto label=Wide(J2meWeaponName(state->game,slot));
                SendDlgItemMessageW(dialog,ID_WEAPON_BASE,CB_ADDSTRING,0,reinterpret_cast<LPARAM>(label.c_str()));
            }
            SendDlgItemMessageW(dialog,ID_WEAPON_CUSTOM_NAME,EM_SETLIMITTEXT,31,0);
            ListSlots(dialog,*state);
            ShowWindow(GetDlgItem(dialog,ID_WEAPON_NEW),state->expansion ? SW_SHOW : SW_HIDE);
            LoadVariants(dialog,*state);
            ShowStats(dialog,*state);
            return TRUE;
        }
        if (message!=WM_COMMAND || !state) return FALSE;
        const auto control=LOWORD(w);
        if (control==IDCANCEL) { EndDialog(dialog,IDCANCEL); return TRUE; }
        if (control==IDOK) { if (SaveStats(dialog,*state)) EndDialog(dialog,IDOK); return TRUE; }
        if (control==ID_WEAPON_NEW && state->expansion) {
            StoreStats(dialog,*state);
            const auto& weapons=*state->expansion;
            const auto slot=std::find_if(weapons.begin(),weapons.end(),[](const auto& weapon) { return weapon.name.empty(); });
            if (slot==weapons.end()) return TRUE;
            state->slot=FirstExtraJ2meWeapon+static_cast<unsigned>(slot-weapons.begin());
            ListSlots(dialog,*state);
            LoadVariants(dialog,*state);
            ShowStats(dialog,*state);
            SetFocus(GetDlgItem(dialog,ID_WEAPON_CUSTOM_NAME));
            return TRUE;
        }
        if (control==ID_WEAPON_COPY_BASE && Custom(*state)) {
            const auto base=SendDlgItemMessageW(dialog,ID_WEAPON_BASE,CB_GETCURSEL,0,0);
            if (base>=0 && base<FirstExtraJ2meWeapon)
                ShowStatFields(dialog,ReadJ2meWeapon(state->tables,state->game,static_cast<unsigned>(base)));
            return TRUE;
        }
        if ((control==ID_WEAPON_SLOT || control==ID_WEAPON_VARIANT) && HIWORD(w)==CBN_SELCHANGE) {
            const auto row=SendDlgItemMessageW(dialog,control,CB_GETCURSEL,0,0);
            if (row<0) return TRUE;
            StoreStats(dialog,*state);
            if (control==ID_WEAPON_SLOT) {
                state->slot=static_cast<unsigned>(row);
                ListSlots(dialog,*state);
                LoadVariants(dialog,*state);
            } else state->variant=static_cast<unsigned>(row);
            ShowStats(dialog,*state);
            return TRUE;
        }
    } catch (const std::exception& error) {
        MessageBoxA(dialog,error.what(),"J2ME weapon stats",MB_OK | MB_ICONERROR);
        if (message==WM_INITDIALOG) EndDialog(dialog,IDCANCEL);
        else if (state) {
            SendDlgItemMessageW(dialog,ID_WEAPON_SLOT,CB_SETCURSEL,state->slot,0);
            SendDlgItemMessageW(dialog,ID_WEAPON_VARIANT,CB_SETCURSEL,state->variant,0);
        }
        return TRUE;
    }
    return FALSE;
}

struct PickupState {
    J2mePickupPlacement result{};
    J2meWeaponExpansion weapons;
    J2meWeaponPickups pickups;
};

INT_PTR CALLBACK PickupDialog(HWND dialog,UINT message,WPARAM w,LPARAM l) {
    auto* state=reinterpret_cast<PickupState*>(GetWindowLongPtrW(dialog,DWLP_USER));
    if (message==WM_INITDIALOG) {
        state=reinterpret_cast<PickupState*>(l);
        SetWindowLongPtrW(dialog,DWLP_USER,l);
        for (size_t i=0;i<state->weapons.size();++i) {
            const auto& name=state->weapons[i].name;
            if (name.empty() || state->pickups[i].map) continue;
            const auto label=std::to_wstring(i+FirstExtraJ2meWeapon)+L"  "+Wide(name);
            const auto row=SendDlgItemMessageW(dialog,ID_WEAPON_PICKUP_SLOT,CB_ADDSTRING,0,
                reinterpret_cast<LPARAM>(label.c_str()));
            if (row>=0) SendDlgItemMessageW(dialog,ID_WEAPON_PICKUP_SLOT,CB_SETITEMDATA,row,i+FirstExtraJ2meWeapon);
        }
        SendDlgItemMessageW(dialog,ID_WEAPON_PICKUP_SLOT,CB_SETCURSEL,0,0);
        SetDlgItemInt(dialog,ID_WEAPON_PICKUP_X,state->result.x,FALSE);
        SetDlgItemInt(dialog,ID_WEAPON_PICKUP_Y,state->result.y,FALSE);
        return TRUE;
    }
    if (message!=WM_COMMAND || !state) return FALSE;
    if (LOWORD(w)==IDCANCEL) { EndDialog(dialog,IDCANCEL); return TRUE; }
    if (LOWORD(w)!=IDOK) return FALSE;
    BOOL validX=FALSE,validY=FALSE;
    const auto x=GetDlgItemInt(dialog,ID_WEAPON_PICKUP_X,&validX,FALSE);
    const auto y=GetDlgItemInt(dialog,ID_WEAPON_PICKUP_Y,&validY,FALSE);
    const auto row=SendDlgItemMessageW(dialog,ID_WEAPON_PICKUP_SLOT,CB_GETCURSEL,0,0);
    if (!validX || !validY || x>=32 || y>=32 || row<0) {
        MessageBoxW(dialog,L"Choose a weapon and tile coordinates from 0 to 31.",L"Place custom weapon",MB_OK | MB_ICONERROR);
        return TRUE;
    }
    const auto weapon=SendDlgItemMessageW(dialog,ID_WEAPON_PICKUP_SLOT,CB_GETITEMDATA,row,0);
    state->result={static_cast<unsigned>(weapon),x,y};
    EndDialog(dialog,IDOK);
    return TRUE;
}
}

bool OpenJ2meWeaponEditor(HINSTANCE instance,HWND owner) {
    if (!g_isJarMode || !J2meIsPackedArchive()) return false;
    const auto game=J2meIsOe1Archive() ? oeedit::Game::OE1 : oeedit::Game::OE2;
    State state{game,ReadWeaponTables()};
    if (SupportsJ2meWeaponExpansion()) state.expansion=ReadJ2meWeaponExpansion(state.tables);
    const auto result=DialogBoxParamW(instance,MAKEINTRESOURCEW(ID_WEAPON_DIALOG),owner,WeaponDialog,reinterpret_cast<LPARAM>(&state));
    if (result==-1) throw std::runtime_error("Could not open the J2ME weapon editor.");
    return result==IDOK;
}

std::optional<J2mePickupPlacement> OpenJ2mePickupEditor(HINSTANCE instance,HWND owner,unsigned x,unsigned y) {
    if (!SupportsJ2meWeaponExpansion()) throw std::runtime_error("Custom pickups require the supported OE2 v481 JAR.");
    PickupState state{{0,x,y},ReadJ2meWeaponExpansion(ReadWeaponTables()),ReadJ2meWeaponPickups()};
    bool available=false;
    for (size_t i=0;i<state.weapons.size();++i)
        if (!state.weapons[i].name.empty() && !state.pickups[i].map) available=true;
    if (!available) throw std::runtime_error("Create an unplaced custom weapon in Edit > J2ME weapons first.");
    const auto result=DialogBoxParamW(instance,MAKEINTRESOURCEW(ID_WEAPON_PICKUP_DIALOG),owner,PickupDialog,
        reinterpret_cast<LPARAM>(&state));
    if (result==-1) throw std::runtime_error("Could not open the weapon pickup editor.");
    return result==IDOK ? std::optional{state.result} : std::nullopt;
}
