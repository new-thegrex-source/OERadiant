#include "EditorScene.h"
#include <algorithm>
#include <cmath>
#include <iomanip>
#include <limits>
#include <locale>
#include <sstream>
#include <stdexcept>

namespace oeedit {
namespace {
void Setup(std::ostringstream& out) {
    out.imbue(std::locale::classic());
    out<<std::setprecision(9);
}
std::string Coordinates(Vec3 p) {
    std::ostringstream out;
    Setup(out);
    out<<p.x<<' '<<p.y<<' '<<p.z;
    return out.str();
}
std::string Quoted(const std::string& input) {
    std::string out="\"";
    for (auto ch : input) {
        if (ch=='\n' || ch=='\r' || ch=='\0') throw std::runtime_error("Entity keys and values must be single lines.");
        if (ch=='"' || ch=='\\') out+='\\';
        out+=ch;
    }
    return out+'"';
}
struct HullPlane {
    Vec3 normal, a, b, c;
    float distance;
    std::string material;
};
std::string PlaneBrush(bool id4,const std::vector<HullPlane>& planes) {
    std::ostringstream out;
    Setup(out);
    out<<(id4 ? "{\nbrushDef3\n{\n" : "{\n");
    for (const auto& plane : planes) {
        if (id4)
            out<<"( "<<Coordinates(plane.normal)<<' '<<-plane.distance
               <<" ) ( ( 0.015625 0 0 ) ( 0 0.015625 0 ) ) "<<Quoted(plane.material)<<" 0 0 0\n";
        else {
            auto material=plane.material;
            if (material.rfind("textures/",0)==0) material.erase(0,9);
            out<<"( "<<Coordinates(plane.a)<<" ) ( "<<Coordinates(plane.c)<<" ) ( "
               <<Coordinates(plane.b)<<" ) "<<Quoted(material)<<" 0 0 0 1 1 0 0 0\n";
        }
    }
    return out.str()+(id4 ? "}\n}\n" : "}\n");
}
std::vector<HullPlane> ConvexHull(const std::vector<Vec3>& points) {
    constexpr float epsilon=0.025f;
    if (points.size()>64) throw std::runtime_error("Vertex editing supports up to 64 corners per convex brush.");
    std::vector<HullPlane> planes;
    for (size_t i=0;i<points.size();++i) for (size_t j=i+1;j<points.size();++j) for (size_t k=j+1;k<points.size();++k) {
        const Vec3 a=points[i];
        auto b=points[j],c=points[k];
        auto n=Unit(Cross(b-a,c-a));
        if (Dot(n,n)<0.5f) continue;
        float lo=0,hi=0;
        for (const auto p:points) {
            const auto distance=Dot(n,p-a);
            lo=std::min(lo,distance);
            hi=std::max(hi,distance);
            if (lo<-epsilon && hi>epsilon) break;
        }
        if ((lo<-epsilon && hi>epsilon) || (lo>=-epsilon && hi<=epsilon)) continue;
        if (hi>epsilon) { n=n*(-1); std::swap(b,c); }
        const auto d=Dot(n,a);
        if (std::any_of(planes.begin(),planes.end(),[&](const auto& plane) {
            return Dot(plane.normal,n)>0.99998f && std::abs(plane.distance-d)<epsilon;
        })) continue;
        planes.push_back({n,a,b,c,d,{}});
    }
    if (planes.size()<4 || planes.size()>128) throw std::runtime_error("The new brush would have invalid volume.");
    return planes;
}

struct Change { size_t begin,end; std::string bytes; };

std::string Apply(std::string text,std::vector<Change> changes) {
    std::sort(changes.begin(),changes.end(),[](const Change& a,const Change& b) { return a.begin>b.begin; });
    size_t end=text.size();
    for (const auto& change:changes) {
        if (change.begin>change.end || change.end>end) throw std::runtime_error("The map changed. Reload the selection.");
        text.replace(change.begin,change.end-change.begin,change.bytes);
        end=change.begin;
    }
    return text;
}

std::string TranslatedPlane(const MapShape::Face& face,Vec3 delta) {
    std::ostringstream out;
    Setup(out);
    if (face.equation)
        out<<"( "<<Coordinates(face.normal)<<' '<<face.constant-Dot(face.normal,delta)<<" )";
    else for (size_t i=0;i<face.definingPoints.size();++i) {
        if (i) out<<' ';
        out<<"( "<<Coordinates(face.definingPoints[i]+delta)<<" )";
    }
    return out.str();
}

std::vector<Change> TranslateShape(const MapShape& shape,Vec3 delta) {
    std::vector<Change> edits;
    for (const auto& face:shape.faces)
        edits.push_back({face.begin,face.end,TranslatedPlane(face,delta)});
    for (const auto& control:shape.controls)
        edits.push_back({control.begin,control.end,Coordinates(control.value+delta)});
    return edits;
}

std::string NewSide(const MapShape::Face& format,Plane plane,std::string material) {
    std::ostringstream out;
    Setup(out);
    if (format.equation)
        out<<"( "<<Coordinates(plane.normal)<<' '<<-plane.distance<<" ) ";
    else {
        const auto a=plane.normal*plane.distance;
        const auto across=Unit(Cross(std::abs(plane.normal.z)<0.9f ? Vec3{0,0,1} : Vec3{0,1,0},plane.normal));
        const auto up=Cross(plane.normal,across);
        out<<"( "<<Coordinates(a)<<" ) ( "<<Coordinates(a+up*64)<<" ) ( "<<Coordinates(a+across*64)<<" ) ";
    }
    if (format.matrix) out<<"( ( 0.015625 0 0 ) ( 0 0.015625 0 ) ) "<<Quoted(material)<<" 0 0 0\n";
    else {
        if (material.rfind("textures/",0)==0) material.erase(0,9);
        out<<Quoted(material)<<" 0 0 0 1 1 0 0 0\n";
    }
    return out.str();
}
}

Vec3 GridAxes(Projection view,Vec3 p) {
    if (view==Projection::XZ) return {p.x,p.z,p.y};
    if (view==Projection::YZ) return {p.y,p.z,p.x};
    return p;
}
Vec3 WorldAxes(Projection view,Vec3 p) {
    if (view==Projection::XZ) return {p.x,p.z,p.y};
    if (view==Projection::YZ) return {p.z,p.x,p.y};
    return p;
}
Vec3 Rotation::Vector(Vec3 value) const {
    const auto p=GridAxes(view,value);
    constexpr float radians=0.017453292519943f;
    float s=std::sin(degrees*radians),c=std::cos(degrees*radians);
    if (std::fmod(degrees,90.f)==0) { s=std::round(s); c=std::round(c); }
    return WorldAxes(view,{p.x*c-p.y*s,p.x*s+p.y*c,p.z});
}

std::string EntitySource(const Entity& keys) {
    std::string text;
    for (const auto& [key,value]:keys) text+=Quoted(key)+" "+Quoted(value)+"\n";
    return text;
}

std::string ReplaceEntityKeys(std::string text,const MapEntity& location,const Entity& keys) {
    for (auto it=location.keys.rbegin();it!=location.keys.rend();++it)
        text.erase(it->first,it->second-it->first);
    text.insert(location.begin+1,"\n"+EntitySource(keys));
    return text;
}

const PlacedObject* FindObject(const Scene& scene,std::pair<bool,size_t> id) {
    const auto [native,index]=id;
    if (native) return index<scene.nativeObjects.size() ? &scene.nativeObjects[index] : nullptr;
    const auto it=std::find_if(scene.objects.begin(),scene.objects.end(),
        [index](const PlacedObject& object) { return object.entity==index; });
    return it==scene.objects.end() ? nullptr : &*it;
}

Vec3 ObjectMoveDelta(const PlacedObject& object,Vec3 delta) {
    if (!object.rawSprite) return object.entity==size_t(-1) ? Vec3{} : delta;
    return {std::round(delta.x/8)*8,std::round(delta.y/8)*8,object.packedSprite && object.standing ? 0.f : delta.z};
}

VertexSelection SelectedCorners(const Scene& scene,const VertexSelection& vertices,const VertexSelection& edges,EditMode mode) {
    if (mode!=EditMode::Edges) return vertices;
    VertexSelection corners;
    for (const auto& [shape,edge]:edges) {
        const auto [a,b]=scene.shapes[shape].edges[edge];
        corners.emplace(shape,a);
        corners.emplace(shape,b);
    }
    return corners;
}

Vec3 SelectionCenter(const Scene& scene,const ShapeSelection& selected,const VertexSelection& vertices,
                     const ObjectSelection& objects) {
    Vec3 lo{1e8f,1e8f,1e8f},hi{-1e8f,-1e8f,-1e8f};
    bool any=false;
    const auto add=[&](Vec3 p) {
        lo={std::min(p.x,lo.x),std::min(p.y,lo.y),std::min(p.z,lo.z)};
        hi={std::max(p.x,hi.x),std::max(p.y,hi.y),std::max(p.z,hi.z)};
        any=true;
    };
    if (!vertices.empty()) {
        for (const auto& [shape,vertex]:vertices) {
            if (shape<scene.shapes.size() && vertex<scene.shapes[shape].handles.size())
                add(scene.shapes[shape].handles[vertex]);
        }
    } else for (auto index:selected) {
        if (index<scene.shapes.size()) for (auto point:scene.shapes[index].points) add(point);
    }
    if (vertices.empty()) for (auto id:objects) if (const auto* object=FindObject(scene,id))
        add(object->origin+Vec3{0,0,(object->height>0 ? object->height : 64)*0.5f});
    return any ? (lo+hi)*0.5f : Vec3{};
}

std::string ModifyShapes(std::string text,const Scene& scene,const ShapeSelection& selected,
                         const VertexSelection& vertices,Vec3 delta,bool remove) {
    std::vector<Change> changes;
    for (auto index:selected) {
        if (index>=scene.shapes.size()) continue;
        const auto& shape=scene.shapes[index];
        if (remove && vertices.empty()) {
            changes.push_back({shape.begin,shape.end,{}});
            continue;
        }
        if (!shape.controls.empty()) {
            if (remove) continue;
            for (size_t i=0;i<shape.controls.size();++i) {
                if (!vertices.empty() && !vertices.count({index,i})) continue;
                const auto& control=shape.controls[i];
                changes.push_back({control.begin,control.end,Coordinates(control.value+delta)});
            }
        } else if (vertices.empty()) {
            for (const auto& face:shape.faces) {
                changes.push_back({face.begin,face.end,TranslatedPlane(face,delta)});
            }
        } else if (vertices.lower_bound({index,0})!=vertices.end() &&
                   vertices.lower_bound({index,0})->first==index) {
            std::vector<Vec3> points;
            for (size_t i=0;i<shape.handles.size();++i) {
                const bool picked=vertices.count({index,i})!=0;
                if (!remove || !picked)
                    points.push_back(shape.handles[i]-shape.offset+(picked ? delta : Vec3{}));
            }
            auto hull=ConvexHull(points);
            std::ostringstream replacement;
            Setup(replacement);
            replacement<<std::string_view(text).substr(shape.begin,shape.faces.front().begin-shape.begin);
            for (const auto& plane:hull) {
                auto best=std::max_element(shape.faces.begin(),shape.faces.end(),[&](const auto& a,const auto& b) {
                    const auto score=[&](const auto& f) {
                        return Dot(plane.normal,f.normal)-0.00001f*std::abs(plane.distance+f.constant);
                    };
                    return score(a)<score(b);
                });
                if (best->equation)
                    replacement<<"( "<<Coordinates(plane.normal)<<' '<<-plane.distance<<" )";
                else replacement<<"( "<<Coordinates(plane.a)<<" ) ( "<<Coordinates(plane.c)
                                <<" ) ( "<<Coordinates(plane.b)<<" )";
                replacement<<std::string_view(text).substr(best->end,best->finish-best->end)<<'\n';
            }
            const auto end=shape.faces.back().finish;
            replacement<<std::string_view(text).substr(end,shape.end-end);
            changes.push_back({shape.begin,shape.end,replacement.str()});
        }
    }
    return Apply(std::move(text),std::move(changes));
}

void ExpandCoincidentFaces(const Scene& scene,const ShapeSelection& selected,FaceSelection& faces) {
    std::vector<Plane> planes;
    for (const auto& [index,indices]:faces) {
        const auto& shape=scene.shapes[index];
        for (auto i:indices) {
            const auto& face=shape.faces[i];
            planes.push_back({face.normal,-face.constant+Dot(face.normal,shape.offset)});
        }
    }
    for (auto index:selected) {
        const auto& shape=scene.shapes[index];
        if (!shape.brush) continue;
        for (size_t i=0;i<shape.faces.size();++i) {
            const auto& face=shape.faces[i];
            if (face.winding.empty()) continue;
            const float distance=-face.constant+Dot(face.normal,shape.offset);
            if (std::any_of(planes.begin(),planes.end(),[&](const Plane& p) {
                const float dir=Dot(face.normal,p.normal);
                return std::abs(dir)>0.9999f && std::abs(distance-(dir<0 ? -p.distance : p.distance))<0.02f;
            })) faces[index].insert(i);
        }
    }
}

BrushResize PreviewResize(const Scene& scene,const FaceSelection& faces,Vec3 delta,float snap) {
    if (faces.empty() || Dot(delta,delta)==0) return {};
    const auto build=[&](Vec3 move,BrushWindings& preview) {
        preview.clear();
        for (const auto& [index,indices]:faces) {
            const auto& shape=scene.shapes[index];
            auto planes=shape.faces;
            for (auto i:indices) planes[i].constant-=Dot(planes[i].normal,move);
            auto& border=preview[index];
            double volume=0;
            const auto origin=shape.handles.front()-shape.offset;
            for (size_t i=0;i<planes.size();++i) {
                bool unbounded;
                auto winding=BrushWinding(planes,i,&unbounded);
                if (unbounded || (winding.empty() && indices.count(i))) return false;
                if (!winding.empty()) for (size_t j=1;j+1<winding.size();++j)
                    volume+=Dot(winding.front()-origin,Cross(winding[j]-origin,winding[j+1]-origin));
                border.push_back(std::move(winding));
            }
            if (std::abs(volume)<0.006) return false;
        }
        return true;
    };
    BrushResize resize{delta,{}};
    if (build(delta,resize.windings)) return resize;

    // Stop at the last grid step before a face collapses or crosses its opposite.
    const int steps=std::max(1,int(std::lround(std::max({std::abs(delta.x),std::abs(delta.y),std::abs(delta.z)})/snap)));
    const auto at=[&](int step) {
        const auto d=delta*(float(step)/steps);
        return Vec3{std::round(d.x/snap)*snap,std::round(d.y/snap)*snap,std::round(d.z/snap)*snap};
    };
    int lo=0,hi=steps;
    while (hi-lo>1) {
        const int m=lo+(hi-lo)/2;
        if (build(at(m),resize.windings)) lo=m;
        else hi=m;
    }
    if (!lo) return {};
    resize.delta=at(lo);
    if (!build(resize.delta,resize.windings)) return {};
    return resize;
}

std::string ResizeBrushes(std::string text,const Scene& scene,const FaceSelection& faces,Vec3 delta) {
    std::vector<Change> edits;
    for (const auto& [index,indices]:faces) for (auto i:indices) {
        const auto& face=scene.shapes[index].faces[i];
        const auto move=face.normal*Dot(face.normal,delta);
        if (Dot(move,move)>0) edits.push_back({face.begin,face.end,TranslatedPlane(face,move)});
    }
    return Apply(std::move(text),std::move(edits));
}
std::string ApplyMaterial(std::string text,const Scene& scene,const ShapeSelection& selected,std::string material,
                          const FaceSelection& faces) {
    if (!scene.id4 && material.rfind("textures/",0)==0) material.erase(0,9);
    const auto quoted=Quoted(material);
    std::vector<Change> edits;
    for (const auto& [shape,indices]:faces) for (const auto index:indices) {
        const auto& face=scene.shapes.at(shape).faces.at(index);
        if (face.material!=material) edits.push_back({face.materialBegin,face.materialEnd,quoted});
    }
    for (const auto index:selected) {
        const auto& shape=scene.shapes[index];
        for (const auto& face:shape.faces)
            if (face.material!=material) edits.push_back({face.materialBegin,face.materialEnd,quoted});
        if (shape.materialBegin<shape.materialEnd)
            edits.push_back({shape.materialBegin,shape.materialEnd,quoted});
    }
    return Apply(std::move(text),std::move(edits));
}

std::map<size_t,Scene> PreviewShapes(const Scene& scene,const ShapeSelection& selected,
                                   const VertexSelection& vertices,const FaceSelection& faces,Vec3 delta) {
    std::map<size_t,Scene> previews;
    if (Dot(delta,delta)==0) return previews;
    const bool translate=vertices.empty() && faces.empty();
    for (const auto index:selected) {
        VertexSelection localVertices;
        for (auto it=vertices.lower_bound({index,0});it!=vertices.end() && it->first==index;++it)
            localVertices.emplace(0,it->second);
        const auto resize=faces.find(index);
        if (!translate && localVertices.empty() && resize==faces.end()) continue;
        Scene local;
        local.shapes.push_back(scene.shapes[index]);
        auto& shape=local.shapes.front();
        const auto begin=shape.begin;
        shape.end-=begin;
        shape.begin=0;
        for (auto& face:shape.faces) {
            face.begin-=begin;
            face.end-=begin;
            face.finish-=begin;
        }
        for (auto& control:shape.controls) {
            control.begin-=begin;
            control.end-=begin;
        }
        auto edited=resize==faces.end() ? ModifyShapes(shape.source,local,{0},localVertices,delta,false)
            : ResizeBrushes(shape.source,local,{{0,resize->second}},delta);
        const auto header=scene.id4 ? "Version 2\n{\n" : "{\n";
        auto preview=ParseMap(header+std::string("\"classname\" \"worldspawn\"\n")+edited+"\n}\n");
        if (preview.shapes.empty()) throw std::runtime_error("The new brush would have invalid volume.");
        previews.emplace(index,std::move(preview));
    }
    return previews;
}

std::string DuplicateShapes(std::string text,const Scene& scene,const ShapeSelection& selected,
                            Vec3 offset,ShapeSelection& result) {
    std::vector<Change> edits;
    size_t added=0;
    for (auto index:selected) {
        const auto& shape=scene.shapes[index];
        auto local=TranslateShape(shape,offset);
        for (auto& edit:local) { edit.begin-=shape.begin; edit.end-=shape.begin; }
        edits.push_back({shape.end,shape.end,"\n"+Apply(text.substr(shape.begin,shape.end-shape.begin),std::move(local))+"\n"});
        result.insert(index+(++added));
    }
    return Apply(std::move(text),std::move(edits));
}

static std::string TransformBrushFaces(std::string text,const Scene& scene,const ShapeSelection& selected,
                                       const Rotation& rotation,bool mirror) {
    const auto vector=[&](Vec3 v) {
        if (!mirror) return rotation.Vector(v);
        const auto p=GridAxes(rotation.view,v);
        return WorldAxes(rotation.view,{-p.x,p.y,p.z});
    };
    std::vector<Change> changes;
    for (auto index:selected) {
        const auto& shape=scene.shapes[index];
        const auto center=rotation.pivot-shape.offset;
        const auto point=[&](Vec3 p) { return center+vector(p-center); };
        if (shape.nativePolygon && rotation.view==Projection::XY && !mirror) {
            for (const auto& control:shape.controls) {
                auto position=point(control.value);
                position.x=8*std::floor(position.x/8+0.5f);
                position.y=8*std::floor(position.y/8+0.5f);
                changes.push_back({control.begin,control.end,Coordinates(position)});
            }
            continue;
        }
        if (shape.nativeWall && !mirror && rotation.view==Projection::XY) {
            const auto start=shape.controls.front().value;
            const auto end=shape.controls.back().value;
            const Vec3 span{end.x-start.x,end.y-start.y,0};
            const float lengthSquared=Dot(span,span);
            if (!lengthSquared) continue;
            const auto snap=[](Vec3 p) {
                return Vec3{8*std::floor(p.x/8+0.5f),8*std::floor(p.y/8+0.5f),p.z};
            };
            const auto first=snap(point(start)),last=snap(point(end));
            if (first.x==last.x && first.y==last.y)
                throw std::runtime_error("The wall would collapse on the 8-unit grid. Use a different angle.");
            for (const auto& control:shape.controls) {
                const float fraction=Dot(control.value-start,span)/lengthSquared;
                auto position=first+(last-first)*fraction;
                position.z=control.value.z;
                changes.push_back({control.begin,control.end,Coordinates(position)});
            }
            continue;
        }
        if (!shape.brush) continue;
        for (const auto& face:shape.faces) {
            std::ostringstream out;
            Setup(out);
            if (face.equation) {
                const auto normal=vector(face.normal);
                out<<"( "<<Coordinates(normal)<<' '<<-Dot(normal,point(face.normal*(-face.constant)))<<" )";
            } else {
                const auto& p=face.definingPoints;
                out<<"( "<<Coordinates(point(p[0]))<<" ) ( "<<Coordinates(point(p[mirror ? 2 : 1]))
                   <<" ) ( "<<Coordinates(point(p[mirror ? 1 : 2]))<<" )";
            }
            changes.push_back({face.begin,face.end,out.str()});
        }
    }
    return Apply(std::move(text),std::move(changes));
}

std::string TransformBrushes(std::string text,const Scene& scene,const ShapeSelection& selected,
                             Projection view,bool mirror,int turns) {
    return TransformBrushFaces(std::move(text),scene,selected,{view,SelectionCenter(scene,selected,{}),90.f*turns},mirror);
}

std::string RotateBrushes(std::string text,const Scene& scene,const ShapeSelection& selected,const Rotation& rotation) {
    return TransformBrushFaces(std::move(text),scene,selected,rotation,false);
}

std::string ClipBrushes(std::string text,const Scene& scene,const ShapeSelection& selected,
                        Plane clip,bool split,const std::string& material,ShapeSelection& result) {
    std::vector<Change> edits;
    ptrdiff_t shift=0;
    for (auto index:selected) {
        const auto& shape=scene.shapes[index];
        const auto position=size_t(ptrdiff_t(index)+shift);
        bool outside=false,inside=false;
        for (const auto p:shape.handles) {
            const float d=Dot(p,clip.normal)-clip.distance;
            outside|=d>0.01f;
            inside|=d<-0.01f;
        }
        if (!shape.brush || !outside || (split && !inside)) { result.insert(position); continue; }
        if (!inside) {
            edits.push_back({shape.begin,shape.end,{}});
            --shift;
            continue;
        }
        const auto clipped=[&](float sign) {
            auto sides=shape.faces;
            Plane local{clip.normal*sign,(clip.distance-Dot(clip.normal,shape.offset))*sign};
            MapShape::Face face;
            face.normal=local.normal;
            face.constant=-local.distance;
            sides.push_back(face);
            if (BrushWinding(sides,sides.size()-1).empty())
                throw std::runtime_error("The clipping plane must cross the brush.");
            std::vector<Change> changes;
            for (size_t i=0;i<shape.faces.size();++i) {
                if (BrushWinding(sides,i).empty())
                    changes.push_back({sides[i].begin-shape.begin,sides[i].finish-shape.begin,{}});
            }
            const auto at=shape.faces.back().finish-shape.begin;
            // Insert after removing any redundant side at the end of the source brush.
            changes.push_back({at,at,"\n"+NewSide(shape.faces.back(),local,material)});
            return Apply(text.substr(shape.begin,shape.end-shape.begin),std::move(changes));
        };
        auto replacement=clipped(1);
        result.insert(position);
        if (split) {
            replacement+='\n'+clipped(-1);
            result.insert(position+1);
            ++shift;
        }
        edits.push_back({shape.begin,shape.end,std::move(replacement)});
    }
    return Apply(std::move(text),std::move(edits));
}

std::string MakePrimitive(Primitive kind,bool id4,Vec3 lo,Vec3 hi,const std::string& material,Projection view) {
    constexpr float tau=6.28318530718f;
    if (kind==Primitive::Box) return BoxBrush(id4,lo,hi,material);
    const auto center=(lo+hi)*0.5f, radius=(hi-lo)*0.5f;
    if (kind==Primitive::Cylinder) {
        constexpr int sides=12;
        std::vector<Vec3> points;
        const auto c=GridAxes(view,center),r=GridAxes(view,radius);
        for (int side=0;side<sides;++side) {
            const auto theta=tau*side/sides;
            for (float depth:{c.z-r.z,c.z+r.z})
                points.push_back(WorldAxes(view,{c.x+r.x*std::cos(theta),c.y+r.y*std::sin(theta),depth}));
        }
        auto planes=ConvexHull(points);
        for (auto& p:planes) p.material=material;
        return PlaneBrush(id4,planes);
    }
    const int width=kind==Primitive::Sphere ? 9 : 5, height=5;
    std::ostringstream out;
    Setup(out);
    out<<"{\npatchDef2\n{\n"<<Quoted(material)<<"\n( "<<width<<' '<<height<<" 0 0 0 )\n(\n";
    const int outer=id4 ? width : height,inner=id4 ? height : width;
    const float u[]={1,1,0,-1,-1,-1,0,1,1},v[]={0,1,1,1,0,-1,-1,-1,0};
    const float rings[]={0,1,1,1,0},z[]={-1,-1,0,1,1};
    for (int i=0;i<outer;++i) {
        out<<"( ";
        for (int j=0;j<inner;++j) {
            const int x=id4 ? i : j,y=id4 ? j : i;
            float s=float(x)/(width-1),t=float(y)/(height-1);
            const Vec3 p=kind==Primitive::Sphere
                ? center+Vec3{radius.x*rings[y]*u[x],radius.y*rings[y]*v[x],radius.z*z[y]}
                : WorldAxes(view,GridAxes(view,lo)+Vec3{GridAxes(view,hi-lo).x*s,GridAxes(view,hi-lo).y*t,0});
            out<<"( "<<Coordinates(p)<<' '<<s<<' '<<t<<" ) ";
        }
        out<<")\n";
    }
    out<<")\n}\n}\n";
    return out.str();
}
}
