#pragma once
#include <windows.h>
#include <cmath>
#include <optional>
#include "EditorScene.h"
#include "J2meBsp.h"

namespace oeedit {
constexpr UINT BrushDrawn = WM_APP+41;
constexpr UINT ShapeSelected = WM_APP+42;
constexpr UINT ObjectPlaced = WM_APP+43;
constexpr UINT VertexPicked = WM_APP+44;
constexpr UINT GeometryMoved = WM_APP+45;
constexpr UINT GridContext = WM_APP+46;
constexpr UINT EditorShortcut = WM_APP+47;
constexpr UINT FacesResized = WM_APP+48;
constexpr UINT GeometryPreview = WM_APP+49;
constexpr UINT MarqueeSelected = WM_APP+50;
constexpr UINT ClipPlaneChanged = WM_APP+51;
constexpr UINT EdgePicked = WM_APP+52;
constexpr UINT ObjectPicked = WM_APP+53;
constexpr UINT CameraChanged = WM_APP+55;
constexpr UINT RotatePreview = WM_APP+56;
constexpr UINT RotateSelection = WM_APP+57;
constexpr UINT FacePicked = WM_APP+58;
constexpr UINT CollisionPainted = WM_APP+59;
constexpr float RotationRingRadius=44.f;
struct RingDrag {
    POINT center, start;
    Rotation rotation;
    float step;
    static bool Hit(POINT center,POINT cursor) {
        return std::abs(std::hypot(float(cursor.x-center.x),float(cursor.y-center.y))-RotationRingRadius)<=8.f;
    }
    float Angle(POINT cursor) const {
        constexpr float degrees=57.29577951308232f;
        const auto heading=[&](POINT point) { return std::atan2(float(center.y-point.y),float(point.x-center.x)); };
        return std::round(std::remainder((heading(cursor)-heading(start))*degrees,360.f)/step)*step;
    }
};
struct DraftBrush { Vec3 start, end; Projection view=Projection::XY; bool cube{},sceneDepth{},wallLine{}; };
struct ResizeDrag { FaceSelection faces; Vec3 delta; };
struct DragPreview { Vec3 offset; bool vertices{}; const FaceSelection* faces{}; };
struct MarqueeSelection { ShapeSelection shapes; ObjectSelection objects; };
struct ContextClick {
    Vec3 location;
    POINT screen;
    Vec3 pointerWorld;
    std::optional<std::pair<bool,size_t>> object;
};
struct CollisionOverlay {
    J2meCollision solid;
    J2meCollisionOverrides overrides{};
};
struct CollisionStroke {
    J2meCollision cells;
    J2meCollisionOverride value{};
};
class Grid {
public:
    bool Create(HINSTANCE instance, HWND parent);
    void Destroy();
    void SetScene(const Scene& scene, bool reset);
    void SetSelection(const ShapeSelection& selected,const ObjectSelection& objects,
                      const VertexSelection& points,const VertexSelection& edges,EditMode mode);
    void SetStep(float value) { snap=value; InvalidateRect(window,nullptr,FALSE); }
    void SetCamera(CameraPose value) { camera=value; InvalidateRect(window,nullptr,FALSE); }
    void SetDragPreview(Vec3 offset,bool component,bool resizing,const std::map<size_t,Scene>& geometry);
    void SetProjection(Projection value);
    void SetRotation(Projection plane,const std::optional<Rotation>& preview,bool wall);
    Projection View() const { return view; }
    float Step() const { return snap; }
    bool ToggleLayer(bool ceiling);
    bool Visible(size_t shape) const;
    bool CancelGesture();
    void ResetClip();
    void FlipClip();
    void PlaceObjects(bool enable) { placeObjects=enable; }
    void DrawWallLines(bool enable) { drawWallLines=enable; }
    void AllowBrushDrawing(bool enable) { drawBrushes=enable; }
    void SetCollisionEditing(bool value) { editCollision=value; }
    void SetCollisionOverlay(std::optional<CollisionOverlay> data);
    HWND window{};
private:
    static LRESULT CALLBACK Proc(HWND hwnd,UINT msg,WPARAM w,LPARAM l);
    LRESULT Handle(UINT msg,WPARAM w,LPARAM l);
    Vec3 Location(POINT point) const;
    POINT Screen(Vec3 p) const;
    Vec3 Axes(Vec3 p) const;
    Vec3 FromAxes(Vec3 p) const;
    Vec3 Delta(POINT point) const;
    size_t PickShape(POINT point,bool cycle=false);
    bool PickObject(POINT point,std::pair<bool,size_t>& hit) const;
    void PickAt(POINT point,bool add);
    FaceSelection PickResize(POINT point,bool direct=false) const;
    MarqueeSelection SelectRectangle(POINT end,bool partial) const;
    void UpdateDrag(POINT point,WPARAM keys);
    void PaintCollisionCells(POINT point);
    void DrawCollisionOverlay(HDC dc,const RECT& bounds) const;
    void AddClipPoint(Vec3 point);
    void ReportClipPlane();
    void Paint();
    enum class Gesture { None, Click, Draw, Move, Vertices, Resize, Rotate, Paint, Pan, Marquee, CtrlMarquee, Collision };
    const Scene* scene{};
    CameraPose camera;
    Vec3 center;
    float scale{1};
    DraftBrush draft{};
    POINT last{};
    bool placeObjects{};
    bool drawWallLines{};
    bool drawBrushes=true;
    bool editCollision{};
    std::optional<CollisionOverlay> collision;
    CollisionStroke collisionStroke;
    std::optional<POINT> lastCollisionCell;
    ShapeSelection selection;
    ObjectSelection objects;
    VertexSelection vertices;
    VertexSelection edges;
    float snap=16.f;
    enum class Layer { Geometry, Floor, Ceiling };
    std::vector<Layer> layers;
    bool showFloor=true, showCeiling=true;
    Projection view=Projection::XY;
    EditMode mode=EditMode::Draw;
    POINT dragStart{};
    POINT clickAt{};
    POINT marqueeEnd{};
    std::vector<size_t> lastPicks;
    size_t cycleIndex{};
    Vec3 movePreview{};
    std::optional<RingDrag> ring;
    std::optional<Rotation> rotation;
    Projection rotatePlane{};
    bool rotateWall{};
    bool vertexPreview{},resizePreview{};
    const std::map<size_t,Scene>* meshes{};
    int dragAxis=-1;
    Gesture gesture=Gesture::None;
    bool crossedThreshold{};
    FaceSelection dragFaces;
    BrushResize resize;
    ShapeSelection painted;
    std::vector<Vec3> clipPoints;
};
}
