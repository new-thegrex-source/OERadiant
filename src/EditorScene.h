#pragma once
#include <map>
#include <array>
#include <set>
#include <string>
#include <string_view>
#include <vector>
#include "oe/oe_ds_sprite_fit.h"

namespace oeedit {
struct Vec3 {
    float x{}, y{}, z{};
    Vec3 operator+(Vec3 b) const { return {x+b.x, y+b.y, z+b.z}; }
    Vec3 operator-(Vec3 b) const { return {x-b.x, y-b.y, z-b.z}; }
    Vec3 operator*(float n) const { return {x*n, y*n, z*n}; }
};
float Dot(Vec3 a, Vec3 b);
Vec3 Cross(Vec3 a, Vec3 b);
Vec3 Unit(Vec3 a);
struct Vertex { Vec3 p, n; float s{}, t{}; };
struct Light { Vec3 origin, color, radius; };
using Entity = std::map<std::string,std::string>;
constexpr std::array<const char*,7> MaterialChannels{
    "diffusemap","bumpmap","heightmap","occlusionmap","roughnessmap","metallicmap","specularmap"};
struct MaterialDecl {
    std::string name,body;
    std::array<std::string,MaterialChannels.size()> images;
};
std::vector<MaterialDecl> ParseMaterialDecls(std::string_view text);
std::string WriteMaterialDecl(const MaterialDecl& material);
struct Plane { Vec3 normal; float distance; };
struct Brush { std::vector<Plane> planes; };
struct PlacedObject {
    Vec3 origin;
    int tile{};
    int angle{};
    bool door{};
    std::string image;
    float height{};  // zero uses the generic preview height
    float width=64;
    std::string model;
    bool mirrored{};
    size_t entity=size_t(-1);
    int spriteIndex=-1; // Index in the original BSP sprite table.
    unsigned frame{}, flags{};
    bool standing{}, rawSprite{};
    bool packedSprite{};
    bool levelExit{};
    std::string dsModel;
    oeDsSpriteRect_t spriteBounds{0,0,1,1};
    bool fitDsModel{};
};
struct MapMarker { Vec3 position; std::string label; };
struct MapShape {
    size_t begin{}, end{};
    bool brush{};
    bool nativeFlat{};
    bool nativeWall{};
    bool nativePolygon{};
    std::vector<Vec3> points;  // triangle positions, grouped by source primitive
    std::string source;
    std::map<std::string,std::pair<size_t,size_t>> surfaces; // offset and vertex count in the scene
    struct Coordinate {
        size_t begin{}, end{};
        Vec3 value;
    };
    struct Face {
        size_t begin{}, end{};
        size_t finish{};
        size_t materialBegin{}, materialEnd{};
        Vec3 normal;
        float constant{};
        bool equation{};
        bool matrix{};
        std::array<Vec3,3> definingPoints{};
        std::string material;
        std::vector<Vec3> winding; // brush-local coordinates
    };
    std::vector<Face> faces;
    size_t materialBegin{}, materialEnd{};  // patch material token
    std::vector<Coordinate> controls;
    std::vector<std::pair<float,float>> controlTexcoords;
    std::vector<Vec3> handles;
    std::vector<std::pair<size_t,size_t>> edges;
    Vec3 offset;
    size_t entity{};
};
struct MapEntity {
    size_t begin{}, end{};
    Vec3 position;
    bool hasPosition{};
    std::vector<std::pair<size_t,size_t>> keys;
};
using ShapeSelection = std::set<size_t>;
using VertexSelection = std::set<std::pair<size_t,size_t>>;
using FaceSelection = std::map<size_t,std::set<size_t>>;
using ObjectSelection = std::set<std::pair<bool,size_t>>; // native BSP object or authored entity
enum class EditMode { Draw, Move, Vertices, Edges, Faces, Clip, Rotate };
constexpr bool ComponentMode(EditMode mode) { return mode==EditMode::Vertices || mode==EditMode::Edges; }
enum class Projection { XY, XZ, YZ };
struct Rotation {
    Projection view{};
    Vec3 pivot;
    float degrees{};
    Vec3 Vector(Vec3 value) const;
    Vec3 Point(Vec3 value) const { return pivot+Vector(value-pivot); }
};
enum class Primitive { Box, Cylinder, Sphere, Terrain };
struct Manipulation { Vec3 delta; };
struct CameraPose {
    Vec3 origin, forward;
    float roll{};
    std::array<bool,3> movable{true,true,true};
};
using BrushWindings = std::map<size_t,std::vector<std::vector<Vec3>>>;
struct BrushResize {
    Vec3 delta;
    BrushWindings windings;
};
struct Scene {
    std::map<std::string, std::vector<Vertex>> surfaces;
    std::vector<Light> lights;
    std::vector<Entity> entities;
    std::vector<Brush> collision;
    std::vector<PlacedObject> objects;
    std::vector<PlacedObject> nativeObjects;
    std::vector<MapMarker> markers;
    std::vector<MapShape> shapes;
    std::vector<MapEntity> entityLocations;
    float ceiling{};
    float gameCeiling{};
    bool hasCeilingOverride{};
    Vec3 spawn;
    float yaw{};
    float eyeHeight=40;
    bool hasSpawn{};
    bool id4{};
    size_t worldEnd{};
    std::array<float,3> modelMins{},modelMaxs{};
};
Scene ParseMap(std::string_view text);
std::map<std::string, std::string> ParseDiffuseMaps(std::string_view text);
std::string BoxBrush(bool id4, Vec3 lo, Vec3 hi, const std::string& material);
std::string MakePrimitive(Primitive kind,bool id4,Vec3 lo,Vec3 hi,const std::string& material,
                          Projection view=Projection::XY);
std::string ModifyShapes(std::string text, const Scene& scene, const ShapeSelection& selected,
                         const VertexSelection& vertices, Vec3 delta, bool remove);
std::vector<Vec3> BrushWinding(const std::vector<MapShape::Face>& sides,size_t index,bool* unbounded=nullptr);
BrushResize PreviewResize(const Scene& scene,const FaceSelection& faces,Vec3 delta,float snap);
std::string ResizeBrushes(std::string text,const Scene& scene,const FaceSelection& faces,Vec3 delta);
std::map<size_t,Scene> PreviewShapes(const Scene& scene,const ShapeSelection& selected,
                                   const VertexSelection& vertices,const FaceSelection& faces,Vec3 delta);
std::string ApplyMaterial(std::string text,const Scene& scene,const ShapeSelection& selected,std::string material,
                          const FaceSelection& faces={});
std::string ClipBrushes(std::string text,const Scene& scene,const ShapeSelection& selected,
                        Plane clip,bool split,const std::string& material,ShapeSelection& result);
std::string DuplicateShapes(std::string text,const Scene& scene,const ShapeSelection& selected,
                            Vec3 offset,ShapeSelection& result);
std::string TransformBrushes(std::string text,const Scene& scene,const ShapeSelection& selected,
                             Projection view,bool mirror,int turns);
std::string RotateBrushes(std::string text,const Scene& scene,const ShapeSelection& selected,
                          const Rotation& rotation);
void ExpandCoincidentFaces(const Scene& scene,const ShapeSelection& selected,FaceSelection& faces);
Vec3 GridAxes(Projection view,Vec3 world);
Vec3 WorldAxes(Projection view,Vec3 grid);
Vec3 SelectionCenter(const Scene& scene, const ShapeSelection& selected, const VertexSelection& vertices,
                     const ObjectSelection& objects={});
const PlacedObject* FindObject(const Scene& scene,std::pair<bool,size_t> id);
Vec3 ObjectMoveDelta(const PlacedObject& object,Vec3 delta);
VertexSelection SelectedCorners(const Scene& scene,const VertexSelection& vertices,const VertexSelection& edges,EditMode mode);
std::string EntitySource(const Entity& keys);
std::string ReplaceEntityKeys(std::string text,const MapEntity& location,const Entity& keys);
}
