#pragma once
#include <windows.h>
#include <map>
#include <optional>
#include <string>
#include <vector>
#include "EditorScene.h"
#include "ToolsAPI.h"
#include "EditorGrid.h"

namespace oeedit {
struct DragPreview;
class RayPreview;
class J2meSpriteAssets;
constexpr UINT RayPreviewFailed=WM_APP+54;
struct Image {
    int width{}, height{};
    std::vector<unsigned char> rgba;
};
class BarTextures {
public:
    void Load(const oeToolsHost_t& host);
    Image Read(const std::string& path) const;
    std::vector<std::string> Names() const;
    std::string_view J2meFlatIds(int slot) const;
private:
    struct Entry { int kind,number; unsigned palette; size_t shape; };
    std::map<std::string,Entry> entries;
    std::map<std::string,Image> j2meWalls;
    std::map<std::string,Entry> j2meMaterials;
    std::map<std::string,Image> j2meFlats;
    std::string j2meFlatLevels;
    std::vector<std::vector<unsigned short>> palettes;
    std::array<std::string,3> bins;
    std::string shapes;
    const oeToolsHost_t* host{};
    bool oe2{};
};
Image ExternalTextureImage();
std::string ReadAsset(const oeToolsHost_t& host, const std::string& path);
Image ReadImage(const oeToolsHost_t& host, const std::string& path, unsigned maxEdge);
Image ReadImageFile(const std::wstring& path, unsigned maxEdge);
std::string ResolveTexture(const std::map<std::string,std::string>& diffuse, const std::string& material);
class Viewport {
public:
    explicit Viewport(const oeToolsHost_t& host) : host(host) {}
    bool Create(HINSTANCE instance, HWND parent);
    void Destroy();
    void SetMaterials(const std::map<std::string,std::string>& values) { diffuse=&values; }
    void SetBarTextures(const BarTextures* values) { bar=values; InvalidateRect(window,nullptr,FALSE); }
    void SetJ2meSpriteAssets(J2meSpriteAssets& values) { j2meSprites=&values; }
    void InvalidateAssetTextures();
    void SetScene(const Scene& scene, bool reset, float minimumExtent=128.f);
    void SetLit(bool value);
    void SetSelection(const ShapeSelection& selected,const ObjectSelection& objects,
                      const VertexSelection& points,const VertexSelection& edges,EditMode tool);
    void SetDragPreview(const DragPreview* preview);
    Vec3 PreviewOffset() const { return movePreview; }
    const std::map<size_t,Scene>& PreviewMeshes() const { return meshPreview; }
    void SetRayPreview(RayPreview* preview);
    bool CancelGesture();
    void SetStep(float value) { snap=value; }
    void SetGameCeiling(bool value) { gameCeiling=value; InvalidateRect(window,nullptr,FALSE); }
    void SetDsModels(bool value) { dsModels=value; InvalidateRect(window,nullptr,FALSE); }
    void SetGridDrawingOnly(bool value) { gridDrawingOnly=value; }
    void SetRotation(Projection plane,const std::optional<Rotation>& preview,bool wall);
    void SetSelectedFaces(const FaceSelection& value) { faces=value; InvalidateRect(window,nullptr,FALSE); }
    void SetCamera(Vec3 origin,float heading);
    void SetCameraPose(CameraPose pose);
    void SetStudioMode(bool fixedCamera);
    void SetStudioCamera(const std::optional<CameraPose>& pose);
    static constexpr UINT StudioCameraMoved=static_cast<UINT>(-2010);
    struct StudioCameraNotice {
        NMHDR header;
        Vec3 position;
        bool finished;
    };
    bool CanLight() const { return program != 0; }
    HWND window{};
private:
    static LRESULT CALLBACK Proc(HWND window, UINT msg, WPARAM w, LPARAM l);
    LRESULT Handle(UINT msg, WPARAM w, LPARAM l);
    void Draw();
    struct Hit {
        size_t shape=size_t(-1),face=size_t(-1);
        Vec3 position;
        std::optional<std::pair<bool,size_t>> object;
    };
    Hit Pick(POINT cursor) const;
    void Select(const Hit& hit,bool add);
    FaceSelection PickResize(POINT cursor,const Hit& hit) const;
    Vec3 Ray(POINT cursor) const;
    Vec3 DragDelta(POINT cursor) const;
    bool PickAxis(Vec3 pivot,POINT cursor);
    void UpdateGeometry(POINT cursor);
    void ReportCamera();
    void DrawStudioCamera() const;
    void UpdateStudioCamera(POINT cursor,bool finished);
    void ReportStudioCamera(bool finished);
    bool Project(Vec3 world,POINT& pixel) const;
    float GizmoLength(Vec3 pivot) const;
    Vec3 Shown(Vec3 p) const;
    unsigned Texture(const std::string& material);
    const oeToolsHost_t& host;
    const Scene* scene{};
    RayPreview* rayPreview{};
    HDC dc{};
    HGLRC context{};
    std::map<std::string,unsigned> textures;
    std::map<std::string,std::vector<unsigned char>> alphaMasks;
    std::map<std::string,Scene> models;
    const std::map<std::string,std::string>* diffuse{};
    const BarTextures* bar{};
    J2meSpriteAssets* j2meSprites{};
    Vec3 position{64,-192,96};
    float yaw{90}, pitch{-12}, roll{};
    POINT last{};
    bool drag{};
    bool lit{};
    unsigned program{};
    ShapeSelection selection;
    ObjectSelection objects;
    VertexSelection vertices;
    VertexSelection edges;
    FaceSelection faces;
    EditMode mode=EditMode::Draw;
    bool gameCeiling{};
    bool dsModels{};
    bool gridDrawingOnly{};
    enum class Use { MapEditor, StudioFree, StudioFixed };
    Use use=Use::MapEditor;
    std::optional<CameraPose> studioCamera;
    std::optional<Vec3> studioDragOrigin;
    float snap=16.f;
    int axis=-1;
    bool geometryDrag{},vertexDrag{},clickSelect{},draftGeometry{},dragged{};
    Vec3 movePreview;
    std::optional<RingDrag> ring;
    std::optional<Rotation> rotation;
    Projection rotatePlane{};
    bool rotateWall{};
    bool faceDragPreview{};
    std::map<size_t,Scene> meshPreview;
    FaceSelection dragFaces;
    Vec3 direction,rightMove,upMove;
    Vec3 draftStart,draftEnd;
    POINT moveStart{},moveAxis{};
    float moveUnits{};
};
}
