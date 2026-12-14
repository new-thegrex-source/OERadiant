#include "EditorScene.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdlib>
#include <iomanip>
#include <locale>
#include <sstream>
#include <stdexcept>

namespace oeedit {
float Dot(Vec3 a, Vec3 b) { return a.x*b.x + a.y*b.y + a.z*b.z; }
Vec3 Cross(Vec3 a, Vec3 b) { return {a.y*b.z-a.z*b.y,a.z*b.x-a.x*b.z,a.x*b.y-a.y*b.x}; }
Vec3 Unit(Vec3 a) { const float m = std::sqrt(Dot(a,a)); return m > 1e-7f ? a*(1/m) : Vec3{}; }

namespace {
class Tokens {
public:
    explicit Tokens(std::string_view text) : text(text) { Next(); }
    std::string value;
    bool quoted{};
    size_t start{};
    size_t previousEnd{};
    void Next() {
        previousEnd=pos;
        for (;;) {
            while (pos < text.size() && static_cast<unsigned char>(text[pos]) <= ' ') ++pos;
            if (text.substr(pos,2) == "//") {
                pos = text.find('\n',pos+2);
                if (pos == text.npos) pos = text.size();
            } else if (text.substr(pos,2) == "/*") {
                auto end = text.find("*/",pos+2);
                if (end == text.npos) Fail("Unclosed comment");
                pos = end+2;
            } else break;
        }
        start = pos;
        quoted = false;
        value.clear();
        if (pos == text.size()) return;
        char c = text[pos++];
        if (c == '"') {
            quoted = true;
            while (pos < text.size() && text[pos] != '"') {
                if (text[pos] == '\\' && pos+1 < text.size() &&
                    (text[pos+1] == '\\' || text[pos+1] == '"')) ++pos;
                value += text[pos++];
            }
            if (pos == text.size()) Fail("Unclosed string");
            ++pos;
        } else {
            value += c;
            if (!Punctuation(c)) {
                while (pos < text.size() && static_cast<unsigned char>(text[pos]) > ' ' &&
                    !Punctuation(text[pos]) && text[pos] != '"' &&
                    text.substr(pos,2) != "//" && text.substr(pos,2) != "/*") value += text[pos++];
            }
        }
    }
    bool Eof() const { return !quoted && value.empty(); }
    bool Is(const char* token) const { return !quoted && value == token; }
    bool Take(const char* token) {
        if (!Is(token)) return false;
        Next();
        return true;
    }
    void Expect(const char* token) {
        if (!Take(token)) Fail(std::string("Expected '") + token + "'");
    }
    std::string Word() {
        if (Eof() || (!quoted && Punctuation(value.front()))) Fail("Expected a value");
        auto result = value;
        Next();
        return result;
    }
    float Number() {
        const auto token = Word();
        char* end;
        float n = std::strtof(token.c_str(), &end);
        if (end == token.c_str() || *end || !std::isfinite(n) || std::abs(n) > 1e7f)
            Fail("Invalid number");
        return n;
    }
    void SkipBlock() {
        Expect("{");
        int depth = 1;
        while (depth) {
            if (Eof()) Fail("Unclosed block");
            if (Is("{")) ++depth;
            if (Is("}")) --depth;
            Next();
        }
    }
    [[noreturn]] void Fail(const std::string& why) const {
        throw std::runtime_error(why + " at byte " + std::to_string(start));
    }
private:
    static bool Punctuation(char c) { return c == '(' || c == ')' || c == '{' || c == '}'; }
    std::string_view text;
    size_t pos{};
};
struct Side {
    Vec3 n, u, v;
    float d{}, su{}, sv{}, tu{}, tv{}, uOffset{}, vOffset{};
    std::string material;
};
Vec3 XYZ(Tokens& tok) { return {tok.Number(),tok.Number(),tok.Number()}; }
Vec3 Point(Tokens& tok) {
    tok.Expect("(");
    const Vec3 p = XYZ(tok);
    tok.Expect(")");
    return p;
}
bool Numeric(const Tokens& tok) {
    if (tok.quoted || tok.value.empty()) return false;
    char* end;
    std::strtof(tok.value.c_str(), &end);
    return end != tok.value.c_str() && !*end;
}
void Triangle(std::vector<Vertex>& dst, Vertex a, Vertex b, Vertex c) {
    const Vec3 n = Unit(Cross(b.p-a.p,c.p-a.p));
    if (Dot(n,n) < 0.5f) return;
    a.n = b.n = c.n = n;
    if (dst.size() > 3000000) throw std::runtime_error("Preview geometry limit exceeded");
    dst.insert(dst.end(), {a,b,c});
}

void TextureAxes(Vec3 n, Vec3& u, Vec3& v) {
    // id Tech 4 brush primitive basis, also used for axis-aligned draft brushes.
    const float yaw = std::abs(n.x)+std::abs(n.y) < 1e-6f ? 0.f : std::atan2(n.y,n.x);
    const float pitch = -std::atan2(n.z,std::sqrt(n.x*n.x+n.y*n.y));
    u = {-std::sin(yaw),std::cos(yaw),0};
    v = {-std::sin(pitch)*std::cos(yaw),-std::sin(pitch)*std::sin(yaw),-std::cos(pitch)};
}
}

std::vector<Vec3> BrushWinding(const std::vector<MapShape::Face>& sides,size_t index,bool* unbounded) {
    const auto& face=sides[index];
    constexpr float extent=1048576.f;
    Vec3 tangent,bitangent;
    TextureAxes(face.normal,tangent,bitangent);
    const Vec3 o=face.normal*(-face.constant),u=tangent*extent,v=bitangent*extent;
    std::vector<Vec3> hull{o-u-v,o+u-v,o+u+v,o-u+v},next;
    for (size_t j=0;j<sides.size() && !hull.empty();++j) {
        if (j==index) continue;
        const auto& clip=sides[j];
        next.clear();
        for (size_t i=0;i<hull.size();++i) {
            const Vec3 a=hull[i],b=hull[(i+1)%hull.size()];
            const float da=Dot(a,clip.normal)+clip.constant,db=Dot(b,clip.normal)+clip.constant;
            const bool inA=da<=0.01f,inB=db<=0.01f;
            if (inA) next.push_back(a);
            if (inA!=inB && std::abs(da-db)>1e-7f)
                next.push_back(a+(b-a)*std::clamp(da/(da-db),0.f,1.f));
        }
        hull.swap(next);
    }
    const auto same=[](Vec3 a,Vec3 b) { return Dot(a-b,a-b)<0.0001f; };
    hull.erase(std::unique(hull.begin(),hull.end(),same),hull.end());
    if (!hull.empty() && same(hull.front(),hull.back())) hull.pop_back();
    const bool artificialEdge=std::any_of(hull.begin(),hull.end(),[&](Vec3 p) {
        return std::abs(Dot(p-o,tangent))>extent-1 || std::abs(Dot(p-o,bitangent))>extent-1;
    });
    if (unbounded) *unbounded=artificialEdge;
    if (hull.size()<3 || artificialEdge) return {};
    Vec3 area;
    for (size_t i=1;i+1<hull.size();++i) area=area+Cross(hull[i]-hull.front(),hull[i+1]-hull.front());
    if (Dot(area,area)<1e-8f) return {};
    return hull;
}

namespace {
void ReadBrush(Tokens& tok, bool equation, bool matrix, Scene& scene, MapShape& shape, size_t bom) {
    std::vector<Side> sides;
    while (tok.Is("(")) {
        Side side;
        MapShape::Face source;
        source.begin=tok.start+bom;
        if (equation) {
            tok.Expect("(");
            auto n = XYZ(tok);
            const float length = std::sqrt(Dot(n,n));
            if (length < 1e-7f) tok.Fail("Degenerate plane");
            side.n = n*(1/length);
            side.d = tok.Number()/length;
            tok.Expect(")");
        } else {
            const Vec3 a = Point(tok), b = Point(tok), c = Point(tok);
            source.definingPoints={a,b,c};
            side.n = Unit(Cross(c-a,b-a));
            if (Dot(side.n,side.n) < 0.5f) tok.Fail("Degenerate plane");
            side.d = -Dot(side.n,a);
        }
        source.end=tok.previousEnd+bom;
        source.normal=side.n;
        source.constant=side.d;
        source.equation=equation;
        source.matrix=matrix;
        TextureAxes(side.n,side.u,side.v);
        const auto readMaterial=[&] {
            source.materialBegin=tok.start+bom;
            side.material=tok.Word();
            source.materialEnd=tok.previousEnd+bom;
        };
        if (matrix) {
            tok.Expect("(");
            Vec3 u = Point(tok), v = Point(tok);
            tok.Expect(")");
            side.su = u.x; side.sv = u.y; side.uOffset = u.z;
            side.tu = v.x; side.tv = v.y; side.vOffset = v.z;
            readMaterial();
        } else {
            readMaterial();
            side.uOffset = tok.Number()/64; side.vOffset = tok.Number()/64;
            float angle = tok.Number()*0.0174532925f;
            float u = tok.Number(), v = tok.Number();
            u = std::abs(u) > 1e-4f ? u*64 : 64;
            v = std::abs(v) > 1e-4f ? v*64 : 64;
            side.su = std::cos(angle)/u; side.sv = -std::sin(angle)/u;
            side.tu = std::sin(angle)/v; side.tv = std::cos(angle)/v;
        }
        for (int i = 0; i < 3 && Numeric(tok); ++i) tok.Number();
        source.finish=tok.previousEnd+bom;
        source.material=side.material;
        shape.faces.push_back(std::move(source));
        if (sides.size() >= 128) tok.Fail("Too many brush sides");
        sides.push_back(std::move(side));
    }
    tok.Expect("}");
    bool bounded=true;
    Brush collision;
    for (size_t i=0;i<sides.size();++i) {
        const auto& face=sides[i];
        auto& hull=shape.faces[i].winding;
        bool unbounded;
        hull=BrushWinding(shape.faces,i,&unbounded);
        bounded&=!unbounded;
        if (hull.empty()) continue;
        collision.planes.push_back({face.n,-face.d});
        const auto vertex = [&](Vec3 p) {
            const float s = Dot(p,face.u), t = Dot(p,face.v);
            return Vertex{p,face.n,face.su*s+face.sv*t+face.uOffset,face.tu*s+face.tv*t+face.vOffset};
        };
        auto& dst = scene.surfaces[face.material];
        for (size_t j = 1; j+1 < hull.size(); ++j)
            Triangle(dst,vertex(hull[0]),vertex(hull[j+1]),vertex(hull[j]));
    }
    if (bounded && collision.planes.size()>=4) scene.collision.push_back(std::move(collision));
}
Vertex Mix(Vertex a, Vertex b, float t) {
    return {a.p+(b.p-a.p)*t,{},a.s+(b.s-a.s)*t,a.t+(b.t-a.t)*t};
}
Vertex Curve(Vertex a, Vertex b, Vertex c, float t) {
    return Mix(Mix(a,b,t),Mix(b,c,t),t);
}
void ReadPatch(Tokens& tok, bool id4, bool explicitSubdivision, Scene& scene, MapShape& shape, size_t bom) {
    tok.Expect("{");
    shape.materialBegin=tok.start+bom;
    const auto material = tok.Word();
    shape.materialEnd=tok.previousEnd+bom;
    tok.Expect("(");
    const float w = tok.Number(), h = tok.Number();
    if (w < 3 || h < 3 || w > 129 || h > 129 || int(w)%2 == 0 || int(h)%2 == 0 || int(w)!=w || int(h)!=h)
        tok.Fail("Invalid patch dimensions");
    int stepsX = 4, stepsY = 4;
    if (explicitSubdivision) {
        stepsX = std::clamp(int(tok.Number()),1,16);
        stepsY = std::clamp(int(tok.Number()),1,16);
    }
    while (Numeric(tok)) tok.Number();
    tok.Expect(")");
    tok.Expect("(");
    const int cols = id4 ? int(h) : int(w), rows = id4 ? int(w) : int(h);
    std::vector<Vertex> points(cols*rows);
    for (int y = 0; y < rows; ++y) {
        tok.Expect("(");
        for (int x = 0; x < cols; ++x) {
            tok.Expect("(");
            auto& point = points[y*cols+x];
            const size_t start=tok.start+bom;
            point.p = XYZ(tok);
            shape.controls.push_back({start,tok.previousEnd+bom,point.p});
            point.s = tok.Number(); point.t = tok.Number();
            tok.Expect(")");
        }
        tok.Expect(")");
    }
    tok.Expect(")");
    tok.Expect("}");
    auto& dst = scene.surfaces[material];
    for (int y = 0; y+2 < rows; y+=2) for (int x = 0; x+2 < cols; x+=2) {
        const auto sample = [&](float s, float t) {
            std::array<Vertex,3> along;
            for (int i = 0; i < 3; ++i) {
                const auto* p = &points[(y+i)*cols+x];
                along[i] = Curve(p[0],p[1],p[2],s);
            }
            return Curve(along[0],along[1],along[2],t);
        };
        // Exported planar patches have linear control points. Keep one quad instead of subdividing.
        bool planar = true;
        for (int i = 0; i < 3; ++i) {
            const Vertex* p = &points[(y+i)*cols+x];
            const auto linear = [](Vertex a, Vertex b, Vertex c) {
                const Vec3 delta = b.p-(a.p+c.p)*0.5f;
                return Dot(delta,delta) < 1e-6f && std::abs(b.s-(a.s+c.s)*0.5f)<1e-5f &&
                    std::abs(b.t-(a.t+c.t)*0.5f)<1e-5f;
            };
            planar &= linear(p[0],p[1],p[2]) &&
                linear(points[y*cols+x+i],points[(y+1)*cols+x+i],points[(y+2)*cols+x+i]);
        }
        int nx = planar ? 1 : stepsX, ny = planar ? 1 : stepsY;
        for (int j = 0; j < ny; ++j) for (int i = 0; i < nx; ++i) {
            auto a = sample(float(i)/nx,float(j)/ny), b = sample(float(i+1)/nx,float(j)/ny);
            auto c = sample(float(i+1)/nx,float(j+1)/ny), d = sample(float(i)/nx,float(j+1)/ny);
            Triangle(dst,a,b,c);
            Triangle(dst,a,c,d);
        }
    }
}
void ReadWolfPolygon(Tokens& tok, Scene& scene, MapShape& shape, size_t bom) {
    tok.Expect("{");
    shape.materialBegin=tok.start+bom;
    const auto material=tok.Word();
    shape.materialEnd=tok.previousEnd+bom;
    std::vector<Vertex> vertices;
    while (tok.Take("(")) {
        if (vertices.size()==9) tok.Fail("Wolf RPG polygons support at most nine vertices");
        const auto start=tok.start+bom;
        const auto point=XYZ(tok);
        shape.controls.push_back({start,tok.previousEnd+bom,point});
        const float s=tok.Number(), t=tok.Number();
        shape.controlTexcoords.emplace_back(s,t);
        vertices.push_back({point,{},s,t});
        tok.Expect(")");
    }
    if (vertices.size()<3) tok.Fail("A Wolf RPG polygon needs at least three vertices");
    tok.Expect("}");
    auto& destination=scene.surfaces[material];
    for (size_t i=2;i<vertices.size();++i) Triangle(destination,vertices[0],vertices[i-1],vertices[i]);
    shape.nativePolygon=true;
}
Vec3 Values(const std::string& text, Vec3 fallback = {}) {
    Vec3 result;
    std::istringstream stream(text);
    stream.imbue(std::locale::classic());
    return stream >> result.x >> result.y >> result.z &&
        std::isfinite(result.x) && std::isfinite(result.y) && std::isfinite(result.z) ? result : fallback;
}
}

Scene ParseMap(std::string_view text) {
    const size_t bom = text.substr(0,3) == "\xef\xbb\xbf" ? 3 : 0;
    text.remove_prefix(bom);
    Tokens tok(text);
    Scene scene;
    if (tok.Take("Version")) {
        float version = tok.Number();
        if (version != 2 && version != 3) tok.Fail("Unsupported id Tech 4 map version");
        scene.id4 = true;
    }
    while (!tok.Eof()) {
        const size_t entityBegin=tok.start+bom;
        tok.Expect("{");
        Entity keys;
        std::vector<std::pair<size_t,size_t>> keySpans;
        Scene entity;
        while (!tok.Is("}")) {
            const auto begin=tok.start+bom;
            if (tok.Take("{")) {
                Scene primitive;
                MapShape shape;
                shape.begin=begin;
                if (tok.Take("patchDef2")) {
                    ReadPatch(tok,scene.id4,false,primitive,shape,bom);
                    tok.Expect("}");
                } else if (tok.Take("patchDef3")) {
                    ReadPatch(tok,scene.id4,true,primitive,shape,bom);
                    tok.Expect("}");
                } else if (tok.Take("wolfPoly")) {
                    ReadWolfPolygon(tok,primitive,shape,bom);
                    tok.Expect("}");
                } else if (tok.Take("brushDef3") || tok.Take("brushDef2")) {
                    tok.Expect("{");
                    ReadBrush(tok,true,true,primitive,shape,bom);
                    tok.Expect("}");
                } else if (tok.Take("brushDef")) {
                    tok.Expect("{");
                    ReadBrush(tok,false,true,primitive,shape,bom);
                    tok.Expect("}");
                } else {
                    ReadBrush(tok,false,false,primitive,shape,bom);
                }
                shape.end=tok.previousEnd+bom;
                shape.source=text.substr(shape.begin-bom,shape.end-shape.begin);
                shape.brush=!primitive.collision.empty();
                shape.nativeFlat=!shape.brush && shape.source.find("// j2me_flat ")!=std::string::npos;
                shape.nativeWall=!shape.brush && shape.controls.size()==9 &&
                    (shape.source.find("// j2me_line ")!=std::string::npos ||
                     shape.source.find("// j2me_wall ")!=std::string::npos ||
                     shape.source.find("// j2me_door ")!=std::string::npos);
                shape.entity=scene.entities.size();
                for (auto& [name,vertices] : primitive.surfaces) {
                    auto& dst=entity.surfaces[name];
                    if (dst.size()+vertices.size()>3000000) tok.Fail("Preview geometry limit exceeded");
                    shape.surfaces.emplace(name,std::pair{dst.size(),vertices.size()});
                    for (const auto& vertex : vertices) shape.points.push_back(vertex.p);
                    dst.insert(dst.end(),vertices.begin(),vertices.end());
                }
                for (auto& brush : primitive.collision) entity.collision.push_back(std::move(brush));
                if (!shape.points.empty() || shape.nativePolygon) entity.shapes.push_back(std::move(shape));
            } else {
                auto key = tok.Word();
                keys[key] = tok.Word();
                keySpans.emplace_back(begin,tok.previousEnd+bom);
            }
        }
        const auto value = [&](const char* key) {
            auto it=keys.find(key);
            return it==keys.end() ? std::string{} : it->second;
        };
        const auto kind = value("classname");
        const auto origin = Values(value("origin"));
        if (kind == "worldspawn") scene.worldEnd = tok.start + bom;
        if (!scene.hasSpawn && (kind == "info_player_start" || kind == "info_player_deathmatch")) {
            scene.hasSpawn = true;
            scene.spawn = origin;
            scene.yaw = std::strtof(value("angle").c_str(),nullptr);
            if (!std::isfinite(scene.yaw)) scene.yaw = 0;
        }
        if (keys.count("origin")) {
            if (kind.rfind("info_player_",0)==0) scene.markers.push_back({origin,"Player start"});
            else if (kind.rfind("trigger_",0)==0 && kind!="trigger_changelevel") scene.markers.push_back({origin,"Trigger"});
            else if (kind=="target_camera") scene.markers.push_back({origin,"Camera"});
        }
        if (kind == "light" && scene.lights.size() < 4096) {
            float power = std::strtof(value("light").c_str(),nullptr);
            if (!std::isfinite(power) || power <= 0) power = 300;
            Vec3 radius = Values(value("light_radius"),{power,power,power});
            if (radius.x > 0 && radius.y > 0 && radius.z > 0) {
                auto center = origin + Values(value("light_center"));
                scene.lights.push_back({center,Values(value("_color"),{1,1,1}),radius});
            }
        }
        if (kind=="trigger_changelevel") {
            PlacedObject object;
            object.origin=origin;
            object.entity=scene.entities.size();
            object.levelExit=true;
            object.width=24;
            object.height=28;
            scene.objects.push_back(std::move(object));
        }
        if (kind=="oe_npc" || kind=="oe_item" || kind=="oe_sprite" || kind=="oe_wolf_sprite" ||
            kind=="oe_door" || (kind=="func_door" && keys.count("oe_tile"))) {
            const auto tile=value("oe_tile");
            const auto facing=value("angle");
            char* end=nullptr;
            long id=std::strtol(tile.c_str(),&end,10);
            if (tile.empty() || *end || id<0 || id>(kind=="oe_wolf_sprite" ? 511 : 255)) tok.Fail("Invalid sprite tile");
            const long angle=facing.empty() ? 0 : std::strtol(facing.c_str(),&end,10);
            if ((!facing.empty() && *end) || angle < -360 || angle > 360) tok.Fail("Invalid object angle");
            scene.objects.push_back({origin,int(id),int(angle),kind=="oe_door" || kind=="func_door",value("oe_image")});
            auto& object=scene.objects.back();
            object.entity=scene.entities.size();
            object.model=value("oe_model");
            const auto readInt=[&](const char* name,long fallback,long maximum) {
                const auto field=value(name);
                if (field.empty()) return fallback;
                char* stop=nullptr;
                const auto val=std::strtol(field.c_str(),&stop,10);
                if (*stop || val<0 || val>maximum) tok.Fail("Invalid sprite property");
                return val;
            };
            if (kind=="oe_sprite") {
                object.rawSprite=true;
                object.spriteIndex=int(readInt("oe_native_index",-1,65535));
                object.frame=unsigned(readInt("oe_frame",0,255));
                object.flags=unsigned(readInt("oe_flags",0,0xfffff));
                object.standing=readInt("oe_standing",0,1)!=0;
            }
            if (kind=="oe_wolf_sprite") {
                object.rawSprite=true;
                object.spriteIndex=int(readInt("oe_native_index",-1,65535));
                object.flags=unsigned(readInt("oe_wolf_flags",0,65535));
                object.frame=unsigned(readInt("oe_frame",0,255));
                const unsigned facing=(object.flags>>8)&15;
                object.door=facing!=0;
                object.angle=facing&1 ? 0 : facing&2 ? 180 : facing&4 ? 90 : 270;
                object.standing=readInt("oe_standing",0,1)!=0;
            }
        }
        for (auto& shape:entity.shapes)
            for (auto& [material,range]:shape.surfaces) range.first+=scene.surfaces[material].size();
        for (auto& [material, vertices] : entity.surfaces) {
            auto& dst = scene.surfaces[material];
            if (dst.size()+vertices.size() > 3000000) tok.Fail("Preview geometry limit exceeded");
            if (scene.id4 && kind != "worldspawn")
                for (auto& vertex : vertices) vertex.p = vertex.p+origin;
            dst.insert(dst.end(),vertices.begin(),vertices.end());
        }
        if (kind=="worldspawn") scene.collision=std::move(entity.collision);
        for (auto& shape : entity.shapes) {
            if (scene.id4 && kind!="worldspawn") {
                shape.offset=origin;
                for (auto& point : shape.points) point=point+origin;
            }
            if (!shape.controls.empty()) {
                for (const auto& control : shape.controls) shape.handles.push_back(control.value+shape.offset);
            } else if (shape.brush) {
                for (const auto& point : shape.points) {
                    if (std::none_of(shape.handles.begin(),shape.handles.end(),[&](Vec3 other) {
                        return Dot(other-point,other-point)<0.01f;
                    })) shape.handles.push_back(point);
                }
                std::set<std::pair<size_t,size_t>> edges;
                const auto index=[&](Vec3 p) {
                    const auto it=std::find_if(shape.handles.begin(),shape.handles.end(),[&](Vec3 h) {
                        return Dot(h-p,h-p)<0.01f;
                    });
                    return size_t(it-shape.handles.begin());
                };
                for (const auto& face:shape.faces) for (size_t i=0;i<face.winding.size();++i) {
                    const auto a=index(face.winding[i]+shape.offset);
                    const auto b=index(face.winding[(i+1)%face.winding.size()]+shape.offset);
                    if (a!=b && a<shape.handles.size() && b<shape.handles.size()) edges.insert(std::minmax(a,b));
                }
                shape.edges.assign(edges.begin(),edges.end());
            }
            scene.shapes.push_back(std::move(shape));
        }
        scene.entityLocations.push_back({entityBegin,tok.start+1+bom,origin,keys.count("origin")!=0,std::move(keySpans)});
        scene.entities.push_back(std::move(keys));
        tok.Expect("}");
    }
    return scene;
}

std::map<std::string,std::string> ParseDiffuseMaps(std::string_view text) {
    std::map<std::string,std::string> result;
    Tokens tok(text);
    while (!tok.Eof()) {
        auto name = tok.Word();
        if (name == "material") name = tok.Word();
        tok.Expect("{");
        std::string diffuse, fallback;
        int depth = 1;
        while (depth) {
            if (tok.Eof()) tok.Fail("Unclosed material");
            if (tok.Is("{")) ++depth;
            if (tok.Is("}")) --depth;
            if (tok.Is("diffusemap") || tok.Is("qer_editorimage") || tok.Is("map")) {
                bool primary = tok.Is("diffusemap");
                tok.Next();
                if (!tok.Eof() && !tok.Is("}") && !tok.Is("{") && !tok.Is("(")) {
                    auto path = tok.Word();
                    if (path.size() && path.front() != '$' && path.front() != '_') {
                        if (primary && diffuse.empty()) diffuse = std::move(path);
                        else if (fallback.empty()) fallback = std::move(path);
                    }
                }
            } else tok.Next();
        }
        if (!diffuse.empty() || !fallback.empty()) result[name] = diffuse.empty() ? fallback : diffuse;
    }
    return result;
}

std::vector<MaterialDecl> ParseMaterialDecls(std::string_view text) {
    if (text.substr(0,3)=="\xef\xbb\xbf") text.remove_prefix(3);
    Tokens tok(text);
    std::vector<MaterialDecl> materials;
    while (!tok.Eof()) {
        MaterialDecl material;
        material.name=tok.Word();
        if (material.name=="material") material.name=tok.Word();
        if (!tok.Is("{")) tok.Fail("Expected a material block");
        const size_t start=tok.start+1;
        int depth=1;
        tok.Next();
        while (depth) {
            if (tok.Eof()) tok.Fail("Unclosed material");
            if (tok.Is("{")) ++depth;
            if (tok.Is("}") && --depth==0) {
                material.body=std::string(text.substr(start,tok.start-start));
                tok.Next();
                break;
            }
            if (depth==1) {
                const auto it=std::find_if(MaterialChannels.begin(),MaterialChannels.end(),[&](auto channel) {
                    return tok.Is(channel);
                });
                if (it!=MaterialChannels.end()) {
                    tok.Next();
                    if (!tok.Eof() && !tok.Is("{") && !tok.Is("}") && !tok.Is("(") && !tok.Is(")")) {
                        const auto begin=tok.start;
                        auto value=tok.Word();
                        if (tok.Take("(")) {
                            int brackets=1;
                            while (!tok.Eof() && brackets) {
                                if (tok.Is("(")) ++brackets;
                                if (tok.Is(")")) --brackets;
                                tok.Next();
                            }
                            if (brackets) tok.Fail("Unclosed image program");
                            value=std::string(text.substr(begin,tok.previousEnd-begin));
                        }
                        material.images[it-MaterialChannels.begin()]=std::move(value);
                    }
                    continue;
                }
            }
            tok.Next();
        }
        materials.push_back(std::move(material));
    }
    return materials;
}

std::string WriteMaterialDecl(const MaterialDecl& material) {
    if (material.name.empty() || material.name.find_first_of(" \"{}()\r\n\t")!=material.name.npos)
        throw std::runtime_error("Enter a single material path.");
    auto body=material.body;
    Tokens tok(body);
    std::vector<std::pair<size_t,size_t>> spans;
    int depth=0;
    while (!tok.Eof()) {
        if (tok.Is("{")) ++depth;
        if (tok.Is("}")) --depth;
        if (depth==0 && std::any_of(MaterialChannels.begin(),MaterialChannels.end(),[&](const char* name) {
            return tok.Is(name);
        })) {
            const auto begin=tok.start;
            tok.Next();
            if (!tok.Eof() && !tok.Is("{") && !tok.Is("}") && !tok.Is("(") && !tok.Is(")")) {
                tok.Word();
                // Image program expressions may follow the first token.
                if (tok.Take("(")) {
                    int brackets=1;
                    while (!tok.Eof() && brackets) {
                        if (tok.Is("(")) ++brackets;
                        if (tok.Is(")")) --brackets;
                        tok.Next();
                    }
                    if (brackets) tok.Fail("Unclosed image program");
                }
                spans.emplace_back(begin,tok.previousEnd);
                continue;
            }
            tok.Fail("Missing texture value");
        }
        tok.Next();
    }
    for (auto it=spans.rbegin();it!=spans.rend();++it) body.erase(it->first,it->second-it->first);
    std::string out=material.name+"\n{\n";
    for (size_t i=0;i<material.images.size();++i) if (!material.images[i].empty()) {
        if (material.images[i].find_first_of("\"{}\r\n")!=material.images[i].npos)
            throw std::runtime_error("A channel value contains unsupported characters.");
        out+="    "+std::string(MaterialChannels[i])+" "+material.images[i]+"\n";
    }
    return out+body+"\n}\n";
}

std::string BoxBrush(bool id4, Vec3 lo, Vec3 hi, const std::string& material) {
    std::ostringstream s;
    s.imbue(std::locale::classic());
    s << std::setprecision(9);
    if (id4) {
        s << "{\nbrushDef3\n{\n";
        const std::array<Vec3,6> n{{{1,0,0},{-1,0,0},{0,1,0},{0,-1,0},{0,0,1},{0,0,-1}}};
        const float d[] = {-hi.x,lo.x,-hi.y,lo.y,-hi.z,lo.z};
        for (size_t i = 0; i < n.size(); ++i)
            s << "( " << n[i].x << ' ' << n[i].y << ' ' << n[i].z << ' ' << d[i]
              << " ) ( ( 0.015625 0 0 ) ( 0 0.015625 0 ) ) \"" << material << "\" 0 0 0\n";
        s << "}\n}\n";
    } else {
        const Vec3 p[] = {{lo.x,lo.y,lo.z},{hi.x,lo.y,lo.z},{hi.x,hi.y,lo.z},{lo.x,hi.y,lo.z},
                          {lo.x,lo.y,hi.z},{hi.x,lo.y,hi.z},{hi.x,hi.y,hi.z},{lo.x,hi.y,hi.z}};
        const int faces[][3] = {{0,1,2},{4,7,6},{0,4,5},{1,5,6},{2,6,7},{3,7,4}};
        const std::string prefix = "textures/";
        s << "{\n";
        for (auto& face : faces) {
            for (int i : face) s << "( " << p[i].x << ' ' << p[i].y << ' ' << p[i].z << " ) ";
            s << (material.compare(0,prefix.size(),prefix)==0 ? material.substr(prefix.size()) : material)
              << " 0 0 0 1 1 0 0 0\n";
        }
        s << "}\n";
    }
    return s.str();
}
}
