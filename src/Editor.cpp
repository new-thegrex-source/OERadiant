#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <windowsx.h>
#include <commdlg.h>
#include <commctrl.h>
#include <objbase.h>
#include <algorithm>
#include <cmath>
#include <cstring>
#include <cstdio>
#include <charconv>
#include <deque>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <locale>
#include <optional>
#include <set>
#include <stdexcept>
#include "EditorResource.h"
#include "EditorGrid.h"
#include "EditorJarResources.h"
#include "EditorCompile.h"
#include "EditorNative.h"
#include "EditorModel.h"
#include "EditorRayPreview.h"
#include "EditorViewport.h"
#include "EditorFlats.h"
#include "EditorWeapons.h"
#include "J2meWeaponExpansion.h"
#include "J2meBsp.h"
#include "J2meMod.h"
#include "J2meScripts.h"
#include "J2meSprites.h"
#include "J2meTextures.h"
#include "WolfAssets.h"
#include "WolfBsp.h"
#include "WolfEvents.h"
#include "WolfText.h"
#include "cgame_common/russian_glyphs.h"
#include "host.h"
#include "j2me_host.h"

namespace {
using namespace oeedit;
HINSTANCE instance;
constexpr int MaxSourceBytes = 8 * 1024 * 1024;
constexpr int MapDialogueBase=10000;
constexpr std::string_view MapDialoguePrefix="oe_dialog_";
constexpr char CollisionKey[]="oe_collision";
constexpr char RebuildKey[]="oe_rebuild_map";
constexpr char WallHelperEntry[]="OEWallTextures.class";
using MapDialogues=std::map<int,std::map<int,std::string>>;
struct MapChange { size_t offset; std::string before,after; };
struct JarMap {
    std::string entry;
    int slot{};
    J2meMapChunks chunks;
    std::string flatIds;
    bool scriptsEdited{};
    bool wolf{};
    std::optional<J2meMapChunks> lastPackedSave;
    std::string lastWolfSave;
    std::string wolfEventDraft;
    std::optional<WolfCameraClips> wolfCameras;
    std::optional<J2meWeaponPickups> originalWeaponPickups;
    J2meWallOverrides wallOverrides;
    WolfStringEdits wolfStrings;
};
enum class ResourceKind { Materials, WallSprites, OtherSprites };
struct Editor {
    explicit Editor(const oeToolsHost_t& host) : host(host), viewport(host), cameraPreview(host), cameraFreeView(host) {}
    void ClearComponents() { selectedVertices.clear(); selectedEdges.clear(); selectedFaces.clear(); }
    const oeToolsHost_t& host;
    J2meSpriteAssets j2meSprites;
    Viewport viewport;
    Viewport cameraPreview, cameraFreeView;
    bool cameraFreeFramed{};
    Grid grid;
    Scene scene;
    ShapeSelection selected;
    ObjectSelection selectedObjects;
    VertexSelection selectedVertices;
    VertexSelection selectedEdges;
    FaceSelection selectedFaces;
    bool wholeMapSelected{};
    EditMode mode=EditMode::Draw;
    Primitive primitive=Primitive::Box;
    std::optional<Plane> clip;
    std::deque<MapChange> undo,redo;
    bool writingMap{};
    NativeScripts native;
    std::optional<NativeScripts> scriptsBeforeRebuild;
    MapDialogues mapDialogues;
    std::string nativeBytes;
    std::vector<PlacedObject> nativePreview;
    std::vector<MaterialDecl> declarations;
    std::map<int,HWND> studio;
    HWND tabs{};
    bool wolfTabs{};
    int page{};
    size_t declaration=size_t(-1), event=size_t(-1);
    std::vector<size_t> studioEvents, studioRows;
    bool scriptsDirty=false;
    bool packedScripts{};
    std::vector<std::string> dialogueLocales;
    size_t dialogueLocale{};
    std::vector<std::string> assets, materials;
    ResourceKind resourceKind{};
    std::string chosenMaterial="textures/common/caulk";
    bool drawWallLines{};
    bool showCollision{},paintCollision{},collisionPreviewCurrent{};
    std::map<std::string,std::string> diffuse;
    Image thumbnail;
    BarTextures bar;
    bool barPreview{};
    std::map<int,std::string> actorImages;
    struct ActorShape {
        unsigned texel;
        oeDsSpriteRect_t bounds;
    };
    std::map<int,ActorShape> actorShapes;
    std::map<int,std::string> dsModels;
    std::map<int,std::string> doorImages;
    std::map<unsigned,std::pair<float,float>> dsSpriteSizes;
    std::map<int,std::wstring> objectNames;
    std::map<int,std::wstring> customPickups;
    std::wstring filename;
    std::string nativeMap,nativeCompanion;
    std::optional<JarMap> jarMap;
    std::wstring savedJarPath;
    std::vector<uint8_t> originalJar;
    bool map = false, sourceVisible = false;
    bool stale = false;
    bool gameCeiling=false;
    bool dsModelPreview=false;
    double verticalSplit=0.53, horizontalSplit=0.73;
    int dragSplit=0;
    RECT verticalGrip{},horizontalGrip{};
};
void ReadNativeDocument(Editor& editor);
void LoadMaterials(Editor& editor);
std::wstring NativeText(std::string_view text);
std::wstring PackedDialogueText(std::string_view bytes,bool russian);
void NewPackedDialogue(HWND dialog,Editor& editor,int tile=-1);
void LayoutStudio(HWND dialog,Editor& editor,int top,int bottom);
void RefreshStudio(HWND dialog,Editor& editor);
void SetStudioViewMaterials(Editor& editor);
void ReplaceMap(HWND dialog,Editor& editor,std::string bytes);
void ChangePlacement(HWND dialog,Editor& editor);
void SetGrid(HWND dialog,Editor& editor,int index);
void SetProjection(HWND dialog,Editor& editor,int id);
void ResetPlacement(HWND dialog,Editor& editor);
void SetCollisionVisibility(HWND dialog,Editor& editor,bool visible);
void ResolveSpriteVisual(Editor& editor,PlacedObject& object);
std::string ActorImage(Editor& editor,int tile,int animationFrame=0);
std::string CompileLevelExits(const Editor& editor,const Scene& scene,Game game,std::string bsp,bool preserveConditions);
std::vector<LevelExit> CollectLevelExits(const Editor& editor,const Scene& scene,Vec3 offset);

Game EditorGame(const Editor& editor) {
    const std::string_view game=editor.host.game ? editor.host.game : "";
    return game=="oeds" ? Game::DS : game=="oe2" ? Game::OE2 : Game::OE1;
}

bool IsPackedMap(const Editor& editor) {
    return editor.jarMap && !editor.jarMap->chunks.empty();
}

bool IsWolfMap(const Editor& editor) { return editor.jarMap && editor.jarMap->wolf; }
bool HasCellCollision(const Editor& editor) { return IsPackedMap(editor) || IsWolfMap(editor); }

const std::string& WolfEventBase(const Editor& editor) {
    const auto& draft=editor.jarMap->wolfEventDraft;
    return draft.empty() ? editor.nativeCompanion : draft;
}

int StudioTabIndex(const Editor& editor) {
    return editor.page==5 ? 4 : editor.page;
}

void SyncStudioTabs(Editor& editor) {
    if (!editor.tabs) return;
    const bool wolf=IsWolfMap(editor);
    if ((wolf && editor.page==4) || (!wolf && editor.page==5)) editor.page=0;
    if (editor.wolfTabs!=wolf || !TabCtrl_GetItemCount(editor.tabs)) {
        const wchar_t* labels[]={L"Map Editor",L"Materials",L"Cutscenes",L"Dialogs",wolf ? L"Events" : L"NPCs and Weapons"};
        TabCtrl_DeleteAllItems(editor.tabs);
        for (int page=0;page<int(std::size(labels));++page) {
            TCITEMW item{};
            item.mask=TCIF_TEXT;
            item.pszText=const_cast<wchar_t*>(labels[page]);
            SendMessageW(editor.tabs,TCM_INSERTITEMW,TabCtrl_GetItemCount(editor.tabs),reinterpret_cast<LPARAM>(&item));
        }
        editor.wolfTabs=wolf;
    }
    TabCtrl_SetCurSel(editor.tabs,StudioTabIndex(editor));
}

bool RebuildsMap(const Scene& scene) {
    if (scene.entities.empty()) return false;
    const auto marker=scene.entities.front().find(RebuildKey);
    return marker!=scene.entities.front().end() && marker->second=="1";
}

std::string WallOverridesEntry(int slot) { return "oe-walltex-"+std::to_string(slot)+".bin"; }

J2meWallOverrides ReadWallOverrides(const Editor& editor,int slot) {
    const auto bytes=ReadAsset(editor.host,WallOverridesEntry(slot));
    if (bytes.size()%2 || bytes.size()>1500) throw std::runtime_error("Invalid extended wall texture table.");
    J2meWallOverrides walls;
    walls.reserve(bytes.size()/2);
    for (size_t i=0;i<bytes.size();i+=2) walls.push_back({uint8_t(bytes[i]),uint8_t(bytes[i+1])});
    return walls;
}

J2meCollisionOverrides CollisionOverrides(const Scene& scene) {
    J2meCollisionOverrides overrides{};
    if (scene.entities.empty()) return overrides;
    const auto key=scene.entities.front().find(CollisionKey);
    if (key==scene.entities.front().end()) return overrides;
    if (key->second.size()!=overrides.size()) throw std::runtime_error("Invalid J2ME collision override size.");
    for (size_t i=0;i<overrides.size();++i) {
        switch (key->second[i]) {
        case '.': break;
        case '+': overrides[i]=J2meCollisionOverride::Walkable; break;
        case '-': overrides[i]=J2meCollisionOverride::Blocked; break;
        default: throw std::runtime_error("Invalid J2ME collision override. Use '.', '+' or '-'.");
        }
    }
    return overrides;
}

void UpdateCollisionView(Editor& editor) {
    std::optional<CollisionOverlay> overlay;
    editor.collisionPreviewCurrent=false;
    if (editor.showCollision && HasCellCollision(editor)) {
        const auto& map=*editor.jarMap;
        overlay.emplace();
        const bool wolf=IsWolfMap(editor);
        overlay->solid=wolf ? ReadWolfJ2meCollision(map.lastWolfSave.empty() ? editor.nativeCompanion : map.lastWolfSave) :
            ReadJ2meCollision(map.lastPackedSave ? *map.lastPackedSave : map.chunks);
        try {
            overlay->overrides=CollisionOverrides(editor.scene);
            overlay->solid=wolf ? PreviewWolfJ2meCollision(editor.nativeCompanion,editor.scene) :
                PreviewJ2meCollision(map.chunks,editor.scene,map.flatIds,{},map.wallOverrides,
                    EditorGame(editor)==Game::OE2);
            editor.collisionPreviewCurrent=true;
        } catch (const std::runtime_error&) {
            // Keep the last saved collision visible during incomplete geometry edits.
        }
    }
    editor.grid.SetCollisionOverlay(std::move(overlay));
}

bool HasSelectedWallSprite(const Editor& editor) {
    if (IsWolfMap(editor)) return false;
    return std::any_of(editor.selectedObjects.begin(),editor.selectedObjects.end(),[&](const auto& id) {
        const auto* object=FindObject(editor.scene,id);
        return object && object->rawSprite && object->door;
    });
}

bool HasSelectedWallLine(const Editor& editor) {
    return std::any_of(editor.selected.begin(),editor.selected.end(),[&](size_t index) {
        const auto& shape=editor.scene.shapes[index];
        return shape.nativeWall || shape.nativePolygon;
    });
}

bool HasSelectedPackedSprite(const Editor& editor,bool originalOnly=false) {
    return std::any_of(editor.selectedObjects.begin(),editor.selectedObjects.end(),[&](const auto& id) {
        const auto* object=FindObject(editor.scene,id);
        return object && object->packedSprite && (!originalOnly || object->spriteIndex>=0);
    });
}
void ShowRotation(Editor& editor,const Rotation* preview) {
    const bool walls=HasSelectedWallSprite(editor) || IsWolfMap(editor);
    const auto plane=walls || HasSelectedWallLine(editor) ? Projection::XY : editor.grid.View();
    const auto pose=preview ? std::optional<Rotation>(*preview) : std::nullopt;
    editor.grid.SetRotation(plane,pose,walls);
    editor.viewport.SetRotation(plane,pose,walls);
}
std::string VectorText(Vec3 point);

MapDialogues ReadMapDialogues(const Scene& scene) {
    MapDialogues result;
    if (scene.entities.empty()) return result;
    for (const auto& [key,value]:scene.entities.front()) {
        if (key.rfind(MapDialoguePrefix,0)!=0) continue;
        int id=0,line=0,used=0;
        const auto* suffix=key.c_str()+MapDialoguePrefix.size();
        if (std::sscanf(suffix,"%d_%d%n",&id,&line,&used)==2 && !suffix[used] &&
            id>=MapDialogueBase && id<MapDialogueBase+4096 && line>=0 && line<127)
            result[id][line]=value;
    }
    return result;
}

std::wstring FromUtf8(std::string_view bytes) {
    if (bytes.empty()) return {};
    const int length=static_cast<int>(bytes.size());
    const int count=MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,bytes.data(),length,nullptr,0);
    if (!count) throw std::runtime_error("The source is not valid UTF-8.");
    std::wstring result(count,L'\0');
    MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,bytes.data(),length,result.data(),count);
    return result;
}
std::string Source(HWND dialog) {
    HWND input=GetDlgItem(dialog,ID_TEXT);
    std::wstring content(GetWindowTextLengthW(input)+1,L'\0');
    content.resize(GetWindowTextW(input,content.data(),static_cast<int>(content.size())));
    if (content.empty()) return {};
    const int chars=static_cast<int>(content.size());
    const int size=WideCharToMultiByte(CP_UTF8,WC_ERR_INVALID_CHARS,content.data(),chars,nullptr,0,nullptr,nullptr);
    if (!size) throw std::runtime_error("The source could not be encoded as UTF-8.");
    std::string bytes(size,'\0');
    WideCharToMultiByte(CP_UTF8,WC_ERR_INVALID_CHARS,content.data(),chars,bytes.data(),size,nullptr,nullptr);
    return bytes;
}
std::wstring WindowsLines(std::wstring_view text) {
    std::wstring result;
    result.reserve(text.size());
    for (size_t i=0;i<text.size();++i) {
        if (text[i]==L'\n' && (i==0 || text[i-1]!=L'\r')) result+=L'\r';
        result+=text[i];
    }
    return result;
}
void AddAssets(HWND dialog, Editor& editor, const char* directory, const char* extension) {
    int count=0;
    auto files=editor.host.listFiles(directory,extension,&count);
    for (int i=0;i<count;++i) {
        auto path=directory[0] ? std::string(directory)+"/"+files[i] : std::string(files[i]);
        try {
            auto label=FromUtf8(path);
            if (SendDlgItemMessageW(dialog,ID_ASSETS,CB_ADDSTRING,0,reinterpret_cast<LPARAM>(label.c_str()))>=0)
                editor.assets.push_back(std::move(path));
        } catch (const std::runtime_error&) {}
    }
    if (files) editor.host.freeFileList(files);
}
void Layout(HWND dialog,Editor& editor) {
    RECT client{},toolbar{},status{};
    GetClientRect(dialog,&client);
    GetWindowRect(GetDlgItem(dialog,ID_SAVE),&toolbar);
    GetWindowRect(GetDlgItem(dialog,ID_HINT),&status);
    constexpr int margin=8,gap=6;
    GetWindowRect(GetDlgItem(dialog,ID_BUILD),&toolbar);
    POINT bottom{toolbar.left,toolbar.bottom};
    ScreenToClient(dialog,&bottom);
    const int tabsY=bottom.y+5;
    if (editor.tabs) MoveWindow(editor.tabs,margin,tabsY,std::max(1,int(client.right)-margin*2),29,TRUE);
    const int top=tabsY+34;
    const int statusHeight=status.bottom-status.top;
    const int statusY=std::max(top+230,int(client.bottom)-statusHeight-margin);
    const int width=std::max(460,int(client.right)-margin*2);
    const int totalHeight=statusY-top-gap;
    const int sourceHeight=editor.sourceVisible ? std::clamp(totalHeight/4,64,210) : 0;
    const int workHeight=totalHeight-(sourceHeight ? sourceHeight+gap : 0);
    const int left=std::clamp(int(width*editor.verticalSplit),180,width-240);
    const int right=width-left-gap;
    const int x=margin+left+gap;
    const int upper=std::clamp(int(workHeight*editor.horizontalSplit),60,workHeight-60);
    const int lower=workHeight-upper-gap;
    constexpr int filterRow=26;
    const int browserY=top+upper+gap;
    const int listHeight=lower-filterRow;
    const int thumb=std::min({126,right/3,listHeight});
    editor.verticalGrip={margin+left,top,x,top+workHeight};
    editor.horizontalGrip={x,top+upper,x+right,top+upper+gap};
    constexpr int gridToolbar=26;
    const int viewButton=std::min(78,left/3-4);
    for (int i=0;i<3;++i)
        MoveWindow(GetDlgItem(dialog,ID_PROJECTION_XY+i),margin+i*(viewButton+4),top,viewButton,23,TRUE);
    if (editor.grid.window) MoveWindow(editor.grid.window,margin,top+gridToolbar,left,workHeight-gridToolbar,TRUE);
    if (editor.viewport.window) MoveWindow(editor.viewport.window,x,top,right,upper,TRUE);
    MoveWindow(GetDlgItem(dialog,ID_MATERIAL_KIND),x,browserY,std::min(180,right),152,TRUE);
    MoveWindow(GetDlgItem(dialog,ID_MATERIALS),x,browserY+filterRow,right-thumb-gap,listHeight,TRUE);
    MoveWindow(GetDlgItem(dialog,ID_PREVIEW),x+right-thumb,browserY+filterRow,thumb,listHeight,TRUE);
    MoveWindow(GetDlgItem(dialog,ID_TEXT),margin,top+workHeight+gap,width,sourceHeight,TRUE);
    ShowWindow(GetDlgItem(dialog,ID_TEXT),sourceHeight ? SW_SHOW : SW_HIDE);
    MoveWindow(GetDlgItem(dialog,ID_HINT),margin,statusY,width,statusHeight,TRUE);
    for (int id:{ID_ASSETS,ID_OPEN_ASSET,ID_NEW,ID_SAVE,ID_REFRESH,ID_LIGHT,ID_SOURCE,ID_HEIGHT_LABEL,ID_LOW,
        ID_HIGH,ID_OPEN_DISK,ID_PLACEMENT,ID_BUILD_FORMAT,ID_BUILD,
        ID_MATERIAL_KIND,ID_MATERIALS,ID_PREVIEW,ID_PROJECTION_XY,ID_PROJECTION_XZ,ID_PROJECTION_YZ,ID_VIEW_DS_MODELS,
        ID_TEXTURE_SOURCE})
        ShowWindow(GetDlgItem(dialog,id),editor.page==0 ? SW_SHOW : SW_HIDE);
    for (int id:{ID_TILE_LABEL,ID_OBJECT_TILE,ID_OBJECT_AXIS})
        ShowWindow(GetDlgItem(dialog,id),editor.page==0 && !HasCellCollision(editor) ? SW_SHOW : SW_HIDE);
    ShowWindow(GetDlgItem(dialog,ID_SHOW_COLLISION),editor.page==0 && HasCellCollision(editor) ? SW_SHOW : SW_HIDE);
    ShowWindow(GetDlgItem(dialog,ID_TEXT),!editor.page && sourceHeight ? SW_SHOW : SW_HIDE);
    ShowWindow(editor.grid.window,editor.page==0 ? SW_SHOW : SW_HIDE);
    ShowWindow(editor.viewport.window,editor.page==0 ? SW_SHOW : SW_HIDE);
    LayoutStudio(dialog,editor,top,statusY-gap);
    InvalidateRect(dialog,nullptr,FALSE);
}
void Hint(HWND dialog,const Editor& editor) {
    if (!editor.map) {
        SetDlgItemTextW(dialog,ID_HINT,L"Material source. Edit the .mtr text below and use Save As.");
        return;
    }
    std::wstring text=L"Grid: drag to draw or edit.  Camera: hold RMB for look and WASD/QE.";
    if (editor.mode==EditMode::Move) text=L"Drag a gizmo axis to move the selection. Space: duplicate. N: inspector.";
    if (editor.mode==EditMode::Rotate) text=IsWolfMap(editor) ?
        L"Rotate Wolf RPG polygons in Top XY, in 90-degree steps." : HasSelectedWallSprite(editor) ?
        L"Drag the rotation ring in Top XY or the 3D view. Wall sprites snap to 90 degrees." :
        HasSelectedWallLine(editor) ? L"Drag the rotation ring in Top XY or the 3D view. Wall lines snap to 15 degrees." :
            L"Drag the rotation ring. The grid view sets the plane, with 15-degree steps.";
    if (editor.mode==EditMode::Clip) text=L"Place two points on the grid. Enter clips; Shift+Enter splits.";
    if (IsPackedMap(editor) && editor.mode==EditMode::Draw)
        text=editor.drawWallLines ?
            L"Drag between two points in Top XY to draw a wall line. R rotates the selection. Save JAR to apply changes." :
            L"Right-click in Top XY to place objects. Choose Draw wall line for walls. Save JAR applies changes.";
    if (IsWolfMap(editor) && editor.mode==EditMode::Draw)
        text=editor.drawWallLines ? L"Drag in Top XY to draw a Wolf RPG wall, then Save JAR." :
            L"Wolf RPG. Right-click a sprite to copy or delete it. W moves the selection. Save JAR applies changes.";
    if (IsPackedMap(editor) && editor.mode==EditMode::Move && !editor.selectedObjects.empty())
        text=L"Drag a gizmo axis to move the sprite. Use 4 for an 8-unit grid. N opens the inspector.";
    if (editor.showCollision && HasCellCollision(editor) && editor.grid.View()==Projection::XY) {
        const auto controls=editor.paintCollision ?
            L"Drag to block. Shift opens. Ctrl resets. " : L"Select Paint collision to edit cells. ";
        const auto legend=L"Terrain: green walkable, red blocked, purple mark manually set.";
        if (editor.paintCollision || editor.mode==EditMode::Draw) text=std::wstring(controls)+legend;
        else text+=std::wstring(L"  ")+legend;
        if (!editor.collisionPreviewCurrent) text+=L" Showing saved collision until the geometry is valid.";
        SetDlgItemTextW(dialog,ID_HINT,text.c_str());
        return;
    }
    if (IsDlgButtonChecked(dialog,ID_LIGHT)==BST_CHECKED)
        text+=editor.scene.lights.empty() ? L"  Lit: preview lamp (no map lights)." :
            L"  Lit: "+std::to_wstring(editor.scene.lights.size())+L" map lights.";
    else text+=L"  Unlit.";
    SetDlgItemTextW(dialog,ID_HINT,text.c_str());
}
bool DiscardChanges(HWND dialog) {
    auto* editor=reinterpret_cast<Editor*>(GetWindowLongPtrW(dialog,DWLP_USER));
    return !(editor && editor->scriptsDirty) && !SendDlgItemMessageW(dialog,ID_TEXT,EM_GETMODIFY,0,0) ||
        MessageBoxW(dialog,L"Discard unsaved changes?",L"OE SDK",MB_YESNO | MB_ICONQUESTION | MB_DEFBUTTON2)==IDYES;
}
std::string SelectedResource(HWND dialog,const Editor& editor) {
    auto index=SendDlgItemMessageW(dialog,ID_MATERIALS,LB_GETCURSEL,0,0);
    if (index>=0 && static_cast<size_t>(index)<editor.materials.size()) return editor.materials[index];
    return {};
}
LRESULT CALLBACK MaterialListProc(HWND list,UINT message,WPARAM w,LPARAM l,UINT_PTR id,DWORD_PTR) {
    if (message==WM_LBUTTONDOWN) {
        const auto selected=SendMessageW(list,LB_GETCURSEL,0,0);
        RECT bounds{};
        const POINT point{GET_X_LPARAM(l),GET_Y_LPARAM(l)};
        if (selected!=LB_ERR && SendMessageW(list,LB_GETITEMRECT,selected,reinterpret_cast<LPARAM>(&bounds))!=LB_ERR &&
            PtInRect(&bounds,point))
            PostMessageW(GetParent(list),WM_COMMAND,MAKEWPARAM(ID_MATERIALS,LBN_SELCHANGE),reinterpret_cast<LPARAM>(list));
    } else if (message==WM_NCDESTROY) RemoveWindowSubclass(list,MaterialListProc,id);
    return DefSubclassProc(list,message,w,l);
}
void Thumbnail(HWND dialog, Editor& editor) {
    const auto selected=SelectedResource(dialog,editor);
    editor.thumbnail={};
    if (selected.rfind("*j2me-editor/",0)==0) editor.thumbnail=editor.j2meSprites.Read(editor.host,selected);
    else if (selected.rfind("*ds-editor/",0)==0) editor.thumbnail=ReadDsSpriteImage(editor.host,selected);
    else if (!selected.empty()) {
        const auto path=ResolveTexture(editor.diffuse,selected);
        if (editor.barPreview) editor.thumbnail=editor.bar.Read(path);
        if (editor.thumbnail.rgba.empty()) {
            if (!editor.barPreview || editor.resourceKind!=ResourceKind::Materials)
                editor.thumbnail=ReadImage(editor.host,path,144);
            else editor.thumbnail=ExternalTextureImage();
        }
    }
    InvalidateRect(GetDlgItem(dialog,ID_PREVIEW),nullptr,TRUE);
}
void Catalog(HWND dialog,Editor& editor) {
    const bool textures=editor.resourceKind==ResourceKind::Materials;
    const auto selected=textures ? editor.chosenMaterial : SelectedResource(dialog,editor);
    if (textures) {
        std::set<std::string> names;
        for (const auto& [name,vertices] : editor.scene.surfaces) names.insert(name);
        for (const auto& [name,texture] : editor.diffuse) names.insert(name);
        if (editor.barPreview)
            for (auto& name:editor.bar.Names()) names.insert(std::move(name));
        if (names.empty()) names.insert("textures/common/caulk");
        editor.materials.assign(names.begin(),names.end());
    } else editor.materials=SpriteMaterials(editor.scene,editor.resourceKind==ResourceKind::WallSprites);
    HWND list=GetDlgItem(dialog,ID_MATERIALS);
    SendMessageW(list,WM_SETREDRAW,FALSE,0);
    SendMessageW(list,LB_RESETCONTENT,0,0);
    int index=0;
    for (size_t i=0;i<editor.materials.size();++i) {
        const auto& name=editor.materials[i];
        auto label=FromUtf8(name);
        const auto slash=name.find('/');
        unsigned tile=0,frame=0;
        if ((name.rfind("*j2me-editor/",0)==0 || name.rfind("*ds-editor/",0)==0) &&
            std::sscanf(name.c_str()+slash+1,"%u/%u",&tile,&frame)==2) {
            label=L"Sprite "+std::to_wstring(tile);
            if (frame) label+=L" / frame "+std::to_wstring(frame);
        }
        SendMessageW(list,LB_ADDSTRING,0,reinterpret_cast<LPARAM>(label.c_str()));
        if (name==selected || (textures && index==0 && selected=="textures/common/caulk" &&
            editor.scene.surfaces.count(name))) index=static_cast<int>(i);
    }
    SendMessageW(list,LB_SETCURSEL,editor.materials.empty() ? -1 : index,0);
    if (textures) editor.chosenMaterial=editor.materials[index];
    SendMessageW(list,WM_SETREDRAW,TRUE,0);
    InvalidateRect(list,nullptr,TRUE);
    const bool canReplace=g_isJarMode && (textures || (J2meIsWolfArchive() && !editor.materials.empty()));
    EnableMenuItem(GetMenu(dialog),ID_REPLACE_JAR_TEXTURE,MF_BYCOMMAND | (canReplace ? MF_ENABLED : MF_GRAYED));
    Thumbnail(dialog,editor);
}
void SyncSelection(Editor& editor) {
    editor.grid.SetSelection(editor.selected,editor.selectedObjects,editor.selectedVertices,editor.selectedEdges,editor.mode);
    editor.viewport.SetSelection(editor.selected,editor.selectedObjects,editor.selectedVertices,editor.selectedEdges,editor.mode);
    editor.viewport.SetSelectedFaces(editor.selectedFaces);
    ShowRotation(editor,nullptr);
}
std::string ExitStem(const Editor& editor,int slot) {
    if (const auto* stem=editor.host.levelStem(slot)) return stem;
    return std::to_string(slot);
}

std::string MaterializeLevelExits(const Editor& editor,std::string source,const Scene& scene) {
    if (scene.entities.empty() || !scene.worldEnd ||
        scene.entities.front().count("oe_exits_authored")) return source;
    bool found=false;
    const auto offset=NativeMapOffset(editor.nativeBytes);
    for (const auto& event:editor.native.events) {
        if (event.tile<0) continue;
        const Vec3 origin=offset+Vec3{float((event.tile%32)*64+32),-float((event.tile/32)*64+32),
            float(editor.native.floor)};
        std::set<int> slots;
        for (const auto& command:event.commands) {
            if (command.opcode!=2) continue;
            const int slot=int(command.argument&255)+1;
            if (!slots.insert(slot).second) continue;
            found=true;
            const Entity keys{{"classname","trigger_changelevel"},{"origin",VectorText(origin)},
                {"map",ExitStem(editor,slot)},{"oe_exit_source_tile",std::to_string(event.tile)},
                {"oe_exit_source_slot",std::to_string(slot)}};
            source+="\n{\n"+EntitySource(keys)+"}\n";
        }
    }
    if (!found) return source;
    auto world=scene.entities.front();
    world["oe_exits_authored"]="1";
    return ReplaceEntityKeys(std::move(source),scene.entityLocations.front(),world);
}

std::string DocumentMapSource(const Editor& editor,std::string bytes,const Scene& scene) {
    if (IsWolfMap(editor)) return bytes;
    if (!IsPackedMap(editor) && editor.nativeBytes.empty()) return bytes;
    auto source=MaterializeMapSprites(std::move(bytes),scene,editor.nativeMap,editor.nativePreview);
    if (editor.nativeBytes.empty() && !editor.packedScripts) return source;
    const auto withSprites=ParseMap(source);
    return MaterializeLevelExits(editor,std::move(source),withSprites);
}

void ShowScene(HWND dialog,Editor& editor,Scene scene,bool reset) {
    const bool hasNativeSource=!scene.entities.empty() && scene.entities.front().count("oe_native_map")!=0;
    const bool rebuild=IsPackedMap(editor) && RebuildsMap(scene);
    if (rebuild && !editor.scriptsBeforeRebuild) {
        editor.scriptsBeforeRebuild=editor.native;
        editor.native.events.clear();
        editor.native.eventTiles.clear();
        editor.native.commandTable.clear();
        editor.event=size_t(-1);
        editor.scriptsDirty=true;
    } else if (!rebuild && editor.scriptsBeforeRebuild) {
        editor.native=std::move(*editor.scriptsBeforeRebuild);
        editor.scriptsBeforeRebuild.reset();
        editor.event=size_t(-1);
        editor.scriptsDirty=true;
    }
    scene.hasCeilingOverride=hasNativeSource && editor.nativeMap.rfind("oe2_",0)==0;
    scene.gameCeiling=64;
    for (auto& object:scene.objects)
        if (object.rawSprite || (!object.levelExit && !object.door)) ResolveSpriteVisual(editor,object);
    if (hasNativeSource && !rebuild) for (const auto& object:editor.nativePreview)
        if (!object.rawSprite) scene.nativeObjects.push_back(object);
    if (hasNativeSource && (!editor.nativeBytes.empty() || HasCellCollision(editor))) scene.eyeHeight=36;
    if (hasNativeSource && !scene.hasSpawn && editor.native.spawnTile>=0 && editor.native.spawnTile<1024) {
        static constexpr float heading[]={180,0,90,270,45,135,315,225};
        const auto tile=editor.native.spawnTile;
        const Vec3 base=NativeMapOffset(editor.nativeBytes)+
            Vec3{float((tile%32)*64+32),-float((tile/32)*64+32),float(editor.native.floor)};
        scene.markers.push_back({base+Vec3{0,0,12},"Player start"});
        scene.spawn=base;
        scene.yaw=heading[editor.native.spawnDir&7];
        scene.hasSpawn=true;
    }
    if (hasNativeSource) for (const auto& event:editor.native.events) if (event.tile>=0 && !event.commands.empty()) {
        auto other=event;
        other.commands.erase(std::remove_if(other.commands.begin(),other.commands.end(),
            [](const NativeCommand& command) { return command.opcode==2; }),other.commands.end());
        if (other.commands.empty()) continue;
        auto label=EventLabel(other,editor.native.game);
        if (label.rfind("Trigger",0)==0) label="Trigger";
        else label.erase(label.find_last_of(' '));
        scene.markers.push_back({NativeMapOffset(editor.nativeBytes)+
            Vec3{float((event.tile%32)*64+32),-float((event.tile/32)*64+32),float(editor.native.floor+12)},std::move(label)});
    }
    editor.scene=std::move(scene);
    editor.wholeMapSelected=false;
    editor.mapDialogues=ReadMapDialogues(editor.scene);
    editor.stale=false;
    if (reset) {
        editor.selected.clear();
        editor.selectedObjects.clear();
        editor.ClearComponents();
        editor.mode=EditMode::Draw;
    } else {
        editor.selected.erase(editor.selected.lower_bound(editor.scene.shapes.size()),editor.selected.end());
        for (auto it=editor.selectedFaces.begin();it!=editor.selectedFaces.end();) {
            if (it->first>=editor.scene.shapes.size()) it=editor.selectedFaces.erase(it);
            else {
                auto& faces=it->second;
                faces.erase(faces.lower_bound(editor.scene.shapes[it->first].faces.size()),faces.end());
                if (faces.empty()) it=editor.selectedFaces.erase(it); else ++it;
            }
        }
        for (auto i=editor.selectedVertices.begin();i!=editor.selectedVertices.end();) {
            if (!editor.selected.count(i->first) || i->second>=editor.scene.shapes[i->first].handles.size())
                i=editor.selectedVertices.erase(i);
            else ++i;
        }
        for (auto i=editor.selectedEdges.begin();i!=editor.selectedEdges.end();) {
            if (!editor.selected.count(i->first) || i->second>=editor.scene.shapes[i->first].edges.size())
                i=editor.selectedEdges.erase(i);
            else ++i;
        }
        for (auto i=editor.selectedObjects.begin();i!=editor.selectedObjects.end();) {
            const auto [native,index]=*i;
            const bool valid=native ? index<editor.scene.nativeObjects.size() :
                std::any_of(editor.scene.objects.begin(),editor.scene.objects.end(),[&](const PlacedObject& o) {
                    return o.entity==index;
                });
            if (!valid) i=editor.selectedObjects.erase(i);
            else ++i;
        }
    }
    editor.grid.SetScene(editor.scene,reset);
    UpdateCollisionView(editor);
    editor.viewport.SetScene(editor.scene,reset);
    if (editor.cameraPreview.window) editor.cameraPreview.SetScene(editor.scene,reset);
    if (editor.cameraFreeView.window) editor.cameraFreeView.SetScene(editor.scene,reset);
    if (reset) {
        editor.cameraFreeFramed=false;
        if (editor.cameraFreeView.window) editor.cameraFreeView.SetStudioCamera(std::nullopt);
    }
    SyncSelection(editor);
    Catalog(dialog,editor);
    Hint(dialog,editor);
}
void SetDocument(HWND dialog,Editor& editor,std::wstring filename,const std::string& bytes,bool map,
                 std::string companion={},std::optional<JarMap> jarMap={}) {
    const auto scene=map ? ParseMap(bytes) : Scene{};
    const bool wasPacked=editor.jarMap && !editor.jarMap->chunks.empty();
    editor.undo.clear();
    editor.redo.clear();
    editor.clip.reset();
    editor.filename=std::move(filename);
    editor.nativeCompanion=std::move(companion);
    editor.jarMap=std::move(jarMap);
    editor.scriptsBeforeRebuild.reset();
    editor.nativeMap=std::filesystem::path(editor.filename).stem().string();
    for (const auto& keys:scene.entities) if (const auto original=keys.find("oe_native_map");original!=keys.end()) {
        editor.nativeMap=original->second;
        break;
    }
    editor.map=map;
    editor.page=map ? (editor.page>=2 ? editor.page : 0) : 1;
    editor.event=size_t(-1);
    SyncStudioTabs(editor);
    if (!map) {
        for (auto& material:ParseMaterialDecls(bytes)) {
            auto it=std::find_if(editor.declarations.begin(),editor.declarations.end(),
                [&](const auto& d){ return d.name==material.name; });
            if (it==editor.declarations.end()) {
                editor.declaration=editor.declarations.size();
                editor.declarations.push_back(std::move(material));
            } else {
                editor.declaration=it-editor.declarations.begin();
                *it=std::move(material);
            }
        }
    }
    ReadNativeDocument(editor);
    const auto content=WindowsLines(FromUtf8(map ? DocumentMapSource(editor,bytes,scene) : bytes));
    if (content.find(L'\0')!=std::wstring::npos || !SetDlgItemTextW(dialog,ID_TEXT,content.c_str()))
        throw std::runtime_error("Could not load the source into the editor.");
    SendDlgItemMessageW(dialog,ID_TEXT,EM_SETMODIFY,FALSE,0);
    editor.scriptsDirty=false;
    editor.sourceVisible=!map;
    CheckDlgButton(dialog,ID_SOURCE,editor.sourceVisible ? BST_CHECKED : BST_UNCHECKED);
    EnableWindow(GetDlgItem(dialog,ID_REFRESH),map);
    EnableWindow(GetDlgItem(dialog,ID_BUILD),map);
    EnableWindow(GetDlgItem(dialog,ID_SAVE),TRUE);
    const bool packed=editor.jarMap && !editor.jarMap->chunks.empty();
    ResetPlacement(dialog,editor);
    if (packed) {
        const auto& header=editor.jarMap->chunks.front();
        const size_t heightOffset=header[0]==11 ? 37 : 22;
        const int floor=header[heightOffset],ceiling=header[heightOffset+1];
        SetDlgItemInt(dialog,ID_LOW,floor,TRUE);
        SetDlgItemInt(dialog,ID_HIGH,ceiling>floor ? ceiling : floor+64,TRUE);
    } else if (wasPacked) {
        SetDlgItemInt(dialog,ID_LOW,0,TRUE);
        SetDlgItemInt(dialog,ID_HIGH,64,TRUE);
    }
    if (editor.jarMap) {
        SetGrid(dialog,editor,packed ? 6 : 3);
    }
    SetDlgItemTextW(dialog,ID_SAVE,editor.jarMap ? L"Save JAR..." : L"Save As");
    ModifyMenuW(GetMenu(dialog),ID_SAVE,MF_BYCOMMAND | MF_STRING,ID_SAVE,
        editor.jarMap ? L"&Save JAR As..." : L"&Save As...");
    SetWindowTextW(dialog,(L"OE SDK - "+editor.filename).c_str());
    Layout(dialog,editor);
    ShowScene(dialog,editor,map ? ParseMap(Source(dialog)) : Scene{},true);
    if (editor.page) RefreshStudio(dialog,editor);
}
void OpenAsset(HWND dialog,Editor& editor) {
    auto index=SendDlgItemMessageW(dialog,ID_ASSETS,CB_GETCURSEL,0,0);
    if (index<0 || static_cast<size_t>(index)>=editor.assets.size() || !DiscardChanges(dialog)) return;
    const auto& path=editor.assets[index];
    const auto filename=std::filesystem::path(FromUtf8(path)).filename();
    if (g_isJarMode && J2meIsWolfArchive() && _wcsicmp(filename.extension().c_str(),L".bin")==0) {
        JarMap map;
        map.entry=path;
        map.wolf=true;
        const auto stem=filename.stem().string();
        if (stem.size()!=5 || stem[3]<'0' || stem[3]>'9' || stem[4]<'0' || stem[4]>'9')
            throw std::runtime_error("Invalid Wolf RPG level name.");
        map.slot=1+10*(stem[3]-'0')+stem[4]-'0';
        auto companion=ReadAsset(editor.host,path);
        const auto source=ImportWolfJ2meMap(companion,stem);
        const auto sourceName=std::filesystem::path(filename).replace_extension(L".map");
        SetDocument(dialog,editor,sourceName.wstring(),source,true,std::move(companion),std::move(map));
        return;
    }
    if (g_isJarMode && _wcsicmp(filename.extension().c_str(),L".bsp")==0) {
        JarMap map;
        map.entry=path;
        const auto stem=filename.stem().string();
        std::string source,companion;
        if (J2meIsPackedArchive()) {
            if (stem.size()!=4 || stem.compare(0,2,"m_")!=0 ||
                stem[2]<'0' || stem[2]>'9' || stem[3]<'0' || stem[3]>'9')
                throw std::runtime_error("Invalid level name for this J2ME archive.");
            map.slot=10*(stem[2]-'0')+(stem[3]-'0');
            if (!J2meReadPackedMap(map.slot,map.chunks)) {
                const char* error=J2meGetLastError();
                throw std::runtime_error(error ? error : "Could not read the level from maps.idx.");
            }
            map.flatIds=editor.bar.J2meFlatIds(map.slot);
            map.wallOverrides=ReadWallOverrides(editor,map.slot);
            source=ImportJ2meBsp(map.chunks,stem,map.flatIds,map.wallOverrides);
        } else {
            companion=ReadAsset(editor.host,path);
            if (companion.empty()) throw std::runtime_error("Could not read the BSP from the JAR.");
            source=ImportJ2meBsp(companion,stem);
        }
        auto sourceName=filename;
        sourceName.replace_extension(L".map");
        SetDocument(dialog,editor,sourceName.wstring(),source,true,std::move(companion),std::move(map));
        return;
    }
    const auto size=editor.host.readFile(path.c_str(),nullptr);
    if (size<0 || size>MaxSourceBytes) throw std::runtime_error("Source is missing or larger than 8 MiB.");
    auto bytes=ReadAsset(editor.host,path);
    if (size && bytes.empty()) throw std::runtime_error("Could not read the source file.");
    const bool map=_wcsicmp(filename.extension().c_str(),L".map")==0;
    const auto companion=path.substr(0,path.size()-4)+".bsp";
    SetDocument(dialog,editor,filename.wstring(),bytes,map,map ? ReadAsset(editor.host,companion) : std::string{});
}

constexpr char EmptyMapSource[]="Version 2\n{\n\"classname\" \"worldspawn\"\n}\n";

void RefreshArchiveAssets(HWND dialog,Editor& editor) {
    editor.assets.clear();
    SendDlgItemMessageW(dialog,ID_ASSETS,CB_RESETCONTENT,0,0);
    if (g_isJarMode) AddAssets(dialog,editor,"",".bsp");
    AddAssets(dialog,editor,"maps",".map");
    AddAssets(dialog,editor,"materials",".mtr");
    if (!editor.assets.empty()) SendDlgItemMessageW(dialog,ID_ASSETS,CB_SETCURSEL,0,0);
    EnableWindow(GetDlgItem(dialog,ID_OPEN_ASSET),!editor.assets.empty());

    EnableMenuItem(GetMenu(dialog),ID_REPLACE_JAR_TEXTURE,MF_BYCOMMAND |
        (g_isJarMode && editor.resourceKind==ResourceKind::Materials ? MF_ENABLED : MF_GRAYED));
    EnableMenuItem(GetMenu(dialog),ID_ADD_JAR_TEXTURE,MF_BYCOMMAND |
        (g_isJarMode && J2meIsPackedArchive() ? MF_ENABLED : MF_GRAYED));
    EnableMenuItem(GetMenu(dialog),ID_EXPORT_MOD,MF_BYCOMMAND | (g_isJarMode ? MF_ENABLED : MF_GRAYED));
    EnableMenuItem(GetMenu(dialog),ID_INSTALL_MOD,MF_BYCOMMAND | (g_isJarMode ? MF_ENABLED : MF_GRAYED));
    EnableMenuItem(GetMenu(dialog),ID_JAR_RESOURCES,MF_BYCOMMAND | (g_isJarMode ? MF_ENABLED : MF_GRAYED));
    EnableMenuItem(GetMenu(dialog),ID_EDIT_J2ME_WEAPONS,
        MF_BYCOMMAND | (g_isJarMode && J2meIsPackedArchive() ? MF_ENABLED : MF_GRAYED));
    EnableMenuItem(GetMenu(dialog),ID_PLACE_J2ME_WEAPON,
        MF_BYCOMMAND | (g_isJarMode && SupportsJ2meWeaponExpansion() ? MF_ENABLED : MF_GRAYED));

    editor.declarations.clear();
    editor.declaration=size_t(-1);
    editor.diffuse.clear();
    editor.chosenMaterial="textures/common/caulk";
    editor.actorImages.clear();
    editor.actorShapes.clear();
    editor.dsModels.clear();
    editor.doorImages.clear();
    editor.dsSpriteSizes.clear();
    editor.objectNames.clear();
    editor.bar=BarTextures{};
    editor.j2meSprites=J2meSpriteAssets{};
    editor.barPreview=g_isJarMode;

    SendDlgItemMessageW(dialog,ID_TEXTURE_SOURCE,CB_SETCURSEL,editor.barPreview ? 1 : 0,0);
    EnableWindow(GetDlgItem(dialog,ID_TEXTURE_SOURCE),g_isJarMode);
    if (editor.barPreview) editor.bar.Load(editor.host);
    LoadMaterials(editor);
    editor.viewport.SetBarTextures(editor.barPreview ? &editor.bar : nullptr);
    editor.viewport.InvalidateAssetTextures();
    SetStudioViewMaterials(editor);
    editor.cameraPreview.InvalidateAssetTextures();
    editor.cameraFreeView.InvalidateAssetTextures();
}

std::filesystem::path ChooseInputFile(HWND dialog,const wchar_t* filter,const wchar_t* title=nullptr) {
    wchar_t path[32768]{};
    OPENFILENAMEW picker{};
    picker.lStructSize=sizeof(picker);
    picker.hwndOwner=dialog;
    picker.lpstrFilter=filter;
    picker.lpstrTitle=title;
    picker.lpstrFile=path;
    picker.nMaxFile=ARRAYSIZE(path);
    picker.Flags=OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
    return GetOpenFileNameW(&picker) ? std::filesystem::path(path) : std::filesystem::path{};
}

void ShowArchive(HWND dialog,Editor& editor) {
    RefreshArchiveAssets(dialog,editor);
    SetDocument(dialog,editor,L"untitled.map",EmptyMapSource,true);
    if (!editor.assets.empty()) OpenAsset(dialog,editor);
}

void OpenJar(HWND dialog,Editor& editor) {
    const auto path=ChooseInputFile(dialog,L"Orcs & Elves Java ME archive\0*.jar\0");
    if (path.empty() || !DiscardChanges(dialog)) return;
    auto original=ReadJ2meModFile(path);
    if (!HostOpenJar(path.wstring())) {
        const auto* error=HostGetLastError();
        throw std::runtime_error(error ? error : "Could not open the Orcs & Elves JAR.");
    }
    editor.originalJar=std::move(original);
    editor.savedJarPath.clear();
    ShowArchive(dialog,editor);
}

void OpenDisk(HWND dialog,Editor& editor) {
    if (!DiscardChanges(dialog)) return;
    wchar_t path[32768]{};
    OPENFILENAMEW picker{};
    picker.lStructSize=sizeof(picker);
    picker.hwndOwner=dialog;
    picker.lpstrFilter=L"Map and material sources\0*.map;*.mtr\0";
    picker.lpstrFile=path;
    picker.nMaxFile=ARRAYSIZE(path);
    picker.Flags=OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
    if (!GetOpenFileNameW(&picker)) return;
    const std::filesystem::path file(path);
    auto extension=file.extension().wstring();
    const bool map=_wcsicmp(extension.c_str(),L".map")==0;
    if (!map && _wcsicmp(extension.c_str(),L".mtr")!=0)
        throw std::runtime_error("Choose a .map or .mtr file.");
    std::ifstream input(file,std::ios::binary | std::ios::ate);
    const auto size=input.tellg();
    if (size<0 || size>MaxSourceBytes) throw std::runtime_error("Source is missing or larger than 8 MiB.");
    std::string bytes(static_cast<size_t>(size),'\0');
    input.seekg(0);
    if (!input.read(bytes.data(),size)) throw std::runtime_error("Could not read the source file.");
    std::string companion;
    if (map) {
        auto bsp=file;
        std::ifstream native(bsp.replace_extension(L".bsp"),std::ios::binary | std::ios::ate);
        const auto length=native.tellg();
        if (length>0 && length<=MaxSourceBytes) {
            companion.resize(static_cast<size_t>(length));
            native.seekg(0);
            if (!native.read(companion.data(),length)) companion.clear();
        }
    }
    SetDocument(dialog,editor,file.filename().wstring(),bytes,map,std::move(companion));
}
bool ChooseOutput(HWND dialog,wchar_t (&path)[32768],const wchar_t* filter,const wchar_t* extension) {
    OPENFILENAMEW picker{};
    picker.lStructSize=sizeof(picker);
    picker.hwndOwner=dialog;
    picker.lpstrFilter=filter;
    picker.lpstrDefExt=extension;
    picker.lpstrFile=path;
    picker.nMaxFile=ARRAYSIZE(path);
    picker.Flags=OFN_OVERWRITEPROMPT | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
    return GetSaveFileNameW(&picker)!=FALSE;
}

bool ChooseJarOutput(HWND dialog,const Editor& editor,wchar_t (&path)[32768]) {
    auto destination=std::filesystem::path(g_jarPath);
    if (editor.savedJarPath!=g_jarPath)
        destination.replace_filename(destination.stem().wstring()+L"-edited.jar");
    return !wcscpy_s(path,destination.c_str()) && ChooseOutput(dialog,path,L"J2ME archive\0*.jar\0",L"jar");
}

std::optional<Image> ChooseTextureImage(HWND dialog,const wchar_t* title) {
    const auto path=ChooseInputFile(dialog,L"Image files\0*.png;*.bmp;*.jpg;*.jpeg;*.tga\0All files\0*.*\0",title);
    if (path.empty()) return std::nullopt;
    auto image=ReadImageFile(path.wstring(),2048);
    if (image.rgba.empty()) throw std::runtime_error("Could not read the texture image.");
    return image;
}

void ReloadSavedJarTextures(HWND dialog,Editor& editor) {
    editor.savedJarPath=g_jarPath;
    editor.bar=BarTextures{};
    editor.bar.Load(editor.host);
    editor.barPreview=true;
    SendDlgItemMessageW(dialog,ID_TEXTURE_SOURCE,CB_SETCURSEL,1,0);
    editor.viewport.SetBarTextures(&editor.bar);
    editor.viewport.InvalidateAssetTextures();
    SetStudioViewMaterials(editor);
    if (editor.cameraPreview.window) editor.cameraPreview.InvalidateAssetTextures();
    if (editor.cameraFreeView.window) editor.cameraFreeView.InvalidateAssetTextures();
    Catalog(dialog,editor);
}

void AddJarTexture(HWND dialog,Editor& editor) {
    if (!g_isJarMode || !J2meIsPackedArchive()) return;
    const auto image=ChooseTextureImage(dialog,L"Choose an image for the new wall texture");
    if (!image) return;
    auto edit=EncodeNewJ2meWallTexture(*image);
    wchar_t path[32768];
    if (!ChooseJarOutput(dialog,editor,path)) return;
    if (!J2meStageEntries(std::move(edit.entries),std::move(edit.additions)) || !HostSaveJarToFile(path)) {
        const auto* error=HostGetLastError();
        throw std::runtime_error(error ? error : "Could not add the texture to the J2ME archive.");
    }
    editor.resourceKind=ResourceKind::Materials;
    SendDlgItemMessageW(dialog,ID_MATERIAL_KIND,CB_SETCURSEL,0,0);
    editor.chosenMaterial=edit.material;
    ReloadSavedJarTextures(dialog,editor);
    const auto status=L"Added "+FromUtf8(edit.material)+L". Select a wall and click this texture to apply it.";
    SetDlgItemTextW(dialog,ID_HINT,status.c_str());
}

void ReplaceJarTexture(HWND dialog,Editor& editor) {
    if (!g_isJarMode) return;
    const bool wolf=J2meIsWolfArchive();
    const auto material=wolf ? SelectedResource(dialog,editor) : editor.chosenMaterial;
    if (wolf ? material.rfind("textures/wolf/",0)!=0 :
        (material.rfind("textures/oe2/wall_",0)!=0 && material.rfind("textures/oe2/flat_",0)!=0))
        throw std::runtime_error(wolf ? "Select a Wolf RPG texture or sprite from the list." :
            "Select a wall, floor or ceiling texture from the JAR material list.");

    const auto image=ChooseTextureImage(dialog,L"Choose a replacement texture");
    if (!image) return;
    auto edit=wolf ? EncodeWolfTexture(material,*image) : EncodeJ2meTexture(material,*image);
    if (!edit.affectedMaterials.empty()) {
        std::wstring prompt=L"The same texel data is used by these other materials:\n";
        size_t shown=0;
        for (const auto& alias:edit.affectedMaterials) {
            if (shown==8) {
                prompt+=L"\nand "+std::to_wstring(edit.affectedMaterials.size()-shown)+L" more";
                break;
            }
            prompt+=L"\n"+FromUtf8(alias);
            ++shown;
        }
        prompt+=L"\n\nReplace the shared texture?";
        if (MessageBoxW(dialog,prompt.c_str(),L"Replace shared JAR texture",
                        MB_YESNO | MB_ICONQUESTION | MB_DEFBUTTON2)!=IDYES) return;
    }
    wchar_t path[32768];
    if (!ChooseJarOutput(dialog,editor,path)) return;
    if (!HostSaveJarEntriesToFile(path,std::move(edit.entries),{})) {
        const auto* error=HostGetLastError();
        throw std::runtime_error(error ? error : "Could not save the texture in the J2ME archive.");
    }

    ReloadSavedJarTextures(dialog,editor);
    const auto filename=std::filesystem::path(path).filename().wstring();
    const auto saved=L"Saved "+FromUtf8(material)+L" ("+std::to_wstring(edit.width)+L" x "+
        std::to_wstring(edit.height)+L") to "+filename+L".";
    SetDlgItemTextW(dialog,ID_HINT,saved.c_str());
}
std::filesystem::path OutputTemp(const std::filesystem::path& target) {
    wchar_t temp[MAX_PATH];
    if (!GetTempFileNameW(target.parent_path().c_str(),L"oe",0,temp))
        throw std::runtime_error("Could not create a temporary file beside the destination.");
    return temp;
}
std::filesystem::path StageOutput(const std::filesystem::path& target,std::string_view bytes) {
    const auto temp=OutputTemp(target);
    std::ofstream output(temp,std::ios::binary | std::ios::trunc);
    output.write(bytes.data(),bytes.size());
    output.close();
    if (!output) {
        DeleteFileW(temp.c_str());
        throw std::runtime_error("Could not write the output file.");
    }
    return temp;
}
void WriteOutput(const std::filesystem::path& target,const std::string& bytes) {
    const auto temp=StageOutput(target,bytes);
    if (!MoveFileExW(temp.c_str(),target.c_str(),MOVEFILE_REPLACE_EXISTING)) {
        DeleteFileW(temp.c_str());
        throw std::runtime_error("Could not replace the output file.");
    }
}

struct MapOutput {
    std::filesystem::path target, staged, backup;
    std::string_view bytes;
    bool replaced=false;
};

void WriteCompiledMap(std::array<MapOutput,3>& files) {
    try {
        for (auto& file:files) {
            if (file.bytes.empty()) continue;
            file.staged=StageOutput(file.target,file.bytes);
            if (std::filesystem::exists(file.target)) {
                file.backup=OutputTemp(file.target);
                if (!CopyFileW(file.target.c_str(),file.backup.c_str(),FALSE))
                    throw std::runtime_error("Could not back up the matching map files.");
            }
        }
        for (auto& file:files) {
            if (file.staged.empty()) continue;
            if (!MoveFileExW(file.staged.c_str(),file.target.c_str(),MOVEFILE_REPLACE_EXISTING))
                throw std::runtime_error("Could not replace the matching map files.");
            file.replaced=true;
        }
    } catch (...) {
        bool restored=true;
        for (auto& file:files) {
            if (file.replaced && !file.backup.empty()) {
                if (!MoveFileExW(file.backup.c_str(),file.target.c_str(),MOVEFILE_REPLACE_EXISTING)) {
                    restored=false;
                    continue;
                }
            } else if (file.replaced && !DeleteFileW(file.target.c_str())) {
                restored=false;
            }
            if (!file.staged.empty()) DeleteFileW(file.staged.c_str());
            if (!file.backup.empty()) DeleteFileW(file.backup.c_str());
        }
        if (!restored) throw std::runtime_error("Could not restore all map files. Backup files are beside the destination.");
        throw;
    }
    for (const auto& file:files)
        if (!file.backup.empty()) DeleteFileW(file.backup.c_str());
}
std::string CompileJarBsp(const Editor& editor,const Scene& scene) {
    if (IsWolfMap(editor)) {
        const auto& map=*editor.jarMap;
        return CompileWolfJ2meMap(WolfEventBase(editor),scene,CollisionOverrides(scene),
            map.wolfCameras ? &*map.wolfCameras : nullptr);
    }
    auto original=editor.nativeCompanion;
    if (!editor.nativeBytes.empty()) {
        if (editor.scriptsDirty || editor.jarMap->scriptsEdited)
            original=WriteNativeScripts(original,editor.native);
        original=CompileLevelExits(editor,scene,Game::OE2,std::move(original),true);
        original=CompileNativeObjects(scene,Game::OE2,original);
    }
    return CompileJ2meGeometry(original,scene);
}

void StageWallOverrides(int slot,const J2meWallOverrides& walls,
                        std::map<std::string,std::vector<uint8_t>>& replacements,
                        std::map<std::string,std::vector<uint8_t>>& additions) {
    const auto name=WallOverridesEntry(slot);
    std::vector<uint8_t> old;
    const bool exists=J2meReadRawEntry(name.c_str(),old,1500);
    if (walls.empty() && !exists) return;
    std::vector<uint8_t> bytes;
    bytes.reserve(walls.size()*2);
    for (const auto& pair:walls) bytes.insert(bytes.end(),pair.begin(),pair.end());
    if (bytes!=old) (exists ? replacements : additions).emplace(name,std::move(bytes));
    if (walls.empty()) return;

    std::vector<uint8_t> renderer;
    if (!J2meReadRawEntry("k.class",renderer,256*1024))
        throw std::runtime_error("This JAR needs the supported OE2 renderer to use more wall textures.");
    auto patched=PatchJ2meExtendedWallRenderer(PatchJ2meWallPageCapacity(renderer));
    if (patched!=renderer) replacements.emplace("k.class",std::move(patched));
    const auto resource=FindResourceW(instance,MAKEINTRESOURCEW(ID_J2ME_WALL_HELPER),MAKEINTRESOURCEW(10));
    const auto handle=resource ? LoadResource(instance,resource) : nullptr;
    const auto* data=handle ? static_cast<const uint8_t*>(LockResource(handle)) : nullptr;
    const auto length=resource ? SizeofResource(instance,resource) : 0;
    if (!data || !length) throw std::runtime_error("The extended wall texture helper is missing.");
    std::vector<uint8_t> existing;
    if (!J2meReadRawEntry(WallHelperEntry,existing,16384))
        additions.emplace(WallHelperEntry,std::vector<uint8_t>(data,data+length));
    else if (!std::equal(data,data+length,existing.begin(),existing.end()))
        throw std::runtime_error("This JAR contains a different extended wall texture helper.");
}

void SaveJarMap(HWND dialog,Editor& editor,std::optional<J2mePickupPlacement> pickup={}) {
    auto& map=*editor.jarMap;
    const auto& scene=editor.scene;
    std::optional<J2meMapChunks> scripts;
    std::map<std::string,std::vector<uint8_t>> scriptEntries;
    std::map<std::string,std::vector<uint8_t>> newEntries;
    if (IsWolfMap(editor) && !map.wolfStrings.empty()) scriptEntries=EncodeWolfMapStrings(map.slot,map.wolfStrings);
    if (IsPackedMap(editor)) {
        if (editor.scriptsDirty && !editor.packedScripts) throw std::runtime_error("The JAR map scripts are unavailable.");
        if (editor.packedScripts) {
            auto native=editor.native;
            const auto exits=CollectLevelExits(editor,scene,{});
            const bool authored=!scene.entities.empty() && scene.entities.front().count("oe_exits_authored")!=0;
            const bool exitsChanged=(!exits.empty() || authored) && UpdateLevelExits(native,exits,true);
            if (editor.scriptsDirty || exitsChanged) {
                scripts.emplace(map.chunks);
                scriptEntries=WriteJ2meScripts(*scripts,map.slot,native,editor.dialogueLocale);
            }
        }
    }
    J2meWallOverrides extendedWalls;
    auto chunks=IsPackedMap(editor) ? CompileJ2meGeometry(scripts ? *scripts : map.chunks,scene,map.flatIds,
        CollisionOverrides(scene),map.wallOverrides,EditorGame(editor)==Game::OE2 ? &extendedWalls : nullptr)
        : J2meMapChunks{};
    auto bsp=IsPackedMap(editor) ? std::string{} : CompileJarBsp(editor,scene);
    std::string updatedSource;
    if (pickup || map.originalWeaponPickups) {
        auto bindings=ReadJ2meWeaponPickups();
        const auto before=EncodeJ2meWeaponPickups(bindings);
        if (RebuildsMap(scene)) {
            for (auto& binding:bindings) if (binding.map==unsigned(map.slot)) binding={};
        } else if (map.originalWeaponPickups) {
            const auto active=ReadJ2mePlacedObjects(chunks);
            const auto exists=[&](unsigned index) {
                return std::any_of(active.begin(),active.end(),[&](const auto& sprite) {
                    return sprite.spriteIndex==int(index);
                });
            };
            for (size_t i=0;i<bindings.size();++i) {
                auto& binding=bindings[i];
                if (binding.map==unsigned(map.slot) && !exists(binding.sprite)) binding={};
                const auto& original=map.originalWeaponPickups->at(i);
                if (!binding.map && original.map==unsigned(map.slot) && exists(original.sprite)) binding=original;
            }
        }
        if (pickup) {
            auto& binding=bindings.at(pickup->weapon-FirstExtraJ2meWeapon);
            if (binding.map) throw std::runtime_error("This custom weapon already has a pickup.");
            binding={static_cast<unsigned>(map.slot),AppendJ2meWeaponSprite(chunks,pickup->x,pickup->y)};
            updatedSource=ImportJ2meBsp(chunks,editor.nativeMap,map.flatIds,extendedWalls);
        }
        auto after=EncodeJ2meWeaponPickups(bindings);
        if (after!=before) scriptEntries.emplace(J2meWeaponPickupEntry,std::move(after));
    }
    if (!chunks.empty() && EditorGame(editor)==Game::OE2)
        StageWallOverrides(map.slot,extendedWalls,scriptEntries,newEntries);
    if (!chunks.empty() && map.lastPackedSave) ReconcileJ2meWorldRevision(chunks,*map.lastPackedSave);
    wchar_t path[32768];
    if (!ChooseJarOutput(dialog,editor,path)) return;
    if (!chunks.empty()) {
        if (!J2meSavePackedMap(map.slot,chunks,std::move(scriptEntries),std::move(newEntries))) {
            const char* error=J2meGetLastError();
            throw std::runtime_error(error ? error : "Could not prepare the packed J2ME map.");
        }
    } else if (IsWolfMap(editor)) {
        scriptEntries.emplace(map.entry,std::vector<uint8_t>(bsp.begin(),bsp.end()));
        if (!J2meStageEntries(std::move(scriptEntries))) {
            const auto* error=J2meGetLastError();
            throw std::runtime_error(error ? error : "Could not prepare the Wolf RPG map.");
        }
    } else if (!HostSaveFileToJar(map.entry.c_str(),bsp.data(),static_cast<int>(bsp.size()))) {
        const char* error=HostGetLastError();
        throw std::runtime_error(error ? error : "Could not prepare the J2ME BSP.");
    }
    if (!HostSaveJarToFile(path)) {
        const char* error=HostGetLastError();
        throw std::runtime_error(error ? error : "Could not save the J2ME archive.");
    }
    editor.savedJarPath=g_jarPath;
    if (pickup) {
        auto updated=std::move(map);
        updated.chunks=std::move(chunks);
        updated.wallOverrides=std::move(extendedWalls);
        updated.lastPackedSave.reset();
        SetDocument(dialog,editor,editor.filename,updatedSource,true,{},std::move(updated));
    } else {
        if (!chunks.empty()) map.lastPackedSave=std::move(chunks);
        if (map.wolf) {
            map.lastWolfSave=std::move(bsp);
            map.wolfStrings.clear();
        }
        if (scripts) map.chunks=std::move(*scripts);
        else if (!IsPackedMap(editor) && editor.scriptsDirty) map.scriptsEdited=true;
    }
    SendDlgItemMessageW(dialog,ID_TEXT,EM_SETMODIFY,FALSE,0);
    SetWindowTextW(dialog,(L"OE SDK - "+editor.filename+L" (saved to "+
        std::filesystem::path(path).filename().wstring()+L")").c_str());
    editor.scriptsDirty=false;
}

void PlaceCustomWeapon(HWND dialog,Editor& editor,std::optional<Vec3> location={}) {
    if (!IsPackedMap(editor)) throw std::runtime_error("Open a map in an OE2 v481 JAR first.");
    auto point=location.value_or(editor.scene.spawn);
    if (!location && editor.selectedObjects.size()==1)
        if (const auto* object=FindObject(editor.scene,*editor.selectedObjects.begin())) point=object->origin;
    const auto x=static_cast<unsigned>(std::clamp(int(point.x/64),0,31));
    const auto y=static_cast<unsigned>(std::clamp(int(-point.y/64),0,31));
    if (const auto weapon=OpenJ2mePickupEditor(instance,dialog,x,y)) {
        ShowScene(dialog,editor,ParseMap(Source(dialog)),false);
        SaveJarMap(dialog,editor,weapon);
    }
}

void SaveAsset(HWND dialog,Editor& editor) {
    const auto bytes=Source(dialog);
    if (editor.map) ShowScene(dialog,editor,ParseMap(bytes),false);

    if (editor.jarMap) {
        SaveJarMap(dialog,editor);
        return;
    }

    // Если источник — .bar, сохраняем карту напрямую обратно в архив
    if (g_isBarMode && editor.map && !editor.nativeMap.empty()) {
        // Извлекаем ID ресурса из nativeMap (например "oe1_6000" -> 6000)
        const auto& nm = editor.nativeMap;
        size_t us = nm.rfind('_');
        if (us != std::string::npos && us + 1 < nm.size()) {
            int resId = std::atoi(nm.c_str() + us + 1);
            const char* barName = nm.c_str();
            // Карты в .bar обычно gzip-сжаты
            bool gzip = true;
            if (HostSaveFileToBar(resId, barName, bytes.data(), (int)bytes.size(), gzip)) {
                // Перезаписываем исходный .bar файл на диск
                if (HostSaveBarToFile(g_barPath)) {
                    SendDlgItemMessageW(dialog,ID_TEXT,EM_SETMODIFY,FALSE,0);
                    editor.scriptsDirty=false;
                    SetWindowTextW(dialog,(L"OE SDK - "+editor.filename+L" (saved to .bar)").c_str());
                    return;
                }
            }
            MessageBoxW(dialog,L"Failed to save map to .bar.",L"OE SDK",MB_OK|MB_ICONERROR);
            return;
        }
    }

    wchar_t path[32768];
    if (wcscpy_s(path,editor.filename.c_str())) return;
    if (!ChooseOutput(dialog,path,editor.map ? L"Map source\0*.map\0" : L"Material source\0*.mtr\0",
        editor.map ? L"map" : L"mtr")) return;
    const std::filesystem::path target(path);
    WriteOutput(target,bytes);
    editor.filename=target.filename().wstring();
    SetWindowTextW(dialog,(L"OE SDK - "+editor.filename).c_str());
    SendDlgItemMessageW(dialog,ID_TEXT,EM_SETMODIFY,FALSE,0);
}

void ExportMod(HWND dialog,Editor& editor) {
    if (!g_isJarMode) return;
    const auto unsaved=[&] {
        return editor.jarMap && (editor.scriptsDirty || SendDlgItemMessageW(dialog,ID_TEXT,EM_GETMODIFY,0,0));
    };
    if (unsaved()) SaveAsset(dialog,editor);
    if (unsaved()) return;

    const std::filesystem::path archive(g_jarPath);
    const auto edited=ReadJ2meModFile(archive);
    const auto* original=&editor.originalJar;
    std::vector<uint8_t> selectedBase;
    if (original->empty() || *original==edited) {
        const auto basePath=ChooseInputFile(dialog,L"Original Java ME archive\0*.jar\0",L"Choose the original JAR for this mod");
        if (basePath.empty()) return;
        selectedBase=ReadJ2meModFile(basePath);
        original=&selectedBase;
    }
    auto destination=archive;
    destination.replace_extension(L".oemod");
    wchar_t path[32768];
    if (wcscpy_s(path,destination.c_str()) || !ChooseOutput(dialog,path,L"Orcs & Elves mod\0*.oemod\0",L"oemod")) return;
    ExportJ2meMod(*original,edited,path);
    const auto status=L"Exported "+std::filesystem::path(path).filename().wstring()+L".";
    SetDlgItemTextW(dialog,ID_HINT,status.c_str());
}

void InstallMod(HWND dialog,Editor& editor) {
    if (!g_isJarMode) return;
    const auto mod=ChooseInputFile(dialog,L"Orcs & Elves mod\0*.oemod\0");
    if (mod.empty()) return;
    const std::filesystem::path archive(g_jarPath);
    auto original=ReadJ2meModFile(archive);
    auto changes=ReadJ2meMod(original,mod);
    if (!DiscardChanges(dialog)) return;
    const auto destination=archive.parent_path()/(archive.stem().wstring()+L"-modded.jar");
    wchar_t path[32768];
    if (wcscpy_s(path,destination.c_str()) || !ChooseOutput(dialog,path,L"J2ME archive\0*.jar\0",L"jar")) return;
    if (!J2meStageEntries(std::move(changes.replacements),std::move(changes.additions)) || !HostSaveJarToFile(path)) {
        const auto* error=HostGetLastError();
        throw std::runtime_error(error ? error : "Could not install the mod in the JAR.");
    }
    editor.originalJar=std::move(original);
    editor.savedJarPath=g_jarPath;
    ShowArchive(dialog,editor);
    const auto status=L"Installed "+mod.filename().wstring()+L" in "+std::filesystem::path(path).filename().wstring()+L".";
    SetDlgItemTextW(dialog,ID_HINT,status.c_str());
}

std::string NativeTemplate(HWND dialog) {
    wchar_t path[32768]{};
    OPENFILENAMEW picker{};
    picker.lStructSize=sizeof(picker);
    picker.hwndOwner=dialog;
    picker.lpstrFilter=L"Original Orcs & Elves BSP\0*.bsp\0";
    picker.lpstrTitle=L"Choose the original BSP for this map";
    picker.lpstrFile=path;
    picker.nMaxFile=ARRAYSIZE(path);
    picker.Flags=OFN_FILEMUSTEXIST | OFN_NOCHANGEDIR;
    if (!GetOpenFileNameW(&picker)) return {};
    std::ifstream file(std::filesystem::path(path),std::ios::binary | std::ios::ate);
    const auto size=file.tellg();
    if (size<=0 || size>MaxSourceBytes) throw std::runtime_error("Invalid or oversized native map template.");
    std::string bytes(static_cast<size_t>(size),'\0');
    file.seekg(0);
    if (!file.read(bytes.data(),size)) throw std::runtime_error("Could not read the native map template.");
    return bytes;
}
std::string GameResource(const Editor& editor,int id,const char* cartridge=nullptr) {
    const auto read=[&](void* ptr,int capacity) {
        if (cartridge) return editor.host.readCartridge ? editor.host.readCartridge(cartridge,ptr,capacity) : -1;
        return editor.host.readResource ? editor.host.readResource(id,ptr,capacity) : -1;
    };
    const auto size=read(nullptr,0);
    if (size<=0 || size>MaxSourceBytes) return {};
    std::string bytes(size,'\0');
    return read(bytes.data(),size)==size ? bytes : std::string{};
}
uint32_t ReadWord(std::string_view bytes,size_t offset,int count) {
    if (offset>bytes.size() || size_t(count)>bytes.size()-offset) throw std::out_of_range("Truncated native resource.");
    uint32_t value=0;
    for (int i=0;i<count;++i) value|=uint32_t(uint8_t(bytes[offset+i]))<<(8*i);
    return value;
}
std::vector<std::string> SplitStrings(std::string_view text) {
    std::vector<std::string> result;
    while (!text.empty()) {
        const auto stop=text.find('\0');
        result.emplace_back(text.substr(0,stop));
        if (stop==text.npos) break;
        text.remove_prefix(stop+1);
    }
    return result;
}
std::string FindNativeTemplate(const Editor& editor,int format) {
    if (!editor.host.game) return {};
    const std::string game=editor.host.game;
    const auto& name=editor.nativeMap;
    if (format==4 && game=="oeds" && name.rfind("oeds_map_",0)==0 &&
        name.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_")==name.npos)
        return GameResource(editor,0,("maps/"+name.substr(5)+".bsp").c_str());
    const std::string prefix=format==2 && game=="oe" ? "oe1_" : format==3 && game=="oe2" ? "oe2_" : "";
    if (prefix.empty() || name.rfind(prefix,0)!=0) return {};
    const auto id=name.substr(prefix.size());
    if (id.empty() || id.size()>4 || id.find_first_not_of("0123456789")!=id.npos) return {};
    const auto value=std::stoi(id);
    if ((format==2 && (value<6000 || value>6009)) || (format==3 && (value<2000 || value>2013))) return {};
    return GameResource(editor,value);
}
std::string ActorImage(Editor& editor,int tile,int animationFrame) {
    const auto [cached,inserted]=editor.actorImages.try_emplace((tile<<8)|animationFrame);
    if (!inserted) return cached->second;
    if (editor.host.game && std::string_view(editor.host.game)=="oeds")
        return cached->second="*ds-editor/"+std::to_string(tile)+"/"+std::to_string(animationFrame);
    const bool oe2=editor.host.game && std::string_view(editor.host.game)=="oe2";
    const auto maps=GameResource(editor,oe2 ? 1004 : 5007);
    const auto shapes=GameResource(editor,oe2 ? 1005 : 5006);
    const auto value=[](std::string_view bytes,size_t offset,unsigned count) {
        if (offset+count>bytes.size()) throw std::out_of_range("Map sprite descriptor outside the resource");
        unsigned result=0;
        for (unsigned i=0;i<count;++i) result|=unsigned(uint8_t(bytes[offset+i]))<<(i*8);
        return result;
    };
    try {
        const size_t walls=value(maps,0,4), flats=value(maps,4,4), sprites=value(maps,8,4),
            wallRemap=value(maps,12,4), flatRemap=value(maps,16,4), spriteRemap=value(maps,20,4);
        if (size_t(tile)<spriteRemap) {
            const auto frame=value(maps,24+8*(walls+flats+sprites)+2*(wallRemap+flatRemap+tile),2)+animationFrame;
            if (frame<sprites) {
                const auto shape=value(maps,24+8*(walls+flats+frame),4);
                const auto base=4+size_t(shape);
                const auto texel=value(shapes,base,4);
                const auto edge=[&](size_t offset,unsigned inclusive) {
                    return std::min(value(shapes,base+offset,1)+inclusive,88u)/88.f;
                };
                editor.actorShapes[(tile<<8)|animationFrame]={
                    texel,{edge(8,0),edge(10,0),edge(9,1),edge(11,1)}};
                const std::string suffix="SPRITE"+std::to_string(texel);
                for (const auto& path : {"Textures/STEXELS_HD/"+suffix+".png","Textures/STEXELS/"+suffix+".png"}) {
                    if (editor.host.readFile(path.c_str(),nullptr)>0) {
                        cached->second=path;
                        break;
                    }
                }
                if (cached->second.empty()) cached->second="Textures/STEXELS/"+suffix+".png";
            }
        }
    } catch (const std::out_of_range&) {}
    if (cached->second.empty())
        cached->second="textures/editor/missing-actor";
    return cached->second;
}
std::string DoorImage(Editor& editor,int tile,bool locked) {
    const std::string_view game=editor.host.game ? editor.host.game : "";
    if (locked && tile==16) tile=18;
    if (game=="oeds")
        return "*ds-editor/"+std::to_string(tile+0x101)+"/0";
    auto [entry,added]=editor.doorImages.try_emplace(tile);
    auto& image=entry->second;
    if (!added) return image;
    const auto maps=GameResource(editor,game=="oe2" ? 1004 : 5007);
    unsigned source=locked ? 5 : 4;
    try {
        const auto walls=ReadWord(maps,0,4),flats=ReadWord(maps,4,4),sprites=ReadWord(maps,8,4);
        if (unsigned(tile)<ReadWord(maps,12,4)) {
            const auto frame=ReadWord(maps,24+8ull*(walls+flats+sprites)+2u*tile,2);
            if (frame<walls) source=ReadWord(maps,24+8u*frame,4);
        }
    } catch (const std::out_of_range&) {}
    const auto filename="/WALL"+std::to_string(source)+".png";
    image="Textures/WTEXELS_HD"+filename;
    if (editor.host.readFile(image.c_str(),nullptr)<=0) image="Textures/WTEXELS"+filename;
    return image;
}
struct PaletteEntity {
    unsigned tile,type,subtype;
    std::wstring name;
};
std::vector<PaletteEntity> PackedEntityPalette(const Editor& editor) {
    const auto ru=std::find(editor.dialogueLocales.begin(),editor.dialogueLocales.end(),"ru");
    const auto locale=ru==editor.dialogueLocales.end() ? std::nullopt :
        std::optional<size_t>(ru-editor.dialogueLocales.begin());
    std::vector<PaletteEntity> result;
    for (const auto& entry:ReadJ2meEntityPalette(editor.host,locale)) {
        auto name=entry.name.empty() ? L"Tile "+std::to_wstring(entry.tile) :
            PackedDialogueText(entry.name,entry.russian);
        result.push_back({entry.tile,entry.type,entry.subtype,std::move(name)});
    }
    return result;
}
std::vector<PaletteEntity> EntityPalette(const Editor& editor) {
    if (IsPackedMap(editor) || IsWolfMap(editor)) return {};
    const std::string_view game=editor.host.game ? editor.host.game : "";
    const bool ds=game=="oeds", oe2=game=="oe2";
    const auto defs=ds ? GameResource(editor,0,"entities.bin") : GameResource(editor,oe2 ? 1000 : 5001);
    std::vector<std::string> names;
    std::vector<PaletteEntity> result;
    try {
        if (ds) names=SplitStrings(GameResource(editor,0,"strings/English/EntityStrings.bin"));
        if (oe2) {
            const auto bytes=GameResource(editor,1002);
            const size_t begin=4ull+ReadWord(bytes,8,4),end=4ull+ReadWord(bytes,12,4);
            if (begin<=end && end<=bytes.size()) names=SplitStrings(std::string_view(bytes).substr(begin,end-begin));
        }
        const auto count=ReadWord(defs,0,2);
        if (count>256) return {};
        size_t pos=2;
        std::set<unsigned> seen;
        for (unsigned i=0;i<count;++i) {
            const auto tile=ReadWord(defs,pos,2);
            unsigned type,subtype;
            std::string name;
            if (ds || oe2) {
                type=ReadWord(defs,pos+(ds ? 12 : 3),1);
                subtype=ReadWord(defs,pos+(ds ? 13 : 4),1);
                const auto label=ReadWord(defs,pos+(ds ? 6 : 7),2);
                if (label<names.size()) name=names[label];
                pos+=ds ? 16 : 13;
            } else {
                const auto length=ReadWord(defs,pos+3,1);
                name=defs.substr(pos+4,length);
                pos+=4+length;
                pos+=1+ReadWord(defs,pos,1);
                const auto end=defs.find('\0',pos);
                if (end==defs.npos) break;
                type=ReadWord(defs,end+1,1);
                subtype=ReadWord(defs,end+2,1);
                pos=end+7;
            }
            if (tile>255 || (type!=2 && type!=3 && type!=6 && type!=7 && type!=11 && type!=12)
                || !seen.insert(tile).second) continue;
            if (name.empty()) name="Tile "+std::to_string(tile);
            result.push_back({tile,type,subtype,NativeText(name)});
        }
    } catch (const std::out_of_range&) {}
    return result;
}
bool HasDialogue(const NativeEvent& event) {
    return std::any_of(event.commands.begin(),event.commands.end(),
        [](const auto& command) { return command.opcode==8; });
}
int PackedSpriteTile(const Editor& editor,const PlacedObject& object) {
    if (!object.packedSprite || !object.rawSprite) return -1;
    return NativeTile(object.origin-NativeSpriteOffset(EditorGame(editor),object.flags),{});
}

int NpcDialogue(const Editor& editor,const Entity& entity,const PlacedObject& object) {
    const auto binding=entity.find("oe_dialog_event");
    if (binding!=entity.end()) {
        int event=-1;
        const auto& value=binding->second;
        const auto parsed=std::from_chars(value.data(),value.data()+value.size(),event);
        return parsed.ec==std::errc{} && parsed.ptr==value.data()+value.size() ? event : -1;
    }
    int tile;
    if (object.packedSprite) {
        tile=PackedSpriteTile(editor,object);
        if (tile<0) return -1;
    } else {
        if (object.spriteIndex<0 || size_t(object.spriteIndex)>=editor.native.sprites.size()) return -1;
        const auto& sprite=editor.native.sprites[object.spriteIndex];
        tile=(sprite.y/64)*32+sprite.x/64;
    }
    for (size_t i=0;i<editor.native.events.size();++i)
        if (editor.native.events[i].tile==tile && HasDialogue(editor.native.events[i])) return int(i);
    return -1;
}
bool IsNpc(const Entity& keys,const PlacedObject* object,const std::vector<PaletteEntity>& palette) {
    if (!object || object->door || object->levelExit) return false;
    const auto def=std::find_if(palette.begin(),palette.end(),
        [&](const auto& item) { return int(item.tile)==object->tile; });
    if (def!=palette.end()) return def->type==3;
    const auto type=keys.find("classname");
    return type!=keys.end() && type->second=="oe_npc";
}
std::wstring ObjectLabel(Editor& editor,const PlacedObject& object) {
    if (object.levelExit) {
        const auto& keys=editor.scene.entities.at(object.entity);
        const auto map=keys.find("map");
        return map==keys.end() || map->second.empty() ? L"Level Exit" : L"Level Exit \u2192 "+FromUtf8(map->second);
    }
    if (object.packedSprite) {
        const auto pickup=editor.customPickups.find(object.spriteIndex);
        if (pickup!=editor.customPickups.end()) return pickup->second;
        if (object.door) return L"Wall sprite "+std::to_wstring(object.tile);
    }
    if (editor.objectNames.empty()) {
        const auto palette=IsPackedMap(editor) ? PackedEntityPalette(editor) : EntityPalette(editor);
        for (const auto& def:palette) editor.objectNames.emplace(def.tile,def.name);
    }
    const auto name=editor.objectNames.find(object.tile);
    return name==editor.objectNames.end() ? L"Object "+std::to_wstring(object.tile) : name->second;
}
void ResolveSpriteVisual(Editor& editor,PlacedObject& object) {
    if (IsWolfMap(editor)) {
        if (object.image.empty()) object.image="textures/wolf/sprite_"+std::to_string(object.tile+int(object.frame));
        return;
    }
    const bool ds=editor.host.game && std::string_view(editor.host.game)=="oeds";
    const bool wallTexture=(object.flags&4)!=0;
    const unsigned axes=(object.flags>>3)&15;
    if (object.rawSprite) {
        const auto game=EditorGame(editor);
        object.angle=!axes ? 0 : IsPackedMap(editor) ? J2meWallSpriteAngle(game,object.flags) :
            WallSpriteAngle(game,object.flags);
        object.door=axes!=0;
    }
    object.width=object.height=64.f;
    if (object.rawSprite && IsPackedMap(editor)) {
        object.packedSprite=true;
        object.mirrored=(object.flags&0x100)!=0;
        if (!wallTexture && editor.j2meSprites.BillboardActor(editor.host,object.tile)) object.door=false;
        object.image=wallTexture ? "textures/oe2/wall_"+std::to_string(object.tile) :
            "*j2me-editor/"+std::to_string(object.tile)+"/"+std::to_string(object.frame);
        return;
    }
    unsigned frame=object.frame;
    auto image=wallTexture ? DoorImage(editor,object.tile,false) : ActorImage(editor,object.tile,frame);
    if (image=="textures/editor/missing-actor" && frame) {
        frame=0;
        image=ActorImage(editor,object.tile);
    }
    if (object.image.empty() || object.image=="textures/editor/missing-actor") object.image=image;
    if (!ds && !wallTexture && object.model.empty() && editor.host.spriteModel) {
        const auto shape=editor.actorShapes.find((object.tile<<8)|frame);
        if (shape!=editor.actorShapes.end())
            if (const auto* model=editor.host.spriteModel(shape->second.texel)) {
                object.dsModel=model;
                object.spriteBounds=shape->second.bounds;
                object.fitDsModel=true;
            }
    }
    if (ds && !wallTexture && object.model.empty()) {
        auto [entry,added]=editor.dsModels.try_emplace((object.tile<<8)|frame);
        if (added) {
            char stem[24];
            std::snprintf(stem,sizeof(stem),"ds_%03x_",unsigned(object.tile));
            for (const char* category:{"props","npc","items","monsters","architecture"}) {
                const std::string base=std::string("models/")+category+"/"+stem;
                const auto path=base+std::to_string(frame)+".md3";
                if (editor.host.readFile(path.c_str(),nullptr)>0) { entry->second=path; break; }
                if (frame && editor.host.readFile((base+"0.md3").c_str(),nullptr)>0) {
                    entry->second=base+"0.md3";
                    break;
                }
            }
        }
        object.dsModel=entry->second;
    }
    if (ds && !wallTexture && editor.host.readDsImage) {
        auto [size,added]=editor.dsSpriteSizes.try_emplace((object.tile<<8)|frame,64.f,64.f);
        if (added) {
            int width=0,height=0;
            float worldWidth=0,worldHeight=0;
            if (editor.host.readDsImage(object.tile,frame,nullptr,0,&width,&height,&worldWidth,&worldHeight)>0
                && worldWidth>0 && worldHeight>0) size->second={worldWidth,worldHeight};
        }
        object.width=size->second.first;
        object.height=size->second.second;
    }
    object.mirrored=ds ? ((object.flags&0x100)!=0)!=((object.flags&0x18)!=0) : (object.flags&0x100)!=0;
}
void ReadNativeDocument(Editor& editor) {
    editor.nativeBytes.clear();
    editor.native={};
    editor.packedScripts=false;
    editor.dialogueLocales.clear();
    editor.dialogueLocale=0;
    editor.nativePreview.clear();
    editor.customPickups.clear();
    if (!editor.map || !editor.host.game) return;
    if (IsWolfMap(editor)) {
        try { editor.jarMap->wolfCameras=ReadWolfJ2meCameras(editor.nativeCompanion); }
        catch (const std::runtime_error&) { editor.jarMap->wolfCameras.reset(); }
        try {
            const auto count=WolfLanguageCount();
            editor.native.strings=ReadWolfMapStrings(editor.jarMap->slot,0);
            for (size_t i=0;i<count;++i) editor.dialogueLocales.push_back("Language "+std::to_string(i+1));
        } catch (const std::runtime_error&) {}
        return;
    }
    if (IsPackedMap(editor)) {
        editor.nativePreview=ReadJ2mePlacedObjects(editor.jarMap->chunks);
        editor.native.game=EditorGame(editor);
        editor.jarMap->originalWeaponPickups.reset();
        if (editor.native.game==Game::OE2) {
            try {
                const auto pickups=ReadJ2meWeaponPickups();
                if (std::any_of(pickups.begin(),pickups.end(),[&](const auto& p) { return p.map==unsigned(editor.jarMap->slot); })) {
                    editor.jarMap->originalWeaponPickups=pickups;
                    const auto weapons=ReadJ2meWeaponExpansion(ReadAsset(editor.host,"tables.bin"));
                    for (size_t i=0;i<pickups.size();++i)
                        if (pickups[i].map==unsigned(editor.jarMap->slot) && !weapons[i].name.empty())
                            editor.customPickups.emplace(int(pickups[i].sprite),FromUtf8(weapons[i].name));
                }
            } catch (const std::runtime_error&) {}
        }
        try {
            auto locales=J2meDialogueLocales(editor.jarMap->chunks,editor.jarMap->slot);
            wchar_t preferred[LOCALE_NAME_MAX_LENGTH]{};
            GetUserDefaultLocaleName(preferred,ARRAYSIZE(preferred));
            const auto language=std::find_if(locales.begin(),locales.end(),[&](const std::string& code) {
                return code.size()==2 && _wcsnicmp(FromUtf8(code).c_str(),preferred,2)==0;
            });
            const auto locale=language!=locales.end() ? size_t(language-locales.begin()) : 0;
            editor.native=ReadJ2meScripts(editor.jarMap->chunks,editor.jarMap->slot,locale);
            editor.dialogueLocales=std::move(locales);
            editor.dialogueLocale=locale;
            editor.packedScripts=true;
        } catch (const std::exception&) {
            // Maps with unsupported scripts remain available for geometry editing.
        }
        return;
    }
    const std::string_view game=editor.host.game;
    const int format=game=="oe2" ? 3 : game=="oeds" ? 4 : 2;
    const auto version=format==3 ? 10 : 7;
    auto bytes=!editor.nativeCompanion.empty() && uint8_t(editor.nativeCompanion.front())==version
        ? editor.nativeCompanion : FindNativeTemplate(editor,format);
    if (bytes.empty()) return;
    try {
        auto native=ReadNativeScripts(format==3 ? Game::OE2 : format==4 ? Game::DS : Game::OE1,bytes);
        const auto& name=editor.nativeMap;
        auto external=ReadAsset(editor.host,"dialogs/"+name+".strings");
        if (!external.empty()) native.strings=SplitStrings(external);
        else if (format==3 && name.size()==8 && name.rfind("oe2_",0)==0 &&
                 name.find_first_not_of("0123456789",4)==name.npos) {
            const auto strings=GameResource(editor,1002);
            const auto group=static_cast<size_t>(std::stoi(name.substr(4))-1996);
            const size_t begin=4ull+ReadWord(strings,4+group*4,4),end=4ull+ReadWord(strings,4+(group+1)*4,4);
            if (begin<=end && end<=strings.size()) native.strings=SplitStrings(std::string_view(strings).substr(begin,end-begin));
        } else if (format==4 && name.rfind("oeds_",0)==0) {
            native.strings=SplitStrings(GameResource(editor,0,("strings/English/"+name.substr(5)+".bin").c_str()));
        }
        editor.native=std::move(native);
        editor.nativeBytes=std::move(bytes);
    } catch (const std::exception&) { return; }
    const auto offset=NativeMapOffset(editor.nativeBytes);
    for (size_t index=0;index<editor.native.sprites.size();++index) {
        const auto& s=editor.native.sprites[index];
        if (s.flags&1) continue;
        PlacedObject object;
        object.origin=offset+Vec3{float(s.x),-float(s.y),float(s.z)}+NativeSpriteOffset(editor.native.game,s.flags);
        object.tile=int(s.tile);
        object.spriteIndex=int(index);
        object.frame=s.frame;
        object.flags=s.flags;
        object.standing=s.standing;
        object.rawSprite=true;
        ResolveSpriteVisual(editor,object);
        editor.nativePreview.push_back(std::move(object));
    }
    std::set<size_t> scriptedDoors;
    for (const auto& command:editor.native.commandTable) {
        if (command.opcode==6 || command.opcode==15 || command.opcode==16 || command.opcode==17)
            scriptedDoors.insert(command.argument);
    }
    for (size_t i=0;i<editor.native.lines.size();++i) {
        const auto& line=editor.native.lines[i];
        if (line.flags&(0x1000000|0x40000|0x40|2)) continue;
        const bool hasDoorTexture=line.texture>=16 && line.texture<=31;
        if (!scriptedDoors.count(i) && (!hasDoorTexture || (format!=4 && !(line.flags&0x80300)))) continue;
        const auto center=offset+(line.a+line.b)*0.5f;
        const int angle=std::abs(line.a.x-line.b.x)<1.f ? 90 : 0;
        const bool locked=line.texture==18 || (line.flags&0x400)!=0;
        const auto edge=line.b-line.a;
        const float height=format==3 && (line.flags&0xc0010000u)
            ? float(std::max(64,editor.native.ceiling-editor.native.floor)) : 64.f;
        editor.nativePreview.push_back({center,line.texture,angle,true,
            DoorImage(editor,line.texture,locked),height,
            std::sqrt(Dot(edge,edge))});
    }
}
std::string UpdateMapHash(std::string bsp) {
    uint32_t hash=2166136261u;
    for (size_t i=5;i<bsp.size();++i) hash=(hash^uint8_t(bsp[i]))*16777619u;
    if (!hash) hash=1;
    for (int i=0;i<4;++i) bsp[1+i]=char(hash>>(8*i));
    return bsp;
}

std::string CompileNpcDialogue(Editor& editor,const Scene& scene,Game game,std::string bsp) {
    const auto custom=ReadMapDialogues(scene);
    if (custom.empty() && (editor.native.events.empty() || editor.native.game!=game)) return bsp;
    const auto palette=EntityPalette(editor);
    std::map<int,std::vector<NativeCommand>> byTile;
    auto strings=editor.native.game==game ? editor.native.strings : std::vector<std::string>{};
    std::map<int,std::vector<NativeCommand>> compiled;
    const uint32_t useFlags=game==Game::OE2 ? 0x1f000u : 0xf000u;
    const auto offset=NativeMapOffset(bsp);
    for (const auto& object:scene.objects) {
        const auto& keys=scene.entities[object.entity];
        if (!IsNpc(keys,&object,palette)) continue;
        const int selected=NpcDialogue(editor,keys,object);
        if (selected<0) continue;
        auto origin=object.origin;
        if (object.rawSprite) origin=origin-NativeSpriteOffset(game,object.flags);
        const int tile=NativeTile(origin,offset);
        if (tile<0)
            throw std::runtime_error("An NPC dialogue is outside the gameplay grid.");
        auto& commands=byTile[tile];
        if (selected>=MapDialogueBase) {
            const auto dialogue=custom.find(selected);
            if (dialogue==custom.end()) throw std::runtime_error("An NPC references a missing map dialogue sequence.");
            auto [parts,added]=compiled.try_emplace(selected);
            if (added) for (const auto& [line,text]:dialogue->second) {
                if (strings.size()>=32767) throw std::runtime_error("The map dialogue table is full.");
                std::string encoded;
                for (auto ch:FromUtf8(text)) {
                    if (ch=='\r') continue;
                    if (ch=='\n') ch='|';
                    const auto* glyph=std::find(std::begin(ruCodepoints),std::end(ruCodepoints),ch);
                    if (glyph!=std::end(ruCodepoints)) encoded+=char(ruGlyphBytes[glyph-ruCodepoints]);
                    else if (ch>0 && ch<=255) encoded+=char(ch);
                    else throw std::runtime_error("A dialogue line contains a character unavailable in the game fonts.");
                }
                parts->second.push_back({8,(uint32_t(strings.size())<<16)|0x105u,useFlags});
                strings.push_back(std::move(encoded));
            }
            commands.insert(commands.end(),parts->second.begin(),parts->second.end());
            continue;
        }
        if (editor.native.game!=game || size_t(selected)>=editor.native.events.size())
            throw std::runtime_error("An NPC references a missing native dialogue sequence.");
        const auto& source=editor.native.events[selected];
        const unsigned state=(source.descriptor>>27)&7;
        const unsigned mask=game==Game::OE2 ? 0x10000u<<state : state ? 0x10000u<<(state-1) : 0;
        for (const auto& line:source.commands) {
            if (line.opcode!=8 || (mask ? !(line.flags&mask) : (line.flags&0x1ff0000u))) continue;
            // A generated map has its own geometry and entity indices. Retain the spoken
            // lines from the initial state and bind them to the new NPC's use event.
            if ((line.argument>>16)>=editor.native.strings.size()) continue;
            commands.push_back({8,line.argument,useFlags});
        }
    }
    auto scripts=ReadNativeScripts(game,bsp);
    for (auto& [tile,commands]:byTile) if (!commands.empty()) {
        const auto descriptor=game==Game::OE1 ? uint32_t(tile) : uint32_t(scripts.eventTiles.size());
        scripts.events.push_back({tile,descriptor,std::move(commands)});
        if (game!=Game::OE1) scripts.eventTiles.push_back(uint16_t(tile));
    }
    if (byTile.empty()) return bsp;
    if (scripts.events.size()>(game==Game::OE2 ? 400u : 250u))
        throw std::runtime_error("Too many NPC dialogue events for this map format.");
    scripts.strings=std::move(strings);
    bsp=WriteNativeScripts(bsp,scripts);
    if (game!=Game::OE1) {
        std::string payload;
        for (const auto& line:scripts.strings) {
            if (line.size()>=4096) throw std::runtime_error("A map dialogue line exceeds 4095 bytes.");
            payload+=line+'\0';
        }
        if (payload.size()>32767) throw std::runtime_error("The map dialogue table exceeds 32767 bytes.");
        const auto bytes=payload.size();
        payload+=char(bytes);
        payload+=char(bytes>>8);
        bsp.insert(bsp.size()-23,payload);
    }
    return UpdateMapHash(std::move(bsp));
}

int ExitNumber(std::string_view text) {
    if (text.empty() || text.size()>4 || text.find_first_not_of("0123456789")!=text.npos) return -1;
    return std::stoi(std::string(text));
}

std::vector<LevelExit> CollectLevelExits(const Editor& editor,const Scene& scene,Vec3 offset) {
    std::vector<LevelExit> exits;
    for (const auto& object:scene.objects) if (object.levelExit) {
        const auto& keys=scene.entities.at(object.entity);
        const auto field=[&](const char* key)->std::string_view {
            const auto i=keys.find(key);
            return i==keys.end() ? std::string_view{} : std::string_view(i->second);
        };
        const auto destination=field("map");
        const int originalSlot=ExitNumber(field("oe_exit_source_slot"));
        int slot=ExitNumber(destination);
        if (slot!=originalSlot || slot<1) {
            slot=-1;
            for (int i=1;i<=32;++i) {
                if (const auto* stem=editor.host.levelStem(i);
                    stem && (destination==stem || ExitNumber(destination)==i)) { slot=i; break; }
            }
        }
        if (slot<1) throw std::runtime_error("Select a destination for each Level Exit in Entity Inspector.");
        exits.push_back({NativeTile(object.origin,offset),slot,ExitNumber(field("oe_exit_source_tile")),originalSlot});
    }
    return exits;
}

std::string CompileLevelExits(const Editor& editor,const Scene& scene,Game game,std::string bsp,bool preserveConditions) {
    if (scene.entities.empty()) return bsp;
    const auto exits=CollectLevelExits(editor,scene,NativeMapOffset(bsp));
    const bool authored=scene.entities.front().count("oe_exits_authored")!=0;
    if (exits.empty() && !authored) return bsp;
    auto scripts=ReadNativeScripts(game,bsp);
    if (!UpdateLevelExits(scripts,exits,preserveConditions)) return bsp;
    return UpdateMapHash(WriteNativeScripts(bsp,scripts));
}

void BuildMap(HWND dialog,Editor& editor) {
    if (!editor.map) return;
    const auto source=Source(dialog);
    const auto scene=ParseMap(source);
    const auto format=SendDlgItemMessageW(dialog,ID_BUILD_FORMAT,CB_GETCURSEL,0,0);
    const bool proc=format==0;
    const std::string_view game=editor.host.game ? editor.host.game : "";
    const int gameFormat=game=="oe" ? 2 : game=="oe2" ? 3 : game=="oeds" ? 4 : -1;
    const auto dialect=gameFormat==2 ? Game::OE1 : gameFormat==3 ? Game::OE2 : Game::DS;
    const bool generated=editor.nativeBytes.size()>=23 && editor.nativeBytes.compare(
        editor.nativeBytes.size()-23,8,"OEBSP\x01\0\0",8)==0;
    const bool rebind=format==gameFormat && (editor.nativeBytes.empty() || generated || std::any_of(scene.entities.begin(),scene.entities.end(),
        [](const auto& keys) { return keys.count("oe_dialog_event")!=0; }));
    std::string bytes,nativeBsp;
    if (editor.jarMap && (format==3 || proc)) {
        if (proc) bytes=CompileProc(scene);
        else if (!editor.jarMap->chunks.empty()) {
            SaveJarMap(dialog,editor);
            return;
        } else bytes=CompileJarBsp(editor,scene);
    } else if (proc || rebind) {
        bytes=CompileProc(scene);
        if (gameFormat>=0) {
            std::vector<char> buffer(OE_TOOLS_NATIVE_BSP_MAX);
            const int length=editor.host.buildNativeBsp(bytes.c_str(),source.c_str(),
                buffer.data(),static_cast<int>(buffer.size()));
            if (length<=0 || static_cast<size_t>(length)>buffer.size())
                throw std::runtime_error("Could not compile the native BSP. Check that the map has a walkable floor and its sprites fit the 32 x 32 grid.");
            nativeBsp=CompileNpcDialogue(editor,scene,dialect,std::string(buffer.data(),length));
            nativeBsp=CompileLevelExits(editor,scene,dialect,std::move(nativeBsp),false);
            if (!proc) { bytes=std::move(nativeBsp); nativeBsp.clear(); }
        }
    }
    else if (format==1) bytes=CompileBsp(scene);
    else {
        const auto game=format==2 ? Game::OE1 : format==3 ? Game::OE2 : Game::DS;
        auto original=!editor.nativeBytes.empty() && editor.native.game==game
            ? WriteNativeScripts(editor.nativeBytes,editor.native) : FindNativeTemplate(editor,static_cast<int>(format));
        if (original.empty()) original=NativeTemplate(dialog);
        if (original.empty()) return;
        if (format==gameFormat)
            original=CompileLevelExits(editor,scene,game,std::move(original),true);
        bytes=CompileNativeObjects(scene,format==2 ? Game::OE1 : format==3 ? Game::OE2 : Game::DS,original);
    }
    auto filename=std::filesystem::path(editor.filename).replace_extension(proc ? L".proc" : L".bsp");
    wchar_t path[32768];
    if (wcscpy_s(path,filename.c_str())) return;
    if (!ChooseOutput(dialog,path,proc ? L"id Tech 4 render world\0*.proc\0" : L"BSP map\0*.bsp\0",
        proc ? L"proc" : L"bsp")) return;
    const std::filesystem::path destination(path);
    if (proc) {
        const auto companion=std::filesystem::path(destination).replace_extension(L".map");
        const auto native=std::filesystem::path(destination).replace_extension(L".bsp");
        if ((std::filesystem::exists(companion) || (!nativeBsp.empty() && std::filesystem::exists(native))) &&
            MessageBoxW(dialog,L"Replace the matching map source and any native BSP included in this build?",
                L"Compile .proc",MB_YESNO | MB_ICONQUESTION | MB_DEFBUTTON2)!=IDYES) return;
        std::array<MapOutput,3> files{{
            {companion,{}, {},source},
            {native,{}, {},nativeBsp},
            {destination,{}, {},bytes},
        }};
        WriteCompiledMap(files);
    } else WriteOutput(destination,bytes);
    SetDlgItemTextW(dialog,ID_HINT,(nativeBsp.empty() ? L"Compiled "+destination.filename().wstring() :
        L"Compiled "+destination.stem().wstring()+L".map, .proc and native .bsp").c_str());
}

void SetWallSprite(Editor& editor,Entity& keys,int tile,int angle,Vec3 anchor) {
    const auto game=EditorGame(editor);
    const unsigned direction=IsPackedMap(editor) ? J2meWallSpriteFlags(game,angle) : WallSpriteFlags(game,angle);
    const unsigned flags=direction|(game==Game::DS ? 0 : 0x80);
    auto shift=NativeSpriteOffset(game,flags);
    shift.z=0;
    keys={{"classname","oe_sprite"},{"origin",VectorText(anchor+shift)},{"oe_tile",std::to_string(tile)},
          {"oe_flags",std::to_string(flags)},{"angle",std::to_string(angle)},{"oe_image",ActorImage(editor,tile)}};
}

void PlaceObject(HWND dialog,Editor& editor,Vec3 origin,Projection view) {
    if (!editor.map) return;
    const auto type=SendDlgItemMessageW(dialog,ID_PLACEMENT,CB_GETCURSEL,0,0);
    const bool door=type==2;
    const bool wall=type==3;
    BOOL valid=FALSE;
    const auto tile=GetDlgItemInt(dialog,ID_OBJECT_TILE,&valid,FALSE);
    if (!valid || tile>255 || (door && tile!=16 && tile!=18) || (!door && !wall && (tile<17 || tile>72)))
        throw std::runtime_error("Use tile 17-72 for an actor, 16/18 for a door or 0-255 for a wall sprite.");
    BOOL validHeight=FALSE;
    const auto height=static_cast<int>(GetDlgItemInt(dialog,ID_LOW,&validHeight,TRUE));
    if (!validHeight || height < -65536 || height > 65536) throw std::runtime_error("Set a valid base height.");
    const int angle=(door || wall) && IsDlgButtonChecked(dialog,ID_OBJECT_AXIS)==BST_CHECKED ? 90 : 0;
    if (wall) {
        auto point=GridAxes(view,origin);
        point.z=float(height);
        auto anchor=WorldAxes(view,point);
        anchor.x=8*std::round(anchor.x/8);
        anchor.y=8*std::round(anchor.y/8);
        Entity keys;
        SetWallSprite(editor,keys,int(tile),angle,anchor);
        ReplaceMap(dialog,editor,Source(dialog)+"\n{\n"+EntitySource(keys)+"}\n");
        return;
    }
    const std::string image=door ? DoorImage(editor,tile,tile==18) : ActorImage(editor,tile);
    std::ostringstream entity;
    entity.imbue(std::locale::classic());
    entity << "\n{\n\"classname\" \"" << (door ? "oe_door" : "oe_npc") << "\"\n"
           << "\"origin\" \"" << origin.x << ' ' << origin.y << ' ' << height << "\"\n"
           << "\"angle\" \"" << angle << "\"\n\"oe_tile\" \"" << tile << "\"\n"
           << "\"oe_image\" \"" << image << "\"\n}\n";
    const auto addition=entity.str();
    auto bytes=Source(dialog);
    ReplaceMap(dialog,editor,std::move(bytes)+addition);
}
void ChangePlacement(HWND dialog,Editor& editor) {
    const auto selected=SendDlgItemMessageW(dialog,ID_PLACEMENT,CB_GETCURSEL,0,0);
    const bool packed=IsPackedMap(editor);
    const bool wolf=IsWolfMap(editor);
    const bool lines=(packed || wolf) && selected==1;
    const bool painting=(packed || wolf) && selected==2;
    const bool placeObject=!packed && !wolf && selected>0;
    editor.grid.CancelGesture();
    editor.viewport.CancelGesture();
    editor.grid.PlaceObjects(placeObject);
    editor.grid.DrawWallLines(lines);
    editor.grid.AllowBrushDrawing(!wolf);
    editor.grid.SetCollisionEditing(painting);
    editor.viewport.SetGridDrawingOnly(lines || painting || wolf);
    EnableWindow(GetDlgItem(dialog,ID_OBJECT_TILE),placeObject);
    EnableWindow(GetDlgItem(dialog,ID_OBJECT_AXIS),placeObject && (selected==2 || selected==3));
    if (placeObject) SetDlgItemInt(dialog,ID_OBJECT_TILE,selected==2 ? 16 : selected==3 ? 150 : 17,FALSE);
    if (lines!=editor.drawWallLines) SetGrid(dialog,editor,lines ? 3 : 6);
    editor.drawWallLines=lines;
    editor.paintCollision=painting;
    if (lines || painting) {
        editor.mode=EditMode::Draw;
        if (painting) {
            editor.selected.clear();
            editor.selectedObjects.clear();
        }
        editor.ClearComponents();
        editor.grid.ResetClip();
        SetProjection(dialog,editor,ID_VIEW_XY);
        SyncSelection(editor);
    }
    if (painting) SetCollisionVisibility(dialog,editor,true);
    Hint(dialog,editor);
}
void ResetPlacement(HWND dialog,Editor& editor) {
    auto combo=GetDlgItem(dialog,ID_PLACEMENT);
    SendMessageW(combo,CB_RESETCONTENT,0,0);
    const auto add=[&](const wchar_t* label) { SendMessageW(combo,CB_ADDSTRING,0,reinterpret_cast<LPARAM>(label)); };
    add(IsWolfMap(editor) ? L"Edit geometry" : L"Draw brush");
    if (HasCellCollision(editor)) {
        add(L"Draw wall line");
        add(L"Paint collision");
    }
    else for (const auto* label:{L"Place NPC / monster",L"Place Orcs & Elves door",L"Place wall sprite"}) add(label);
    SendMessageW(combo,CB_SETCURSEL,0,0);
    EnableWindow(combo,editor.map);
    EnableMenuItem(GetMenu(dialog),ID_DRAW_WALL_LINE,MF_BYCOMMAND | (HasCellCollision(editor) ? MF_ENABLED : MF_GRAYED));
    const bool visible=HasCellCollision(editor) && editor.showCollision;
    CheckDlgButton(dialog,ID_SHOW_COLLISION,visible ? BST_CHECKED : BST_UNCHECKED);
    EnableMenuItem(GetMenu(dialog),ID_SHOW_COLLISION,MF_BYCOMMAND | (HasCellCollision(editor) ? MF_ENABLED : MF_GRAYED));
    CheckMenuItem(GetMenu(dialog),ID_SHOW_COLLISION,MF_BYCOMMAND | (visible ? MF_CHECKED : MF_UNCHECKED));
    ChangePlacement(dialog,editor);
}
void SetCollisionVisibility(HWND dialog,Editor& editor,bool visible) {
    if (!HasCellCollision(editor)) return;
    editor.showCollision=visible;
    CheckDlgButton(dialog,ID_SHOW_COLLISION,visible ? BST_CHECKED : BST_UNCHECKED);
    CheckMenuItem(GetMenu(dialog),ID_SHOW_COLLISION,MF_BYCOMMAND | (visible ? MF_CHECKED : MF_UNCHECKED));
    if (!visible && editor.paintCollision) {
        SendDlgItemMessageW(dialog,ID_PLACEMENT,CB_SETCURSEL,0,0);
        ChangePlacement(dialog,editor);
    }
    if (visible) SetProjection(dialog,editor,ID_VIEW_XY);
    UpdateCollisionView(editor);
    Hint(dialog,editor);
}
void PaintCollision(HWND dialog,Editor& editor,const CollisionStroke& stroke) {
    if (!HasCellCollision(editor) || !editor.paintCollision || editor.scene.entities.empty()) return;
    if (editor.stale) {
        SetDlgItemTextW(dialog,ID_HINT,L"Use Update View to apply the latest source before painting collision.");
        return;
    }
    auto overrides=CollisionOverrides(editor.scene);
    bool changed=false;
    for (size_t i=0;i<overrides.size();++i) {
        if (!stroke.cells.test(i) || overrides[i]==stroke.value) continue;
        overrides[i]=stroke.value;
        changed=true;
    }
    if (!changed) return;
    auto world=editor.scene.entities.front();
    std::string encoded(overrides.size(),'.');
    for (size_t i=0;i<overrides.size();++i) {
        if (overrides[i]==J2meCollisionOverride::Walkable) encoded[i]='+';
        else if (overrides[i]==J2meCollisionOverride::Blocked) encoded[i]='-';
    }
    if (encoded.find_first_not_of('.')==std::string::npos) world.erase(CollisionKey);
    else world[CollisionKey]=std::move(encoded);
    ReplaceMap(dialog,editor,ReplaceEntityKeys(Source(dialog),editor.scene.entityLocations.front(),world));
    Hint(dialog,editor);
}
void AddBrush(HWND dialog,Editor& editor,const DraftBrush& draft) {
    if (!editor.map || editor.paintCollision) return;
    auto bytes=Source(dialog);
    auto current=ParseMap(bytes);
    if (!current.worldEnd) throw std::runtime_error("The source has no worldspawn.");
    const auto next=std::lower_bound(current.shapes.begin(),current.shapes.end(),current.worldEnd,
        [](const MapShape& shape,size_t at) { return shape.begin<at; });
    const auto index=size_t(next-current.shapes.begin());
    const auto selectAdded=[&] {
        if (index>=editor.scene.shapes.size()) return;
        editor.selected={index};
        editor.selectedObjects.clear();
        editor.ClearComponents();
        SyncSelection(editor);
    };
    const auto& material=editor.chosenMaterial;
    if (draft.wallLine) {
        if (IsWolfMap(editor)) {
            BOOL validLow=FALSE,validHigh=FALSE;
            const auto low=int(GetDlgItemInt(dialog,ID_LOW,&validLow,TRUE));
            const auto high=int(GetDlgItemInt(dialog,ID_HIGH,&validHigh,TRUE));
            if (!validLow || !validHigh) throw std::runtime_error("Set the Wolf RPG wall's base and top heights.");
            ReplaceMap(dialog,editor,AddWolfJ2meWall(std::move(bytes),current,draft.start,draft.end,float(low),float(high),material));
        } else ReplaceMap(dialog,editor,AddJ2meWallLine(std::move(bytes),current,draft.start,draft.end,material));
        selectAdded();
        Hint(dialog,editor);
        return;
    }
    BOOL validLow,validHigh;
    auto low=static_cast<int>(GetDlgItemInt(dialog,ID_LOW,&validLow,TRUE));
    auto high=static_cast<int>(GetDlgItemInt(dialog,ID_HIGH,&validHigh,TRUE));
    if (draft.sceneDepth && validLow && validHigh) {
        high=static_cast<int>(draft.start.z)+high-low;
        low=static_cast<int>(draft.start.z);
    }
    if (draft.cube && validLow) {
        high=low+int(std::abs(GridAxes(draft.view,draft.end-draft.start).x));
        validHigh=TRUE;
    }
    if (!validLow || !validHigh || low>=high || low<-65536 || high>65536)
        throw std::runtime_error("Set the brush depth to two increasing coordinates between -65536 and 65536.");
    const Vec3 a=draft.start,b=draft.end;
    if (material.find_first_of("\"\\\r\n\t ")!=material.npos)
        throw std::runtime_error("Choose a material with a valid path.");
    Vec3 lo={std::min(a.x,b.x),std::min(a.y,b.y),std::min(a.z,b.z)};
    Vec3 hi={std::max(a.x,b.x),std::max(a.y,b.y),std::max(a.z,b.z)};
    if (draft.view==Projection::XY) { lo.z=float(low); hi.z=float(high); }
    if (draft.view==Projection::XZ) { lo.y=float(low); hi.y=float(high); }
    if (draft.view==Projection::YZ) { lo.x=float(low); hi.x=float(high); }
    const auto brush=MakePrimitive(editor.primitive,current.id4,lo,hi,material,draft.view);
    bytes.insert(current.worldEnd,brush);
    ReplaceMap(dialog,editor,std::move(bytes));
    selectAdded();
    SetDlgItemTextW(dialog,ID_HINT,L"Brush selected.");
}
void DrawThumb(const DRAWITEMSTRUCT& item,const Image& image) {
    RECT r=item.rcItem;
    constexpr unsigned shade=64;
    const auto background=CreateSolidBrush(RGB(shade,shade,shade));
    FillRect(item.hDC,&r,background);
    DeleteObject(background);
    if (image.rgba.empty()) {
        SetBkMode(item.hDC,TRANSPARENT);
        SetTextColor(item.hDC,RGB(225,225,225));
        DrawTextW(item.hDC,L"No preview",-1,&r,DT_SINGLELINE | DT_CENTER | DT_VCENTER);
        return;
    }
    std::vector<unsigned char> pixels=image.rgba;
    for (size_t i=0;i<pixels.size();i+=4) {
        const unsigned alpha=pixels[i+3];
        for (size_t channel=0;channel<3;++channel)
            pixels[i+channel]=(pixels[i+channel]*alpha+shade*(255-alpha)+127)/255;
        std::swap(pixels[i],pixels[i+2]);
    }
    BITMAPINFO info{};
    info.bmiHeader.biSize=sizeof(info.bmiHeader);
    info.bmiHeader.biWidth=image.width;
    info.bmiHeader.biHeight=-image.height;
    info.bmiHeader.biPlanes=1;
    info.bmiHeader.biBitCount=32;
    const auto scale=std::min(float(r.right-r.left)/image.width,float(r.bottom-r.top)/image.height);
    const int w=std::max(1,int(scale*image.width)),h=std::max(1,int(scale*image.height));
    StretchDIBits(item.hDC,(r.right+r.left-w)/2,(r.bottom+r.top-h)/2,w,h,0,0,image.width,image.height,
        pixels.data(),&info,DIB_RGB_COLORS,SRCCOPY);
}
void LoadMaterials(Editor& editor) {
    for (const auto& type : {std::pair{"scripts",".shader"},std::pair{"materials",".mtr"}}) {
        int count=0;
        auto list=editor.host.listFiles(type.first,type.second,&count);
        for (int i=0;i<count;++i) {
            try {
                const auto bytes=ReadAsset(editor.host,std::string(type.first)+"/"+list[i]);
                auto parsed=ParseDiffuseMaps(bytes);
                for (auto& [name,image] : parsed) editor.diffuse.insert_or_assign(name,std::move(image));
                if (std::string_view(type.second)==".mtr") {
                    auto materials=ParseMaterialDecls(bytes);
                    for (auto& material:materials) {
                        auto found=std::find_if(editor.declarations.begin(),editor.declarations.end(),
                            [&](const auto& d){return d.name==material.name;});
                        if (found==editor.declarations.end()) editor.declarations.push_back(std::move(material));
                        else *found=std::move(material);
                    }
                }
            } catch (const std::runtime_error&) {}
        }
        if (list) editor.host.freeFileList(list);
    }
}
void WriteMap(HWND dialog,Editor& editor,const std::wstring& content,Scene validated) {
    if (!validated.worldEnd) throw std::runtime_error("The map must retain its worldspawn.");
    if (content.size()>2u*MaxSourceBytes) throw std::runtime_error("Source is larger than the editor limit.");
    editor.writingMap=true;
    const auto written=SetDlgItemTextW(dialog,ID_TEXT,content.c_str());
    editor.writingMap=false;
    if (!written) throw std::runtime_error("Could not update the map source.");
    SendDlgItemMessageW(dialog,ID_TEXT,EM_SETMODIFY,TRUE,0);
    ShowScene(dialog,editor,std::move(validated),false);
}
void ReplaceMap(HWND dialog,Editor& editor,std::string bytes) {
    std::string canonical;
    canonical.reserve(bytes.size());
    for (size_t i=0;i<bytes.size();++i) {
        if (bytes[i]=='\n' && (!i || bytes[i-1]!='\r')) canonical+='\r';
        canonical+=bytes[i];
    }
    const auto old=Source(dialog);
    if (canonical==old) return;
    const auto b=std::mismatch(old.begin(),old.end(),canonical.begin(),canonical.end());
    const auto e=std::mismatch(old.rbegin(),std::make_reverse_iterator(b.first),
                              canonical.rbegin(),std::make_reverse_iterator(b.second));
    const auto offset=size_t(b.first-old.begin());
    MapChange change{offset,std::string(b.first,e.first.base()),std::string(b.second,e.second.base())};
    WriteMap(dialog,editor,FromUtf8(canonical),ParseMap(canonical));
    editor.undo.push_back(std::move(change));
    if (editor.undo.size()>48) editor.undo.pop_front();
    editor.redo.clear();
}
void NavigateHistory(HWND dialog,Editor& editor,bool redo) {
    if (!editor.map) return;
    auto& from=redo ? editor.redo : editor.undo;
    auto& to=redo ? editor.undo : editor.redo;
    if (from.empty()) {
        if (!redo && SendDlgItemMessageW(dialog,ID_TEXT,EM_UNDO,0,0))
            ShowScene(dialog,editor,ParseMap(Source(dialog)),false);
        return;
    }
    const auto& change=from.back();
    auto text=Source(dialog);
    text.replace(change.offset,redo ? change.before.size() : change.after.size(),redo ? change.after : change.before);
    auto parsed=ParseMap(text);
    editor.selected.clear();
    editor.selectedObjects.clear();
    editor.ClearComponents();
    editor.mode=EditMode::Draw;
    editor.clip.reset();
    WriteMap(dialog,editor,FromUtf8(text),std::move(parsed));
    to.push_back(std::move(from.back()));
    from.pop_back();
}

Entity ObjectKeys(const Editor& editor,const PlacedObject& object) {
    if (object.entity!=size_t(-1)) return editor.scene.entities[object.entity];
    return NativeSpriteKeys(object,editor.nativeMap);
}
void MoveObjects(HWND dialog,Editor& editor,Vec3 delta,std::string text) {
    ObjectSelection moved;
    std::map<size_t,Entity> updated;
    std::string newEntities;
    size_t next=editor.scene.entities.size();
    for (const auto id:editor.selectedObjects) {
        const auto* object=FindObject(editor.scene,id);
        if (!object) continue;
        const auto offset=ObjectMoveDelta(*object,delta);
        if (Dot(offset,offset)==0) continue;
        auto keys=ObjectKeys(editor,*object);
        keys["origin"]=VectorText(object->origin+offset);
        if (id.first) {
            newEntities+="\n{\n"+EntitySource(keys)+"}\n";
            moved.emplace(false,next++);
        } else {
            updated.emplace(id.second,std::move(keys));
            moved.insert(id);
        }
    }
    if (!updated.empty()) {
        const auto scene=ParseMap(text);
        for (auto it=updated.rbegin();it!=updated.rend();++it)
            text=ReplaceEntityKeys(std::move(text),scene.entityLocations[it->first],it->second);
    }
    ReplaceMap(dialog,editor,std::move(text)+newEntities);
    if (!moved.empty()) {
        editor.selectedObjects=std::move(moved);
        SyncSelection(editor);
    }
}
void SelectAllMap(HWND dialog,Editor& editor) {
    if (!editor.map || editor.stale) return;
    editor.grid.CancelGesture();
    editor.viewport.CancelGesture();
    editor.mode=EditMode::Draw;
    editor.selected.clear();
    editor.selectedObjects.clear();
    editor.ClearComponents();
    for (size_t i=0;i<editor.scene.shapes.size();++i)
        if (!editor.scene.shapes[i].nativeFlat) editor.selected.insert(i);
    for (const auto& object:editor.scene.objects) editor.selectedObjects.emplace(false,object.entity);
    editor.wholeMapSelected=true;
    SyncSelection(editor);
    SetDlgItemTextW(dialog,ID_HINT,IsPackedMap(editor) ?
        L"Map selected. Delete clears walls, sprites, events and collision for rebuilding." : L"Map selected.");
}

bool HasWholePackedMapSelection(const Editor& editor) {
    if (!IsPackedMap(editor)) return false;
    if (editor.wholeMapSelected) return true;
    if (editor.selected.empty()) return false;
    for (size_t i=0;i<editor.scene.shapes.size();++i)
        if (!editor.scene.shapes[i].nativeFlat && !editor.selected.count(i)) return false;
    return std::all_of(editor.scene.objects.begin(),editor.scene.objects.end(),[&](const auto& object) {
        return editor.selectedObjects.count({false,object.entity})!=0;
    });
}

void ClearPackedMap(HWND dialog,Editor& editor) {
    auto bytes=ModifyShapes(Source(dialog),editor.scene,editor.selected,{},{},true);
    const auto after=ParseMap(bytes);
    for (size_t i=after.entities.size();i>1;--i) {
        const auto entity=i-1;
        const auto type=after.entities[entity].find("classname");
        if (type!=after.entities[entity].end() && type->second=="info_player_start") continue;
        const auto& location=after.entityLocations[entity];
        bytes.erase(location.begin,location.end-location.begin);
    }
    auto world=after.entities.front();
    world.erase(CollisionKey);
    world.erase("oe_exits_authored");
    world[RebuildKey]="1";
    if (editor.scriptsBeforeRebuild) {
        editor.native.events.clear();
        editor.native.eventTiles.clear();
        editor.native.commandTable.clear();
        editor.event=size_t(-1);
        editor.scriptsDirty=true;
    }
    editor.selected.clear();
    editor.selectedObjects.clear();
    editor.ClearComponents();
    editor.mode=EditMode::Draw;
    ReplaceMap(dialog,editor,ReplaceEntityKeys(std::move(bytes),after.entityLocations.front(),world));
    SetDlgItemTextW(dialog,ID_HINT,L"Map cleared. Draw walls, place objects and paint collision, then Save JAR.");
}

void EditGeometry(HWND dialog,Editor& editor,Vec3 delta,bool remove) {
    if (editor.stale || (editor.selected.empty() && editor.selectedObjects.empty() &&
        !(remove && editor.wholeMapSelected && IsPackedMap(editor)))) return;
    if (remove) { editor.grid.CancelGesture(); editor.viewport.CancelGesture(); }
    const bool points=ComponentMode(editor.mode);
    if (remove && !points && HasWholePackedMapSelection(editor)) {
        ClearPackedMap(dialog,editor);
        return;
    }
    const auto components=points ? SelectedCorners(editor.scene,editor.selectedVertices,editor.selectedEdges,editor.mode)
        : VertexSelection{};
    if (points && components.empty()) return;
    auto shapes=editor.selected;
    if (!remove && !points && !editor.selectedObjects.empty()) {
        for (size_t i=0;i<editor.scene.shapes.size();++i) if (editor.selectedObjects.count({false,editor.scene.shapes[i].entity})) {
            if (editor.scene.id4) shapes.erase(i); // Entity origin moves its local brushes.
            else shapes.insert(i);
        }
    }
    auto bytes=ModifyShapes(Source(dialog),editor.scene,shapes,components,delta,remove);
    if (remove && !points) {
        if (!editor.selectedObjects.empty()) {
            const auto after=ParseMap(bytes);
            for (auto it=editor.selectedObjects.rbegin();it!=editor.selectedObjects.rend();++it) {
                const auto [native,index]=*it;
                if (native || index>=after.entityLocations.size()) continue;
                const auto& entity=after.entityLocations[index];
                bytes.erase(entity.begin,entity.end-entity.begin);
            }
            editor.selectedObjects.clear();
        }
        editor.selected.clear();
        editor.mode=EditMode::Draw;
    }
    // Brush topology can change after moving a corner. Keep the shape selected.
    if (remove || points) editor.ClearComponents();
    if (!points && !remove && !editor.selectedObjects.empty()) MoveObjects(dialog,editor,delta,std::move(bytes));
    else ReplaceMap(dialog,editor,std::move(bytes));
}

void PickShape(HWND dialog,Editor& editor,size_t index,bool add) {
    if (editor.stale) {
        SetDlgItemTextW(dialog,ID_HINT,L"Source changed. Use Update View to refresh selection.");
        return;
    }
    editor.wholeMapSelected=false;
    if (!add) {
        editor.selected.clear();
        editor.selectedObjects.clear();
    }
    if (index<editor.scene.shapes.size()) {
        if (add && editor.selected.count(index)) editor.selected.erase(index);
        else editor.selected.insert(index);
    }
    editor.ClearComponents();
    if (editor.selected.empty()) editor.mode=EditMode::Draw;
    SyncSelection(editor);
    if (editor.selected.empty()) {
        SendDlgItemMessageW(dialog,ID_TEXT,EM_SETSEL,-1,-1);
        Hint(dialog,editor);
    } else if (editor.selected.size()==1) {
        const auto& shape=editor.scene.shapes[*editor.selected.begin()];
        const auto source=Source(dialog);
        const auto begin=FromUtf8(std::string_view(source).substr(0,shape.begin)).size();
        const auto end=FromUtf8(std::string_view(source).substr(0,shape.end)).size();
        SendDlgItemMessageW(dialog,ID_TEXT,EM_SETSEL,begin,end);
        SendDlgItemMessageW(dialog,ID_TEXT,EM_SCROLLCARET,0,0);
        SetDlgItemTextW(dialog,ID_HINT,shape.brush ? L"Brush selected." : L"Surface selected.");
    } else SetDlgItemTextW(dialog,ID_HINT,(std::to_wstring(editor.selected.size())+L" shapes selected.").c_str());
}
void SelectObject(HWND dialog,Editor& editor,std::pair<bool,size_t> hit,bool add) {
    if (editor.stale) return;
    const auto* object=FindObject(editor.scene,hit);
    if (!object) return;
    editor.wholeMapSelected=false;
    if (!add) {
        editor.selected.clear();
        editor.selectedObjects.clear();
    }
    if (!add || !editor.selectedObjects.erase(hit)) editor.selectedObjects.insert(hit);
    editor.ClearComponents();
    if (editor.selected.empty() && editor.mode!=EditMode::Move) editor.mode=EditMode::Draw;
    SyncSelection(editor);
    if (editor.selectedObjects.empty()) Hint(dialog,editor);
    else if (editor.selectedObjects.size()==1)
        SetDlgItemTextW(dialog,ID_HINT,(L"Selected "+ObjectLabel(editor,*FindObject(editor.scene,*editor.selectedObjects.begin()))+
            (HasSelectedPackedSprite(editor) ? L"   W: Move   Del: Delete   N: Entity Inspector" :
                                               L"   W: Move   Space: Duplicate   N: Entity Inspector")).c_str());
    else SetDlgItemTextW(dialog,ID_HINT,(std::to_wstring(editor.selectedObjects.size())+L" objects selected.").c_str());
}

void SetGrid(HWND dialog,Editor& editor,int index) {
    if (index<0 || index>8) return;
    editor.grid.SetStep(float(1<<index));
    editor.viewport.SetStep(float(1<<index));
    CheckMenuRadioItem(GetMenu(dialog),ID_GRID_FIRST,ID_GRID_FIRST+8,ID_GRID_FIRST+index,MF_BYCOMMAND);
}
void SetProjection(HWND dialog,Editor& editor,int id) {
    if (id!=ID_VIEW_XY && editor.paintCollision) {
        SendDlgItemMessageW(dialog,ID_PLACEMENT,CB_SETCURSEL,0,0);
        ChangePlacement(dialog,editor);
    }
    editor.grid.SetProjection(static_cast<Projection>(id-ID_VIEW_XY));
    CheckMenuRadioItem(GetMenu(dialog),ID_VIEW_XY,ID_VIEW_YZ,id,MF_BYCOMMAND);
    CheckRadioButton(dialog,ID_PROJECTION_XY,ID_PROJECTION_YZ,ID_PROJECTION_XY+id-ID_VIEW_XY);
    SetDlgItemTextW(dialog,ID_HEIGHT_LABEL,id==ID_VIEW_XY ? L"Brush Z" : id==ID_VIEW_XZ ? L"Brush Y" : L"Brush X");
    ShowRotation(editor,nullptr);
    Hint(dialog,editor);
}
void EscapeEditor(HWND dialog,Editor& editor) {
    if (editor.grid.CancelGesture() || editor.viewport.CancelGesture()) return;
    if (editor.paintCollision) {
        SendDlgItemMessageW(dialog,ID_PLACEMENT,CB_SETCURSEL,0,0);
        ChangePlacement(dialog,editor);
    }
    editor.grid.ResetClip();
    editor.mode=EditMode::Draw;
    if (editor.stale) {
        editor.selected.clear();
        editor.selectedObjects.clear();
        editor.ClearComponents();
        SyncSelection(editor);
        return;
    }
    PickShape(dialog,editor,size_t(-1),false);
}
void ChangeEditMode(HWND dialog,Editor& editor,EditMode target) {
    if (!editor.map || editor.stale) return;
    if (target==EditMode::Rotate) {
        const bool brush=std::any_of(editor.selected.begin(),editor.selected.end(),[&](size_t index) {
            return editor.scene.shapes[index].brush;
        });
        if (!brush && !HasSelectedWallLine(editor) && !HasSelectedWallSprite(editor)) return;
    } else if (editor.selected.empty() && (target!=EditMode::Move || editor.selectedObjects.empty())) return;
    if (target==EditMode::Move && editor.selected.empty() &&
        std::none_of(editor.selectedObjects.begin(),editor.selectedObjects.end(),[&](auto id) {
            return !id.first || FindObject(editor.scene,id)->rawSprite;
        })) return;
    editor.grid.CancelGesture();
    editor.viewport.CancelGesture();
    editor.grid.ResetClip();
    if ((target==EditMode::Move || target==EditMode::Rotate) &&
        !editor.drawWallLines && SendDlgItemMessageW(dialog,ID_PLACEMENT,CB_GETCURSEL,0,0)>0) {
        SendDlgItemMessageW(dialog,ID_PLACEMENT,CB_SETCURSEL,0,0);
        ChangePlacement(dialog,editor);
    }
    editor.mode=target==EditMode::Move ? target : editor.mode==target ? EditMode::Draw : target;
    if (editor.mode==EditMode::Rotate && (HasSelectedWallLine(editor) || HasSelectedWallSprite(editor)))
        SetProjection(dialog,editor,ID_VIEW_XY);
    editor.ClearComponents();
    SyncSelection(editor);
    Hint(dialog,editor);
}
void ApplyRotation(HWND dialog,Editor& editor,const Rotation& rotation) {
    auto text=RotateBrushes(Source(dialog),editor.scene,editor.selected,rotation);
    if (HasSelectedWallSprite(editor)) {
        const auto game=EditorGame(editor);
        const auto scene=ParseMap(text);
        std::map<size_t,Entity> changed;
        for (const auto& id:editor.selectedObjects) {
            const auto* sprite=FindObject(editor.scene,id);
            if (!sprite || !sprite->rawSprite || !sprite->door || id.first) continue;
            auto keys=ObjectKeys(editor,*sprite);
            const int angle=(sprite->angle+int(rotation.degrees)+360)%360;
            const auto direction=sprite->packedSprite ? J2meWallSpriteFlags(game,angle) : WallSpriteFlags(game,angle);
            const auto flags=(sprite->flags&~0x78u)|direction;
            keys["oe_flags"]=std::to_string(flags);
            keys["angle"]=std::to_string(angle);
            keys["origin"]=VectorText(sprite->origin+NativeSpriteOffset(game,flags)-NativeSpriteOffset(game,sprite->flags));
            changed.emplace(sprite->entity,std::move(keys));
        }
        for (auto it=changed.rbegin();it!=changed.rend();++it)
            text=ReplaceEntityKeys(std::move(text),scene.entityLocations[it->first],it->second);
    }
    ReplaceMap(dialog,editor,std::move(text));
}
void ApplyClip(HWND dialog,Editor& editor,bool split) {
    if (editor.mode!=EditMode::Clip || !editor.clip || editor.stale) return;
    ShapeSelection kept;
    auto text=ClipBrushes(Source(dialog),editor.scene,editor.selected,*editor.clip,split,
                          editor.chosenMaterial,kept);
    ReplaceMap(dialog,editor,std::move(text));
    editor.selected=std::move(kept);
    editor.ClearComponents();
    editor.grid.ResetClip();
    if (editor.selected.empty()) editor.mode=EditMode::Draw;
    SyncSelection(editor);
    Hint(dialog,editor);
}
void Duplicate(HWND dialog,Editor& editor) {
    if (editor.stale || (editor.selected.empty() && editor.selectedObjects.empty())) return;
    if (HasSelectedPackedSprite(editor,true)) {
        SetDlgItemTextW(dialog,ID_HINT,L"Keep original J2ME sprite IDs for game scripts. Use W to move these sprites.");
        return;
    }
    ShapeSelection copies;
    ObjectSelection objects;
    const float step=editor.grid.Step();
    const auto offset=WorldAxes(editor.grid.View(),{step,-step,0});
    const auto source=Source(dialog);
    std::set<std::string> names;
    for (const auto& keys:editor.scene.entities) for (const auto key:{"name","targetname"})
        if (const auto found=keys.find(key);found!=keys.end() && !found->second.empty()) names.insert(found->second);
    auto shapes=editor.selected;
    for (auto it=shapes.begin();it!=shapes.end();) {
        if (editor.selectedObjects.count({false,editor.scene.shapes[*it].entity})) it=shapes.erase(it);
        else ++it;
    }
    auto text=DuplicateShapes(source,editor.scene,shapes,offset,copies);
    size_t next=editor.scene.entities.size();
    for (const auto id:editor.selectedObjects) {
        const auto* object=FindObject(editor.scene,id);
        if (!object || (id.first && !object->rawSprite)) continue;
        auto keys=ObjectKeys(editor,*object);
        if (object->levelExit) {
            keys.erase("oe_exit_source_tile");
            keys.erase("oe_exit_source_slot");
        }
        const float cloneStep=object->levelExit ? std::max(step,64.f) : object->rawSprite ? std::max(step,8.f) : step;
        const auto displacement=WorldAxes(editor.grid.View(),{cloneStep,-cloneStep,0});
        keys["origin"]=VectorText(object->origin+ObjectMoveDelta(*object,displacement));
        if (object->rawSprite) {
            const int dialogue=NpcDialogue(editor,keys,*object);
            if (dialogue>=0) keys["oe_dialog_event"]=std::to_string(dialogue);
            keys.erase("oe_native_index");
            keys["oe_standing"]="0";
        }
        for (const auto key:{"name","targetname"}) if (auto found=keys.find(key);found!=keys.end() && !found->second.empty()) {
            const auto base=found->second+"_copy";
            auto unique=base;
            for (int i=2;!names.insert(unique).second;++i) unique=base+std::to_string(i);
            found->second=std::move(unique);
        }
        if (id.first) text+="\n{\n"+EntitySource(keys)+"}\n";
        else {
            auto entity=editor.scene.entityLocations[id.second];
            const auto begin=entity.begin;
            for (auto& [first,last]:entity.keys) { first-=begin; last-=begin; }
            entity.begin=0;
            auto fragment=ReplaceEntityKeys(source.substr(begin,entity.end-begin),entity,keys);
            if (!editor.scene.id4) {
                const auto local=ParseMap(fragment);
                ShapeSelection all;
                for (size_t i=0;i<local.shapes.size();++i) all.insert(i);
                fragment=ModifyShapes(std::move(fragment),local,all,{},displacement,false);
            }
            text+="\n"+fragment+"\n";
        }
        objects.emplace(false,next++);
    }
    if (copies.empty() && objects.empty()) return;
    ReplaceMap(dialog,editor,std::move(text));
    editor.selected=std::move(copies);
    editor.selectedObjects=std::move(objects);
    editor.ClearComponents();
    SyncSelection(editor);
    SetDlgItemTextW(dialog,ID_HINT,L"Clones selected. W: Move   N: Entity Inspector");
}
std::string VectorText(Vec3 point) {
    std::ostringstream out;
    out.imbue(std::locale::classic());
    out<<point.x<<' '<<point.y<<' '<<point.z;
    return out.str();
}
void PlacePackedGridObject(HWND dialog,Editor& editor,UINT choice,Vec3 pointer,
                           const PaletteEntity* definition,const PlacedObject* wall,int exitSlot) {
    if (choice==ID_PLACE_J2ME_WEAPON) {
        PlaceCustomWeapon(dialog,editor,pointer);
        return;
    }
    constexpr int size=J2meCollisionTileSize,side=J2meCollisionSide;
    const int tile=NativeTile(pointer,{});
    if (tile<0) throw std::runtime_error("Choose a location inside the J2ME map grid.");
    if (choice==ID_CONTEXT_DIALOGUE) {
        NewPackedDialogue(dialog,editor,tile);
        return;
    }
    const Vec3 center{float((tile%side)*size+size/2),float(-(tile/side)*size-size/2),32};
    auto bytes=Source(dialog);
    if (exitSlot) {
        const Entity keys{{"classname","trigger_changelevel"},{"map",ExitStem(editor,exitSlot)},
            {"origin",VectorText({center.x,center.y,float(editor.native.floor)})}};
        auto world=editor.scene.entities.front();
        world["oe_exits_authored"]="1";
        bytes=ReplaceEntityKeys(std::move(bytes),editor.scene.entityLocations.front(),world);
        ReplaceMap(dialog,editor,std::move(bytes)+"\n{\n"+EntitySource(keys)+"}\n");
        return;
    }
    if (choice==ID_CONTEXT_DOOR || choice==ID_CONTEXT_DOOR_ALONG_Y) {
        ReplaceMap(dialog,editor,AddJ2meDoor(std::move(bytes),editor.scene,editor.jarMap->chunks,
                                           pointer,choice==ID_CONTEXT_DOOR_ALONG_Y));
        return;
    }
    if (choice==ID_CONTEXT_SPAWN) {
        auto origin=center;
        const auto& header=editor.jarMap->chunks.front();
        origin.z=header[header[0]==11 ? 37 : 22];
        const auto& entities=editor.scene.entities;
        const auto existing=std::find_if(entities.begin(),entities.end(),[](const Entity& keys) {
            const auto type=keys.find("classname");
            return type!=keys.end() && type->second=="info_player_start";
        });
        if (existing==entities.end()) {
            const Entity keys{{"classname","info_player_start"},{"oe_native_spawn","1"},
                {"origin",VectorText(origin)},{"angle","0"}};
            ReplaceMap(dialog,editor,std::move(bytes)+"\n{\n"+EntitySource(keys)+"}\n");
        } else {
            auto keys=*existing;
            keys["origin"]=VectorText(origin);
            ReplaceMap(dialog,editor,ReplaceEntityKeys(std::move(bytes),
                editor.scene.entityLocations[existing-entities.begin()],keys));
        }
        return;
    }
    if (!definition && !wall) return;
    auto origin=center;
    const auto flags=wall ? wall->flags : 0u;
    const auto offset=NativeSpriteOffset(EditorGame(editor),flags);
    if (wall) {
        origin={std::clamp(8*std::round(pointer.x/8),0.f,2040.f),
                std::clamp(8*std::round(pointer.y/8),-2040.f,0.f),wall->origin.z-offset.z};
    }
    origin=origin+offset;
    const Entity keys{{"classname","oe_sprite"},{"oe_new_sprite","1"},{"origin",VectorText(origin)},
        {"oe_tile",std::to_string(wall ? wall->tile : definition->tile)},
        {"oe_flags",std::to_string(flags)},{"oe_frame",std::to_string(wall ? wall->frame : 0)}};
    const auto index=editor.scene.entities.size();
    ReplaceMap(dialog,editor,std::move(bytes)+"\n{\n"+EntitySource(keys)+"}\n");
    editor.selected.clear();
    editor.selectedObjects={{false,index}};
    editor.ClearComponents();
    SyncSelection(editor);
    SetDlgItemTextW(dialog,ID_HINT,L"Object placed. W moves it. Save JAR applies the change.");
}
void WolfGridMenu(HWND dialog,Editor& editor,const ContextClick& click) {
    const auto hit=click.object && !click.object->first ? FindObject(editor.scene,*click.object) : nullptr;
    const auto* sprite=hit && hit->rawSprite ? hit : nullptr;
    const auto* selected=editor.selectedObjects.size()==1 ?
        FindObject(editor.scene,*editor.selectedObjects.begin()) : nullptr;
    const auto* copy=sprite ? sprite : selected && selected->rawSprite ? selected : nullptr;
    const auto menu=CreatePopupMenu();
    if (!menu) return;
    AppendMenuW(menu,MF_STRING,ID_CONTEXT_SPAWN,L"Move player start here");
    if (copy) AppendMenuW(menu,MF_STRING,ID_CONTEXT_COPY_WOLF_SPRITE,L"Place a copy of the sprite here");
    if (sprite) AppendMenuW(menu,MF_STRING,ID_CONTEXT_DELETE_SPRITE,L"Delete sprite");
    const auto choice=TrackPopupMenuEx(menu,TPM_RETURNCMD | TPM_RIGHTBUTTON,click.screen.x,click.screen.y,dialog,nullptr);
    DestroyMenu(menu);
    if (!choice) return;
    if (choice==ID_CONTEXT_DELETE_SPRITE && sprite) {
        editor.wholeMapSelected=false;
        editor.mode=EditMode::Draw;
        editor.selected.clear();
        editor.selectedObjects={*click.object};
        editor.ClearComponents();
        EditGeometry(dialog,editor,{},true);
        return;
    }

    const int tile=NativeTile(click.pointerWorld,{});
    if (tile<0) throw std::runtime_error("Choose a location inside the Wolf RPG map grid.");
    Vec3 point{float((tile%32)*64+32),float(-(tile/32)*64-32),editor.scene.spawn.z};
    auto text=Source(dialog);
    if (choice==ID_CONTEXT_COPY_WOLF_SPRITE && copy) {
        auto keys=ObjectKeys(editor,*copy);
        keys.erase("oe_native_index");
        keys["oe_standing"]="0";
        point.z=copy->origin.z;
        keys["origin"]=VectorText(point);
        ReplaceMap(dialog,editor,std::move(text)+"\n{\n"+EntitySource(keys)+"}\n");
        return;
    }
    if (choice!=ID_CONTEXT_SPAWN) return;
    for (size_t i=0;i<editor.scene.entities.size();++i) {
        auto keys=editor.scene.entities[i];
        const auto classname=keys.find("classname");
        if (classname==keys.end() || classname->second!="info_player_start") continue;
        keys["origin"]=VectorText(point);
        ReplaceMap(dialog,editor,ReplaceEntityKeys(std::move(text),editor.scene.entityLocations[i],keys));
        return;
    }
}

void GridMenu(HWND dialog,Editor& editor,const ContextClick& click,Projection view) {
    if (!editor.map) return;
    if (IsWolfMap(editor)) {
        if (!editor.stale && view==Projection::XY) WolfGridMenu(dialog,editor,click);
        return;
    }
    const bool packed=IsPackedMap(editor);
    if (packed && view!=Projection::XY) return;
    const auto hit=editor.stale ? std::nullopt : click.object;
    if (packed && editor.stale) ShowScene(dialog,editor,ParseMap(Source(dialog)),false);
    HMENU menu=CreatePopupMenu();
    if (!menu) return;
    const auto* sprite=hit && !hit->first ? FindObject(editor.scene,*hit) : nullptr;
    if (sprite && sprite->rawSprite) {
        AppendMenuW(menu,MF_STRING,ID_CONTEXT_DELETE_SPRITE,L"Delete sprite");
        AppendMenuW(menu,MF_SEPARATOR,0,nullptr);
    }
    AppendMenuW(menu,MF_STRING,ID_CONTEXT_SPAWN,packed ? L"Move player start here" : L"info_player_start");
    if (!packed) AppendMenuW(menu,MF_STRING,ID_CONTEXT_DOOR,L"func_door");
    else if (RebuildsMap(editor.scene) || CanAddJ2meDoor(editor.jarMap->chunks)) {
        if (auto doors=CreatePopupMenu()) {
            AppendMenuW(doors,MF_STRING,ID_CONTEXT_DOOR,L"Along X");
            AppendMenuW(doors,MF_STRING,ID_CONTEXT_DOOR_ALONG_Y,L"Along Y");
            AppendMenuW(menu,MF_POPUP,reinterpret_cast<UINT_PTR>(doors),L"Door");
        }
    } else AppendMenuW(menu,MF_STRING | MF_GRAYED,ID_CONTEXT_DOOR,L"Door (no free wall texture slot)");
    constexpr UINT paletteBase=1000;
    const auto palette=packed ? PackedEntityPalette(editor) : EntityPalette(editor);
    HMENU groups[]={CreatePopupMenu(),CreatePopupMenu(),CreatePopupMenu(),CreatePopupMenu()};
    for (size_t i=0;i<palette.size();++i) {
        const auto& e=palette[i];
        if (packed && editor.j2meSprites.Read(editor.host,e.tile,0).rgba.empty()) continue;
        const int group=e.type==2 ? 0 : e.type==3 ? 1 : e.type==6 && e.subtype==1 ? 2 : 3;
        if (groups[group]) AppendMenuW(groups[group],MF_STRING,paletteBase+i,e.name.c_str());
    }
    const wchar_t* labels[]={L"Monsters",L"NPCs",L"Weapons",L"Items and props"};
    for (int i=0;i<4;++i) if (groups[i]) {
        if (GetMenuItemCount(groups[i])>0)
            AppendMenuW(menu,MF_POPUP,reinterpret_cast<UINT_PTR>(groups[i]),labels[i]);
        else DestroyMenu(groups[i]);
    }
    if (!packed) {
        if (palette.empty()) AppendMenuW(menu,MF_STRING,ID_CONTEXT_NPC,L"Orc recruit");
        AppendMenuW(menu,MF_STRING,ID_CONTEXT_ITEM,L"Item / prop by tile number");
    }
    auto walls=CreatePopupMenu();
    constexpr UINT wallBase=3000;
    std::map<int,const PlacedObject*> packedWalls;
    if (walls) {
        std::map<int,std::wstring> tiles;
        if (!packed) {
            tiles={{150,L"Sconce"},{180,L"Message scroll"}};
            AppendMenuW(walls,MF_STRING,ID_CONTEXT_WALL_SPRITE,L"Use toolbar tile number");
        }
        for (const auto& object:packed ? editor.scene.objects : editor.nativePreview) {
            if (object.rawSprite && object.door && !(object.flags&4u)) {
                tiles.try_emplace(object.tile,ObjectLabel(editor,object));
                if (packed) packedWalls.try_emplace(object.tile,&object);
            }
        }
        for (const auto& [tile,label]:tiles) {
            const auto item=label+L" ("+std::to_wstring(tile)+L")";
            AppendMenuW(walls,MF_STRING,wallBase+tile,item.c_str());
        }
        if (GetMenuItemCount(walls)>0) AppendMenuW(menu,MF_POPUP,reinterpret_cast<UINT_PTR>(walls),L"Wall sprite");
        else DestroyMenu(walls);
    }
    if (packed) {
        if (editor.packedScripts) {
            AppendMenuW(menu,MF_STRING,ID_CONTEXT_DIALOGUE,L"New dialogue here...");
            if (auto exits=CreatePopupMenu()) {
                for (int i=1;i<=J2mePackedMapCount();++i) {
                    const auto label=FromUtf8(ExitStem(editor,i));
                    AppendMenuW(exits,MF_STRING,4000+i,label.c_str());
                }
                AppendMenuW(menu,MF_POPUP,reinterpret_cast<UINT_PTR>(exits),L"Level exit");
            }
        }
        if (SupportsJ2meWeaponExpansion())
            AppendMenuW(menu,MF_STRING,ID_PLACE_J2ME_WEAPON,L"Place custom weapon...");
    } else {
        AppendMenuW(menu,MF_SEPARATOR,0,nullptr);
        AppendMenuW(menu,MF_STRING,ID_CONTEXT_EXIT,L"Level Exit (trigger_changelevel)");
        AppendMenuW(menu,MF_STRING,ID_CONTEXT_TRIGGER,L"trigger_once");
        AppendMenuW(menu,MF_STRING,ID_CONTEXT_CAMERA,L"target_camera");
    }
    const auto choice=TrackPopupMenuEx(menu,TPM_RETURNCMD | TPM_RIGHTBUTTON,click.screen.x,click.screen.y,dialog,nullptr);
    DestroyMenu(menu);
    if (!choice) return;
    if (choice==ID_CONTEXT_DELETE_SPRITE && hit) {
        editor.wholeMapSelected=false;
        editor.mode=EditMode::Draw;
        editor.selected.clear();
        editor.selectedObjects={*hit};
        editor.ClearComponents();
        SyncSelection(editor);
        EditGeometry(dialog,editor,{},true);
        return;
    }
    if (packed) {
        const auto* definition=choice>=paletteBase && choice-paletteBase<palette.size() ?
            &palette[choice-paletteBase] : nullptr;
        const auto wall=packedWalls.find(int(choice)-int(wallBase));
        const int exitSlot=choice>4000 && choice<=4032 ? int(choice)-4000 : 0;
        PlacePackedGridObject(dialog,editor,choice,click.pointerWorld,definition,
                              wall==packedWalls.end() ? nullptr : wall->second,exitSlot);
        return;
    }
    auto origin=click.location;
    const float level=float(static_cast<int>(GetDlgItemInt(dialog,ID_LOW,nullptr,TRUE)));
    if (view==Projection::XY) origin.z=level;
    if (view==Projection::XZ) origin.y=level;
    if (view==Projection::YZ) origin.x=level;
    Entity keys{{"origin",VectorText(origin)},{"angle","0"}};
    if (choice==ID_CONTEXT_WALL_SPRITE || (choice>=wallBase && choice-wallBase<256)) {
        BOOL valid=FALSE;
        const auto tile=choice==ID_CONTEXT_WALL_SPRITE ? GetDlgItemInt(dialog,ID_OBJECT_TILE,&valid,FALSE) : choice-wallBase;
        if (tile>255 || (choice==ID_CONTEXT_WALL_SPRITE && !valid))
            throw std::runtime_error("Enter a wall sprite tile between 0 and 255 in the toolbar.");
        origin.x=8*std::round(origin.x/8);
        origin.y=8*std::round(origin.y/8);
        SetWallSprite(editor,keys,int(tile),IsDlgButtonChecked(dialog,ID_OBJECT_AXIS)==BST_CHECKED ? 90 : 0,origin);
    } else if (choice>=paletteBase && choice-paletteBase<palette.size()) {
        const auto& def=palette[choice-paletteBase];
        keys["classname"]=def.type==2 || def.type==3 ? "oe_npc" : "oe_item";
        keys["oe_tile"]=std::to_string(def.tile);
        keys["oe_image"]=ActorImage(editor,def.tile);
    } else switch (choice) {
    case ID_CONTEXT_SPAWN:
        keys["classname"]="info_player_start";
        keys["oe_native_spawn"]="1";
        break;
    case ID_CONTEXT_DOOR:
        keys["classname"]="func_door";
        keys["oe_tile"]="16";
        keys["oe_image"]=DoorImage(editor,16,false);
        break;
    case ID_CONTEXT_NPC:
        keys["classname"]="oe_npc";
        keys["oe_tile"]="17";
        keys["oe_image"]=ActorImage(editor,17);
        break;
    case ID_CONTEXT_ITEM:
        keys["classname"]="oe_item";
        {
            BOOL valid=FALSE;
            const auto tile=GetDlgItemInt(dialog,ID_OBJECT_TILE,&valid,FALSE);
            const int item=valid && tile<256 ? int(tile) : 1;
            keys["oe_tile"]=std::to_string(item);
            keys["oe_image"]=ActorImage(editor,item);
        }
        break;
    case ID_CONTEXT_EXIT: keys["classname"]="trigger_changelevel"; keys["map"]=""; break;
    case ID_CONTEXT_TRIGGER: keys["classname"]="trigger_once"; keys["target"]=""; break;
    case ID_CONTEXT_CAMERA: keys["classname"]="target_camera"; break;
    default: return;
    }
    ReplaceMap(dialog,editor,Source(dialog)+"\n{\n"+EntitySource(keys)+"}\n");
}

std::string EditContent(HWND input) {
    std::wstring text(GetWindowTextLengthW(input)+1,L'\0');
    text.resize(GetWindowTextW(input,text.data(),static_cast<int>(text.size())));
    const auto size=WideCharToMultiByte(CP_UTF8,WC_ERR_INVALID_CHARS,text.data(),int(text.size()),nullptr,0,nullptr,nullptr);
    if (!text.empty() && !size) throw std::runtime_error("Text cannot be encoded as UTF-8.");
    std::string bytes(size,'\0');
    if (size) WideCharToMultiByte(CP_UTF8,WC_ERR_INVALID_CHARS,text.data(),int(text.size()),bytes.data(),size,nullptr,nullptr);
    return bytes;
}
struct InspectorState {
    HWND main;
    Editor& editor;
    size_t index;
    Entity keys;
    std::vector<std::string> rows;
    bool readOnly{},rawSprite{},packedSprite{},updating{},npc{},levelExit{},exitsOnly{};
};
std::pair<bool,size_t> InspectId(const InspectorState& state) {
    const auto count=state.editor.scene.entities.size();
    return state.index<count ? std::pair{false,state.index} : std::pair{true,state.index-count};
}
bool InspectProtected(const InspectorState& state,std::string_view key) {
    return state.readOnly || key=="oe_native_index" || key=="oe_native_map" || key=="oe_dialog_event" ||
        key=="oe_exit_source_tile" || key=="oe_exit_source_slot" ||
        (state.packedSprite && key!="origin") ||
        (state.rawSprite && (key=="angle" || key=="classname"));
}
bool InspectCanRemove(const InspectorState& state,std::string_view key) {
    return !state.packedSprite && key!="classname" && !InspectProtected(state,key);
}
void InspectFields(HWND panel,InspectorState& state,const std::string& key) {
    const auto row=state.keys.find(key);
    SetDlgItemTextW(panel,ID_INSPECT_KEY,FromUtf8(key).c_str());
    SetDlgItemTextW(panel,ID_INSPECT_VALUE,row==state.keys.end() ? L"" : FromUtf8(row->second).c_str());
    const bool write=!InspectProtected(state,key);
    SendDlgItemMessageW(panel,ID_INSPECT_VALUE,EM_SETREADONLY,!write,0);
    EnableWindow(GetDlgItem(panel,ID_INSPECT_SET),write);
    EnableWindow(GetDlgItem(panel,ID_INSPECT_REMOVE),InspectCanRemove(state,key));
}
void InspectRows(HWND panel,InspectorState& state,const std::string& focus={}) {
    const auto list=GetDlgItem(panel,ID_INSPECT_PROPERTIES);
    state.updating=true;
    state.rows.clear();
    ListView_DeleteAllItems(list);
    const auto add=[&](const auto& entry) {
        const auto& [key,value]=entry;
        if (key=="oe_exit_source_tile" || key=="oe_exit_source_slot") return;
        auto label=FromUtf8(key),text=FromUtf8(value);
        LVITEMW item{};
        item.mask=LVIF_TEXT;
        item.iItem=int(state.rows.size());
        item.pszText=label.data();
        const auto index=SendMessageW(list,LVM_INSERTITEMW,0,reinterpret_cast<LPARAM>(&item));
        state.rows.push_back(key);
        item.iSubItem=1;
        item.pszText=text.data();
        SendMessageW(list,LVM_SETITEMTEXTW,index,reinterpret_cast<LPARAM>(&item));
        if (key==focus) ListView_SetItemState(list,int(index),LVIS_SELECTED | LVIS_FOCUSED,LVIS_SELECTED | LVIS_FOCUSED);
    };
    constexpr std::array<std::string_view,9> first{"classname","origin","map","angle","oe_tile","oe_frame","oe_flags","oe_image","oe_model"};
    for (const auto key:first) {
        const auto field=state.keys.find(std::string(key));
        if (field!=state.keys.end()) add(*field);
    }
    for (const auto& field:state.keys) if (std::find(first.begin(),first.end(),field.first)==first.end()) add(field);
    state.updating=false;
    InspectFields(panel,state,focus);
}
void InspectShow(HWND panel,InspectorState& state) {
    auto& editor=state.editor;
    const auto id=InspectId(state);
    const auto* object=FindObject(editor.scene,id);
    state.rawSprite=object && object->rawSprite;
    state.packedSprite=object && object->packedSprite;
    state.readOnly=id.first && !state.rawSprite;
    std::wstring summary;
    if (id.first && object) {
        summary=ObjectLabel(editor,*object)+L"   |   Native BSP object";
        if (state.rawSprite) state.keys=ObjectKeys(editor,*object);
        else state.keys={{"classname","native_door_line"},{"origin",VectorText(object->origin)},
            {"angle",std::to_string(object->angle)},{"oe_tile",std::to_string(object->tile)}};
    } else if (!id.first) {
        summary=object ? ObjectLabel(editor,*object)+L"   |   Map entity" : L"Map entity";
        state.keys=editor.scene.entities[id.second];
    }
    if (state.rawSprite) state.keys["angle"]=std::to_string(object->angle);
    state.npc=IsNpc(state.keys,object,EntityPalette(editor));
    state.levelExit=object && object->levelExit;
    const auto picker=GetDlgItem(panel,ID_INSPECT_DIALOG);
    ShowWindow(picker,state.npc || state.levelExit ? SW_SHOW : SW_HIDE);
    EnableWindow(picker,!(state.npc && state.packedSprite));
    ShowWindow(GetDlgItem(panel,ID_INSPECT_DIALOG_LABEL),state.npc || state.levelExit ? SW_SHOW : SW_HIDE);
    SetDlgItemTextW(panel,ID_INSPECT_DIALOG_LABEL,state.levelExit ? L"Destination map" : L"Dialogue sequence");
    if (state.levelExit) {
        SendMessageW(picker,CB_RESETCONTENT,0,0);
        const auto map=state.keys.find("map");
        const auto active=map==state.keys.end() ? std::string{} : map->second;
        const auto label=active.empty() ? std::wstring(L"(Choose a map)") : FromUtf8(active);
        SendMessageW(picker,CB_ADDSTRING,0,reinterpret_cast<LPARAM>(label.c_str()));
        SendMessageW(picker,CB_SETITEMDATA,0,0);
        for (int slot=1;slot<=32;++slot) {
            const auto* stem=editor.host.levelStem(slot);
            if (!stem || active==stem) continue;
            const auto name=FromUtf8(stem);
            const auto row=SendMessageW(picker,CB_ADDSTRING,0,reinterpret_cast<LPARAM>(name.c_str()));
            if (row>=0) SendMessageW(picker,CB_SETITEMDATA,row,slot);
        }
        SendMessageW(picker,CB_SETCURSEL,0,0);
    } else if (state.npc) {
        SendMessageW(picker,CB_RESETCONTENT,0,0);
        SendMessageW(picker,CB_ADDSTRING,0,reinterpret_cast<LPARAM>(L"(None)"));
        SendMessageW(picker,CB_SETITEMDATA,0,LPARAM(-1));
        const int active=NpcDialogue(editor,state.keys,*object);
        LRESULT selected=0;
        for (size_t i=0;i<editor.native.events.size();++i) {
            const auto& event=editor.native.events[i];
            if (!HasDialogue(event)) continue;
            auto label=std::to_wstring(i)+L"   "+FromUtf8(EventLabel(event,editor.native.game));
            const auto first=std::find_if(event.commands.begin(),event.commands.end(),
                [](const auto& c) { return c.opcode==8; });
            const size_t index=first->argument>>16;
            if (index<editor.native.strings.size())
                label+=L"   "+NativeText(editor.native.strings[index]).substr(0,70);
            const auto row=SendMessageW(picker,CB_ADDSTRING,0,reinterpret_cast<LPARAM>(label.c_str()));
            if (row>=0) {
                SendMessageW(picker,CB_SETITEMDATA,row,i);
                if (int(i)==active) selected=row;
            }
        }
        for (const auto& [id,lines]:editor.mapDialogues) {
            const auto label=L"Sequence "+std::to_wstring(id-MapDialogueBase+1)+L"   "+FromUtf8(lines.begin()->second).substr(0,70);
            const auto row=SendMessageW(picker,CB_ADDSTRING,0,reinterpret_cast<LPARAM>(label.c_str()));
            if (row>=0) {
                SendMessageW(picker,CB_SETITEMDATA,row,id);
                if (id==active) selected=row;
            }
        }
        SendMessageW(picker,CB_SETCURSEL,selected,0);
    }
    SetDlgItemTextW(panel,ID_INSPECT_KEYS,summary.c_str());
    EnableWindow(GetDlgItem(panel,ID_INSPECT_APPLY),!state.readOnly);
    EnableWindow(GetDlgItem(panel,ID_INSPECT_KEY),!state.readOnly);
    EnableWindow(GetDlgItem(panel,ID_INSPECT_SELECT),object ||
        std::any_of(editor.scene.shapes.begin(),editor.scene.shapes.end(),[&](const MapShape& shape) {
            return !id.first && shape.entity==id.second;
        }));
    InspectRows(panel,state);
}
void InspectEntities(HWND panel,InspectorState& state) {
    const auto list=GetDlgItem(panel,ID_INSPECT_ENTS);
    SendMessageW(list,LB_RESETCONTENT,0,0);
    const auto& scene=state.editor.scene;
    const auto add=[&](size_t index,const std::wstring& name) {
        const auto row=SendMessageW(list,LB_ADDSTRING,0,reinterpret_cast<LPARAM>(name.c_str()));
        if (row>=0) {
            SendMessageW(list,LB_SETITEMDATA,row,index);
            if (index==state.index) SendMessageW(list,LB_SETCURSEL,row,0);
        }
    };
    for (size_t i=0;i<scene.entities.size();++i) {
        const auto& entity=scene.entities[i];
        const auto* object=FindObject(scene,{false,i});
        if (state.exitsOnly && (!object || !object->levelExit)) continue;
        const auto type=entity.find("classname");
        auto name=std::to_wstring(i)+L"  "+FromUtf8(type==entity.end() ? "(no classname)" : type->second);
        if (object) name+=L"  "+ObjectLabel(state.editor,*object);
        add(i,name);
    }
    if (!state.exitsOnly) {
        for (size_t i=0;i<scene.nativeObjects.size();++i)
            add(scene.entities.size()+i,ObjectLabel(state.editor,scene.nativeObjects[i])+L" (BSP)");
    }
    InspectShow(panel,state);
}
void InspectSetField(HWND panel,InspectorState& state,const std::string& key) {
    if (key.empty() || InspectProtected(state,key)) return;
    const auto value=EditContent(GetDlgItem(panel,ID_INSPECT_VALUE));
    if (key=="origin") {
        std::istringstream input(value);
        input.imbue(std::locale::classic());
        Vec3 p;
        std::string extra;
        if (!(input>>p.x>>p.y>>p.z) || (input>>extra) || !std::isfinite(p.x) || !std::isfinite(p.y) || !std::isfinite(p.z))
            throw std::runtime_error("Enter X Y Z as three finite coordinates.");
    }
    state.keys[key]=value;
}
INT_PTR CALLBACK InspectProc(HWND panel,UINT message,WPARAM w,LPARAM l) {
    try {
        auto* state=reinterpret_cast<InspectorState*>(GetWindowLongPtrW(panel,DWLP_USER));
        if (message==WM_INITDIALOG) {
            state=reinterpret_cast<InspectorState*>(l);
            SetWindowLongPtrW(panel,DWLP_USER,l);
            const auto list=GetDlgItem(panel,ID_INSPECT_PROPERTIES);
            ListView_SetExtendedListViewStyle(list,LVS_EX_FULLROWSELECT | LVS_EX_DOUBLEBUFFER);
            RECT bounds{};
            GetClientRect(list,&bounds);
            for (int i=0;i<2;++i) {
                wchar_t name[8]{};
                wcscpy_s(name,i==0 ? L"Key" : L"Value");
                LVCOLUMNW column{};
                column.mask=LVCF_TEXT | LVCF_WIDTH;
                column.pszText=name;
                column.cx=i==0 ? bounds.right/3 : bounds.right*2/3-20;
                SendMessageW(list,LVM_INSERTCOLUMNW,i,reinterpret_cast<LPARAM>(&column));
            }
            InspectEntities(panel,*state);
            return TRUE;
        }
        if (state && message==WM_NOTIFY && w==ID_INSPECT_PROPERTIES && !state->updating) {
            const auto& notice=*reinterpret_cast<const NMLISTVIEW*>(l);
            if (notice.hdr.code==LVN_ITEMCHANGED && (notice.uNewState&LVIS_SELECTED) &&
                notice.iItem>=0 && size_t(notice.iItem)<state->rows.size())
                InspectFields(panel,*state,state->rows[notice.iItem]);
        }
        if (message!=WM_COMMAND || !state) return FALSE;
        if (LOWORD(w)==IDCANCEL) { EndDialog(panel,0); return TRUE; }
        if (LOWORD(w)==ID_INSPECT_KEY && HIWORD(w)==EN_CHANGE) {
            const auto key=EditContent(GetDlgItem(panel,ID_INSPECT_KEY));
            const bool write=!InspectProtected(*state,key);
            SendDlgItemMessageW(panel,ID_INSPECT_VALUE,EM_SETREADONLY,!write,0);
            EnableWindow(GetDlgItem(panel,ID_INSPECT_SET),write);
            EnableWindow(GetDlgItem(panel,ID_INSPECT_REMOVE),write && key!="classname");
            return TRUE;
        }
        if (LOWORD(w)==ID_INSPECT_ENTS && HIWORD(w)==LBN_SELCHANGE) {
            auto row=SendDlgItemMessageW(panel,ID_INSPECT_ENTS,LB_GETCURSEL,0,0);
            if (row>=0) {
                state->index=static_cast<size_t>(SendDlgItemMessageW(panel,ID_INSPECT_ENTS,LB_GETITEMDATA,row,0));
                InspectShow(panel,*state);
            }
            return TRUE;
        }
        if (LOWORD(w)==ID_INSPECT_DIALOG && HIWORD(w)==CBN_SELCHANGE && state->npc) {
            const auto choice=SendDlgItemMessageW(panel,ID_INSPECT_DIALOG,CB_GETCURSEL,0,0);
            if (choice>=0)
                state->keys["oe_dialog_event"]=std::to_string(SendDlgItemMessageW(panel,
                    ID_INSPECT_DIALOG,CB_GETITEMDATA,choice,0));
            InspectRows(panel,*state,"oe_dialog_event");
            return TRUE;
        }
        if (LOWORD(w)==ID_INSPECT_DIALOG && HIWORD(w)==CBN_SELCHANGE && state->levelExit) {
            const auto picker=GetDlgItem(panel,ID_INSPECT_DIALOG);
            const auto row=SendMessageW(picker,CB_GETCURSEL,0,0);
            if (row>0) {
                const auto slot=int(SendMessageW(picker,CB_GETITEMDATA,row,0));
                state->keys["map"]=ExitStem(state->editor,slot);
            } else if (row==0) {
                const auto id=InspectId(*state);
                const auto& keys=state->editor.scene.entities[id.second];
                const auto map=keys.find("map");
                state->keys["map"]=map==keys.end() ? "" : map->second;
            }
            InspectRows(panel,*state,"map");
            return TRUE;
        }
        if (LOWORD(w)==ID_INSPECT_SELECT) {
            const auto id=InspectId(*state);
            if (FindObject(state->editor.scene,id)) SelectObject(state->main,state->editor,id,false);
            else {
                const auto& shapes=state->editor.scene.shapes;
                const auto it=std::find_if(shapes.begin(),shapes.end(),[&](const auto& shape) { return shape.entity==id.second; });
                if (it!=shapes.end()) PickShape(state->main,state->editor,size_t(it-shapes.begin()),false);
            }
            EndDialog(panel,0);
            return TRUE;
        }
        if (LOWORD(w)==ID_INSPECT_SET || LOWORD(w)==ID_INSPECT_REMOVE || LOWORD(w)==ID_INSPECT_APPLY) {
            const auto key=EditContent(GetDlgItem(panel,ID_INSPECT_KEY));
            if (LOWORD(w)==ID_INSPECT_REMOVE) {
                if (InspectCanRemove(*state,key)) state->keys.erase(key);
                InspectRows(panel,*state);
                return TRUE;
            }
            InspectSetField(panel,*state,key);
            if (LOWORD(w)==ID_INSPECT_SET) { InspectRows(panel,*state,key); return TRUE; }
            if (state->readOnly) return TRUE;
            const auto id=InspectId(*state);
            const auto* object=FindObject(state->editor.scene,id);
            if (state->rawSprite) state->keys.erase("angle");
            auto baseline=id.first ? ObjectKeys(state->editor,*object) : state->editor.scene.entities[id.second];
            if (state->rawSprite) baseline.erase("angle");
            if (baseline==state->keys) { InspectRows(panel,*state,key); return TRUE; }
            auto source=Source(state->main);
            if (id.first) {
                const auto newIndex=state->editor.scene.entities.size();
                source+="\n{\n"+EntitySource(state->keys)+"}\n";
                ReplaceMap(state->main,state->editor,std::move(source));
                state->index=newIndex;
                SelectObject(state->main,state->editor,{false,newIndex},false);
            } else {
                const auto& location=state->editor.scene.entityLocations.at(id.second);
                ReplaceMap(state->main,state->editor,ReplaceEntityKeys(std::move(source),location,state->keys));
            }
            InspectEntities(panel,*state);
            return TRUE;
        }
    } catch (const std::exception& e) { MessageBoxA(panel,e.what(),"Entity Inspector",MB_OK | MB_ICONERROR); }
    return FALSE;
}

void Inspect(HWND dialog,Editor& editor,bool exitsOnly=false) {
    if (!editor.map || editor.stale || editor.scene.entities.empty()) return;
    size_t entity=0;
    if (!editor.selectedObjects.empty()) {
        const auto [native,index]=*editor.selectedObjects.begin();
        entity=native ? editor.scene.entities.size()+index : index;
    } else if (!editor.selected.empty()) entity=editor.scene.shapes[*editor.selected.begin()].entity;
    if (exitsOnly) {
        const auto* selected=FindObject(editor.scene,{false,entity});
        if (!selected || !selected->levelExit || editor.selectedObjects.count({true,entity})) {
            const auto& objects=editor.scene.objects;
            const auto first=std::find_if(objects.begin(),objects.end(),[](const auto& o) { return o.levelExit; });
            if (first==objects.end()) {
                SetDlgItemTextW(dialog,ID_HINT,L"No level exits. Right-click the grid to place one.");
                return;
            }
            entity=first->entity;
        }
    }
    InspectorState state{dialog,editor,entity};
    state.exitsOnly=exitsOnly;
    DialogBoxParamW(instance,MAKEINTRESOURCEW(ID_INSPECTOR),dialog,InspectProc,reinterpret_cast<LPARAM>(&state));
}
std::wstring NativeText(std::string_view text) {
    std::wstring wide;
    for (auto c:text) {
        if (!c) break;
        wide+=wchar_t(uint8_t(c));
    }
    return wide;
}

std::wstring NativeEditText(HWND input) {
    std::wstring wide(GetWindowTextLengthW(input)+1,L'\0');
    wide.resize(GetWindowTextW(input,wide.data(),int(wide.size())));
    return wide;
}

std::string FromNativeText(HWND input) {
    std::string bytes;
    for (auto c:NativeEditText(input)) {
        if (c>255 || c==0) throw std::runtime_error("This native dialogue text must use the game's original character set.");
        if (c!='\r') bytes+=char(c);
    }
    if (bytes.size()>800) throw std::runtime_error("A dialogue line can hold at most 800 bytes.");
    return bytes;
}

constexpr uint8_t J2meRussianBytes[]={
    1,2,3,4,5,7,8,11,12,14,15,16,17,18,19,20,21,22,23,24,25,26,28,29,30,
    150,151,152,153,154,156,157,158,159,162,163,164,165,166,167,168,169,170,171,172,173,174,
    'A','B','E','K','M','H','O','P','C','T','X','a','e','o','p','c','x',0xcb,0xeb
};
constexpr std::wstring_view J2meRussianLetters=
    L"\u0411\u0413\u0414\u0416\u0417\u0418\u0419\u041b\u041f\u0423\u0424\u0426\u0427\u0428\u0429\u042a\u042b\u042c\u042d\u042e\u042f\u0431\u0432\u0433\u0434"
    L"\u0436\u0437\u0438\u0439\u043a\u043b\u043c\u043d\u043f\u0442\u0443\u0444\u0446\u0447\u0448\u0449\u044a\u044b\u044c\u044d\u044e\u044f"
    L"\u0410\u0412\u0415\u041a\u041c\u041d\u041e\u0420\u0421\u0422\u0425\u0430\u0435\u043e\u0440\u0441\u0445\u0401\u0451";
static_assert(std::size(J2meRussianBytes)==J2meRussianLetters.size());

bool RussianDialogue(const Editor& editor) {
    return editor.dialogueLocale<editor.dialogueLocales.size() &&
        editor.dialogueLocales[editor.dialogueLocale]=="ru";
}

std::string FromPackedDialogueText(HWND input,bool russian) {
    std::string text;
    for (auto c:NativeEditText(input)) {
        if (c=='\r') continue;
        if (c=='\n') c=L'|';
        const auto index=russian ? J2meRussianLetters.find(c) : std::wstring_view::npos;
        if (index!=std::wstring_view::npos) c=J2meRussianBytes[index];
        if (c>255 || c==0) throw std::runtime_error("This character is unavailable in the selected game's font.");
        text+=char(c);
    }
    if (text.empty()) throw std::runtime_error("Enter a dialogue line.");
    if (text.size()>800) throw std::runtime_error("A dialogue line can hold at most 800 bytes.");
    return text;
}

std::wstring PackedDialogueText(std::string_view bytes,bool russian) {
    auto text=NativeText(bytes);
    if (russian) for (auto& c:text) {
        const auto index=std::find(std::begin(J2meRussianBytes),std::end(J2meRussianBytes),uint8_t(c));
        if (index!=std::end(J2meRussianBytes)) c=J2meRussianLetters[index-J2meRussianBytes];
    }
    std::replace(text.begin(),text.end(),L'|',L'\n');
    return WindowsLines(text);
}

struct PreviewDialog {
    using Maps=std::array<std::string,MaterialChannels.size()>;
    explicit PreviewDialog(const oeToolsHost_t& host,Maps paths)
        : host(host),view(host),paths(std::move(paths)),textures{{"__studio_preview",this->paths[0]}} {}
    const oeToolsHost_t& host;
    Viewport view;
    Maps paths;
    Scene scene;
    std::map<std::string,std::string> textures;
    std::vector<std::string> models;
    std::unique_ptr<RayPreview> raytrace;
};
void UpdatePreviewLight(HWND dialog,PreviewDialog& state,bool modelChanged) {
    const bool requested=IsDlgButtonChecked(dialog,ID_MODEL_RTX)==BST_CHECKED;
    if (requested && !state.scene.surfaces.empty()) {
        try {
            if (!state.raytrace) {
                state.raytrace=std::make_unique<RayPreview>();
                std::array<Image,MaterialChannels.size()> images;
                for (size_t i=0;i<images.size();++i)
                    if (!state.paths[i].empty()) images[i]=ReadImage(state.host,state.paths[i],512);
                state.raytrace->SetMaterial(images);
                modelChanged=true;
            }
            if (modelChanged) state.raytrace->SetModel(state.scene);
            state.view.SetRayPreview(state.raytrace.get());
            SetDlgItemTextW(dialog,ID_MODEL_STATUS,L"DXR studio lighting");
            return;
        } catch (const std::exception& error) {
            state.view.SetRayPreview(nullptr);
            state.raytrace.reset();
            CheckDlgButton(dialog,ID_MODEL_RTX,BST_UNCHECKED);
            SetDlgItemTextW(dialog,ID_MODEL_STATUS,FromUtf8(error.what()).c_str());
            return;
        }
    }
    state.view.SetRayPreview(nullptr);
    SetDlgItemTextW(dialog,ID_MODEL_STATUS,L"Unlit");
}
INT_PTR CALLBACK PreviewProc(HWND dialog,UINT message,WPARAM w,LPARAM l) {
    try {
        auto* state=reinterpret_cast<PreviewDialog*>(GetWindowLongPtrW(dialog,DWLP_USER));
        if (message==WM_INITDIALOG) {
            state=reinterpret_cast<PreviewDialog*>(l);
            SetWindowLongPtrW(dialog,DWLP_USER,l);
            RECT r{},top{},bottom{};
            GetClientRect(dialog,&r);
            GetWindowRect(GetDlgItem(dialog,ID_MODEL_LOAD),&top);
            GetWindowRect(GetDlgItem(dialog,IDCANCEL),&bottom);
            POINT a{top.left,top.bottom},b{bottom.left,bottom.top};
            ScreenToClient(dialog,&a); ScreenToClient(dialog,&b);
            if (!state->view.Create(instance,dialog)) { EndDialog(dialog,0); return TRUE; }
            state->view.SetMaterials(state->textures);
            MoveWindow(state->view.window,10,a.y+7,r.right-20,b.y-a.y-14,TRUE);
            CheckDlgButton(dialog,ID_MODEL_RTX,BST_CHECKED);
            int count=0;
            auto models=state->host.listFiles("SDK",".md3",&count);
            for (int i=0;i<count;++i) {
                const std::string name=models[i];
                auto label=FromUtf8(name);
                if (SendDlgItemMessageW(dialog,ID_MODEL_NAME,CB_ADDSTRING,0,reinterpret_cast<LPARAM>(label.c_str()))>=0)
                    state->models.push_back("SDK/"+name);
            }
            if (models) state->host.freeFileList(models);
            if (state->models.empty()) {
                auto label=L"No MD3 files under models/ in tools/toolspak0.pk3";
                SendDlgItemMessageW(dialog,ID_MODEL_NAME,CB_ADDSTRING,0,reinterpret_cast<LPARAM>(label));
                EnableWindow(GetDlgItem(dialog,ID_MODEL_LOAD),FALSE);
            }
            SendDlgItemMessageW(dialog,ID_MODEL_NAME,CB_SETCURSEL,0,0);
            if (!state->models.empty()) SendMessageW(dialog,WM_COMMAND,ID_MODEL_LOAD,0);
            return TRUE;
        }
        if (!state) return FALSE;
        if (message==RayPreviewFailed) {
            CheckDlgButton(dialog,ID_MODEL_RTX,BST_UNCHECKED);
            state->raytrace.reset();
            SetDlgItemTextW(dialog,ID_MODEL_STATUS,L"The RTX preview could not render this frame.");
            return TRUE;
        }
        if (message==WM_DESTROY) { state->view.Destroy(); return TRUE; }
        if (message==WM_COMMAND && LOWORD(w)==IDCANCEL) { EndDialog(dialog,0); return TRUE; }
        if (message==WM_COMMAND && LOWORD(w)==ID_MODEL_LOAD) {
            const auto index=SendDlgItemMessageW(dialog,ID_MODEL_NAME,CB_GETCURSEL,0,0);
            if (index>=0 && size_t(index)<state->models.size()) {
                state->scene=ReadPreviewMD3(ReadAsset(state->host,state->models[index]));
                state->view.SetScene(state->scene,true,8.f);
                UpdatePreviewLight(dialog,*state,true);
            }
            return TRUE;
        }
        if (message==WM_COMMAND && LOWORD(w)==ID_MODEL_RTX) {
            UpdatePreviewLight(dialog,*state,false);
            return TRUE;
        }
    } catch (const std::exception& error) { MessageBoxA(dialog,error.what(),"MD3 preview",MB_OK | MB_ICONERROR); }
    return FALSE;
}
void PreviewMaterial(HWND dialog,Editor& editor,PreviewDialog::Maps maps) {
    PreviewDialog preview(editor.host,std::move(maps));
    DialogBoxParamW(instance,MAKEINTRESOURCEW(ID_MODEL_DIALOG),dialog,PreviewProc,reinterpret_cast<LPARAM>(&preview));
}
void PreviewMaterial(HWND dialog,Editor& editor,const std::string& material) {
    const auto decl=std::find_if(editor.declarations.begin(),editor.declarations.end(),[&](const MaterialDecl& d) {
        return !_stricmp(material.c_str(),d.name.c_str());
    });
    PreviewDialog::Maps maps;
    if (decl!=editor.declarations.end()) maps=decl->images;
    if (maps[0].empty()) maps[0]=ResolveTexture(editor.diffuse,material);
    PreviewMaterial(dialog,editor,std::move(maps));
}

struct KeyFrame {
    size_t opcode{}, angles=size_t(-1);
    int duration{},start{};
    Vec3 pos;
    float yaw{};
};
std::vector<KeyFrame> CameraTrack(const NativeEvent& event,Game game,bool packed=false) {
    std::vector<KeyFrame> keys;
    int duration=1000,start=0;
    constexpr int directions[]={512,0,256,768,128,384,896,640};
    for (size_t i=0;i<event.commands.size();++i) {
        const auto c=event.commands[i];
        if (c.opcode==0x35) duration=std::clamp(int(c.argument),0,packed ? 32767 : 60000);
        if (!IsCameraKey(c,game)) continue;
        uint32_t bits=c.argument;
        KeyFrame key{i,size_t(-1),duration,start,{},0};
        int angle=0;
        if (game==Game::DS && c.opcode==0x37) {
            if (i+1==event.commands.size() || event.commands[i+1].opcode!=0x38) continue;
            key.pos={float(bits&2047),-float((bits>>11)&2047),float(int((bits>>22)&255)-128)};
            key.angles=i+1;
            angle=(event.commands[i+1].argument>>10)&1023;
        } else if (packed || game==Game::OE1) {
            key.pos={float((bits&255)*64+32),-float(((bits>>8)&255)*64+32),float((bits>>16)&255)};
            angle=directions[(bits>>24)&7];
        } else {
            key.pos={float((bits&31)*64+32),-float(((bits>>5)&31)*64+32),
                game==Game::DS ? float(int8_t(bits>>10)) : float((bits>>10)&255)};
            angle=directions[(bits>>18)&7];
        }
        key.yaw=-angle*(360.f/1024);
        keys.push_back(key);
        start+=duration;
    }
    return keys;
}
void StudioText(HWND window,const std::wstring& text) { SetWindowTextW(window,text.c_str()); }
int StudioInt(HWND editor, int id, int min,int max) {
    BOOL valid=FALSE;
    const auto n=static_cast<int>(GetDlgItemInt(editor,id,&valid,TRUE));
    if (!valid || n<min || n>max) throw std::runtime_error("A numeric value is outside its allowed range.");
    return n;
}

void SetStudioViewMaterials(Editor& editor) {
    for (auto* view:{&editor.cameraPreview,&editor.cameraFreeView}) if (view->window) {
        view->SetMaterials(editor.diffuse);
        view->SetBarTextures(editor.barPreview ? &editor.bar : nullptr);
        view->SetJ2meSpriteAssets(editor.j2meSprites);
        view->SetGameCeiling(editor.gameCeiling);
        view->SetDsModels(editor.dsModelPreview);
        view->SetLit(IsDlgButtonChecked(GetParent(view->window),ID_LIGHT)==BST_CHECKED);
    }
}

void CreateStudioViews(HWND dialog,Editor& editor) {
    if (editor.cameraPreview.window && editor.cameraFreeView.window) return;
    if (!editor.cameraPreview.Create(instance,dialog) || !editor.cameraFreeView.Create(instance,dialog)) {
        editor.cameraPreview.Destroy();
        editor.cameraFreeView.Destroy();
        throw std::runtime_error("Could not create the cutscene viewports.");
    }
    editor.cameraPreview.SetStudioMode(true);
    editor.cameraFreeView.SetStudioMode(false);
    SetStudioViewMaterials(editor);
    editor.cameraPreview.SetScene(editor.scene,true);
    editor.cameraFreeView.SetScene(editor.scene,true);
}

void StudioControls(HWND parent,Editor& editor) {
    INITCOMMONCONTROLSEX init{sizeof(init),ICC_TAB_CLASSES | ICC_BAR_CLASSES | ICC_LISTVIEW_CLASSES};
    InitCommonControlsEx(&init);
    editor.tabs=CreateWindowExW(0,WC_TABCONTROLW,L"",WS_CHILD | WS_VISIBLE | WS_TABSTOP,0,0,1,1,parent,
        reinterpret_cast<HMENU>(ID_TABS),instance,nullptr);
    const auto font=SendMessageW(parent,WM_GETFONT,0,0);
    SendMessageW(editor.tabs,WM_SETFONT,font,0);
    SyncStudioTabs(editor);
    auto create=[&](int id,const wchar_t* cls,const wchar_t* text,DWORD style) {
        const bool edit=lstrcmpW(cls,L"EDIT")==0 || lstrcmpW(cls,L"LISTBOX")==0;
        HWND h=CreateWindowExW(edit ? WS_EX_CLIENTEDGE : 0,cls,text,WS_CHILD | style,0,0,1,1,parent,
            reinterpret_cast<HMENU>(INT_PTR(id)),instance,nullptr);
        if (!h) throw std::runtime_error("Could not create editor tabs.");
        SendMessageW(h,WM_SETFONT,font,0);
        editor.studio[id]=h;
    };
    create(ID_STUDIO_EVENT,L"LISTBOX",L"",LBS_NOTIFY | WS_TABSTOP | WS_VSCROLL);
    create(ID_STUDIO_ROWS,L"LISTBOX",L"",LBS_NOTIFY | WS_TABSTOP | WS_VSCROLL);
    create(ID_STUDIO_TEXT,L"EDIT",L"",ES_MULTILINE | ES_AUTOVSCROLL | ES_WANTRETURN | WS_VSCROLL | WS_TABSTOP);
    create(ID_STUDIO_NAME,L"EDIT",L"",ES_AUTOHSCROLL | WS_TABSTOP);
    for (int i=0;i<7;++i) {
        create(ID_STUDIO_SLOT+i,L"EDIT",L"",ES_AUTOHSCROLL | WS_TABSTOP);
        create(ID_STUDIO_LABEL+i,L"STATIC",L"",SS_NOPREFIX);
    }
    create(ID_STUDIO_LABEL+7,L"STATIC",L"",SS_NOPREFIX);
    for (int id:{ID_STUDIO_X,ID_STUDIO_Y,ID_STUDIO_Z,ID_STUDIO_YAW,ID_STUDIO_TIME})
        create(id,L"EDIT",L"",ES_AUTOHSCROLL | WS_TABSTOP);
    create(ID_STUDIO_ADD,L"BUTTON",L"New",WS_TABSTOP);
    create(ID_STUDIO_DELETE,L"BUTTON",L"Remove",WS_TABSTOP);
    create(ID_STUDIO_APPLY,L"BUTTON",L"Apply",WS_TABSTOP);
    create(ID_STUDIO_SAVE,L"BUTTON",L"Export...",WS_TABSTOP);
    create(ID_STUDIO_PREVIEW,L"BUTTON",L"Preview on MD3...",WS_TABSTOP);
    create(ID_STUDIO_NEW_DIALOGUE,L"BUTTON",L"New sequence",WS_TABSTOP);
    create(ID_STUDIO_SLIDER,TRACKBAR_CLASSW,L"",TBS_AUTOTICKS | WS_TABSTOP);
    create(ID_STUDIO_CAMERA_EVENTS,L"STATIC",L"Camera events",SS_NOPREFIX);
    create(ID_STUDIO_CAMERA_KEYS,L"STATIC",L"Keyframes",SS_NOPREFIX);
    create(ID_STUDIO_CAMERA_PREVIEW,L"STATIC",L"Camera preview",SS_NOPREFIX);
    create(ID_STUDIO_CAMERA_FREE,L"STATIC",L"Free view",SS_NOPREFIX);
    create(ID_STUDIO_CAMERA_FRAME,L"BUTTON",L"Frame key",WS_TABSTOP);
    create(ID_STUDIO_DELETE_DIALOGUE,L"BUTTON",L"Delete dialogue",WS_TABSTOP);
    create(ID_STUDIO_DIALOGUE_EVENTS,L"STATIC",L"Dialogue events",SS_NOPREFIX);
    create(ID_STUDIO_DIALOGUE_LINES,L"STATIC",L"Lines",SS_NOPREFIX);
    create(ID_STUDIO_DIALOGUE_LANGUAGE,L"STATIC",L"Language",SS_NOPREFIX);
    create(ID_STUDIO_DIALOGUE_LOCALE,L"COMBOBOX",L"",CBS_DROPDOWNLIST | WS_TABSTOP | WS_VSCROLL);
    create(ID_STUDIO_ENABLED,L"BUTTON",L"Enabled when the map starts",BS_AUTOCHECKBOX | WS_TABSTOP);
}

void LayoutStudio(HWND dialog,Editor& editor,int top,int bottom) {
    for (auto [id,window]:editor.studio) ShowWindow(window,SW_HIDE);
    for (auto* view:{&editor.cameraPreview,&editor.cameraFreeView})
        if (view->window) ShowWindow(view->window,editor.page==2 ? SW_SHOW : SW_HIDE);
    if (!editor.page || editor.studio.empty()) return;
    RECT client{}; GetClientRect(dialog,&client);
    const int width=int(client.right),height=bottom-top;
    const int first=std::clamp(width/4,176,320),x=14+first;
    const auto move=[&](int id,int x,int y,int w,int h) {
        auto window=editor.studio.at(id);
        MoveWindow(window,x,y,std::max(w,1),std::max(h,1),TRUE);
        ShowWindow(window,SW_SHOW);
    };
    if (editor.page==1) {
        move(ID_STUDIO_EVENT,8,top,first,height);
        move(ID_STUDIO_LABEL,x,top+5,95,22);
        move(ID_STUDIO_NAME,x+105,top,width-x-120,25);
        for (int i=0;i<7;++i) move(ID_STUDIO_LABEL+1+i,x,top+35+i*31,105,22);
        for (int i=0;i<7;++i) move(ID_STUDIO_SLOT+i,x+105,top+31+i*31,width-x-120,25);
        move(ID_STUDIO_ADD,x,top+257,90,28);
        move(ID_STUDIO_PREVIEW,x+98,top+257,145,28);
        move(ID_STUDIO_SAVE,x+251,top+257,110,28);
        return;
    }
    if (editor.page==4) {
        const int half=height/2;
        move(ID_STUDIO_LABEL,8,top,first,22);
        move(ID_STUDIO_EVENT,8,top+22,first,half-27);
        move(ID_STUDIO_LABEL+1,8,top+half,first,22);
        move(ID_STUDIO_ROWS,8,top+half+22,first,half-22);
        move(ID_STUDIO_LABEL+2,x,top+7,90,22);
        move(ID_STUDIO_NAME,x+96,top+3,width-x-113,25);
        for (int i=0;i<3;++i) {
            move(ID_STUDIO_LABEL+3+i,x,top+39+31*i,90,22);
            move(ID_STUDIO_X+i,x+96,top+35+31*i,110,25);
        }
        move(ID_STUDIO_ADD,x,top+140,100,28);
        move(ID_STUDIO_APPLY,x+108,top+140,100,28);
        move(ID_STUDIO_DELETE,x+216,top+140,105,28);
        return;
    }
    if (editor.page==5) {
        move(ID_STUDIO_EVENT,8,top,first,height);
        move(ID_STUDIO_LABEL,x,top+3,width-x-12,22);
        move(ID_STUDIO_LABEL+1,x,top+34,80,22);
        move(ID_STUDIO_X,x+83,top+31,58,25);
        move(ID_STUDIO_LABEL+2,x+152,top+34,44,22);
        move(ID_STUDIO_Y,x+198,top+31,58,25);
        move(ID_STUDIO_ENABLED,x,top+66,250,26);
        move(ID_STUDIO_LABEL+3,x,top+101,width-x-12,22);
        move(ID_STUDIO_APPLY,x,top+136,109,25);
        move(ID_STUDIO_SAVE,x+120,top+136,109,25);
        return;
    }
    if (editor.page==2) {
        constexpr int margin=8, gap=6, labelHeight=22;
        const int side=std::clamp((width-2*margin)/3,240,314);
        const int half=(side-gap)/2, third=(side-2*gap)/3;
        const int listRight=margin+half+gap;
        const int listHeight=std::max(36,height-165);
        move(ID_STUDIO_CAMERA_EVENTS,margin,top+3,half,labelHeight);
        move(ID_STUDIO_CAMERA_KEYS,listRight,top+3,side-half-gap,labelHeight);
        move(ID_STUDIO_EVENT,margin,top+labelHeight,half,listHeight);
        move(ID_STUDIO_ROWS,listRight,top+labelHeight,side-half-gap,listHeight);
        const int fieldsY=top+labelHeight+listHeight+5;
        for (int i=0;i<3;++i) {
            const int column=margin+i*(third+gap);
            move(ID_STUDIO_LABEL+i,column,fieldsY+4,20,20);
            move(ID_STUDIO_X+i,column+22,fieldsY,third-22,23);
        }
        if (IsWolfMap(editor)) {
            const int labels[]={ID_STUDIO_LABEL+5,ID_STUDIO_LABEL+3,ID_STUDIO_LABEL+6};
            const int fields[]={ID_STUDIO_SLOT,ID_STUDIO_YAW,ID_STUDIO_SLOT+1};
            for (int i=0;i<3;++i) {
                const int column=margin+i*(third+gap);
                move(labels[i],column,fieldsY+30,32,20);
                move(fields[i],column+33,fieldsY+26,third-33,23);
            }
            move(ID_STUDIO_LABEL+4,margin,fieldsY+57,91,20);
            move(ID_STUDIO_TIME,margin+91,fieldsY+53,side-91,23);
            move(ID_STUDIO_SLIDER,margin,fieldsY+78,side,27);
            move(ID_STUDIO_APPLY,margin,fieldsY+109,half,24);
            move(ID_STUDIO_SAVE,listRight,fieldsY+109,side-half-gap,24);
        } else {
            move(ID_STUDIO_LABEL+3,margin,fieldsY+30,38,20);
            move(ID_STUDIO_YAW,margin+40,fieldsY+26,third-40,23);
            move(ID_STUDIO_LABEL+4,margin+third+gap,fieldsY+30,94,20);
            move(ID_STUDIO_TIME,margin+third+gap+96,fieldsY+26,side-third-gap-96,23);
            move(ID_STUDIO_SLIDER,margin,fieldsY+52,side,28);
            move(ID_STUDIO_APPLY,margin,fieldsY+82,half,24);
            move(ID_STUDIO_ADD,listRight,fieldsY+82,side-half-gap,24);
            move(ID_STUDIO_DELETE,margin,fieldsY+109,half,24);
            move(ID_STUDIO_SAVE,listRight,fieldsY+109,side-half-gap,24);
        }

        const int panesX=margin+side+gap;
        const int panesWidth=width-panesX-margin;
        const int previewWidth=(panesWidth-gap)/2;
        const int freeX=panesX+previewWidth+gap;
        const int freeWidth=panesWidth-previewWidth-gap;
        const int viewsY=top+26;
        move(ID_STUDIO_CAMERA_PREVIEW,panesX,top+4,previewWidth,labelHeight);
        move(ID_STUDIO_CAMERA_FREE,freeX,top+4,freeWidth-86,labelHeight);
        move(ID_STUDIO_CAMERA_FRAME,freeX+freeWidth-84,top,84,22);
        if (editor.cameraPreview.window)
            MoveWindow(editor.cameraPreview.window,panesX,viewsY,previewWidth,bottom-viewsY,TRUE);
        if (editor.cameraFreeView.window)
            MoveWindow(editor.cameraFreeView.window,freeX,viewsY,freeWidth,bottom-viewsY,TRUE);
        return;
    }
    const int side=width-16;
    constexpr int labelHeight=18;
    move(ID_STUDIO_DIALOGUE_EVENTS,8,top+2,first,labelHeight);
    move(ID_STUDIO_EVENT,8,top+labelHeight,first,height/2-labelHeight-5);
    move(ID_STUDIO_DIALOGUE_LINES,8,top+height/2+2,first,labelHeight);
    move(ID_STUDIO_ROWS,8,top+height/2+labelHeight,first,height/2-labelHeight);
    int textTop=top;
    if (!editor.dialogueLocales.empty()) {
        move(ID_STUDIO_DIALOGUE_LANGUAGE,x,top+4,69,labelHeight);
        move(ID_STUDIO_DIALOGUE_LOCALE,x+73,top,std::min(150,side-x-73),180);
        textTop+=28;
    }
    move(ID_STUDIO_TEXT,x,textTop,side-x,height-72-(textTop-top));
    const int y=bottom-58;
    const int bw=std::max(65,(side-x)/3-7);
    move(ID_STUDIO_APPLY,x,y,bw,25);
    move(ID_STUDIO_ADD,x+bw+5,y,bw,25);
    move(ID_STUDIO_DELETE,x,y+29,bw,25);
    move(ID_STUDIO_SAVE,x+bw+5,y+29,bw,25);
    move(ID_STUDIO_NEW_DIALOGUE,x+2*(bw+5),y,bw,25);
    move(ID_STUDIO_DELETE_DIALOGUE,x+2*(bw+5),y+29,bw,25);
}

void StudioClearList(Editor& editor,int id) { SendMessageW(editor.studio.at(id),LB_RESETCONTENT,0,0); }
void StudioRow(Editor& editor,int id,const std::wstring& text) {
    SendMessageW(editor.studio.at(id),LB_ADDSTRING,0,reinterpret_cast<LPARAM>(text.c_str()));
}
size_t StudioSelection(Editor& editor,int id) {
    return static_cast<size_t>(SendMessageW(editor.studio.at(id),LB_GETCURSEL,0,0));
}

std::optional<KeyFrame> SelectedCameraKey(Editor& editor) {
    if (editor.event>=editor.native.events.size()) return {};
    const auto row=StudioSelection(editor,ID_STUDIO_ROWS);
    const auto track=CameraTrack(editor.native.events[editor.event],editor.native.game,IsPackedMap(editor));
    if (row>=track.size()) return {};
    return track[row];
}

CameraPose StudioCameraPose(const Editor& editor,Vec3 nativePosition,float yaw) {
    constexpr float radiansPerDegree=0.01745329252f;
    const float angle=yaw*radiansPerDegree;
    return {nativePosition+NativeMapOffset(editor.nativeBytes),{std::cos(angle),std::sin(angle),0}};
}

void SetStudioPosition(HWND dialog,Vec3 position) {
    SetDlgItemInt(dialog,ID_STUDIO_X,int(position.x),TRUE);
    SetDlgItemInt(dialog,ID_STUDIO_Y,int(position.y),TRUE);
    SetDlgItemInt(dialog,ID_STUDIO_Z,int(position.z),TRUE);
}

void FrameStudioCamera(Editor& editor,CameraPose pose) {
    constexpr Vec3 offset{106,-135,94};
    editor.cameraFreeView.SetCameraPose({pose.origin+offset,offset*-1.f});
    editor.cameraFreeFramed=true;
}

constexpr int WolfCameraFields[]={ID_STUDIO_X,ID_STUDIO_Y,ID_STUDIO_Z,ID_STUDIO_SLOT,ID_STUDIO_YAW,ID_STUDIO_SLOT+1};
constexpr int16_t WolfCameraKey::*WolfCameraChannels[]={&WolfCameraKey::x,&WolfCameraKey::y,&WolfCameraKey::z,
    &WolfCameraKey::pitch,&WolfCameraKey::yaw,&WolfCameraKey::roll};

WolfCameraClip* SelectedWolfClip(Editor& editor) {
    auto& clips=editor.jarMap->wolfCameras;
    return clips && editor.event<clips->size() ? &(*clips)[editor.event] : nullptr;
}

WolfCameraKey* SelectedWolfKey(Editor& editor) {
    auto* clip=SelectedWolfClip(editor);
    const auto row=StudioSelection(editor,ID_STUDIO_ROWS);
    return clip && row<clip->keys.size() ? &clip->keys[row] : nullptr;
}

CameraPose WolfCameraPose(const Editor& editor,const WolfCameraKey& key) {
    constexpr float radians=6.28318530718f/1024.f;
    const auto player=editor.scene.spawn+Vec3{0,0,editor.scene.eyeHeight};
    const auto yaw=key.yaw==-2 ? editor.scene.yaw*0.01745329252f : float(key.yaw)*radians;
    const auto pitch=key.pitch==-2 ? 0.f : float(key.pitch)*radians;
    return {{key.x==-2 ? player.x : float(key.x),key.y==-2 ? player.y : -float(key.y),key.z==-2 ? player.z : float(key.z)},
        {std::cos(yaw)*std::cos(pitch),std::sin(yaw)*std::cos(pitch),std::sin(pitch)},
        float(key.roll)*360.f/1024.f,{key.editable[0],key.editable[1],key.editable[2]}};
}

void ShowWolfCamera(HWND dialog,Editor& editor,const WolfCameraKey* key) {
    bool canApply=false;
    for (size_t i=0;i<std::size(WolfCameraFields);++i) {
        const auto control=WolfCameraFields[i];
        const bool editable=key && key->editable[i];
        canApply=canApply || editable;
        EnableWindow(editor.studio.at(control),editable);
        if (!key) StudioText(editor.studio.at(control),L"");
        else if (i<5 && key->*WolfCameraChannels[i]==-2) StudioText(editor.studio.at(control),L"Player");
        else SetDlgItemInt(dialog,control,i==1 ? -int(key->*WolfCameraChannels[i]) : int(key->*WolfCameraChannels[i]),TRUE);
    }
    EnableWindow(editor.studio.at(ID_STUDIO_APPLY),canApply);
    EnableWindow(editor.studio.at(ID_STUDIO_CAMERA_FRAME),key!=nullptr);
    EnableWindow(editor.studio.at(ID_STUDIO_TIME),FALSE);
    if (key) {
        SetDlgItemInt(dialog,ID_STUDIO_TIME,key->duration,FALSE);
        SendMessageW(editor.studio.at(ID_STUDIO_SLIDER),TBM_SETPOS,TRUE,StudioSelection(editor,ID_STUDIO_ROWS));
        const auto pose=WolfCameraPose(editor,*key);
        editor.cameraPreview.SetCameraPose(pose);
        editor.cameraFreeView.SetStudioCamera(pose);
        if (!editor.cameraFreeFramed) FrameStudioCamera(editor,pose);
    } else {
        StudioText(editor.studio.at(ID_STUDIO_TIME),L"");
        editor.cameraFreeView.SetStudioCamera(std::nullopt);
        editor.cameraPreview.SetScene(editor.scene,true);
    }
}

void WolfCameraRows(HWND dialog,Editor& editor) {
    StudioClearList(editor,ID_STUDIO_ROWS);
    const auto* clip=SelectedWolfClip(editor);
    const auto count=clip ? clip->keys.size() : 0;
    for (size_t i=0,time=0;i<count;++i) {
        StudioRow(editor,ID_STUDIO_ROWS,L"Key "+std::to_wstring(i+1)+L"   "+std::to_wstring(time)+L" ms");
        time+=clip->keys[i].duration;
    }
    const auto slider=editor.studio.at(ID_STUDIO_SLIDER);
    SendMessageW(slider,TBM_SETRANGEMAX,TRUE,count ? count-1 : 0);
    EnableWindow(slider,count>1);
    EnableWindow(editor.studio.at(ID_STUDIO_ROWS),count!=0);
    if (count) SendMessageW(editor.studio.at(ID_STUDIO_ROWS),LB_SETCURSEL,0,0);
    ShowWolfCamera(dialog,editor,SelectedWolfKey(editor));
}

void RefreshWolfCutscenes(HWND dialog,Editor& editor) {
    constexpr const wchar_t* fields[]={L"X",L"Y",L"Z",L"Yaw",L"Duration (ms)",L"Pitch",L"Roll"};
    for (size_t i=0;i<std::size(fields);++i) StudioText(editor.studio.at(ID_STUDIO_LABEL+int(i)),fields[i]);
    StudioText(editor.studio.at(ID_STUDIO_CAMERA_EVENTS),L"Cameras");
    StudioText(editor.studio.at(ID_STUDIO_APPLY),L"Apply key");
    StudioText(editor.studio.at(ID_STUDIO_SAVE),L"Save JAR...");
    StudioClearList(editor,ID_STUDIO_EVENT);
    const auto& clips=editor.jarMap->wolfCameras;
    const auto count=clips ? clips->size() : 0;
    EnableWindow(editor.studio.at(ID_STUDIO_EVENT),count!=0);
    EnableWindow(editor.studio.at(ID_STUDIO_SAVE),count!=0);
    if (editor.event>=count) editor.event=count ? 0 : size_t(-1);
    for (size_t i=0;i<count;++i) StudioRow(editor,ID_STUDIO_EVENT,L"Camera "+std::to_wstring(i+1));
    if (count) SendMessageW(editor.studio.at(ID_STUDIO_EVENT),LB_SETCURSEL,editor.event,0);
    WolfCameraRows(dialog,editor);
    SetDlgItemTextW(dialog,ID_HINT,count ?
        L"Edit fixed key values or drag a visible camera axis. Angles use 1024 units per turn. The slider selects keys." :
        L"This map has no editable camera tracks. Use Free view to inspect the scene.");
}

void SetCameraControls(HWND dialog,Editor& editor,bool hasKey) {
    for (int id:{ID_STUDIO_X,ID_STUDIO_Y,ID_STUDIO_Z,ID_STUDIO_YAW,ID_STUDIO_TIME,
                ID_STUDIO_ADD,ID_STUDIO_APPLY,ID_STUDIO_SAVE,ID_STUDIO_SLIDER,ID_STUDIO_CAMERA_FRAME})
        EnableWindow(editor.studio.at(id),hasKey);
    EnableWindow(editor.studio.at(ID_STUDIO_EVENT),!editor.studioEvents.empty());
    EnableWindow(editor.studio.at(ID_STUDIO_ROWS),!editor.studioRows.empty());
    EnableWindow(editor.studio.at(ID_STUDIO_DELETE),hasKey && editor.studioRows.size()>1);
    if (hasKey) {
        SetDlgItemTextW(dialog,ID_HINT,L"Select a key or scrub the timeline. Drag a camera axis in Free view to move the selected key.");
        return;
    }
    for (int id:{ID_STUDIO_X,ID_STUDIO_Y,ID_STUDIO_Z,ID_STUDIO_YAW,ID_STUDIO_TIME})
        StudioText(editor.studio.at(id),L"");
    SendMessageW(editor.studio.at(ID_STUDIO_SLIDER),TBM_SETRANGEMAX,TRUE,0);
    SendMessageW(editor.studio.at(ID_STUDIO_SLIDER),TBM_SETPOS,TRUE,0);
    editor.cameraFreeView.SetStudioCamera(std::nullopt);
    if (editor.cameraPreview.window) editor.cameraPreview.SetScene(editor.scene,true);
    SetDlgItemTextW(dialog,ID_HINT,IsPackedMap(editor) && !editor.packedScripts ?
        L"Camera scripts are unavailable for this J2ME map. Use Free view to inspect the scene." :
        !editor.packedScripts && editor.nativeBytes.empty() ?
        L"Open an original map with a camera script to edit keyframes." :
        L"This map has no camera keyframes. Use Free view to inspect the scene.");
}

void SetDialogueControls(Editor& editor) {
    const bool writable=editor.map && (!IsPackedMap(editor) || editor.packedScripts);
    const bool hasLine=writable && StudioSelection(editor,ID_STUDIO_ROWS)<editor.studioRows.size();
    const bool native=editor.event<editor.native.events.size();
    for (int id:{ID_STUDIO_ADD,ID_STUDIO_APPLY,ID_STUDIO_DELETE})
        EnableWindow(editor.studio.at(id),hasLine);
    EnableWindow(editor.studio.at(ID_STUDIO_DELETE_DIALOGUE),hasLine && native);
    EnableWindow(editor.studio.at(ID_STUDIO_NEW_DIALOGUE),writable);
    EnableWindow(editor.studio.at(ID_STUDIO_SAVE),writable);
    EnableWindow(editor.studio.at(ID_STUDIO_TEXT),writable && (hasLine || !IsPackedMap(editor)));
}

void ShowMaterial(Editor& editor) {
    const MaterialDecl empty;
    const auto& decl=editor.declaration<editor.declarations.size() ? editor.declarations[editor.declaration] : empty;
    StudioText(editor.studio.at(ID_STUDIO_NAME),FromUtf8(decl.name));
    for (size_t i=0;i<decl.images.size();++i)
        StudioText(editor.studio.at(ID_STUDIO_SLOT+int(i)),FromUtf8(decl.images[i]));
}
void ShowStudioRow(HWND dialog,Editor& editor) {
    if (editor.page==2) {
        const auto selected=SelectedCameraKey(editor);
        SetCameraControls(dialog,editor,selected.has_value());
        if (!selected) return;
        const auto& key=*selected;
        SetStudioPosition(dialog,key.pos);
        SetDlgItemInt(dialog,ID_STUDIO_YAW,int(std::lround(key.yaw)),TRUE);
        SetDlgItemInt(dialog,ID_STUDIO_TIME,key.duration,FALSE);
        SendMessageW(editor.studio.at(ID_STUDIO_SLIDER),TBM_SETPOS,TRUE,key.start);
        const auto pose=StudioCameraPose(editor,key.pos,key.yaw);
        editor.cameraPreview.SetCameraPose(pose);
        editor.cameraFreeView.SetStudioCamera(pose);
        if (!editor.cameraFreeFramed) FrameStudioCamera(editor,pose);
        return;
    }
    if (editor.page==3) SetDialogueControls(editor);
    auto index=StudioSelection(editor,ID_STUDIO_ROWS);
    if (index>=editor.studioRows.size()) return;
    if (const auto found=editor.mapDialogues.find(int(editor.event)); editor.page==3 && found!=editor.mapDialogues.end()) {
        StudioText(editor.studio.at(ID_STUDIO_TEXT),FromUtf8(found->second.at(int(editor.studioRows[index]))));
        return;
    }
    if (editor.event>=editor.native.events.size()) return;
    const auto& event=editor.native.events[editor.event];
    const auto string=event.commands[editor.studioRows[index]].argument>>16;
    StudioText(editor.studio.at(ID_STUDIO_TEXT),string<editor.native.strings.size()
        ? editor.packedScripts ? PackedDialogueText(editor.native.strings[string],RussianDialogue(editor)) :
          NativeText(editor.native.strings[string]) : L"");
}
void StudioRows(HWND dialog,Editor& editor,size_t row=0) {
    StudioClearList(editor,ID_STUDIO_ROWS);
    editor.studioRows.clear();
    const auto authored=editor.mapDialogues.find(int(editor.event));
    if (editor.page==3 && authored!=editor.mapDialogues.end()) {
        for (const auto& [line,text]:authored->second) {
            editor.studioRows.push_back(line);
            StudioRow(editor,ID_STUDIO_ROWS,std::to_wstring(line+1)+L"   "+FromUtf8(text).substr(0,65));
        }
    } else if (editor.event>=editor.native.events.size()) {
        StudioText(editor.studio.at(ID_STUDIO_TEXT),L"");
    } else if (editor.page==2) {
        const auto& event=editor.native.events[editor.event];
        auto frames=CameraTrack(event,editor.native.game,IsPackedMap(editor));
        for (const auto& k:frames) {
            editor.studioRows.push_back(k.opcode);
            StudioRow(editor,ID_STUDIO_ROWS,L"Key "+std::to_wstring(editor.studioRows.size())+
                L"   "+std::to_wstring(k.start)+L" ms");
        }
        SendMessageW(editor.studio.at(ID_STUDIO_SLIDER),TBM_SETRANGEMAX,TRUE,
            frames.empty() ? 0 : frames.back().start+frames.back().duration);
    } else {
        const auto& event=editor.native.events[editor.event];
        for (size_t i=0;i<event.commands.size();++i) if (event.commands[i].opcode==8) {
            editor.studioRows.push_back(i);
            const auto string=event.commands[i].argument>>16;
            auto label=string<editor.native.strings.size() ?
                (editor.packedScripts ? PackedDialogueText(editor.native.strings[string],RussianDialogue(editor)) :
                NativeText(editor.native.strings[string])) : L"";
            StudioRow(editor,ID_STUDIO_ROWS,L"#"+std::to_wstring(string)+L"  "+label.substr(0,65));
        }
    }
    if (!editor.studioRows.empty()) {
        SendMessageW(editor.studio.at(ID_STUDIO_ROWS),LB_SETCURSEL,std::min(row,editor.studioRows.size()-1),0);
        ShowStudioRow(dialog,editor);
    } else if (editor.page==2) {
        SetCameraControls(dialog,editor,false);
    } else {
        StudioText(editor.studio.at(ID_STUDIO_TEXT),L"");
        if (editor.page==3) SetDialogueControls(editor);
    }
}
void ShowWolfString(Editor& editor) {
    const auto row=StudioSelection(editor,ID_STUDIO_ROWS);
    const bool present=row<editor.native.strings.size();
    StudioText(editor.studio.at(ID_STUDIO_TEXT),present ? PackedDialogueText(editor.native.strings[row],false) : L"");
    EnableWindow(editor.studio.at(ID_STUDIO_APPLY),present);
    EnableWindow(editor.studio.at(ID_STUDIO_TEXT),present);
}

void WolfDialogueRows(HWND dialog,Editor& editor,size_t row=0) {
    StudioClearList(editor,ID_STUDIO_EVENT);
    StudioClearList(editor,ID_STUDIO_ROWS);
    StudioRow(editor,ID_STUDIO_EVENT,L"Level text");
    SendMessageW(editor.studio.at(ID_STUDIO_EVENT),LB_SETCURSEL,0,0);
    const auto locale=editor.studio.at(ID_STUDIO_DIALOGUE_LOCALE);
    SendMessageW(locale,CB_RESETCONTENT,0,0);
    for (const auto& language:editor.dialogueLocales) {
        const auto label=FromUtf8(language);
        SendMessageW(locale,CB_ADDSTRING,0,reinterpret_cast<LPARAM>(label.c_str()));
    }
    SendMessageW(locale,CB_SETCURSEL,editor.dialogueLocale,0);
    EnableWindow(locale,editor.dialogueLocales.size()>1);
    for (size_t i=0;i<editor.native.strings.size();++i)
        StudioRow(editor,ID_STUDIO_ROWS,L"#"+std::to_wstring(i)+L"  "+NativeText(editor.native.strings[i]).substr(0,70));
    if (!editor.native.strings.empty())
        SendMessageW(editor.studio.at(ID_STUDIO_ROWS),LB_SETCURSEL,std::min(row,editor.native.strings.size()-1),0);
    for (int id:{ID_STUDIO_ADD,ID_STUDIO_DELETE,ID_STUDIO_NEW_DIALOGUE,ID_STUDIO_DELETE_DIALOGUE})
        EnableWindow(editor.studio.at(id),FALSE);
    StudioText(editor.studio.at(ID_STUDIO_APPLY),L"Apply");
    StudioText(editor.studio.at(ID_STUDIO_SAVE),L"Save JAR...");
    EnableWindow(editor.studio.at(ID_STUDIO_SAVE),!editor.native.strings.empty());
    ShowWolfString(editor);
    SetDlgItemTextW(dialog,ID_HINT,L"Edit the selected Wolf RPG string and save the JAR. Script string IDs are retained.");
}

void ShowWolfEvent(HWND dialog,Editor& editor,const std::vector<WolfJ2meEvent>& events) {
    const auto row=StudioSelection(editor,ID_STUDIO_EVENT);
    const bool present=row<events.size();
    for (int id:{ID_STUDIO_X,ID_STUDIO_Y,ID_STUDIO_ENABLED,ID_STUDIO_APPLY})
        EnableWindow(editor.studio.at(id),present);
    if (!present) {
        for (int id:{ID_STUDIO_LABEL,ID_STUDIO_X,ID_STUDIO_Y}) StudioText(editor.studio.at(id),L"");
        CheckDlgButton(dialog,ID_STUDIO_ENABLED,BST_UNCHECKED);
        return;
    }
    const auto& event=events[row];
    wchar_t info[100];
    swprintf_s(info,L"Event %u    Script offset %u    Trigger flags 0x%X",event.ordinal,event.bytecodeOffset,event.triggerBits);
    StudioText(editor.studio.at(ID_STUDIO_LABEL),info);
    SetDlgItemInt(dialog,ID_STUDIO_X,event.tile%32,FALSE);
    SetDlgItemInt(dialog,ID_STUDIO_Y,event.tile/32,FALSE);
    CheckDlgButton(dialog,ID_STUDIO_ENABLED,event.disabled ? BST_UNCHECKED : BST_CHECKED);
}

void WolfEventRows(HWND dialog,Editor& editor,size_t row=0) {
    const auto events=ReadWolfJ2meEvents(WolfEventBase(editor));
    StudioClearList(editor,ID_STUDIO_EVENT);
    EnableWindow(editor.studio.at(ID_STUDIO_EVENT),!events.empty());
    for (const auto& event:events) {
        auto label=L"#"+std::to_wstring(event.ordinal)+L"   Cell "+std::to_wstring(event.tile%32)+L", "+std::to_wstring(event.tile/32);
        if (event.disabled) label+=L"   disabled";
        StudioRow(editor,ID_STUDIO_EVENT,label);
    }
    StudioText(editor.studio.at(ID_STUDIO_LABEL+1),L"Cell X");
    StudioText(editor.studio.at(ID_STUDIO_LABEL+2),L"Y");
    StudioText(editor.studio.at(ID_STUDIO_LABEL+3),L"Moving a trigger relocates all events on the cell. Script targets retain their coordinates.");
    StudioText(editor.studio.at(ID_STUDIO_APPLY),L"Apply event");
    StudioText(editor.studio.at(ID_STUDIO_SAVE),L"Save JAR...");
    EnableWindow(editor.studio.at(ID_STUDIO_SAVE),!events.empty());
    if (!events.empty()) SendMessageW(editor.studio.at(ID_STUDIO_EVENT),LB_SETCURSEL,std::min(row,events.size()-1),0);
    ShowWolfEvent(dialog,editor,events);
    SetDlgItemTextW(dialog,ID_HINT,L"Move an existing activation cell or set whether its selected event starts enabled.");
}

void ShowActor(HWND dialog,Editor& editor) {
    const auto row=StudioSelection(editor,ID_STUDIO_ROWS);
    const auto* object=row<editor.studioRows.size()
        ? FindObject(editor.scene,{false,editor.studioRows[row]}) : nullptr;
    EnableWindow(editor.studio.at(ID_STUDIO_APPLY),object!=nullptr);
    EnableWindow(editor.studio.at(ID_STUDIO_DELETE),object!=nullptr);
    const auto origin=object ? object->origin : editor.scene.spawn;
    for (int i=0;i<3;++i)
        SetDlgItemInt(dialog,ID_STUDIO_X+i,int(std::lround(i==0 ? origin.x : i==1 ? origin.y : origin.z)),TRUE);
    const auto readName=[&]() -> std::wstring {
        if (!object) return {};
        const auto& entity=editor.scene.entities[object->entity];
        const auto name=entity.find("name");
        return name==entity.end() ? L"" : FromUtf8(name->second);
    };
    StudioText(editor.studio.at(ID_STUDIO_NAME),readName());
}

void RefreshStudio(HWND dialog,Editor& editor) {
    if (!editor.page) return;
    if (editor.page==2 && IsWolfMap(editor)) {
        RefreshWolfCutscenes(dialog,editor);
        return;
    }
    if (editor.page==5 && IsWolfMap(editor)) {
        WolfEventRows(dialog,editor);
        return;
    }
    if (editor.page==3 && IsWolfMap(editor)) {
        WolfDialogueRows(dialog,editor);
        return;
    }
    for (int id:{ID_STUDIO_EVENT,ID_STUDIO_ROWS,ID_STUDIO_X,ID_STUDIO_Y,ID_STUDIO_Z,ID_STUDIO_YAW,ID_STUDIO_TIME,
                ID_STUDIO_ADD,ID_STUDIO_APPLY,ID_STUDIO_DELETE,ID_STUDIO_SAVE,ID_STUDIO_SLIDER})
        EnableWindow(editor.studio.at(id),TRUE);
    StudioClearList(editor,ID_STUDIO_EVENT);
    editor.studioEvents.clear();
    if (editor.page==1) {
        constexpr const wchar_t* labels[]={L"Material name",L"Diffuse",L"Normal",L"Height",L"AO",L"Roughness",L"Metallic",L"Specular"};
        for (size_t i=0;i<std::size(labels);++i) StudioText(editor.studio.at(ID_STUDIO_LABEL+int(i)),labels[i]);
        for (const auto& declaration:editor.declarations) StudioRow(editor,ID_STUDIO_EVENT,FromUtf8(declaration.name));
        if (editor.declaration>=editor.declarations.size() && !editor.declarations.empty()) editor.declaration=0;
        SendMessageW(editor.studio.at(ID_STUDIO_EVENT),LB_SETCURSEL,editor.declaration,0);
        ShowMaterial(editor);
        StudioText(editor.studio.at(ID_STUDIO_ADD),L"New");
        StudioText(editor.studio.at(ID_STUDIO_SAVE),L"Save .mtr...");
        SetDlgItemTextW(dialog,ID_HINT,L"Double-click a material to preview it on an MD3 from tools/toolspak0.pk3.");
        return;
    }
    if (editor.page==4) {
        constexpr const wchar_t* labels[]={L"Available types",L"Placed on map",L"Name",L"X",L"Y",L"Z"};
        for (int i=0;i<6;++i) StudioText(editor.studio.at(ID_STUDIO_LABEL+i),labels[i]);
        StudioText(editor.studio.at(ID_STUDIO_ADD),L"Add to map");
        StudioText(editor.studio.at(ID_STUDIO_APPLY),L"Apply");
        StudioText(editor.studio.at(ID_STUDIO_DELETE),L"Remove");
        const auto palette=EntityPalette(editor);
        for (size_t i=0;i<palette.size();++i) {
            const auto& def=palette[i];
            if (def.type!=3 && !(def.type==6 && def.subtype==1)) continue;
            editor.studioEvents.push_back(i);
            StudioRow(editor,ID_STUDIO_EVENT,(def.type==3 ? L"NPC   " : L"Weapon   ")+def.name);
        }
        StudioClearList(editor,ID_STUDIO_ROWS);
        editor.studioRows.clear();
        for (const auto& object:editor.scene.objects) {
            if (object.entity>=editor.scene.entities.size() || object.door || object.levelExit) continue;
            const auto& keys=editor.scene.entities[object.entity];
            const bool weapon=std::any_of(palette.begin(),palette.end(),[&](const auto& def) {
                return int(def.tile)==object.tile && def.type==6 && def.subtype==1;
            });
            if (!weapon && !IsNpc(keys,&object,palette)) continue;
            editor.studioRows.push_back(object.entity);
            auto name=keys.find("name");
            StudioRow(editor,ID_STUDIO_ROWS,(name!=keys.end() && !name->second.empty() ?
                FromUtf8(name->second)+L"  |  " : L"")+ObjectLabel(editor,object));
        }
        if (!editor.studioEvents.empty()) SendMessageW(editor.studio.at(ID_STUDIO_EVENT),LB_SETCURSEL,0,0);
        EnableWindow(editor.studio.at(ID_STUDIO_ADD),editor.map && !editor.studioEvents.empty());
        ShowActor(dialog,editor);
        SetDlgItemTextW(dialog,ID_HINT,L"Place NPCs and weapons in the current map. Assign dialogue in Entity Inspector.");
        return;
    }
    StudioText(editor.studio.at(ID_STUDIO_ADD),editor.page==2 ? L"Add key" : L"Add line");
    StudioText(editor.studio.at(ID_STUDIO_APPLY),editor.page==2 ? L"Apply key" : L"Apply");
    StudioText(editor.studio.at(ID_STUDIO_DELETE),editor.page==2 ? L"Delete key" : L"Delete line");
    StudioText(editor.studio.at(ID_STUDIO_SAVE),editor.jarMap ? L"Save JAR..." :
        editor.page==3 && editor.nativeBytes.empty() ? L"Save map..." : L"Save scripts...");
    StudioText(editor.studio.at(ID_STUDIO_NEW_DIALOGUE),IsPackedMap(editor) ? L"New dialogue..." : L"New sequence");
    if (editor.page==3) {
        const auto picker=editor.studio.at(ID_STUDIO_DIALOGUE_LOCALE);
        SendMessageW(picker,CB_RESETCONTENT,0,0);
        for (const auto& language:editor.dialogueLocales) {
            const auto label=FromUtf8(language);
            SendMessageW(picker,CB_ADDSTRING,0,reinterpret_cast<LPARAM>(label.c_str()));
        }
        SendMessageW(picker,CB_SETCURSEL,editor.dialogueLocale,0);
        EnableWindow(picker,editor.dialogueLocales.size()>1);
    }
    const wchar_t* labels[]={L"X",L"Y",L"Z",L"Yaw",L"Duration (ms)"};
    StudioText(editor.studio.at(ID_STUDIO_CAMERA_EVENTS),L"Camera events");
    for (int i=0;i<5;++i) StudioText(editor.studio.at(ID_STUDIO_LABEL+i),labels[i]);
    for (size_t i=0;i<editor.native.events.size();++i) {
        const auto& e=editor.native.events[i];
        if (editor.page==2 ? !HasCamera(e,editor.native.game) :
            e.commands.empty() || std::none_of(e.commands.begin(),e.commands.end(),[](const auto& c) { return c.opcode==8; })) continue;
        editor.studioEvents.push_back(i);
        StudioRow(editor,ID_STUDIO_EVENT,FromUtf8(EventLabel(e,editor.native.game)));
    }
    if (editor.page==3 && !IsPackedMap(editor)) for (const auto& [id,lines]:editor.mapDialogues) {
        editor.studioEvents.push_back(id);
        StudioRow(editor,ID_STUDIO_EVENT,L"Sequence "+std::to_wstring(id-MapDialogueBase+1));
    }
    auto active=std::find(editor.studioEvents.begin(),editor.studioEvents.end(),editor.event);
    if (active==editor.studioEvents.end()) active=editor.studioEvents.begin();
    editor.event=active==editor.studioEvents.end() ? size_t(-1) : *active;
    if (active!=editor.studioEvents.end()) SendMessageW(editor.studio.at(ID_STUDIO_EVENT),LB_SETCURSEL,
        active-editor.studioEvents.begin(),0);
    StudioRows(dialog,editor);
    if (editor.page==3) {
        SetDlgItemTextW(dialog,ID_HINT,editor.packedScripts ?
            L"Create a dialogue at a map tile, or select an existing line to edit. Use Save JAR to keep changes." :
            IsPackedMap(editor) ? L"Dialogue scripts are unavailable for this J2ME map." :
            L"Enter the first line and choose New sequence. Assign it to an NPC in Entity Inspector.");
    }
}

void EditMapDialogue(HWND dialog,Editor& editor,int action) {
    if (!editor.map || editor.stale || editor.scene.entities.empty()) return;
    auto dialogues=editor.mapDialogues;
    const int id=action==ID_STUDIO_NEW_DIALOGUE ?
        (dialogues.empty() ? MapDialogueBase : dialogues.rbegin()->first+1) : int(editor.event);
    if (id<MapDialogueBase || id>=MapDialogueBase+4096)
        throw std::runtime_error("The map dialogue sequence limit has been reached.");
    const auto current=StudioSelection(editor,ID_STUDIO_ROWS);
    auto& sequence=dialogues[id];
    std::vector<std::string> lines;
    for (const auto& [index,text]:sequence) lines.push_back(text);
    size_t row=current;
    if (action==ID_STUDIO_DELETE) {
        if (row>=lines.size()) return;
        if (lines.size()==1)
            throw std::runtime_error("A sequence needs one line. Replace the text with Apply.");
        lines.erase(lines.begin()+row);
    } else {
        auto text=EditContent(editor.studio.at(ID_STUDIO_TEXT));
        text.erase(std::remove(text.begin(),text.end(),'\r'),text.end());
        std::replace(text.begin(),text.end(),'\n','|');
        if (text.empty() || text.size()>2400)
            throw std::runtime_error("Enter a dialogue line of at most 2400 UTF-8 bytes.");
        if (action==ID_STUDIO_APPLY) {
            if (row>=lines.size()) return;
            lines[row]=std::move(text);
        } else {
            if (lines.size()>=127) throw std::runtime_error("A sequence can contain at most 127 lines.");
            row=std::min(row,lines.size());
            if (row<lines.size()) ++row;
            lines.insert(lines.begin()+row,std::move(text));
        }
    }
    auto keys=editor.scene.entities.front();
    const auto prefix=std::string(MapDialoguePrefix)+std::to_string(id)+"_";
    for (auto it=keys.lower_bound(prefix);it!=keys.end() && it->first.rfind(prefix,0)==0;)
        it=keys.erase(it);
    for (size_t i=0;i<lines.size();++i) keys[prefix+std::to_string(i)]=std::move(lines[i]);
    ReplaceMap(dialog,editor,ReplaceEntityKeys(Source(dialog),editor.scene.entityLocations.front(),keys));
    editor.event=id;
    RefreshStudio(dialog,editor);
    StudioRows(dialog,editor,row);
}

void ValidateStudioScripts(const Editor& editor,const NativeScripts& scripts) {
    if (editor.packedScripts) {
        auto chunks=editor.jarMap->chunks;
        WriteJ2meScripts(chunks,editor.jarMap->slot,scripts,editor.dialogueLocale);
    } else {
        WriteEventPayload(scripts);
    }
}

struct NewDialogueState {
    const Editor& editor;
    int spriteTile;
    NativeScripts scripts;
    size_t event=size_t(-1);
};

void SetDialogueTile(HWND dialog,int tile) {
    SetDlgItemInt(dialog,ID_NEW_DIALOGUE_X,tile%32,FALSE);
    SetDlgItemInt(dialog,ID_NEW_DIALOGUE_Y,tile/32,FALSE);
}

INT_PTR CALLBACK NewDialogueProc(HWND dialog,UINT message,WPARAM w,LPARAM l) {
    auto* state=reinterpret_cast<NewDialogueState*>(GetWindowLongPtrW(dialog,DWLP_USER));
    if (message==WM_INITDIALOG) {
        state=reinterpret_cast<NewDialogueState*>(l);
        SetWindowLongPtrW(dialog,DWLP_USER,l);
        EnableWindow(GetDlgItem(dialog,ID_NEW_DIALOGUE_SPRITE),state->spriteTile>=0);
        if (state->spriteTile>=0) SetDialogueTile(dialog,state->spriteTile);
        return TRUE;
    }
    if (message!=WM_COMMAND || !state) return FALSE;
    switch (LOWORD(w)) {
    case ID_NEW_DIALOGUE_SPRITE:
        if (state->spriteTile>=0) SetDialogueTile(dialog,state->spriteTile);
        return TRUE;
    case IDCANCEL:
        EndDialog(dialog,IDCANCEL);
        return TRUE;
    case IDOK:
        try {
            const int x=StudioInt(dialog,ID_NEW_DIALOGUE_X,0,31);
            const int y=StudioInt(dialog,ID_NEW_DIALOGUE_Y,0,31);
            auto scripts=state->editor.native;
            const auto event=NewJ2meDialogue(scripts,x+32*y,
                FromPackedDialogueText(GetDlgItem(dialog,ID_NEW_DIALOGUE_TEXT),RussianDialogue(state->editor)));
            ValidateStudioScripts(state->editor,scripts);
            state->scripts=std::move(scripts);
            state->event=event;
            EndDialog(dialog,IDOK);
        } catch (const std::exception& error) {
            MessageBoxA(dialog,error.what(),"New J2ME dialogue",MB_OK | MB_ICONERROR);
        }
        return TRUE;
    }
    return FALSE;
}

void NewPackedDialogue(HWND dialog,Editor& editor,int tile) {
    if (!editor.packedScripts) return;
    if (tile<0 && editor.selectedObjects.size()==1) {
        if (const auto* object=FindObject(editor.scene,*editor.selectedObjects.begin()))
            tile=PackedSpriteTile(editor,*object);
    }
    NewDialogueState state{editor,tile,{}};
    const auto result=DialogBoxParamW(instance,MAKEINTRESOURCEW(ID_NEW_DIALOGUE),dialog,
        NewDialogueProc,reinterpret_cast<LPARAM>(&state));
    if (result==-1) throw std::runtime_error("Could not open the new dialogue window.");
    if (result!=IDOK) return;
    editor.native=std::move(state.scripts);
    editor.scriptsDirty=true;
    editor.event=state.event;
    if (editor.page==0) {
        ShowScene(dialog,editor,ParseMap(Source(dialog)),false);
        SetDlgItemTextW(dialog,ID_HINT,L"Dialogue placed. Save JAR applies the change.");
        return;
    }
    const auto& commands=editor.native.events.at(state.event).commands;
    const auto lines=std::count_if(commands.begin(),commands.end(),[](const auto& command) { return command.opcode==8; });
    RefreshStudio(dialog,editor);
    StudioRows(dialog,editor,lines ? size_t(lines-1) : 0);
}

void SaveStudioScripts(HWND dialog,Editor& editor) {
    if (editor.jarMap) {
        SaveAsset(dialog,editor);
        return;
    }
    if (editor.nativeBytes.empty()) return;
    const auto stem=std::filesystem::path(editor.filename).stem().wstring();
    wchar_t name[32768];
    if (wcscpy_s(name,(stem+L".events").c_str())) return;
    if (!ChooseOutput(dialog,name,L"Native map scripts\0*.events\0",L"events")) return;
    const std::filesystem::path path(name);
    const auto payload=WriteEventPayload(editor.native);
    if (editor.native.game!=Game::OE1) {
        auto strings=path; strings.replace_extension(L".strings");
        if (std::filesystem::exists(strings) && MessageBoxW(dialog,L"Replace the companion string group?",
            L"Save scripts",MB_YESNO | MB_DEFBUTTON2)!=IDYES) return;
        std::string bytes;
        for (const auto& line:editor.native.strings) bytes+=line+'\0';
        if (bytes.size()>32767) throw std::runtime_error("Native string group exceeds 32767 bytes.");
        WriteOutput(strings,bytes);
    }
    WriteOutput(path,payload);
    editor.scriptsDirty=false;
    SetDlgItemTextW(dialog,ID_HINT,L"Saved native script payload. Add it to the game's dialogs folder.");
}

struct CameraPositionEncoding { uint32_t bits,mask; };

CameraPositionEncoding EncodeCameraPosition(Game game,bool packed,bool precise,int x,int y,int z) {
    if (precise) return {uint32_t(x|y<<11|(z+128)<<22),0x3fffffffu};
    if (packed || game==Game::OE1) return {uint32_t(x/64|y/64<<8|z<<16),0x00ffffffu};
    return {uint32_t(x/64|y/64<<5|(z&255)<<10),0x0003ffffu};
}

void ChangeDialogueLocale(HWND dialog,Editor& editor) {
    const auto picker=editor.studio.at(ID_STUDIO_DIALOGUE_LOCALE);
    const auto locale=size_t(SendMessageW(picker,CB_GETCURSEL,0,0));
    if (locale>=editor.dialogueLocales.size() || locale==editor.dialogueLocale) return;
    SendMessageW(picker,CB_SETCURSEL,editor.dialogueLocale,0);
    const int tile=editor.event<editor.native.events.size() ? editor.native.events[editor.event].tile : -1;
    if (editor.scriptsDirty) {
        const auto answer=MessageBoxW(dialog,L"Save script changes before switching languages?",
            L"Dialogue language",MB_YESNOCANCEL | MB_ICONQUESTION);
        if (answer==IDCANCEL) return;
        if (answer==IDYES) {
            SaveStudioScripts(dialog,editor);
            if (editor.scriptsDirty) return;
        }
    }
    auto native=ReadJ2meScripts(editor.jarMap->chunks,editor.jarMap->slot,locale);
    const auto event=std::find_if(native.events.begin(),native.events.end(),[tile](const NativeEvent& row) {
        return row.tile==tile;
    });
    editor.event=event==native.events.end() ? size_t(-1) : size_t(event-native.events.begin());
    editor.native=std::move(native);
    editor.dialogueLocale=locale;
    editor.scriptsDirty=false;
    RefreshStudio(dialog,editor);
}

void StudioAction(HWND dialog,Editor& editor,int id,int notification) {
    if (editor.page==2 && IsWolfMap(editor)) {
        if (id==ID_STUDIO_SAVE) SaveAsset(dialog,editor);
        if (id==ID_STUDIO_EVENT && notification==LBN_SELCHANGE) {
            editor.event=StudioSelection(editor,ID_STUDIO_EVENT);
            WolfCameraRows(dialog,editor);
        }
        if (id==ID_STUDIO_ROWS && notification==LBN_SELCHANGE)
            ShowWolfCamera(dialog,editor,SelectedWolfKey(editor));
        if (id==ID_STUDIO_CAMERA_FRAME)
            if (const auto* key=SelectedWolfKey(editor)) FrameStudioCamera(editor,WolfCameraPose(editor,*key));
        if (id==ID_STUDIO_APPLY) {
            auto* key=SelectedWolfKey(editor);
            if (!key) return;
            auto updated=*key;
            bool changed=false;
            for (size_t i=0;i<std::size(WolfCameraFields);++i) if (key->editable[i]) {
                const int minimum=i==1 ? -32767 : -32768;
                const int maximum=i==1 ? 32768 : 32767;
                auto value=StudioInt(dialog,WolfCameraFields[i],minimum,maximum);
                if (i==1) value=-value;
                if (value==-2) throw std::runtime_error("The camera value -2 is reserved in Wolf RPG.");
                const auto channel=WolfCameraChannels[i];
                changed=changed || updated.*channel!=value;
                updated.*channel=static_cast<int16_t>(value);
            }
            if (changed) {
                *key=updated;
                editor.scriptsDirty=true;
            }
            ShowWolfCamera(dialog,editor,key);
        }
        return;
    }
    if (editor.page==5 && IsWolfMap(editor)) {
        if (id==ID_STUDIO_SAVE) SaveAsset(dialog,editor);
        if (id==ID_STUDIO_EVENT && notification==LBN_SELCHANGE)
            ShowWolfEvent(dialog,editor,ReadWolfJ2meEvents(WolfEventBase(editor)));
        if (id==ID_STUDIO_APPLY) {
            const auto& base=WolfEventBase(editor);
            const auto events=ReadWolfJ2meEvents(base);
            const auto row=StudioSelection(editor,ID_STUDIO_EVENT);
            if (row>=events.size()) return;
            const auto ordinal=events[row].ordinal;
            const auto x=StudioInt(dialog,ID_STUDIO_X,0,31),y=StudioInt(dialog,ID_STUDIO_Y,0,31);
            const bool enabled=IsDlgButtonChecked(dialog,ID_STUDIO_ENABLED)==BST_CHECKED;
            auto updated=MoveWolfJ2meEventGroup(base,ordinal,unsigned(y*32+x));
            if (enabled==events[row].disabled) updated=SetWolfJ2meEventEnabled(updated,ordinal,enabled);
            if (updated!=base) {
                editor.jarMap->wolfEventDraft=std::move(updated);
                editor.scriptsDirty=true;
                WolfEventRows(dialog,editor,row);
            }
        }
        return;
    }
    if (editor.page==3 && IsWolfMap(editor)) {
        if (id==ID_STUDIO_SAVE) SaveAsset(dialog,editor);
        if (id==ID_STUDIO_ROWS && notification==LBN_SELCHANGE) ShowWolfString(editor);
        if (id==ID_STUDIO_DIALOGUE_LOCALE && notification==CBN_SELCHANGE) {
            const auto selected=SendMessageW(editor.studio.at(id),CB_GETCURSEL,0,0);
            if (selected>=0 && size_t(selected)<editor.dialogueLocales.size()) {
                editor.dialogueLocale=size_t(selected);
                const auto& edits=editor.jarMap->wolfStrings;
                const auto found=edits.find(editor.dialogueLocale);
                editor.native.strings=found==edits.end() ?
                    ReadWolfMapStrings(editor.jarMap->slot,editor.dialogueLocale) : found->second;
                WolfDialogueRows(dialog,editor);
            }
        }
        if (id==ID_STUDIO_APPLY) {
            const auto row=StudioSelection(editor,ID_STUDIO_ROWS);
            if (row<editor.native.strings.size()) {
                auto lines=editor.native.strings;
                auto text=FromNativeText(editor.studio.at(ID_STUDIO_TEXT));
                std::replace(text.begin(),text.end(),'\n','|');
                if (text==lines[row]) return;
                lines[row]=std::move(text);
                auto edits=editor.jarMap->wolfStrings;
                edits.insert_or_assign(editor.dialogueLocale,lines);
                EncodeWolfMapStrings(editor.jarMap->slot,edits);
                editor.jarMap->wolfStrings=std::move(edits);
                editor.native.strings=std::move(lines);
                editor.scriptsDirty=true;
                WolfDialogueRows(dialog,editor,row);
            }
        }
        return;
    }
    if (!editor.page) return;
    if (editor.page==2 && id==ID_STUDIO_CAMERA_FRAME) {
        if (const auto key=SelectedCameraKey(editor))
            FrameStudioCamera(editor,StudioCameraPose(editor,key->pos,key->yaw));
        return;
    }
    if (editor.page==1) {
        if (id==ID_STUDIO_EVENT && (notification==LBN_SELCHANGE || notification==LBN_DBLCLK)) {
            editor.declaration=StudioSelection(editor,ID_STUDIO_EVENT);
            ShowMaterial(editor);
            if (notification==LBN_DBLCLK && editor.declaration<editor.declarations.size())
                PreviewMaterial(dialog,editor,editor.declarations[editor.declaration].images);
        } else if (id==ID_STUDIO_ADD) {
            editor.declaration=size_t(-1);
            SendMessageW(editor.studio.at(ID_STUDIO_EVENT),LB_SETCURSEL,WPARAM(-1),0);
            ShowMaterial(editor);
        } else if (id==ID_STUDIO_PREVIEW) {
            PreviewDialog::Maps maps;
            for (size_t i=0;i<maps.size();++i) maps[i]=EditContent(editor.studio.at(ID_STUDIO_SLOT+int(i)));
            PreviewMaterial(dialog,editor,std::move(maps));
        } else if (id==ID_STUDIO_SAVE) {
            MaterialDecl material=editor.declaration<editor.declarations.size() ? editor.declarations[editor.declaration] : MaterialDecl{};
            material.name=EditContent(editor.studio.at(ID_STUDIO_NAME));
            for (size_t i=0;i<material.images.size();++i) material.images[i]=EditContent(editor.studio.at(ID_STUDIO_SLOT+int(i)));
            const auto bytes=WriteMaterialDecl(material);
            wchar_t path[32768]=L"oe_custom.mtr";
            if (!ChooseOutput(dialog,path,L"id Tech 4 material declaration\0*.mtr\0",L"mtr")) return;
            WriteOutput(path,bytes);
            editor.diffuse[material.name]=material.images[0];
            auto found=std::find_if(editor.declarations.begin(),editor.declarations.end(),[&](const auto& d){ return d.name==material.name; });
            if (found==editor.declarations.end()) {
                editor.declaration=editor.declarations.size();
                editor.declarations.push_back(std::move(material));
            } else {
                editor.declaration=found-editor.declarations.begin();
                *found=std::move(material);
            }
            RefreshStudio(dialog,editor);
        }
        return;
    }
    if (editor.page==4) {
        if (id==ID_STUDIO_ROWS && notification==LBN_SELCHANGE) ShowActor(dialog,editor);
        if (!editor.map || (id!=ID_STUDIO_ADD && id!=ID_STUDIO_APPLY && id!=ID_STUDIO_DELETE)) return;
        const auto row=StudioSelection(editor,ID_STUDIO_ROWS);
        const size_t entity=row<editor.studioRows.size() ? editor.studioRows[row] : size_t(-1);
        if (id!=ID_STUDIO_ADD && entity==size_t(-1)) return;
        auto text=Source(dialog);
        if (id==ID_STUDIO_DELETE) {
            const auto& location=editor.scene.entityLocations.at(entity);
            text.erase(location.begin,location.end-location.begin);
        } else {
            const auto base=StudioSelection(editor,ID_STUDIO_EVENT);
            if (id==ID_STUDIO_ADD && base>=editor.studioEvents.size()) return;
            auto keys=id==ID_STUDIO_ADD ? Entity{} : editor.scene.entities.at(entity);
            if (id==ID_STUDIO_ADD) {
                const auto def=EntityPalette(editor).at(editor.studioEvents[base]);
                keys["classname"]=def.type==3 ? "oe_npc" : "oe_item";
                keys["oe_tile"]=std::to_string(def.tile);
                keys["oe_image"]=ActorImage(editor,def.tile);
            }
            const auto name=EditContent(editor.studio.at(ID_STUDIO_NAME));
            if (name.empty()) keys.erase("name");
            else keys["name"]=name;
            keys["origin"]=VectorText({float(StudioInt(dialog,ID_STUDIO_X,-65536,65536)),
                float(StudioInt(dialog,ID_STUDIO_Y,-65536,65536)),float(StudioInt(dialog,ID_STUDIO_Z,-65536,65536))});
            if (id==ID_STUDIO_ADD) text+="\n{\n"+EntitySource(keys)+"}\n";
            else text=ReplaceEntityKeys(std::move(text),editor.scene.entityLocations.at(entity),keys);
        }
        ReplaceMap(dialog,editor,std::move(text));
        RefreshStudio(dialog,editor);
        return;
    }
    if (id==ID_STUDIO_SAVE) {
        if (editor.page==3 && editor.nativeBytes.empty()) SaveAsset(dialog,editor);
        else SaveStudioScripts(dialog,editor);
        return;
    }
    if (editor.page==3 && id==ID_STUDIO_DIALOGUE_LOCALE && notification==CBN_SELCHANGE) {
        ChangeDialogueLocale(dialog,editor);
        return;
    }
    if (id==ID_STUDIO_EVENT && notification==LBN_SELCHANGE) {
        auto row=StudioSelection(editor,ID_STUDIO_EVENT);
        if (row<editor.studioEvents.size()) { editor.event=editor.studioEvents[row]; StudioRows(dialog,editor); }
    }
    if (id==ID_STUDIO_ROWS && notification==LBN_SELCHANGE) ShowStudioRow(dialog,editor);
    if (editor.page==3 && id==ID_STUDIO_NEW_DIALOGUE && IsPackedMap(editor)) {
        NewPackedDialogue(dialog,editor);
        return;
    }
    if (editor.page==3 && (id==ID_STUDIO_NEW_DIALOGUE || (editor.mapDialogues.count(int(editor.event)) &&
        (id==ID_STUDIO_ADD || id==ID_STUDIO_DELETE || id==ID_STUDIO_APPLY)))) {
        EditMapDialogue(dialog,editor,id);
        return;
    }
    const bool deleteDialogue=editor.page==3 && id==ID_STUDIO_DELETE_DIALOGUE;
    if (editor.event>=editor.native.events.size() ||
        (id!=ID_STUDIO_ADD && id!=ID_STUDIO_DELETE && id!=ID_STUDIO_APPLY && !deleteDialogue)) return;
    auto row=StudioSelection(editor,ID_STUDIO_ROWS);
    auto updated=editor.native;
    auto& event=updated.events[editor.event];
    if (editor.page==3) {
        if (row>=editor.studioRows.size()) return;
        const auto at=event.commands.begin()+editor.studioRows[row];
        if (deleteDialogue) {
            event.commands.erase(std::remove_if(event.commands.begin(),event.commands.end(),
                [](const auto& command) { return command.opcode==8; }),event.commands.end());
        } else if (id==ID_STUDIO_DELETE) {
            event.commands.erase(at);
        } else {
            const auto input=editor.studio.at(ID_STUDIO_TEXT);
            auto text=editor.packedScripts ? FromPackedDialogueText(input,RussianDialogue(editor)) : FromNativeText(input);
            auto command=*at;
            const auto old=command.argument>>16;
            if (editor.packedScripts && id==ID_STUDIO_APPLY) {
                if (old>=updated.strings.size()) throw std::runtime_error("The dialogue references an unavailable string ID.");
                updated.strings[old]=std::move(text);
            } else {
                const auto string=updated.strings.size();
                if (string>=32766) throw std::runtime_error("The native string group is full.");
                updated.strings.push_back(std::move(text));
                if (updated.game==Game::DS && (command.argument&255)==2)
                    updated.strings.push_back(old+1<string ? updated.strings[old+1] : std::string{});
                command.argument=(command.argument&65535)|(uint32_t(string)<<16);
                if (id==ID_STUDIO_APPLY) *at=command;
                else {
                    event.commands.insert(at+1,command);
                    ++row;
                }
            }
        }
    } else {
        const bool packed=IsPackedMap(editor);
        const auto track=CameraTrack(event,updated.game,packed);
        if (row>=track.size()) return;
        const auto current=track[row];
        const auto count=current.angles==size_t(-1) ? 1 : 2;
        if (id==ID_STUDIO_DELETE) {
            if (track.size()==1) throw std::runtime_error("Keep at least one key in the existing camera event.");
            event.commands.erase(event.commands.begin()+current.opcode,event.commands.begin()+current.opcode+count);
        } else {
            if (packed && id==ID_STUDIO_ADD) {
                size_t keys=0;
                for (const auto& row:updated.events)
                    keys+=std::count_if(row.commands.begin(),row.commands.end(),[&](const NativeCommand& command) {
                        return IsCameraKey(command,updated.game);
                    });
                if (keys>=64) throw std::runtime_error("A J2ME map supports up to 64 camera keys.");
            }
            int x=StudioInt(dialog,ID_STUDIO_X,0,2047),y=-StudioInt(dialog,ID_STUDIO_Y,-2047,0);
            int z=StudioInt(dialog,ID_STUDIO_Z,updated.game==Game::DS ? -128 : 0,updated.game==Game::DS ? 127 : 255);
            int yaw=StudioInt(dialog,ID_STUDIO_YAW,-720,720);
            int duration=StudioInt(dialog,ID_STUDIO_TIME,packed ? 1 : 0,packed ? 32767 : 60000);
            constexpr int directionForStep[]={1,4,2,5,0,7,3,6};
            const int step=(int(std::lround(-yaw/45.0))%8+8)%8;
            const auto dir=uint32_t(directionForStep[step]);
            auto key=event.commands[current.opcode];
            const bool precise=updated.game==Game::DS && current.angles!=size_t(-1);
            const auto position=EncodeCameraPosition(updated.game,packed,precise,x,y,z);
            std::vector<NativeCommand> replacement;
            if (!packed || duration!=current.duration) replacement.push_back({0x35,uint32_t(duration),0});
            if (precise) {
                key.argument=position.bits;
                replacement.push_back(key);
                auto angle=event.commands[current.angles];
                int degrees=int(std::lround(-yaw*1024.f/360.f))&1023;
                angle.argument=(angle.argument&~(1023u<<10))|(uint32_t(degrees)<<10);
                replacement.push_back(angle);
            } else {
                key.argument=packed || updated.game==Game::OE1 ? position.bits | (dir<<24)
                    : (key.argument&0xf0000000u) | position.bits | (dir<<18);
                replacement.push_back(key);
            }
            if (duration!=current.duration) replacement.push_back({0x35,uint32_t(current.duration),0});
            auto at=event.commands.begin()+current.opcode;
            if (id==ID_STUDIO_APPLY) at=event.commands.erase(at,at+count);
            else { at+=count; ++row; }
            event.commands.insert(at,replacement.begin(),replacement.end());
        }
    }
    ValidateStudioScripts(editor,updated);
    editor.native=std::move(updated);
    editor.scriptsDirty=true;
    if (editor.page==3 && !HasDialogue(editor.native.events[editor.event])) RefreshStudio(dialog,editor);
    else StudioRows(dialog,editor,row);
}

void MoveStudioCamera(HWND dialog,Editor& editor,const Viewport::StudioCameraNotice& notice) {
    if (IsWolfMap(editor)) {
        auto* key=SelectedWolfKey(editor);
        if (!key) return;
        const auto point=notice.position;
        if (!std::isfinite(point.x) || !std::isfinite(point.y) || !std::isfinite(point.z)) {
            ShowWolfCamera(dialog,editor,key);
            return;
        }
        auto updated=*key;
        const float values[]={point.x,-point.y,point.z};
        bool changed=false;
        for (size_t i=0;i<std::size(values);++i) if (key->editable[i]) {
            const auto rounded=std::lround(std::clamp(values[i],-32768.f,32767.f));
            const auto channel=WolfCameraChannels[i];
            updated.*channel=static_cast<int16_t>(rounded==-2 ? -1 : rounded);
            changed=changed || key->*channel!=updated.*channel;
        }
        if (notice.finished && changed) {
            *key=updated;
            editor.scriptsDirty=true;
        }
        ShowWolfCamera(dialog,editor,&updated);
        return;
    }
    const auto key=SelectedCameraKey(editor);
    if (!key) return;
    const auto local=notice.position-NativeMapOffset(editor.nativeBytes);
    if (!std::isfinite(local.x) || !std::isfinite(local.y) || !std::isfinite(local.z)) {
        ShowStudioRow(dialog,editor);
        return;
    }
    const bool ds=editor.native.game==Game::DS;
    const bool precise=ds && key->angles!=size_t(-1);
    const auto coordinate=[](float value,int low,int high) {
        return static_cast<int>(std::lround(std::clamp(value,float(low),float(high))));
    };
    const int x=coordinate(local.x,0,2047), y=coordinate(-local.y,0,2047);
    const int z=coordinate(local.z,ds ? -128 : 0,ds ? 127 : 255);
    const Vec3 snapped{float(precise ? x : x/64*64+32),-float(precise ? y : y/64*64+32),float(z)};
    SetStudioPosition(dialog,snapped);
    const auto pose=StudioCameraPose(editor,snapped,key->yaw);
    editor.cameraPreview.SetCameraPose(pose);
    SendMessageW(editor.studio.at(ID_STUDIO_SLIDER),TBM_SETPOS,TRUE,key->start);
    if (!notice.finished) return;

    const auto position=EncodeCameraPosition(editor.native.game,IsPackedMap(editor),precise,x,y,z);
    auto updated=editor.native;
    auto& argument=updated.events[editor.event].commands[key->opcode].argument;
    const auto edited=(argument&~position.mask)|position.bits;
    if (edited!=argument) {
        argument=edited;
        try { ValidateStudioScripts(editor,updated); }
        catch (...) { ShowStudioRow(dialog,editor); throw; }
        editor.native=std::move(updated);
        editor.scriptsDirty=true;
    }
    ShowStudioRow(dialog,editor);
}

void SeekCamera(HWND dialog,Editor& editor) {
    if (IsWolfMap(editor)) {
        const auto row=SendMessageW(editor.studio.at(ID_STUDIO_SLIDER),TBM_GETPOS,0,0);
        SendMessageW(editor.studio.at(ID_STUDIO_ROWS),LB_SETCURSEL,row,0);
        ShowWolfCamera(dialog,editor,SelectedWolfKey(editor));
        return;
    }
    if (editor.page!=2 || editor.event>=editor.native.events.size()) return;
    auto track=CameraTrack(editor.native.events[editor.event],editor.native.game,IsPackedMap(editor));
    const auto ms=SendMessageW(editor.studio.at(ID_STUDIO_SLIDER),TBM_GETPOS,0,0);
    if (track.empty()) return;
    auto i=std::upper_bound(track.begin(),track.end(),ms,[](auto t,const auto& frame){ return t<frame.start; });
    auto a=i==track.begin() ? i : i-1;
    const auto b=i==track.end() ? a : i;
    const auto fraction=a==b || !a->duration ? 0.f : std::clamp(float(ms-a->start)/a->duration,0.f,1.f);
    const auto bYaw=a->yaw+std::remainder(b->yaw-a->yaw,360.f);
    auto position=a->pos+(b->pos-a->pos)*fraction;
    auto yaw=a->yaw+(bYaw-a->yaw)*fraction;
    if (IsPackedMap(editor) && a!=b) {
        const auto before=a==track.begin() ? a : a-1;
        const auto after=b+1==track.end() ? b : b+1;
        const auto beforeYaw=a->yaw+std::remainder(before->yaw-a->yaw,360.f);
        const auto afterYaw=bYaw+std::remainder(after->yaw-bYaw,360.f);
        // Retail camera paths use Catmull–Rom with duplicated endpoints.
        const auto curve=[fraction](auto p0,auto p1,auto p2,auto p3) {
            const auto slope=(p2-p0)*0.5f;
            const auto bend=p0-p1*2.5f+p2*2.f-p3*0.5f;
            const auto taper=(p1-p2)*1.5f+(p3-p0)*0.5f;
            return p1+(slope+(bend+taper*fraction)*fraction)*fraction;
        };
        position=curve(before->pos,a->pos,b->pos,after->pos);
        yaw=curve(beforeYaw,a->yaw,bYaw,afterYaw);
    }
    editor.cameraPreview.SetCameraPose(StudioCameraPose(editor,position,yaw));
}
INT_PTR HandleDialog(HWND dialog,UINT message,WPARAM w,LPARAM l) {
    auto* state=reinterpret_cast<Editor*>(GetWindowLongPtrW(dialog,DWLP_USER));
    if (message==WM_INITDIALOG) {
        auto& editor=*reinterpret_cast<Editor*>(l);
        SetWindowLongPtrW(dialog,DWLP_USER,l);
        SetWindowSubclass(GetDlgItem(dialog,ID_MATERIALS),MaterialListProc,0,0);
        if (!editor.grid.Create(instance,dialog) || !editor.viewport.Create(instance,dialog)) {
            editor.viewport.Destroy();
            editor.grid.Destroy();
            EndDialog(dialog,-1);
            return TRUE;
        }
        SendDlgItemMessageW(dialog,ID_TEXT,EM_SETLIMITTEXT,2*MaxSourceBytes,0);
        SendDlgItemMessageW(dialog,ID_LOW,EM_SETLIMITTEXT,6,0);
        SendDlgItemMessageW(dialog,ID_HIGH,EM_SETLIMITTEXT,6,0);
        SetDlgItemInt(dialog,ID_LOW,0,TRUE); SetDlgItemInt(dialog,ID_HIGH,64,TRUE);
        editor.viewport.SetJ2meSpriteAssets(editor.j2meSprites);
        for (const auto* label:{L"Textures / materials",L"Wall sprites",L"Other sprites"})
            SendDlgItemMessageW(dialog,ID_MATERIAL_KIND,CB_ADDSTRING,0,reinterpret_cast<LPARAM>(label));
        SendDlgItemMessageW(dialog,ID_MATERIAL_KIND,CB_SETCURSEL,0,0);
        for (const auto* label:{L"Texture packs",L"JAR textures"})
            SendDlgItemMessageW(dialog,ID_TEXTURE_SOURCE,CB_ADDSTRING,0,reinterpret_cast<LPARAM>(label));
        ResetPlacement(dialog,editor);
        for (const auto* label : {L"id Tech 4 .proc",L"id Tech 3 .bsp",L"OE1 .bsp (template)",
                                  L"OE2 .bsp (template)",L"DS .bsp (template)"})
            SendDlgItemMessageW(dialog,ID_BUILD_FORMAT,CB_ADDSTRING,0,reinterpret_cast<LPARAM>(label));
        SendDlgItemMessageW(dialog,ID_BUILD_FORMAT,CB_SETCURSEL,0,0);
        EnableWindow(GetDlgItem(dialog,ID_LIGHT),editor.viewport.CanLight());
        editor.viewport.SetMaterials(editor.diffuse);
        StudioControls(dialog,editor);
        RefreshArchiveAssets(dialog,editor);
        SetDocument(dialog,editor,L"untitled.map",EmptyMapSource,true);
        SetGrid(dialog,editor,4);
        SetProjection(dialog,editor,ID_VIEW_XY);
        SetDlgItemTextW(dialog,ID_HINT,L"Open an Orcs & Elves archive with File > Open JAR.");
        return TRUE;
    }
    if (!state) return FALSE;
    auto& editor=*state;
    switch (message) {
    case WM_CLOSE:
        if (DiscardChanges(dialog)) EndDialog(dialog,0);
        return TRUE;
    case WM_DESTROY:
        editor.cameraFreeView.Destroy();
        editor.cameraPreview.Destroy();
        editor.viewport.Destroy();
        editor.grid.Destroy();
        return TRUE;
    case WM_GETMINMAXINFO: {
        auto* minmax=reinterpret_cast<MINMAXINFO*>(l);
        minmax->ptMinTrackSize={790,440};
        return TRUE;
    }
    case WM_SIZE: if (w!=SIZE_MINIMIZED) Layout(dialog,editor); return TRUE;
    case WM_NOTIFY: {
        auto* notice=reinterpret_cast<NMHDR*>(l);
        if (!notice) break;
        if (editor.page==2 && notice->hwndFrom==editor.cameraFreeView.window &&
            notice->code==Viewport::StudioCameraMoved) {
            MoveStudioCamera(dialog,editor,*reinterpret_cast<const Viewport::StudioCameraNotice*>(l));
            return TRUE;
        }
        if (notice->hwndFrom==editor.tabs && notice->code==TCN_SELCHANGE) {
            const int index=TabCtrl_GetCurSel(editor.tabs);
            if (index<0) return TRUE;
            const int next=IsWolfMap(editor) && index==4 ? 5 : index;
            if (next==2) {
                try { CreateStudioViews(dialog,editor); }
                catch (...) { TabCtrl_SetCurSel(editor.tabs,StudioTabIndex(editor)); throw; }
            }
            if (editor.page==2) editor.cameraFreeView.CancelGesture();
            editor.page=next;
            Layout(dialog,editor);
            if (!editor.page) Hint(dialog,editor);
            else RefreshStudio(dialog,editor);
            return TRUE;
        }
        break;
    }
    case WM_HSCROLL:
        if (editor.page==2 && reinterpret_cast<HWND>(l)==editor.studio.at(ID_STUDIO_SLIDER)) {
            SeekCamera(dialog,editor);
            return TRUE;
        }
        break;
    case WM_SETCURSOR:
    case WM_LBUTTONDOWN: {
        if (editor.page!=0) break;
        POINT cursor{};
        GetCursorPos(&cursor);
        ScreenToClient(dialog,&cursor);
        const int grip=PtInRect(&editor.verticalGrip,cursor) ? 1 : PtInRect(&editor.horizontalGrip,cursor) ? 2 : 0;
        if (grip && message==WM_SETCURSOR) {
            SetCursor(LoadCursor(nullptr,grip==1 ? IDC_SIZEWE : IDC_SIZENS));
            return TRUE;
        }
        if (grip) { editor.dragSplit=grip; SetCapture(dialog); return TRUE; }
        break;
    }
    case WM_MOUSEMOVE:
        if (editor.dragSplit) {
            RECT client{};
            GetClientRect(dialog,&client);
            if (editor.dragSplit==1)
                editor.verticalSplit=std::clamp(double(GET_X_LPARAM(l)-8)/std::max(1L,client.right-16),0.15,0.85);
            else
                editor.horizontalSplit=std::clamp(double(GET_Y_LPARAM(l)-editor.verticalGrip.top)/
                    std::max(1L,editor.verticalGrip.bottom-editor.verticalGrip.top),0.2,0.9);
            Layout(dialog,editor);
            return TRUE;
        }
        break;
    case WM_LBUTTONUP: if (editor.dragSplit) { ReleaseCapture(); return TRUE; } break;
    case WM_CAPTURECHANGED: editor.dragSplit=0; break;
    case WM_DRAWITEM:
        if (w==ID_PREVIEW) { DrawThumb(*reinterpret_cast<DRAWITEMSTRUCT*>(l),editor.thumbnail); return TRUE; }
        break;
    case BrushDrawn:
        AddBrush(dialog,editor,*reinterpret_cast<const DraftBrush*>(l));
        return TRUE;
    case CollisionPainted:
        if (l) PaintCollision(dialog,editor,*reinterpret_cast<const CollisionStroke*>(l));
        return TRUE;
    case ObjectPlaced:
        PlaceObject(dialog,editor,*reinterpret_cast<const Vec3*>(l),static_cast<Projection>(w));
        return TRUE;
    case RotatePreview: ShowRotation(editor,reinterpret_cast<const Rotation*>(l)); return TRUE;
    case RotateSelection:
        if (l && !editor.stale && editor.mode==EditMode::Rotate)
            ApplyRotation(dialog,editor,*reinterpret_cast<const Rotation*>(l));
        return TRUE;
    case ShapeSelected: PickShape(dialog,editor,w,l!=0); return TRUE;
    case FacePicked: {
        if (editor.stale || !l) return TRUE;
        const auto [shape,face]=*reinterpret_cast<const std::pair<size_t,size_t>*>(l);
        if (shape>=editor.scene.shapes.size() || face>=editor.scene.shapes[shape].faces.size()) return TRUE;
        editor.selected.clear();
        editor.selectedObjects.clear();
        if (!w) editor.ClearComponents();
        auto& selected=editor.selectedFaces[shape];
        if (w && selected.count(face)) selected.erase(face); else selected.insert(face);
        if (selected.empty()) editor.selectedFaces.erase(shape);
        editor.mode=EditMode::Draw;
        editor.wholeMapSelected=false;
        SyncSelection(editor);
        SetDlgItemTextW(dialog,ID_HINT,L"Ctrl+Shift+click adds or removes a face. Pick a material to apply it.");
        return TRUE;
    }
    case ObjectPicked: SelectObject(dialog,editor,*reinterpret_cast<const std::pair<bool,size_t>*>(l),w!=0); return TRUE;
    case CameraChanged: editor.grid.SetCamera(*reinterpret_cast<const CameraPose*>(l)); return TRUE;
    case MarqueeSelected:
        if (!editor.stale && l) {
            const auto& selected=*reinterpret_cast<const MarqueeSelection*>(l);
            editor.selected.insert(selected.shapes.begin(),selected.shapes.end());
            editor.selectedObjects.insert(selected.objects.begin(),selected.objects.end());
            editor.ClearComponents();
            editor.mode=EditMode::Draw;
            editor.wholeMapSelected=false;
            SyncSelection(editor);
            SetDlgItemTextW(dialog,ID_HINT,(std::to_wstring(editor.selected.size())+L" shapes, "+
                std::to_wstring(editor.selectedObjects.size())+L" objects selected.").c_str());
        }
        return TRUE;
    case VertexPicked: case EdgePicked: {
        const auto key=*reinterpret_cast<const std::pair<size_t,size_t>*>(l);
        auto& components=message==EdgePicked ? editor.selectedEdges : editor.selectedVertices;
        if (!w) components.clear();
        if (editor.selected.count(key.first)) {
            const auto& shape=editor.scene.shapes[key.first];
            if (key.second<(message==EdgePicked ? shape.edges.size() : shape.handles.size())) {
                if (w && components.count(key)) components.erase(key);
                else components.insert(key);
            }
        }
        SyncSelection(editor);
        return TRUE;
    }
    case GeometryMoved: EditGeometry(dialog,editor,reinterpret_cast<const Manipulation*>(l)->delta,false); return TRUE;
    case FacesResized:
        if (!editor.stale) {
            const auto& motion=*reinterpret_cast<const ResizeDrag*>(l);
            ReplaceMap(dialog,editor,ResizeBrushes(Source(dialog),editor.scene,motion.faces,motion.delta));
        }
        return TRUE;
    case GeometryPreview: {
        const auto* preview=reinterpret_cast<const DragPreview*>(l);
        editor.viewport.SetDragPreview(preview);
        editor.grid.SetDragPreview(editor.viewport.PreviewOffset(),preview && preview->vertices,
            preview && preview->faces,editor.viewport.PreviewMeshes());
        return TRUE;
    }
    case ClipPlaneChanged:
        if (l) editor.clip=*reinterpret_cast<const Plane*>(l);
        else editor.clip.reset();
        return TRUE;
    case GridContext:
        GridMenu(dialog,editor,*reinterpret_cast<const ContextClick*>(l),static_cast<Projection>(w));
        return TRUE;
    case EditorShortcut:
        if (w==VK_ESCAPE) { EscapeEditor(dialog,editor); return TRUE; }
        if (editor.page!=0) return FALSE;
        if (w=='A' && GetKeyState(VK_CONTROL)<0) { SelectAllMap(dialog,editor); return TRUE; }
        if (w>='1' && w<='9') { SetGrid(dialog,editor,int(w-'1')); return TRUE; }
        if (w=='W' && (!editor.selected.empty() || !editor.selectedObjects.empty())) {
            SendMessageW(dialog,WM_COMMAND,ID_SELECT_MOVE,0); return TRUE;
        }
        if (w=='R') { ChangeEditMode(dialog,editor,EditMode::Rotate); return TRUE; }
        if (w=='C' && !editor.selected.empty()) { SendMessageW(dialog,WM_COMMAND,ID_SELECT_VERT,0); return TRUE; }
        if (w=='E' && !editor.selected.empty()) { ChangeEditMode(dialog,editor,EditMode::Edges); return TRUE; }
        if (w=='F') { ChangeEditMode(dialog,editor,EditMode::Faces); return TRUE; }
        if (w=='X') { ChangeEditMode(dialog,editor,EditMode::Clip); return TRUE; }
        if (w==VK_RETURN && editor.mode==EditMode::Clip) { ApplyClip(dialog,editor,GetKeyState(VK_SHIFT)<0); return TRUE; }
        if (w==VK_SPACE) { Duplicate(dialog,editor); return TRUE; }
        if (w=='N') { Inspect(dialog,editor); return TRUE; }
        if (w==VK_DELETE) { EditGeometry(dialog,editor,{},true); return TRUE; }
        if (w==VK_TAB && GetKeyState(VK_CONTROL)<0) {
            SetProjection(dialog,editor,ID_VIEW_XY+(int(editor.grid.View())+1)%3);
            return TRUE;
        }
        if ((w=='Z' || w=='Y') && GetKeyState(VK_CONTROL)<0) {
            NavigateHistory(dialog,editor,w=='Y' || GetKeyState(VK_SHIFT)<0);
            return TRUE;
        }
        return FALSE;
    case WM_COMMAND: {
        if (LOWORD(w)>=ID_STUDIO_EVENT && LOWORD(w)<=ID_STUDIO_SLOT+6 && editor.page) {
            StudioAction(dialog,editor,LOWORD(w),HIWORD(w));
            return TRUE;
        }
        if (LOWORD(w)>=ID_GRID_FIRST && LOWORD(w)<ID_GRID_FIRST+9) {
            SetGrid(dialog,editor,LOWORD(w)-ID_GRID_FIRST);
            return TRUE;
        }
        const bool fromMenu=l==0;
        switch (LOWORD(w)) {
        case ID_PATCH_FLATS: OpenFlatsPatcher(instance,dialog); return TRUE;
        case ID_EDIT_J2ME_WEAPONS:
            if (OpenJ2meWeaponEditor(instance,dialog)) editor.savedJarPath=g_jarPath;
            return TRUE;
        case ID_PLACE_J2ME_WEAPON: PlaceCustomWeapon(dialog,editor); return TRUE;
        case ID_OPEN_ASSET: OpenAsset(dialog,editor); return TRUE;
        case ID_OPEN_JAR: OpenJar(dialog,editor); return TRUE;
        case ID_EXPORT_MOD: ExportMod(dialog,editor); return TRUE;
        case ID_INSTALL_MOD: InstallMod(dialog,editor); return TRUE;
        case ID_JAR_RESOURCES:
            if (g_isJarMode && DiscardChanges(dialog) && OpenJarResourceEditor(instance,dialog)) {
                editor.savedJarPath=g_jarPath;
                ShowArchive(dialog,editor);
            }
            return TRUE;
        case ID_OPEN_DISK: OpenDisk(dialog,editor); return TRUE;
        case ID_NEW:
            if (DiscardChanges(dialog)) SetDocument(dialog,editor,L"untitled.map",EmptyMapSource,true);
            return TRUE;
        case ID_SAVE: SaveAsset(dialog,editor); return TRUE;
        case ID_ADD_JAR_TEXTURE: AddJarTexture(dialog,editor); return TRUE;
        case ID_REPLACE_JAR_TEXTURE: ReplaceJarTexture(dialog,editor); return TRUE;
        case ID_BUILD: BuildMap(dialog,editor); return TRUE;
        case ID_BUILD_PROC: case ID_BUILD_IBSP:
            SendDlgItemMessageW(dialog,ID_BUILD_FORMAT,CB_SETCURSEL,LOWORD(w)==ID_BUILD_PROC ? 0 : 1,0);
            if (editor.map) BuildMap(dialog,editor);
            return TRUE;
        case ID_VIEW_XY: case ID_VIEW_XZ: case ID_VIEW_YZ: SetProjection(dialog,editor,LOWORD(w)); return TRUE;
        case ID_SHOW_COLLISION:
            SetCollisionVisibility(dialog,editor,fromMenu ? !editor.showCollision :
                IsDlgButtonChecked(dialog,ID_SHOW_COLLISION)==BST_CHECKED);
            return TRUE;
        case ID_PROJECTION_XY: case ID_PROJECTION_XZ: case ID_PROJECTION_YZ:
            SetProjection(dialog,editor,ID_VIEW_XY+LOWORD(w)-ID_PROJECTION_XY);
            SetFocus(editor.grid.window);
            return TRUE;
        case ID_VIEW_CEIL:
            editor.gameCeiling=!editor.gameCeiling;
            editor.viewport.SetGameCeiling(editor.gameCeiling);
            SetStudioViewMaterials(editor);
            CheckMenuItem(GetMenu(dialog),ID_VIEW_CEIL,MF_BYCOMMAND | (editor.gameCeiling ? MF_CHECKED : MF_UNCHECKED));
            SetDlgItemTextW(dialog,ID_HINT,editor.gameCeiling ? L"Game ceiling enabled (OE2: 64 units)." : L"Using authored ceiling.");
            return TRUE;
        case ID_VIEW_DS_MODELS:
            editor.dsModelPreview=!editor.dsModelPreview;
            editor.viewport.SetDsModels(editor.dsModelPreview);
            SetStudioViewMaterials(editor);
            CheckDlgButton(dialog,ID_VIEW_DS_MODELS,editor.dsModelPreview ? BST_CHECKED : BST_UNCHECKED);
            CheckMenuItem(GetMenu(dialog),ID_VIEW_DS_MODELS,MF_BYCOMMAND |
                (editor.dsModelPreview ? MF_CHECKED : MF_UNCHECKED));
            return TRUE;
        case ID_GRID_FLOOR: case ID_GRID_CEILING: {
            const auto id=LOWORD(w);
            const bool visible=editor.grid.ToggleLayer(id==ID_GRID_CEILING);
            CheckMenuItem(GetMenu(dialog),id,MF_BYCOMMAND | (visible ? MF_CHECKED : MF_UNCHECKED));
            for (auto it=editor.selected.begin();it!=editor.selected.end();)
                if (!editor.grid.Visible(*it)) it=editor.selected.erase(it); else ++it;
            editor.ClearComponents();
            SyncSelection(editor);
            return TRUE;
        }
        case ID_RESET_CAMERA: editor.viewport.SetScene(editor.scene,true); return TRUE;
        case ID_INSPECT: Inspect(dialog,editor); return TRUE;
        case ID_VIEW_EXITS: Inspect(dialog,editor,true); return TRUE;
        case ID_SELECT_MOVE: ChangeEditMode(dialog,editor,EditMode::Move); return TRUE;
        case ID_SELECT_ROTATE: ChangeEditMode(dialog,editor,EditMode::Rotate); return TRUE;
        case ID_SELECT_VERT: ChangeEditMode(dialog,editor,EditMode::Vertices); return TRUE;
        case ID_SELECT_EDGE: ChangeEditMode(dialog,editor,EditMode::Edges); return TRUE;
        case ID_SELECT_FACE: ChangeEditMode(dialog,editor,EditMode::Faces); return TRUE;
        case ID_CLIP_TOOL: ChangeEditMode(dialog,editor,EditMode::Clip); SetFocus(editor.grid.window); return TRUE;
        case ID_CLIP_APPLY: case ID_CLIP_SPLIT: ApplyClip(dialog,editor,LOWORD(w)==ID_CLIP_SPLIT); return TRUE;
        case ID_CLIP_FLIP: editor.grid.FlipClip(); return TRUE;
        case ID_ROTATE_CW: case ID_ROTATE_CCW:
            if (!editor.stale && (!editor.selected.empty() || HasSelectedWallSprite(editor))) {
                editor.ClearComponents();
                const auto plane=HasSelectedWallLine(editor) || HasSelectedWallSprite(editor) ?
                    Projection::XY : editor.grid.View();
                ApplyRotation(dialog,editor,{plane,SelectionCenter(editor.scene,editor.selected,{},editor.selectedObjects),
                    LOWORD(w)==ID_ROTATE_CW ? -90.f : 90.f});
            }
            return TRUE;
        case ID_MIRROR_BRUSH:
            if (!editor.stale && !editor.selected.empty()) {
                editor.ClearComponents();
                ReplaceMap(dialog,editor,TransformBrushes(Source(dialog),editor.scene,editor.selected,editor.grid.View(),true,1));
            }
            return TRUE;
        case ID_SELECT_DELETE: EditGeometry(dialog,editor,{},true); return TRUE;
        case ID_SELECT_ALL: SelectAllMap(dialog,editor); return TRUE;
        case ID_SELECT_CLEAR: EscapeEditor(dialog,editor); return TRUE;
        case ID_UNDO: case ID_REDO: NavigateHistory(dialog,editor,LOWORD(w)==ID_REDO); return TRUE;
        case ID_DUPLICATE: Duplicate(dialog,editor); return TRUE;
        case ID_PRIM_BOX: case ID_PRIM_CYLINDER: case ID_PRIM_SPHERE: case ID_PRIM_TERRAIN:
            editor.primitive=static_cast<Primitive>(LOWORD(w)-ID_PRIM_BOX);
            editor.mode=EditMode::Draw;
            editor.ClearComponents();
            SendDlgItemMessageW(dialog,ID_PLACEMENT,CB_SETCURSEL,0,0);
            ChangePlacement(dialog,editor);
            SyncSelection(editor);
            SetDlgItemTextW(dialog,ID_HINT,L"Drag on the grid to set the primitive footprint.");
            return TRUE;
        case ID_HELP_KEYS:
            MessageBoxW(dialog,L"Ctrl+click toggles selection. Ctrl+drag in the grid selects a rectangle. Ctrl+A selects the map.\n"
                L"Drag empty grid to draw. Hold Shift for a square or Ctrl for a cube.\n"
                L"J2ME: Collision overlay shows walkable and blocked cells. Select Paint collision to edit them.\n"
                L"Paint collision: drag to block, Shift-drag to open, Ctrl-drag to reset.\n"
                L"Drag inside the selection to move it; drag near an edge to resize.\n"
                L"W: translate. R: rotate. C: vertices. E: edges. F: faces. X: clipper. Enter: clip. Shift+Enter: split.\n"
                L"Space: duplicate. Del: delete. Esc: cancel drag or deselect. Ctrl+Z/Y: undo/redo.\n"
                L"Ctrl+Tab: next grid view. 1-9: grid step. N: inspector. Right-click opens the object menu. Right-drag pans.\n"
                L"3D view: hold RMB to look and use WASD/QE. Scroll to dolly.",
                L"Editor controls",MB_OK);
            return TRUE;
        case ID_PLACEMENT: if (HIWORD(w)==CBN_SELCHANGE) ChangePlacement(dialog,editor); return TRUE;
        case ID_DRAW_WALL_LINE:
            if (HasCellCollision(editor)) {
                SendDlgItemMessageW(dialog,ID_PLACEMENT,CB_SETCURSEL,1,0);
                ChangePlacement(dialog,editor);
                SetFocus(editor.grid.window);
            }
            return TRUE;
        case ID_TEXTURE_SOURCE:
            if (HIWORD(w)==CBN_SELCHANGE) {
                editor.barPreview=SendDlgItemMessageW(dialog,ID_TEXTURE_SOURCE,CB_GETCURSEL,0,0)==1;
                if (editor.barPreview) editor.bar.Load(editor.host);
                editor.viewport.SetBarTextures(editor.barPreview ? &editor.bar : nullptr);
                SetStudioViewMaterials(editor);
                Catalog(dialog,editor);
            }
            return TRUE;
        case ID_TEXT:
            if (HIWORD(w)==EN_CHANGE && !editor.writingMap) {
                editor.stale=true;
                editor.undo.clear();
                editor.redo.clear();
            }
            return TRUE;
        case ID_REFRESH: if (editor.map) ShowScene(dialog,editor,ParseMap(Source(dialog)),false); return TRUE;
        case ID_LIGHT:
            if (fromMenu && editor.viewport.CanLight())
                CheckDlgButton(dialog,ID_LIGHT,IsDlgButtonChecked(dialog,ID_LIGHT)==BST_CHECKED ? BST_UNCHECKED : BST_CHECKED);
            editor.viewport.SetLit(IsDlgButtonChecked(dialog,ID_LIGHT)==BST_CHECKED);
            SetStudioViewMaterials(editor);
            Hint(dialog,editor);
            return TRUE;
        case ID_SOURCE:
            if (fromMenu) CheckDlgButton(dialog,ID_SOURCE,editor.sourceVisible ? BST_UNCHECKED : BST_CHECKED);
            editor.sourceVisible=IsDlgButtonChecked(dialog,ID_SOURCE)==BST_CHECKED;
            Layout(dialog,editor);
            return TRUE;
        case ID_MATERIAL_KIND:
            if (HIWORD(w)==CBN_SELCHANGE) {
                const auto index=SendDlgItemMessageW(dialog,ID_MATERIAL_KIND,CB_GETCURSEL,0,0);
                if (index!=CB_ERR) {
                    editor.resourceKind=static_cast<ResourceKind>(index);
                    Catalog(dialog,editor);
                }
            }
            return TRUE;
        case ID_MATERIALS:
            if (HIWORD(w)==LBN_SELCHANGE) {
                if (editor.resourceKind==ResourceKind::Materials) {
                    const auto material=SelectedResource(dialog,editor);
                    if (!material.empty()) {
                        editor.chosenMaterial=material;
                        if (editor.map && !editor.stale && (!editor.selected.empty() || !editor.selectedFaces.empty()) &&
                            (IsWolfMap(editor) ? material.rfind("textures/wolf/",0)==0 :
                                (!HasSelectedWallLine(editor) || material.rfind("textures/oe2/wall_",0)==0))) {
                            const auto original=Source(dialog);
                            auto updated=ApplyMaterial(original,editor.scene,editor.selected,material,editor.selectedFaces);
                            if (updated!=original) {
                                ReplaceMap(dialog,editor,std::move(updated));
                                return TRUE;
                            }
                        }
                    }
                }
                Thumbnail(dialog,editor);
            }
            if (HIWORD(w)==LBN_DBLCLK && editor.resourceKind==ResourceKind::Materials)
                PreviewMaterial(dialog,editor,editor.chosenMaterial);
            return TRUE;
        case IDCANCEL:
            if (editor.page==2) editor.cameraFreeView.CancelGesture();
            else EscapeEditor(dialog,editor);
            return TRUE;
        case ID_CLOSE_EDITOR: if (DiscardChanges(dialog)) EndDialog(dialog,0); return TRUE;
        }
        break;
    }
    }
    return FALSE;
}
INT_PTR CALLBACK DialogProc(HWND dialog,UINT message,WPARAM w,LPARAM l) {
    try {
        return HandleDialog(dialog,message,w,l);
    } catch (const std::exception& ex) {
        MessageBoxA(dialog,ex.what(),"OE SDK",MB_OK | MB_ICONERROR);
        if (message==WM_INITDIALOG) EndDialog(dialog,-1);
        return TRUE;
    }
}
}
BOOL WINAPI DllMain(HINSTANCE module,DWORD reason,LPVOID) {
    if (reason==DLL_PROCESS_ATTACH) instance=module;
    return TRUE;
}
extern "C" __declspec(dllexport) void OE_SetInstance(HINSTANCE module) {
    instance=module;
}
extern "C" __declspec(dllexport) int OE_OpenEditorV1(const oeToolsHost_t* host) {
    if (!host || host->version!=OE_TOOLS_API_VERSION || !host->listFiles ||
        !host->freeFileList || !host->readFile || !host->freeFile || !host->buildNativeBsp || !host->levelStem) return 0;
    const auto com=CoInitializeEx(nullptr,COINIT_APARTMENTTHREADED);
    Editor editor(*host);
    const auto result=DialogBoxParamW(instance,MAKEINTRESOURCEW(ID_EDITOR),nullptr,
        DialogProc,reinterpret_cast<LPARAM>(&editor));
    if (SUCCEEDED(com)) CoUninitialize();
    return result!=-1;
}
