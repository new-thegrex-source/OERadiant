#include "EditorGrid.h"
#include <windowsx.h>
#include <algorithm>
#include <climits>
#include <cmath>

namespace oeedit {
namespace {
constexpr wchar_t ClassName[]=L"OEEditorGrid";
constexpr size_t Nothing=static_cast<size_t>(-1);
constexpr Vec3 Basis[]={{1,0,0},{0,1,0},{0,0,1}};
const POINT Arrows[3][3]={{{56,0},{0,-56},{-33,-33}},{{56,0},{-33,-33},{0,-56}},{{-33,-33},{56,0},{0,-56}}};
const COLORREF Colors[]={RGB(205,49,39),RGB(30,138,51),RGB(42,98,216)};
float Dist(POINT p,POINT a,POINT b) {
    const float x=float(b.x-a.x),y=float(b.y-a.y),len=x*x+y*y;
    const float f=len>0 ? std::clamp(((p.x-a.x)*x+(p.y-a.y)*y)/len,0.f,1.f) : 0;
    const float dx=p.x-a.x-x*f,dy=p.y-a.y-y*f;
    return dx*dx+dy*dy;
}
}
bool Grid::Create(HINSTANCE instance, HWND parent) {
    WNDCLASSW wc{};
    wc.lpfnWndProc=Proc;
    wc.hInstance=instance;
    wc.hCursor=LoadCursor(nullptr,IDC_CROSS);
    wc.lpszClassName=ClassName;
    if (!RegisterClassW(&wc)) return false;
    window=CreateWindowExW(WS_EX_CLIENTEDGE,ClassName,L"",WS_CHILD | WS_VISIBLE | WS_TABSTOP,
        0,0,1,1,parent,nullptr,instance,this);
    if (!window) UnregisterClassW(ClassName,instance);
    return window!=nullptr;
}
void Grid::Destroy() {
    if (!window) return;
    auto instance=reinterpret_cast<HINSTANCE>(GetWindowLongPtrW(window,GWLP_HINSTANCE));
    DestroyWindow(window);
    window=nullptr;
    UnregisterClassW(ClassName,instance);
}
void Grid::SetSelection(const ShapeSelection& selected,const ObjectSelection& objects,
                        const VertexSelection& points,const VertexSelection& chosenEdges,EditMode tool) {
    if (mode==EditMode::Clip && tool!=mode) clipPoints.clear();
    selection=selected;
    this->objects=objects;
    vertices=points;
    edges=chosenEdges;
    mode=tool;
    InvalidateRect(window,nullptr,FALSE);
}
void Grid::SetDragPreview(Vec3 offset,bool component,bool resizing,const std::map<size_t,Scene>& geometry) {
    movePreview=offset;
    vertexPreview=component;
    resizePreview=resizing;
    meshes=&geometry;
    InvalidateRect(window,nullptr,FALSE);
}
void Grid::SetRotation(Projection plane,const std::optional<Rotation>& preview,bool wall) {
    rotatePlane=plane;
    rotation=preview;
    rotateWall=wall;
    InvalidateRect(window,nullptr,FALSE);
}
void Grid::SetCollisionOverlay(std::optional<CollisionOverlay> data) {
    collision=std::move(data);
    InvalidateRect(window,nullptr,FALSE);
}
void Grid::SetScene(const Scene& value,bool reset) {
    scene=&value;
    layers.assign(value.shapes.size(),Layer::Geometry);
    const float eye=value.hasSpawn ? value.spawn.z+value.eyeHeight : value.eyeHeight;
    for (size_t i=0;i<value.shapes.size();++i) {
        const auto& shape=value.shapes[i];
        if (shape.nativeFlat || shape.points.empty() || shape.entity>=value.entities.size()) continue;
        const auto& entity=value.entities[shape.entity];
        const auto type=entity.find("classname");
        if (type==entity.end() || type->second!="worldspawn") continue;
        Vec3 low=shape.points.front(),high=low;
        for (auto p:shape.points) {
            low={std::min(low.x,p.x),std::min(low.y,p.y),std::min(low.z,p.z)};
            high={std::max(high.x,p.x),std::max(high.y,p.y),std::max(high.z,p.z)};
        }
        const float thickness=high.z-low.z;
        if (thickness<0.02f || (shape.brush && thickness<=16 && thickness*2<=std::min(high.x-low.x,high.y-low.y)))
            layers[i]=(low.z+high.z)*0.5f>eye ? Layer::Ceiling : Layer::Floor;
    }
    lastPicks.clear();
    if (reset) clipPoints.clear();
    if (reset) {
        Vec3 lo{1e8f,1e8f,1e8f},hi{-1e8f,-1e8f,-1e8f};
        for (const auto& [material,vertices] : scene->surfaces) for (const auto& v : vertices) {
            lo={std::min(lo.x,v.p.x),std::min(lo.y,v.p.y),std::min(lo.z,v.p.z)};
            hi={std::max(hi.x,v.p.x),std::max(hi.y,v.p.y),std::max(hi.z,v.p.z)};
        }
        RECT r{};
        GetClientRect(window,&r);
        center=(hi+lo)*0.5f;
        const auto bounds=Axes(hi-lo);
        scale=std::clamp(std::min(r.right/std::max(bounds.x+64,256.f),
            r.bottom/std::max(bounds.y+64,256.f)),0.08f,2.f);
    }
    InvalidateRect(window,nullptr,FALSE);
}
bool Grid::Visible(size_t shape) const {
    return !scene->shapes.at(shape).nativeFlat &&
        (layers.at(shape)==Layer::Geometry || (layers[shape]==Layer::Floor ? showFloor : showCeiling));
}
bool Grid::ToggleLayer(bool ceiling) {
    CancelGesture();
    bool& visible=ceiling ? showCeiling : showFloor;
    visible=!visible;
    lastPicks.clear();
    InvalidateRect(window,nullptr,FALSE);
    return visible;
}
Vec3 Grid::Axes(Vec3 p) const {
    return GridAxes(view,p);
}
Vec3 Grid::FromAxes(Vec3 p) const {
    return WorldAxes(view,p);
}
void Grid::SetProjection(Projection value) {
    if (view!=value) {
        CancelGesture();
        ResetClip();
        lastPicks.clear();
        view=value;
    }
    InvalidateRect(window,nullptr,FALSE);
}
bool Grid::CancelGesture() {
    if (GetCapture()!=window) return false;
    ReleaseCapture();
    return true;
}
void Grid::ResetClip() {
    clipPoints.clear();
    SendMessageW(GetParent(window),ClipPlaneChanged,0,0);
    InvalidateRect(window,nullptr,FALSE);
}
void Grid::FlipClip() {
    if (clipPoints.size()!=2) return;
    std::swap(clipPoints.front(),clipPoints.back());
    ReportClipPlane();
}
Vec3 Grid::Location(POINT p) const {
    RECT r{};
    GetClientRect(window,&r);
    const auto c=Axes(center);
    return FromAxes({c.x+(p.x-r.right*0.5f)/scale,c.y-(p.y-r.bottom*0.5f)/scale,c.z});
}
POINT Grid::Screen(Vec3 p) const {
    RECT r{};
    GetClientRect(window,&r);
    p=Axes(p-center);
    return {LONG(std::clamp(r.right*0.5f+p.x*scale,-1e8f,1e8f)),
        LONG(std::clamp(r.bottom*0.5f-p.y*scale,-1e8f,1e8f))};
}
Vec3 Grid::Delta(POINT point) const {
    const auto round=[&](float x) { return std::round(x/snap)*snap; };
    if (dragAxis>=0) {
        auto a=Arrows[int(view)][dragAxis];
        const auto length=std::sqrt(float(a.x*a.x+a.y*a.y));
        return Basis[dragAxis]*round(((point.x-dragStart.x)*a.x+(point.y-dragStart.y)*a.y)/(length*scale));
    }
    return FromAxes({round((point.x-dragStart.x)/scale),round((dragStart.y-point.y)/scale),0});
}
size_t Grid::PickShape(POINT p,bool cycle) {
    if (!scene) return Nothing;
    struct Hit { size_t index; float edge,depth; };
    std::vector<Hit> hits;
    const auto cross=[](POINT u,POINT v,POINT p) {
        return double(v.x-u.x)*(p.y-u.y)-double(v.y-u.y)*(p.x-u.x);
    };
    for (size_t index=0;index<scene->shapes.size();++index) {
        if (!Visible(index)) continue;
        const auto& shape=scene->shapes[index];
        const auto& v=shape.points;
        float edge=64.f,depth=-1e8f;
        bool interior=false;
        for (size_t i=0;i+2<v.size();i+=3) {
            const POINT a=Screen(v[i]),b=Screen(v[i+1]),c=Screen(v[i+2]);
            if (cross(a,b,c)!=0) {
                const auto x=cross(a,b,p),y=cross(b,c,p),z=cross(c,a,p);
                interior|=(x>=0 && y>=0 && z>=0) || (x<=0 && y<=0 && z<=0);
            }
            if (shape.faces.empty())
                edge=std::min({edge,Dist(p,a,b),Dist(p,b,c),Dist(p,c,a)});
            depth=std::max(depth,Axes(v[i]).z);
        }
        for (const auto& face:shape.faces) for (size_t i=0;i<face.winding.size();++i) {
            edge=std::min(edge,Dist(p,Screen(face.winding[i]+shape.offset),
                                   Screen(face.winding[(i+1)%face.winding.size()]+shape.offset)));
        }
        if (edge<64.f || interior) hits.push_back({index,edge,depth});
    }
    std::stable_sort(hits.begin(),hits.end(),[](const Hit& a,const Hit& b) {
        return a.edge==b.edge ? a.depth>b.depth : a.edge<b.edge;
    });
    if (hits.empty()) { if (cycle) lastPicks.clear(); return Nothing; }
    if (!cycle) return hits.front().index;
    std::vector<size_t> picks;
    for (const auto& hit:hits) picks.push_back(hit.index);
    cycleIndex=Dist(clickAt,p,p)<=16 && picks==lastPicks ? (cycleIndex+1)%picks.size() : 0;
    clickAt=p;
    lastPicks=std::move(picks);
    return lastPicks[cycleIndex];
}

bool Grid::PickObject(POINT p,std::pair<bool,size_t>& hit) const {
    if (!scene) return false;
    float best=100.f;
    bool found=false;
    for (const bool native:{false,true}) {
        const auto& list=native ? scene->nativeObjects : scene->objects;
        for (size_t i=0;i<list.size();++i) {
            const auto& object=list[i];
            const auto point=Screen(object.origin);
            float distance=Dist(p,point,point);
            if (object.door) {
                const auto half=object.width*0.5f;
                const Vec3 a=object.angle%180 ? Vec3{0,half,0} : Vec3{half,0,0};
                distance=std::min(distance,Dist(p,Screen(object.origin-a),Screen(object.origin+a)));
            }
            if (distance>=best) continue;
            best=distance;
            hit={native,native ? i : object.entity};
            found=true;
        }
    }
    return found;
}
void Grid::PickAt(POINT p,bool add) {
    std::pair<bool,size_t> object;
    if (PickObject(p,object))
        SendMessageW(GetParent(window),ObjectPicked,add,reinterpret_cast<LPARAM>(&object));
    else SendMessageW(GetParent(window),ShapeSelected,PickShape(p,true),add);
}

FaceSelection Grid::PickResize(POINT p,bool direct) const {
    FaceSelection faces;
    const auto cursor=Axes(Location(p));
    float best=24.f*24.f;
    size_t nearest=Nothing;
    for (const auto index:selection) {
        if (!Visible(index)) continue;
        const auto& shape=scene->shapes[index];
        if (!shape.brush) continue;
        std::set<size_t> candidates;
        float closest=24.f*24.f;
        for (size_t i=0;i<shape.faces.size();++i) {
            const auto& face=shape.faces[i];
            if (face.winding.empty()) continue;
            const auto normal=Axes(face.normal);
            if (std::abs(normal.z)>0.98f) continue;
            const auto center=Axes(face.winding.front()+shape.offset);
            float hidden=0;
            float distance=24.f*24.f;
            for (size_t j=0;j<face.winding.size();++j) {
                const auto a=face.winding[j]+shape.offset,b=face.winding[(j+1)%face.winding.size()]+shape.offset;
                distance=std::min(distance,Dist(p,Screen(a),Screen(b)));
                hidden+=Axes(a).z;
            }
            hidden/=face.winding.size();
            const float side=Dot(normal,Vec3{cursor.x,cursor.y,hidden}-center)*scale;
            if (distance>=24.f*24.f || (direct ? distance>81.f : side<-3.f)) continue;
            if (direct && distance+1<closest) candidates.clear();
            if (!direct || distance<=closest+1) candidates.insert(i);
            closest=std::min(closest,distance);
        }
        if (closest>=best || candidates.empty()) continue;
        if (nearest!=Nothing) faces.erase(nearest);
        nearest=index;
        best=closest;
        faces[index]=std::move(candidates);
    }
    if (!faces.empty()) ExpandCoincidentFaces(*scene,selection,faces);
    return faces;
}

MarqueeSelection Grid::SelectRectangle(POINT end,bool partial) const {
    const RECT area{std::min(dragStart.x,end.x),std::min(dragStart.y,end.y),
                    std::max(dragStart.x,end.x)+1,std::max(dragStart.y,end.y)+1};
    MarqueeSelection result;
    for (size_t i=0;i<scene->shapes.size();++i) {
        if (!Visible(i)) continue;
        const auto& points=scene->shapes[i].points;
        if (points.empty()) continue;
        if (!partial) {
            if (std::all_of(points.begin(),points.end(),[&](Vec3 p) { return PtInRect(&area,Screen(p)); }))
                result.shapes.insert(i);
        } else {
            RECT bounds{LONG_MAX,LONG_MAX,LONG_MIN,LONG_MIN},intersection{};
            for (auto point:points) {
                const auto p=Screen(point);
                bounds={std::min(bounds.left,p.x),std::min(bounds.top,p.y),
                        std::max(bounds.right,p.x+1),std::max(bounds.bottom,p.y+1)};
            }
            if (IntersectRect(&intersection,&area,&bounds)) result.shapes.insert(i);
        }
    }
    for (const bool native:{false,true}) {
        const auto& list=native ? scene->nativeObjects : scene->objects;
        for (size_t i=0;i<list.size();++i)
            if (PtInRect(&area,Screen(list[i].origin))) result.objects.emplace(native,native ? i : list[i].entity);
    }
    return result;
}
void Grid::DrawCollisionOverlay(HDC dc,const RECT& bounds) const {
    constexpr int side=J2meCollisionSide,tile=J2meCollisionTileSize;
    HBRUSH walkable=CreateSolidBrush(RGB(221,242,224));
    HBRUSH blocked=CreateSolidBrush(RGB(247,216,213));
    HBRUSH manual=CreateSolidBrush(RGB(84,78,164));
    for (int y=0;y<side;++y) for (int x=0;x<side;++x) {
        const auto from=Screen({float(x*tile),float(-y*tile),0});
        const auto to=Screen({float((x+1)*tile),float(-(y+1)*tile),0});
        const RECT cell{from.x,from.y,to.x,to.y};
        RECT clipped{};
        if (!IntersectRect(&clipped,&bounds,&cell)) continue;
        const auto index=y*side+x;
        const auto value=collisionStroke.cells[index] ? collisionStroke.value : collision->overrides[index];
        const bool automatic=value==J2meCollisionOverride::Automatic;
        const bool solid=automatic ? collision->solid[index] : value==J2meCollisionOverride::Blocked;
        FillRect(dc,&clipped,solid ? blocked : walkable);
        if (!automatic) {
            const RECT mark{cell.left+2,cell.top+2,std::min(cell.left+6,cell.right),std::min(cell.top+6,cell.bottom)};
            FillRect(dc,&mark,manual);
        }
    }
    DeleteObject(manual);
    DeleteObject(blocked);
    DeleteObject(walkable);
}

void Grid::Paint() {
    PAINTSTRUCT paint;
    HDC screen=BeginPaint(window,&paint);
    RECT rect{};
    GetClientRect(window,&rect);
    HDC dc=CreateCompatibleDC(screen);
    HBITMAP bitmap=CreateCompatibleBitmap(screen,rect.right,rect.bottom);
    if (!dc || !bitmap) {
        if (bitmap) DeleteObject(bitmap);
        if (dc) DeleteDC(dc);
        EndPaint(window,&paint);
        return;
    }
    HGDIOBJ previous=SelectObject(dc,bitmap);
    FillRect(dc,&rect,static_cast<HBRUSH>(GetStockObject(WHITE_BRUSH)));
    const bool showCollision=collision && view==Projection::XY;
    if (showCollision) DrawCollisionOverlay(dc,rect);
    const auto lo=Axes(Location({0,rect.bottom})),hi=Axes(Location({rect.right,0}));
    float interval=snap;
    while (interval*scale<5) interval*=2;
    auto minor=CreatePen(PS_SOLID,1,RGB(222,228,232));
    auto major=CreatePen(PS_SOLID,1,RGB(174,187,196));
    auto axis=CreatePen(PS_SOLID,1,RGB(84,120,145));
    auto line=[&](POINT a,POINT b) { MoveToEx(dc,a.x,a.y,nullptr); LineTo(dc,b.x,b.y); };
    HGDIOBJ previousPen=SelectObject(dc,minor);
    for (float x=std::ceil(lo.x/interval)*interval;x<=hi.x;x+=interval) {
        SelectObject(dc,x==0 ? axis : std::fmod(x,interval*4)==0 ? major : minor);
        line(Screen(FromAxes({x,lo.y,0})),Screen(FromAxes({x,hi.y,0})));
    }
    for (float y=std::ceil(lo.y/interval)*interval;y<=hi.y;y+=interval) {
        SelectObject(dc,y==0 ? axis : std::fmod(y,interval*4)==0 ? major : minor);
        line(Screen(FromAxes({lo.x,y,0})),Screen(FromAxes({hi.x,y,0})));
    }
    if (showCollision) {
        constexpr int tile=J2meCollisionTileSize,extent=J2meCollisionSide*tile;
        const auto cellPen=CreatePen(PS_SOLID,1,RGB(156,169,160));
        const auto oldPen=SelectObject(dc,cellPen);
        for (int at=0;at<=extent;at+=tile) {
            line(Screen({float(at),0,0}),Screen({float(at),float(-extent),0}));
            line(Screen({0,float(-at),0}),Screen({float(extent),float(-at),0}));
        }
        SelectObject(dc,oldPen);
        DeleteObject(cellPen);
    }
    auto geometry=CreatePen(PS_SOLID,1,RGB(40,52,64));
    auto selected=CreatePen(PS_SOLID,2,RGB(226,73,34));
    auto marker=CreatePen(PS_SOLID,1,RGB(21,126,139));
    auto exitPen=CreatePen(PS_SOLID,2,RGB(38,101,201));
    auto draftPen=CreatePen(PS_DOT,1,RGB(225,76,33));
    SetBkMode(dc,TRANSPARENT);
    if (scene) {
        const bool translating=!vertexPreview && !resizePreview && Dot(movePreview,movePreview)>0;
        for (size_t s=0;s<scene->shapes.size();++s) {
            if (!Visible(s)) continue;
            const auto& shape=scene->shapes[s];
            const bool active=selection.count(s)!=0;
            SelectObject(dc,active ? selected : geometry);
            const auto replacement=meshes ? meshes->find(s) : std::map<size_t,Scene>::const_iterator{};
            const bool rebuilt=meshes && replacement!=meshes->end();
            const auto& visible=rebuilt ? replacement->second.shapes.front() : shape;
            const auto translation=translating && !rebuilt && (active || objects.count({false,shape.entity})) ?
                movePreview : Vec3{};
            if (!visible.faces.empty()) {
                for (const auto& face:visible.faces)
                    for (size_t i=0;i<face.winding.size();++i)
                        line(Screen(face.winding[i]+shape.offset+translation),
                             Screen(face.winding[(i+1)%face.winding.size()]+shape.offset+translation));
            } else for (size_t i=0;i+2<visible.points.size();i+=3) {
                const auto offset=translation+(rebuilt ? shape.offset : Vec3{});
                const auto a=visible.points[i]+offset,b=visible.points[i+1]+offset,c=visible.points[i+2]+offset;
                const auto point=[&](Vec3 v) {
                    return Screen(active && (shape.nativeWall || shape.nativePolygon) && rotation ? rotation->Point(v) : v);
                };
                POINT points[]={point(a),point(b),point(c),point(a)};
                Polyline(dc,points,4);
            }
            if (active && mode==EditMode::Vertices) {
                for (size_t i=0;i<shape.handles.size();++i) {
                    const bool picked=vertices.count({s,i})!=0;
                    const auto p=Screen(shape.handles[i]+(picked && vertexPreview ? movePreview : Vec3{}));
                    RECT q{p.x-3,p.y-3,p.x+4,p.y+4};
                    auto brush=CreateSolidBrush(picked ? RGB(232,189,45) : RGB(42,194,81));
                    FillRect(dc,&q,brush);
                    DeleteObject(brush);
                }
            }
            if (active && mode==EditMode::Edges) {
                for (size_t i=0;i<shape.edges.size();++i) {
                    const auto [a,b]=shape.edges[i];
                    const auto p=Screen((shape.handles[a]+shape.handles[b])*0.5f+
                        (edges.count({s,i}) ? movePreview : Vec3{}));
                    RECT box{p.x-3,p.y-3,p.x+4,p.y+4};
                    auto brush=CreateSolidBrush(edges.count({s,i}) ? RGB(232,189,45) : RGB(42,194,81));
                    FillRect(dc,&box,brush);
                    DeleteObject(brush);
                }
            }
        }
        SelectObject(dc,marker);
        for (const auto& l:scene->lights) {
            const auto p=Screen(l.origin);
            line({p.x-4,p.y},{p.x+5,p.y});
            line({p.x,p.y-4},{p.x,p.y+5});
        }
        const auto diamond=[&](Vec3 at,const wchar_t* label) {
            const auto p=Screen(at);
            POINT q[]={{p.x,p.y-5},{p.x+5,p.y},{p.x,p.y+5},{p.x-5,p.y},{p.x,p.y-5}};
            Polyline(dc,q,5);
            if (*label) TextOutW(dc,p.x+7,p.y-8,label,lstrlenW(label));
        };
        for (const bool native:{false,true}) {
            const auto& list=native ? scene->nativeObjects : scene->objects;
            for (size_t i=0;i<list.size();++i) {
                const auto& o=list[i];
                const bool picked=objects.count({native,native ? i : o.entity})!=0;
                const auto origin=o.origin+(picked && translating ? ObjectMoveDelta(o,movePreview) : Vec3{});
                SelectObject(dc,picked ? selected : o.levelExit ? exitPen : marker);
                if (o.door) {
                    const auto halfWidth=o.width*0.5f;
                    const int angle=o.angle+(picked && o.rawSprite && rotation ? int(rotation->degrees) : 0);
                    const auto extent=angle%180!=0 ? Vec3{0,halfWidth,0} : Vec3{halfWidth,0,0};
                    line(Screen(origin-extent),Screen(origin+extent));
                }
                if (o.levelExit) {
                    const auto at=Screen(origin);
                    POINT frame[]={{at.x-8,at.y-8},{at.x+8,at.y-8},{at.x+8,at.y+8},{at.x-8,at.y+8},{at.x-8,at.y-8}};
                    Polyline(dc,frame,5);
                    std::wstring label=L"Level Exit";
                    const auto& keys=scene->entities[o.entity];
                    if (const auto target=keys.find("map");target!=keys.end() && !target->second.empty())
                        label+=L" \u2192 "+std::wstring(target->second.begin(),target->second.end());
                    SetTextColor(dc,picked ? RGB(181,54,23) : RGB(27,74,147));
                    TextOutW(dc,at.x+10,at.y-10,label.c_str(),int(label.size()));
                    SetTextColor(dc,RGB(0,0,0));
                } else diamond(origin,L"");
            }
        }
        SelectObject(dc,marker);
        for (const auto& marker:scene->markers) {
            std::wstring label(marker.label.begin(),marker.label.end());
            diamond(marker.position,label.c_str());
        }
        if (mode==EditMode::Move && (!selection.empty() || !objects.empty())) {
            const auto p=Screen(SelectionCenter(*scene,selection,{},objects)+(translating ? movePreview : Vec3{}));
            for (int i=0;i<3;++i) {
                auto pen=CreatePen(PS_SOLID,2,Colors[i]);
                SelectObject(dc,pen);
                const auto a=Arrows[int(view)][i];
                const POINT tip{p.x+a.x,p.y+a.y};
                line(p,tip);
                wchar_t name=L'X'+i;
                SetTextColor(dc,Colors[i]);
                TextOutW(dc,tip.x+3,tip.y-8,&name,1);
                SelectObject(dc,marker);
                DeleteObject(pen);
            }
            SetTextColor(dc,RGB(0,0,0));
        }
        if (mode==EditMode::Rotate && view==rotatePlane && (!selection.empty() || !objects.empty())) {
            const auto p=Screen(SelectionCenter(*scene,selection,{},objects));
            const LONG r=LONG(RotationRingRadius);
            SelectObject(dc,selected);
            const auto brush=SelectObject(dc,GetStockObject(HOLLOW_BRUSH));
            Ellipse(dc,p.x-r,p.y-r,p.x+r+1,p.y+r+1);
            SelectObject(dc,brush);
            if (rotation) {
                const auto angle=std::to_wstring(int(rotation->degrees))+L"\u00b0";
                TextOutW(dc,p.x+r+6,p.y-8,angle.c_str(),int(angle.size()));
            }
        }
        const auto at=Screen(camera.origin);
        auto cameraPen=CreatePen(PS_SOLID,2,RGB(40,112,211));
        SelectObject(dc,cameraPen);
        diamond(camera.origin,L"");
        const auto planar=Axes(camera.forward);
        const auto length=std::sqrt(planar.x*planar.x+planar.y*planar.y);
        if (length>0.03f) {
            const float x=planar.x/length,y=-planar.y/length;
            for (const auto side:{-1,1})
                line(at,{at.x+LONG(25*x+12*side*y),at.y+LONG(25*y-12*side*x)});
        }
        SelectObject(dc,marker);
        DeleteObject(cameraPen);
    }
    if (gesture==Gesture::Draw || gesture==Gesture::Marquee || gesture==Gesture::CtrlMarquee) {
        auto a=gesture==Gesture::Draw ? Screen(draft.start) : dragStart;
        auto b=gesture==Gesture::Draw ? Screen(draft.end) : marqueeEnd;
        SelectObject(dc,draftPen);
        if (gesture==Gesture::Draw && draft.wallLine) {
            line(a,b);
            Ellipse(dc,a.x-3,a.y-3,a.x+4,a.y+4);
            Ellipse(dc,b.x-3,b.y-3,b.x+4,b.y+4);
        } else {
            POINT points[]={a,{a.x,b.y},b,{b.x,a.y},a};
            Polyline(dc,points,5);
        }
    }
    if (!clipPoints.empty()) {
        SelectObject(dc,marker);
        POINT a=Screen(clipPoints.front());
        Ellipse(dc,a.x-4,a.y-4,a.x+5,a.y+5);
        if (clipPoints.size()==2) {
            POINT b=Screen(clipPoints.back());
            Ellipse(dc,b.x-4,b.y-4,b.x+5,b.y+5);
            line(a,b);
            const float dx=float(b.x-a.x),dy=float(b.y-a.y),length=std::sqrt(dx*dx+dy*dy);
            if (length>0) {
                const POINT mid{(a.x+b.x)/2,(a.y+b.y)/2};
                line(mid,{mid.x+LONG(dy*20/length),mid.y-LONG(dx*20/length)});
            }
        }
    }
    const wchar_t* name=view==Projection::XY ? L"XY" : view==Projection::XZ ? L"XZ" : L"YZ";
    auto label=std::wstring(name)+L"   Snap "+std::to_wstring(int(snap));
    TextOutW(dc,9,8,label.data(),static_cast<int>(label.size()));
    BitBlt(screen,0,0,rect.right,rect.bottom,dc,0,0,SRCCOPY);
    SelectObject(dc,previousPen);
    SelectObject(dc,previous);
    for (auto pen:{minor,major,axis,geometry,selected,marker,exitPen,draftPen}) DeleteObject(pen);
    DeleteObject(bitmap);
    DeleteDC(dc);
    EndPaint(window,&paint);
}
LRESULT CALLBACK Grid::Proc(HWND hwnd,UINT msg,WPARAM w,LPARAM l) {
    if (msg==WM_NCCREATE) {
        auto self=static_cast<Grid*>(reinterpret_cast<CREATESTRUCTW*>(l)->lpCreateParams);
        self->window=hwnd;
        SetWindowLongPtrW(hwnd,GWLP_USERDATA,reinterpret_cast<LONG_PTR>(self));
    }
    auto self=reinterpret_cast<Grid*>(GetWindowLongPtrW(hwnd,GWLP_USERDATA));
    return self ? self->Handle(msg,w,l) : DefWindowProcW(hwnd,msg,w,l);
}
void Grid::AddClipPoint(Vec3 point) {
    if (clipPoints.size()==2) ResetClip();
    if (!clipPoints.empty() && Dot(clipPoints.front()-point,clipPoints.front()-point)<0.001f) return;
    clipPoints.push_back(point);
    ReportClipPlane();
}
void Grid::ReportClipPlane() {
    if (clipPoints.size()==2) {
        const auto edge=Axes(clipPoints.back()-clipPoints.front());
        const auto normal=Unit(FromAxes({edge.y,-edge.x,0}));
        const Plane plane{normal,Dot(normal,clipPoints.back())};
        SendMessageW(GetParent(window),ClipPlaneChanged,0,reinterpret_cast<LPARAM>(&plane));
    }
    InvalidateRect(window,nullptr,FALSE);
}
void Grid::PaintCollisionCells(POINT p) {
    constexpr int side=J2meCollisionSide,tile=J2meCollisionTileSize;
    const auto world=Location(p);
    const int x=int(std::floor(world.x/tile)),y=int(std::floor(-world.y/tile));
    if (x<0 || y<0 || x>=side || y>=side) {
        lastCollisionCell.reset();
        return;
    }
    auto previous=lastCollisionCell.value_or(POINT{x,y});
    const int dx=std::abs(x-int(previous.x)),dy=-std::abs(y-int(previous.y));
    const int stepX=previous.x<x ? 1 : -1,stepY=previous.y<y ? 1 : -1;
    int error=dx+dy;
    for (;;) {
        collisionStroke.cells.set(previous.y*side+previous.x);
        if (previous.x==x && previous.y==y) break;
        const int doubled=2*error;
        if (doubled>=dy) { error+=dy; previous.x+=stepX; }
        if (doubled<=dx) { error+=dx; previous.y+=stepY; }
    }
    lastCollisionCell=POINT{x,y};
}

void Grid::UpdateDrag(POINT p,WPARAM w) {
    if (gesture==Gesture::Collision) {
        PaintCollisionCells(p);
        InvalidateRect(window,nullptr,FALSE);
        return;
    }
    if (!crossedThreshold && std::abs(p.x-dragStart.x)+std::abs(p.y-dragStart.y)<4) return;
    crossedThreshold=true;
    if (gesture==Gesture::Resize) {
        const auto delta=Delta(p);
        resize=PreviewResize(*scene,dragFaces,delta,snap);
        const DragPreview preview{resize.delta,false,&dragFaces};
        SendMessageW(GetParent(window),GeometryPreview,0,reinterpret_cast<LPARAM>(&preview));
    } else if (gesture==Gesture::Move || gesture==Gesture::Vertices) {
        const auto delta=Delta(p);
        const auto change=delta-movePreview;
        if (Dot(change,change)>0) {
            const DragPreview preview{delta,gesture==Gesture::Vertices};
            SendMessageW(GetParent(window),GeometryPreview,0,reinterpret_cast<LPARAM>(&preview));
        }
    } else if (gesture==Gesture::Draw) {
        const auto to=Axes(Location(p)),from=Axes(draft.start);
        const float step=draft.wallLine ? std::max(8.f,snap) : snap;
        Vec3 delta{std::round(to.x/step)*step-from.x,std::round(to.y/step)*step-from.y,0};
        if (!draft.wallLine && (w&(MK_SHIFT|MK_CONTROL))) {
            const auto side=std::max(std::abs(delta.x),std::abs(delta.y));
            delta.x=std::copysign(side,float(p.x-dragStart.x));
            delta.y=std::copysign(side,float(dragStart.y-p.y));
        }
        draft.end=draft.start+FromAxes(delta);
        draft.cube=!draft.wallLine && (w&MK_CONTROL);
    } else if (gesture==Gesture::Pan) {
        center=center+FromAxes({-(p.x-last.x)/scale,(p.y-last.y)/scale,0});
        last=p;
    } else if (gesture==Gesture::Marquee || gesture==Gesture::CtrlMarquee) {
        marqueeEnd=p;
    } else if (gesture==Gesture::Paint) {
        const auto hit=PickShape(p);
        if (hit!=Nothing && painted.insert(hit).second)
            SendMessageW(GetParent(window),ShapeSelected,hit,TRUE);
    }
    InvalidateRect(window,nullptr,FALSE);
}
LRESULT Grid::Handle(UINT msg,WPARAM w,LPARAM l) {
    POINT p{GET_X_LPARAM(l),GET_Y_LPARAM(l)};
    auto snapped=[&](float step) {
        const auto pos=Axes(Location(p));
        return FromAxes({std::round(pos.x/step)*step,std::round(pos.y/step)*step,0});
    };
    const auto begin=[&](Gesture action,int axis=-1) {
        dragAxis=axis;
        gesture=action;
        dragStart=p;
        crossedThreshold=false;
        SetCapture(window);
    };
    switch (msg) {
    case WM_PAINT: Paint(); return 0;
    case WM_ERASEBKGND: return 1;
    case WM_SIZE: InvalidateRect(window,nullptr,FALSE); return 0;
    case WM_SETCURSOR:
        if (LOWORD(l)==HTCLIENT && scene && !selection.empty() && !ComponentMode(mode) &&
            mode!=EditMode::Clip && mode!=EditMode::Rotate) {
            POINT mouse{};
            GetCursorPos(&mouse);
            ScreenToClient(window,&mouse);
            const auto faces=PickResize(mouse,mode==EditMode::Faces);
            if (!faces.empty()) {
                const auto& [shape,indices]=*faces.begin();
                float x=0,y=0;
                for (const auto i:indices) {
                    const auto n=Axes(scene->shapes[shape].faces[i].normal);
                    x+=n.x;
                    y+=n.y;
                }
                const auto cursor=std::abs(x)>2*std::abs(y) ? IDC_SIZEWE :
                    std::abs(y)>2*std::abs(x) ? IDC_SIZENS : x*y>0 ? IDC_SIZENESW : IDC_SIZENWSE;
                SetCursor(LoadCursor(nullptr,cursor));
                return TRUE;
            }
        }
        break;
    case WM_GETDLGCODE:
        if (l && (w==VK_ESCAPE || (w==VK_TAB && GetKeyState(VK_CONTROL)<0) || (w==VK_RETURN && mode==EditMode::Clip)))
            return DLGC_WANTMESSAGE;
        return DLGC_WANTARROWS | DLGC_WANTCHARS;
    case WM_KEYDOWN:
        if (SendMessageW(GetParent(window),EditorShortcut,w,0)) return 0;
        break;
    case WM_SYSKEYDOWN:
        if ((!selection.empty() || !objects.empty()) && gesture==Gesture::None && w>=VK_LEFT && w<=VK_DOWN && (l&0x20000000)) {
            const Vec3 directions[]={{-1,0,0},{0,1,0},{1,0,0},{0,-1,0}};
            const Manipulation drag{FromAxes(directions[w-VK_LEFT]*snap)};
            SendMessageW(GetParent(window),GeometryMoved,0,reinterpret_cast<LPARAM>(&drag));
            return 0;
        }
        break;
    case WM_LBUTTONDOWN: {
        SetFocus(window);
        if (!scene || gesture!=Gesture::None) return 0;
        if (editCollision) {
            if (collision && view==Projection::XY) {
                collisionStroke.value=(w&MK_CONTROL) ? J2meCollisionOverride::Automatic :
                    (w&MK_SHIFT) ? J2meCollisionOverride::Walkable : J2meCollisionOverride::Blocked;
                begin(Gesture::Collision);
                UpdateDrag(p,w);
            }
            return 0;
        }
        if (w & MK_CONTROL) {
            marqueeEnd=p;
            begin(Gesture::CtrlMarquee);
            return 0;
        }
        if (mode==EditMode::Clip) {
            AddClipPoint(snapped(snap));
            return 0;
        }
        if (ComponentMode(mode) && !selection.empty()) {
            std::pair<size_t,size_t> hit{Nothing,Nothing};
            float best=64.f;
            const bool edgeMode=mode==EditMode::Edges;
            const auto& chosen=edgeMode ? edges : vertices;
            for (auto s:selection) {
                const auto& shape=scene->shapes[s];
                const auto count=edgeMode ? shape.edges.size() : shape.handles.size();
                for (size_t i=0;i<count;++i) {
                    const auto [a,b]=edgeMode ? shape.edges[i] : std::pair{i,i};
                    const float d=Dist(p,Screen(shape.handles[a]),Screen(shape.handles[b]));
                    if (d<best || (d==best && chosen.count({s,i}))) { best=d; hit={s,i}; }
                }
            }
            const bool keep=chosen.count(hit)!=0 && !(w & MK_SHIFT);
            if (!keep) SendMessageW(GetParent(window),edgeMode ? EdgePicked : VertexPicked,
                                    w & MK_SHIFT,reinterpret_cast<LPARAM>(&hit));
            if (!(w & MK_SHIFT) && hit.first!=Nothing) begin(Gesture::Vertices);
            return 0;
        }
        if (w & MK_SHIFT) {
            painted.clear();
            std::pair<bool,size_t> object;
            if (PickObject(p,object)) { PickAt(p,true); return 0; }
            const auto hit=PickShape(p);
            if (hit!=Nothing) {
                painted.insert(hit);
                SendMessageW(GetParent(window),ShapeSelected,hit,TRUE);
            }
            begin(Gesture::Paint);
            return 0;
        }
        if (placeObjects && scene->worldEnd) {
            const auto origin=snapped(snap);
            SendMessageW(GetParent(window),ObjectPlaced,static_cast<WPARAM>(view),reinterpret_cast<LPARAM>(&origin));
            return 0;
        }
        if (mode==EditMode::Rotate) {
            const auto pivot=SelectionCenter(*scene,selection,{},objects);
            const auto center=Screen(pivot);
            if (view==rotatePlane && RingDrag::Hit(center,p)) {
                ring=RingDrag{center,p,{rotatePlane,pivot,0},rotateWall ? 90.f : 15.f};
                begin(Gesture::Rotate);
            } else PickAt(p,false);
            return 0;
        }
        if (mode==EditMode::Move && (!selection.empty() || !objects.empty())) {
            const auto at=Screen(SelectionCenter(*scene,selection,{},objects));
            int axis=-1;
            float best=65.f;
            for (int i=0;i<3;++i) {
                const auto hint=Arrows[int(view)][i];
                const POINT a={at.x+hint.x/5,at.y+hint.y/5},b={at.x+hint.x,at.y+hint.y};
                const auto d=Dist(p,a,b);
                if (d<best) { best=d; axis=i; }
            }
            if (axis>=0 || Dist(p,at,at)<=81) { begin(Gesture::Move,axis); return 0; }
        }
        if (drawWallLines && mode==EditMode::Draw && scene->worldEnd) {
            if (view==Projection::XY) {
                const auto origin=snapped(std::max(8.f,snap));
                draft={origin,origin,view,false,false,true};
                begin(Gesture::Draw);
            } else begin(Gesture::Click);
            return 0;
        }
        std::pair<bool,size_t> object;
        if (PickObject(p,object)) begin(mode==EditMode::Move && objects.count(object) ? Gesture::Move : Gesture::Click);
        else if (!selection.empty()) {
            const auto hit=PickShape(p);
            dragFaces=PickResize(p,mode==EditMode::Faces);
            if (!dragFaces.empty()) begin(Gesture::Resize);
            else if (selection.count(hit) && mode!=EditMode::Faces) begin(Gesture::Move);
            else begin(Gesture::Click);
        } else if (drawBrushes && scene->worldEnd && objects.empty()) {
            draft={snapped(snap),snapped(snap),view};
            begin(Gesture::Draw);
        } else begin(Gesture::Click);
        return 0;
    }
    case WM_LBUTTONUP:
        if (gesture==Gesture::CtrlMarquee) {
            UpdateDrag(p,w);
            const bool moved=crossedThreshold;
            const auto selected=moved ? SelectRectangle(p,p.x<dragStart.x) : MarqueeSelection{};
            ReleaseCapture();
            if (moved)
                SendMessageW(GetParent(window),MarqueeSelected,0,reinterpret_cast<LPARAM>(&selected));
            else PickAt(p,true);
            return 0;
        }
        if (gesture==Gesture::Collision) {
            PaintCollisionCells(p);
            const auto stroke=collisionStroke;
            ReleaseCapture();
            if (stroke.cells.any())
                SendMessageW(GetParent(window),CollisionPainted,0,reinterpret_cast<LPARAM>(&stroke));
            return 0;
        }
        if (ring) {
            auto result=ring->rotation;
            result.degrees=ring->Angle(p);
            ReleaseCapture();
            if (result.degrees!=0)
                SendMessageW(GetParent(window),RotateSelection,0,reinterpret_cast<LPARAM>(&result));
            return 0;
        }
        if (gesture!=Gesture::None && gesture!=Gesture::Pan && gesture!=Gesture::Marquee) {
            UpdateDrag(p,w);
            const auto action=gesture;
            const auto moved=crossedThreshold;
            const Manipulation drag{movePreview};
            const ResizeDrag faceDrag{std::move(dragFaces),resize.delta};
            const auto brush=draft;
            ReleaseCapture();
            if (action==Gesture::Resize && Dot(faceDrag.delta,faceDrag.delta)>0)
                SendMessageW(GetParent(window),FacesResized,0,reinterpret_cast<LPARAM>(&faceDrag));
            else if ((action==Gesture::Move || action==Gesture::Vertices) && Dot(drag.delta,drag.delta)>0)
                SendMessageW(GetParent(window),GeometryMoved,0,reinterpret_cast<LPARAM>(&drag));
            else if (action==Gesture::Draw && moved) {
                const auto d=Axes(brush.end-brush.start);
                if (brush.wallLine ? (d.x!=0 || d.y!=0) : (d.x!=0 && d.y!=0))
                    SendMessageW(GetParent(window),BrushDrawn,0,reinterpret_cast<LPARAM>(&brush));
            } else if (!moved && action!=Gesture::Paint && action!=Gesture::Vertices &&
                       action!=Gesture::Resize && dragAxis<0)
                PickAt(p,false);
        }
        return 0;
    case WM_RBUTTONDOWN:
        if (gesture==Gesture::None) {
            last=marqueeEnd=p;
            SetFocus(window);
            begin((w & MK_SHIFT) && scene ? Gesture::Marquee : Gesture::Pan);
        }
        return 0;
    case WM_RBUTTONUP:
        if (gesture==Gesture::Pan || gesture==Gesture::Marquee) {
            UpdateDrag(p,w);
            const bool marquee=gesture==Gesture::Marquee,moved=crossedThreshold;
            const auto selected=marquee && moved ? SelectRectangle(p,(w & MK_CONTROL)!=0) : MarqueeSelection{};
            ContextClick click{snapped(snap),p,Location(p)};
            std::pair<bool,size_t> hit;
            if (!moved && !marquee && PickObject(p,hit)) click.object=hit;
            ClientToScreen(window,&click.screen);
            ReleaseCapture();
            if (marquee && moved) SendMessageW(GetParent(window),MarqueeSelected,0,reinterpret_cast<LPARAM>(&selected));
            else if (marquee) PickAt(p,true);
            else if (!moved) SendMessageW(GetParent(window),GridContext,static_cast<WPARAM>(view),reinterpret_cast<LPARAM>(&click));
        }
        return 0;
    case WM_CANCELMODE: CancelGesture(); return 0;
    case WM_CAPTURECHANGED:
        if (ring) {
            ring.reset();
            SendMessageW(GetParent(window),RotatePreview,0,0);
        }
        gesture=Gesture::None;
        collisionStroke.cells.reset();
        lastCollisionCell.reset();
        movePreview={};
        dragFaces.clear();
        resize={};
        SendMessageW(GetParent(window),GeometryPreview,0,0);
        InvalidateRect(window,nullptr,FALSE);
        return 0;
    case WM_MOUSEMOVE:
        if (ring) {
            ring->rotation.degrees=ring->Angle(p);
            SendMessageW(GetParent(window),RotatePreview,0,reinterpret_cast<LPARAM>(&ring->rotation));
            return 0;
        }
        if (gesture!=Gesture::None) UpdateDrag(p,w);
        return 0;
    case WM_MOUSEWHEEL: {
        ScreenToClient(window,&p);
        const auto before=Location(p);
        scale=std::clamp(scale*std::pow(1.2f,float(GET_WHEEL_DELTA_WPARAM(w))/WHEEL_DELTA),0.08f,16.f);
        center=center+before-Location(p);
        InvalidateRect(window,nullptr,FALSE);
        return 0;
    }
    }
    return DefWindowProcW(window,msg,w,l);
}
}
