#include "WolfBsp.h"
#include "WolfEvents.h"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <cstdint>
#include <optional>
#include <sstream>
#include <stdexcept>

namespace oeedit {
namespace {
constexpr unsigned Side=32, Cell=64, Step=8, Tiles=Side*Side, MaxMedia=510;
constexpr std::string_view Wall="textures/wolf/wall_",Flat="textures/wolf/flat_",Sprite="textures/wolf/sprite_";
constexpr std::string_view Marker="\xbe\xba\xfe\xca", MediaMarker="\xef\xbe\xad\xde";
constexpr std::string_view PolyTag="// wolf_poly ", NewWallTag="// wolf_wall ";

unsigned Byte(std::string_view bytes,size_t i) { return static_cast<unsigned char>(bytes[i]); }
int SignedByte(unsigned n) { return n<128 ? int(n) : int(n)-256; }
unsigned Word(std::string_view bytes,size_t i) { return Byte(bytes,i)|(Byte(bytes,i+1)<<8); }
unsigned Dword(std::string_view bytes,size_t i) { return Word(bytes,i)|(Word(bytes,i+2)<<16); }
int SignedWord(unsigned n) { return n<32768 ? int(n) : int(n)-65536; }
void PutWord(std::string& bytes,size_t i,unsigned n) {
    bytes.at(i)=char(n&255);
    bytes.at(i+1)=char((n>>8)&255);
}
void PutDword(std::string& bytes,size_t i,unsigned n) {
    PutWord(bytes,i,n);
    PutWord(bytes,i+2,n>>16);
}
void AppendWord(std::string& bytes,unsigned n) {
    bytes.push_back(char(n&255));
    bytes.push_back(char((n>>8)&255));
}
uint32_t MapRevision(std::string_view bytes,uint32_t previous) {
    uint32_t hash=2166136261u;
    for (size_t i=0;i<bytes.size();++i) {
        // The save format compares this field before loading geometry and sprite state.
        // Hash edited map content independently of the revision it was based on.
        const auto value=i>=1 && i<5 ? 0u : Byte(bytes,i);
        hash=(hash^value)*16777619u;
    }
    while (!hash || hash==previous) ++hash;
    return hash;
}
struct Reader {
    std::string_view data;
    size_t at{};
    std::string_view Take(size_t length) {
        if (length>data.size()-at) throw std::runtime_error("Truncated Wolf RPG map section.");
        const auto result=data.substr(at,length);
        at+=length;
        return result;
    }
    void Expect(std::string_view marker) {
        if (Take(marker.size())!=marker) throw std::runtime_error("Invalid Wolf RPG map marker.");
    }
    std::string_view Block(size_t length) {
        const auto result=Take(length);
        Expect(Marker);
        return result;
    }
};
struct Point {
    unsigned x,y,z;
    int u,v;
    bool operator==(const Point& b) const { return x==b.x && y==b.y && z==b.z && u==b.u && v==b.v; }
};
struct Polygon {
    unsigned media{},flags{},leaf{};
    std::vector<Point> points;
    bool operator==(const Polygon& other) const {
        return media==other.media && flags==other.flags && leaf==other.leaf && points==other.points;
    }
};
struct Edge {
    unsigned x1,y1,x2,y2,flags,leaf;
    bool operator==(const Edge& other) const {
        return x1==other.x1 && y1==other.y1 && x2==other.x2 && y2==other.y2 &&
            flags==other.flags && leaf==other.leaf;
    }
};
struct WolfSprite {
    unsigned x,y,media,flags,z,frame;
};
struct Leaf { unsigned node,firstPoly,numPolys,firstVert,firstLine,numLines; };
struct WolfMap {
    std::string_view header, media, normals, offsets, normalIds, children, bounds, leafData, polyData, lineData;
    std::string_view heights, spriteXY, spriteFlags, spriteZ, spriteFrames, functions, events, bytecode, cameras, tileFlags;
    unsigned nodes{},leafCount{},numLines{},normalCount{},polyCount{},vertCount{},standing{},placed{};
    std::vector<Leaf> leaves;
    std::vector<Polygon> polygons;
    std::vector<Edge> lines;
    std::vector<WolfSprite> sprites;
};

WolfMap Read(std::string_view source) {
    Reader reader{source};
    WolfMap result;
    result.header=reader.Take(46);
    if (Byte(result.header,0)!=3) throw std::runtime_error("Expected a version 3 Wolf RPG map.");
    result.nodes=Word(result.header,11); result.leafCount=Word(result.header,13);
    result.numLines=Word(result.header,15); result.normalCount=Word(result.header,17);
    result.polyCount=Word(result.header,19); result.vertCount=Word(result.header,21);
    result.standing=Word(result.header,23); result.placed=Word(result.header,25);
    const auto eventCount=Word(result.header,27), scriptSize=Word(result.header,29);
    if (!result.nodes || !result.leafCount || result.leafCount>512 ||
        result.numLines>1024 || result.normalCount>256 || result.standing+result.placed>1024 ||
        eventCount>32767 || scriptSize>32767 || Word(result.header,5)>=Tiles)
        throw std::runtime_error("Invalid Wolf RPG map dimensions.");
    reader.Expect(MediaMarker);
    const auto mediaCount=Word(reader.Take(2),0);
    if (mediaCount>512) throw std::runtime_error("Invalid Wolf RPG media table.");
    result.media=reader.Take(2*mediaCount);
    reader.Expect(MediaMarker);
    result.normals=reader.Block(6*result.normalCount);
    result.offsets=reader.Block(2*result.nodes);
    result.normalIds=reader.Block(result.nodes);
    result.children=reader.Block(4*result.nodes);
    result.bounds=reader.Block(4*result.nodes);
    result.leafData=reader.Block(4*result.leafCount);
    result.polyData=reader.Block(2*result.polyCount+5*result.vertCount);
    const auto packedLineFlags=(result.numLines+1)/2;
    result.lineData=reader.Block(packedLineFlags+4*result.numLines);
    result.heights=reader.Block(Tiles);
    const auto sprites=result.standing+result.placed;
    result.spriteXY=reader.Block(3*sprites);
    result.spriteFlags=reader.Block(2*sprites);
    result.spriteZ=reader.Block(result.placed);
    result.spriteFrames=reader.Block(result.placed);
    result.functions=reader.Block(24);
    result.events=reader.Block(8*eventCount);
    result.bytecode=reader.Block(scriptSize);
    if (source.size()-reader.at<516 || source.substr(source.size()-4)!=Marker)
        throw std::runtime_error("Invalid Wolf RPG map footer.");
    result.cameras=reader.Take(source.size()-reader.at-516);
    if (result.cameras.size()<4 || result.cameras.substr(result.cameras.size()-4)!=Marker)
        throw std::runtime_error("Invalid Wolf RPG camera block.");
    result.tileFlags=reader.Block(512);

    result.leaves.resize(result.leafCount);
    result.polygons.resize(result.polyCount);
    result.lines.resize(result.numLines);
    std::vector<bool> usedLeaves(result.leafCount),usedPolys(result.polyCount),usedVerts(result.vertCount),usedLines(result.numLines);
    for (unsigned node=0;node<result.nodes;++node) {
        const auto first=Word(result.children,node*2), second=Word(result.children,(node+result.nodes)*2);
        if (Word(result.offsets,node*2)!=65535) {
            if (first>=result.nodes || second>=result.nodes || Byte(result.normalIds,node)>=result.normalCount)
                throw std::runtime_error("Invalid Wolf RPG BSP node.");
            continue;
        }
        const unsigned leaf=first&511;
        if (leaf>=result.leafCount || usedLeaves[leaf]) throw std::runtime_error("Invalid Wolf RPG BSP leaf.");
        usedLeaves[leaf]=true;
        const unsigned startVert=Word(result.leafData,leaf*2);
        const unsigned startPoly=Word(result.leafData,(leaf+result.leafCount)*2);
        const unsigned numPolys=first>>9,startLine=second&1023,numLines=second>>10;
        result.leaves[leaf]={node,startPoly,numPolys,startVert,startLine,numLines};
        if (startPoly+numPolys>result.polyCount || startVert>result.vertCount || startLine+numLines>result.numLines)
            throw std::runtime_error("Wolf RPG BSP leaf range exceeds its section.");
        auto vert=startVert;
        for (auto index=startPoly;index<startPoly+numPolys;++index) {
            if (usedPolys[index]) throw std::runtime_error("Wolf RPG BSP polygons are shared.");
            usedPolys[index]=true;
            auto& poly=result.polygons[index];
            poly.flags=Byte(result.polyData,result.polyCount+index);
            poly.media=Byte(result.polyData,index)+((poly.flags&32) ? 257 : 0);
            poly.leaf=leaf;
            const auto num=(poly.flags&7)+2;
            if (vert+num>result.vertCount) throw std::runtime_error("Wolf RPG polygon vertices are out of range.");
            for (unsigned i=0;i<num;++i,++vert) {
                if (usedVerts[vert]) throw std::runtime_error("Wolf RPG BSP vertices are shared.");
                usedVerts[vert]=true;
                const auto at=2*result.polyCount+vert;
                const auto size=result.vertCount;
                poly.points.push_back({Byte(result.polyData,at),Byte(result.polyData,at+size),
                    Byte(result.polyData,at+2*size),SignedByte(Byte(result.polyData,at+3*size)),
                    SignedByte(Byte(result.polyData,at+4*size))});
            }
        }
        for (auto i=startLine;i<startLine+numLines;++i) {
            if (usedLines[i]) throw std::runtime_error("Wolf RPG BSP collision lines are shared.");
            usedLines[i]=true;
            const auto x=packedLineFlags+2*i,y=x+2*result.numLines;
            result.lines[i]={Byte(result.lineData,x),Byte(result.lineData,y),
                Byte(result.lineData,x+1),Byte(result.lineData,y+1),
                (Byte(result.lineData,i/2)>>((i%2)*4))&15,leaf};
        }
    }
    const auto complete=[](const auto& a) { return std::all_of(a.begin(),a.end(),[](bool used) { return used; }); };
    if (!complete(usedLeaves) || !complete(usedPolys) || !complete(usedVerts) || !complete(usedLines))
        throw std::runtime_error("Wolf RPG BSP omits records.");
    for (unsigned i=0;i<sprites;++i) {
        const auto flags=Word(result.spriteFlags,i*2);
        const bool extra=i>=result.standing;
        const auto local=extra ? i-result.standing : 0;
        result.sprites.push_back({Byte(result.spriteXY,i),Byte(result.spriteXY,sprites+i),
            Byte(result.spriteXY,2*sprites+i)+((flags&64) ? 257 : 0),flags,
            extra ? Byte(result.spriteZ,local) : 64u,extra ? Byte(result.spriteFrames,local) : 0u});
    }
    return result;
}

std::vector<Point> Corners(const Polygon& polygon) {
    if (polygon.points.size()!=2) return polygon.points;
    const auto a=polygon.points[0], b=polygon.points[1];
    auto c=a,d=b;
    switch (polygon.flags&24) {
    case 8: c.y=b.y; d.y=a.y; break;
    case 16: c.z=b.z; d.z=a.z; break;
    default: c.x=b.x; d.x=a.x; break;
    }
    if (polygon.flags&128) { c.u=b.u; d.u=a.u; }
    else { c.v=b.v; d.v=a.v; }
    return {a,c,b,d};
}

bool Horizontal(const std::vector<Point>& points) {
    return std::all_of(points.begin()+1,points.end(),[&](const Point& p) { return p.z==points.front().z; });
}
std::string Material(unsigned media,bool flat) { return std::string(flat ? Flat : Wall)+std::to_string(media); }
bool ValidMedia(unsigned media) { return media<=MaxMedia && media!=256; }
std::optional<unsigned> Number(std::string_view text) {
    unsigned value{};
    if (text.empty()) return std::nullopt;
    const auto last=text.data()+text.size();
    const auto result=std::from_chars(text.data(),last,value);
    if (result.ec!=std::errc{} || result.ptr!=last) return std::nullopt;
    return value;
}
std::optional<unsigned> ReadTag(std::string_view source,std::string_view tag) {
    const auto at=source.find(tag);
    if (at==source.npos) return std::nullopt;
    const auto tail=source.substr(at+tag.size());
    const auto id=Number(tail.substr(0,tail.find_first_of(" \t\r\n")));
    if (!id) throw std::runtime_error("Invalid Wolf RPG polygon ID.");
    return id;
}
unsigned MediaId(std::string_view material) {
    for (const auto prefix:{Wall,Flat}) {
        if (material.substr(0,prefix.size())!=prefix) continue;
        const auto value=Number(material.substr(prefix.size()));
        if (value && ValidMedia(*value)) return *value;
    }
    throw std::runtime_error("Select a native Wolf RPG wall or floor material.");
}
unsigned Coord(float value) {
    if (!std::isfinite(value) || value<-0.001f || value>2040.001f) 
        throw std::runtime_error("Wolf RPG coordinates must fit the 0–2040 native grid.");
    return unsigned(std::lround(value/Step));
}
int TextureCoord(float value) {
    if (!std::isfinite(value) || value<-8 || value>127.f/16)
        throw std::runtime_error("Wolf RPG UV coordinates exceed the signed byte range.");
    return int(std::lround(value*16));
}
int Height(const WolfMap& map,unsigned x,unsigned y) {
    return SignedByte(Byte(map.heights,(y/8)*Side+(x/8)))*int(Step);
}
std::string PolySource(const std::vector<Point>& points,unsigned media,std::string_view tag,unsigned index) {
    std::ostringstream text;
    text.imbue(std::locale::classic());
    text<<"{\nwolfPoly {\n"<<tag<<index<<"\n\""<<Material(media,Horizontal(points))<<"\"\n";
    for (const auto& p:points)
        text<<"( "<<p.x*Step<<' '<<-int(p.y*Step)<<' '<<p.z*Step<<' '<<p.u/16.f<<' '<<p.v/16.f<<" )\n";
    text<<"}\n}\n";
    return text.str();
}

unsigned LeafForPosition(const WolfMap& map,const std::vector<Point>& points) {
    float x=0,y=0,z=0;
    for (const auto& point:points) { x+=point.x; y+=point.y; z+=point.z; }
    const auto scale=128.f/points.size();
    x*=scale; y*=scale; z*=scale;
    unsigned node=0;
    for (unsigned depth=0;depth<map.nodes;++depth) {
        const auto offset=Word(map.offsets,node*2);
        const auto first=Word(map.children,node*2);
        if (offset==65535) return first&511;
        const auto at=Byte(map.normalIds,node)*6;
        const auto dot=x*SignedWord(Word(map.normals,at))+y*SignedWord(Word(map.normals,at+2))+
            z*SignedWord(Word(map.normals,at+4));
        node=dot+offset*16384.f>=0 ? first : Word(map.children,(node+map.nodes)*2);
    }
    throw std::runtime_error("Wolf RPG BSP has a cycle.");
}

std::vector<Point> AuthoredCorners(const MapShape& shape) {
    if (!shape.nativePolygon || shape.controls.size()<3 || shape.controls.size()>9 ||
        shape.controlTexcoords.size()!=shape.controls.size())
        throw std::runtime_error("Use Wolf RPG polygons or the wall-line tool to edit this map.");
    std::vector<Point> points;
    for (size_t i=0;i<shape.controls.size();++i) {
        const auto [u,v]=shape.controlTexcoords[i];
        const auto p=shape.controls[i].value+shape.offset;
        points.push_back({Coord(p.x),Coord(-p.y),Coord(p.z),TextureCoord(u),TextureCoord(v)});
    }
    return points;
}

using XY=std::pair<unsigned,unsigned>;
std::optional<std::pair<XY,XY>> WallEnds(const std::vector<Point>& points) {
    if (Horizontal(points)) return std::nullopt;
    const XY first{points.front().x,points.front().y};
    std::optional<XY> second;
    for (const auto& p:points) {
        const XY xy{p.x,p.y};
        if (xy==first) continue;
        if (second && xy!=*second) return std::nullopt;
        second=xy;
    }
    if (!second) return std::nullopt;
    return std::pair{first,*second};
}

unsigned TileFlags(std::string_view flags,unsigned tile) { return (Byte(flags,tile/2)>>(4*(tile%2)))&15; }
void SetTileFlags(std::string& flags,unsigned tile,unsigned value) {
    const unsigned shift=4*(tile%2);
    flags[tile/2]=char((Byte(flags,tile/2)&~(15u<<shift))|((value&15)<<shift));
}
std::string TileEdits(const WolfMap& map,const J2meCollisionOverrides& overrides) {
    std::string flags(map.tileFlags);
    for (unsigned i=0;i<Tiles;++i) {
        const auto value=overrides[i];
        if (value!=J2meCollisionOverride::Automatic)
            SetTileFlags(flags,i,(TileFlags(flags,i)&~1u)|(value==J2meCollisionOverride::Blocked ? 1u : 0u));
    }
    return flags;
}
J2meCollision CollisionBits(std::string_view flags) {
    J2meCollision bits;
    for (unsigned i=0;i<Tiles;++i) bits.set(i,(TileFlags(flags,i)&1)!=0);
    return bits;
}

std::string Field(const Entity& keys,const char* key) {
    const auto value=keys.find(key);
    return value==keys.end() ? std::string() : value->second;
}
bool ManagesSprites(const Scene& scene) { return Field(scene.entities.front(),"oe_wolf_sprites")=="1"; }

void AddEntity(std::string& text,const Entity& keys) {
    text+="{\n"+EntitySource(keys)+"}\n";
}

struct Bounds {
    unsigned x1,y1,x2,y2;
    void Include(unsigned x,unsigned y) {
        x1=std::min(x1,x); y1=std::min(y1,y); x2=std::max(x2,x); y2=std::max(y2,y);
    }
    void Include(const Bounds& b) { Include(b.x1,b.y1); Include(b.x2,b.y2); }
};
void AddBlock(std::string& result,std::string_view block) {
    result+=block;
    result+=Marker;
}
} // namespace

namespace {
constexpr std::array<int16_t WolfCameraKey::*,6> CameraComponents{
    &WolfCameraKey::x,&WolfCameraKey::y,&WolfCameraKey::z,
    &WolfCameraKey::pitch,&WolfCameraKey::yaw,&WolfCameraKey::roll
};
struct WolfCameraTable {
    WolfCameraClips clips;
    std::vector<size_t> keyOffsets;
};

WolfCameraTable DecodeCameras(const WolfMap& map) {
    const auto cameraCount=Byte(map.header,31), totalKeys=Word(map.header,32);
    if (cameraCount>127 || totalKeys>32767) throw std::runtime_error("Invalid Wolf RPG camera counts.");

    Reader reader{map.cameras};
    WolfCameraTable table;
    std::array<unsigned,6> totalTweens{};
    unsigned readKeys=0;
    for (unsigned index=0;index<cameraCount;++index) {
        const auto header=reader.Take(3);
        const auto count=Byte(header,0);
        const auto samplePeriod=SignedWord(Word(header,1));
        if (!count || count>127 || samplePeriod<=0 || readKeys+count>totalKeys)
            throw std::runtime_error("Invalid Wolf RPG camera header.");
        readKeys+=count;
        table.keyOffsets.push_back(reader.at);
        const auto keys=reader.Take(14*count);
        const auto indices=reader.Take(12*count);
        const auto counts=reader.Take(12);
        unsigned tweenBytes=0;
        for (size_t component=0;component<CameraComponents.size();++component) {
            const auto length=Word(counts,2*component);
            if (length>32767) throw std::runtime_error("Invalid Wolf RPG camera tween count.");
            totalTweens[component]+=length;
            tweenBytes+=length;
        }
        reader.Expect(MediaMarker);
        reader.Take(tweenBytes);

        WolfCameraClip clip;
        clip.samplePeriod=static_cast<int16_t>(samplePeriod);
        clip.keys.resize(count);
        for (unsigned frame=0;frame<count;++frame) {
            auto& key=clip.keys[frame];
            for (size_t component=0;component<CameraComponents.size();++component) {
                const auto channel=CameraComponents[component];
                key.*channel=static_cast<int16_t>(SignedWord(Word(keys,2*(component*count+frame))));
                const auto outgoing=SignedWord(Word(indices,2*(6*frame+component)));
                const auto incoming=frame ? SignedWord(Word(indices,2*(6*(frame-1)+component))) : -1;
                // The engine adds sampled deltas to each starting key. Moving either endpoint of
                // a sampled segment would require rebuilding its intermediate path.
                key.editable[component]=key.*channel!=-2 && outgoing<0 && incoming<0;
            }
            key.duration=static_cast<uint16_t>(Word(keys,2*(6*count+frame)));
        }
        table.clips.push_back(std::move(clip));
    }
    reader.Expect(Marker);
    if (reader.at!=map.cameras.size() || readKeys!=totalKeys)
        throw std::runtime_error("Invalid Wolf RPG camera data length.");
    for (size_t component=0;component<CameraComponents.size();++component) {
        const auto expected=Word(map.header,34+2*component);
        if (totalTweens[component]!=(expected==65535 ? 0u : expected))
            throw std::runtime_error("Invalid Wolf RPG camera tween table.");
    }
    return table;
}

std::string PatchCameras(const WolfMap& map,const WolfCameraClips& edited) {
    const auto original=DecodeCameras(map);
    if (edited.size()!=original.clips.size()) throw std::runtime_error("Keep the original Wolf RPG camera count.");
    std::string result(map.cameras);
    for (size_t index=0;index<edited.size();++index) {
        const auto& clip=edited[index];
        const auto& before=original.clips[index];
        const auto count=clip.keys.size();
        if (count!=before.keys.size() || clip.samplePeriod!=before.samplePeriod)
            throw std::runtime_error("Keep the original Wolf RPG camera keys and sample period.");
        for (size_t frame=0;frame<count;++frame) {
            const auto& key=clip.keys[frame];
            const auto& previous=before.keys[frame];
            if (key.duration!=previous.duration) throw std::runtime_error("Keep the original Wolf RPG camera timing.");
            for (size_t component=0;component<CameraComponents.size();++component) {
                const auto channel=CameraComponents[component];
                if (key.*channel==previous.*channel) continue;
                if (!previous.editable[component] || key.*channel==-2)
                    throw std::runtime_error("Keep inherited and tweened Wolf RPG camera axes.");
                PutWord(result,original.keyOffsets[index]+2*(component*count+frame),static_cast<uint16_t>(key.*channel));
            }
        }
    }
    return result;
}
}

bool IsWolfJ2meMap(std::string_view bytes) {
    return bytes.size()>=56 && Byte(bytes,0)==3 &&
        bytes.substr(46,4)==MediaMarker && bytes.substr(bytes.size()-4)==Marker;
}

WolfCameraClips ReadWolfJ2meCameras(std::string_view bytes) {
    return DecodeCameras(Read(bytes)).clips;
}

std::string ImportWolfJ2meMap(std::string_view bytes,std::string_view stem) {
    const auto map=Read(bytes);
    if (stem.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_-")!=stem.npos)
        throw std::runtime_error("Invalid Wolf RPG map name.");
    std::string text="Version 2\n{\n"+EntitySource({{"classname","worldspawn"},
        {"oe_native_map",std::string(stem)},{"oe_wolf_sprites","1"}});
    for (unsigned i=0;i<map.polygons.size();++i)
        text+=PolySource(Corners(map.polygons[i]),map.polygons[i].media,PolyTag,i);
    text+="}\n";
    const auto tile=Word(map.header,5),x=(tile%Side)*Cell+Cell/2,y=(tile/Side)*Cell+Cell/2;
    AddEntity(text,{{"classname","info_player_start"},{"oe_native_spawn","1"},
        {"origin",std::to_string(x)+" "+std::to_string(-int(y))+" "+std::to_string(Height(map,x/Step,y/Step))},
        {"angle",std::to_string(45*(Byte(map.header,7)&7))}});
    for (unsigned i=0;i<map.sprites.size();++i) {
        const auto& sprite=map.sprites[i];
        // Keep intentionally disabled native records and their script IDs in the archive.
        if ((sprite.flags&33)==33) continue;
        const bool standing=i<map.standing;
        const int z=Height(map,sprite.x,sprite.y)+int(sprite.z)-64;
        AddEntity(text,{{"classname","oe_wolf_sprite"},{"oe_native_index",std::to_string(i)},
            {"origin",std::to_string(sprite.x*Step)+" "+std::to_string(-int(sprite.y*Step))+" "+std::to_string(z)},
            {"oe_tile",std::to_string(sprite.media)},{"oe_standing",standing ? "1" : "0"},
            {"oe_wolf_flags",std::to_string(sprite.flags)},{"oe_frame",std::to_string(sprite.frame)},
            {"oe_image",std::string(Sprite)+std::to_string(sprite.media)}});
    }
    return text;
}

J2meCollision ReadWolfJ2meCollision(std::string_view bytes) { return CollisionBits(Read(bytes).tileFlags); }

J2meCollision PreviewWolfJ2meCollision(std::string_view original,const Scene&,const J2meCollisionOverrides& overrides) {
    return CollisionBits(TileEdits(Read(original),overrides));
}

namespace {
constexpr unsigned EventDisabled=1u<<19;
constexpr unsigned EventRecordSize=8;

std::vector<WolfJ2meEvent> EventRecords(const WolfMap& map) {
    std::vector<WolfJ2meEvent> events;
    events.reserve(map.events.size()/EventRecordSize);
    for (size_t offset=0;offset<map.events.size();offset+=EventRecordSize) {
        const auto address=Dword(map.events,offset);
        const auto flags=Dword(map.events,offset+4);
        const auto bytecodeOffset=address>>16;
        if (bytecodeOffset>=map.bytecode.size())
            throw std::runtime_error("A Wolf RPG map event points outside its bytecode section.");
        events.push_back({unsigned(events.size()),address&(Tiles-1),flags&~EventDisabled,
            bytecodeOffset,(flags&EventDisabled)!=0});
    }
    return events;
}
}

std::vector<WolfJ2meEvent> ReadWolfJ2meEvents(std::string_view source) {
    return EventRecords(Read(source));
}

std::string SetWolfJ2meEventEnabled(std::string_view source,unsigned ordinal,bool enabled) {
    const auto map=Read(source);
    const auto events=EventRecords(map);
    if (ordinal>=events.size()) throw std::runtime_error("Unknown Wolf RPG map event.");
    const auto& event=events[ordinal];
    const bool disabled=!enabled;
    if (event.disabled==disabled) return std::string(source);

    const auto offset=size_t(map.events.data()-source.data())+EventRecordSize*ordinal+4;
    std::string output(source);
    PutDword(output,offset,event.triggerBits|(disabled ? EventDisabled : 0u));
    PutDword(output,1,MapRevision(output,Dword(map.header,1)));
    return output;
}

std::string MoveWolfJ2meEventGroup(std::string_view source,unsigned ordinal,unsigned tile) {
    const auto map=Read(source);
    const auto events=EventRecords(map);
    if (ordinal>=events.size() || tile>=Tiles) throw std::runtime_error("Unknown Wolf RPG map event or tile.");
    const auto oldTile=events[ordinal].tile;
    if (tile==oldTile) return std::string(source);

    size_t first=events.size(),last=0,count=0;
    for (const auto& event:events) {
        if (event.tile==tile) throw std::runtime_error("The destination already has Wolf RPG map events.");
        if (event.tile!=oldTile) continue;
        first=std::min(first,size_t(event.ordinal));
        last=event.ordinal;
        ++count;
    }
    if (last-first+1!=count) throw std::runtime_error("Wolf RPG events on the source tile are not contiguous.");

    // The engine derives tile presence from these records. It uses ordinal IDs in scripts and saves.
    const auto start=size_t(map.events.data()-source.data());
    std::string output(source);
    for (size_t i=first;i<=last;++i) {
        const auto offset=EventRecordSize*i;
        PutDword(output,start+offset,(Dword(map.events,offset)&~(Tiles-1))|tile);
    }
    PutDword(output,1,MapRevision(output,Dword(map.header,1)));
    return output;
}

std::string AddWolfJ2meWall(std::string source,const Scene& scene,Vec3 first,Vec3 second,
    float low,float high,std::string_view material) {
    if (!scene.worldEnd || scene.worldEnd>=source.size()) throw std::runtime_error("The Wolf RPG map has no worldspawn.");
    const auto media=MediaId(material);
    const auto a=Coord(first.x), b=Coord(-first.y), c=Coord(second.x), d=Coord(-second.y);
    const auto bottom=Coord(low),top=Coord(high);
    if ((a==c && b==d) || bottom>=top)
        throw std::runtime_error("A Wolf RPG wall needs two different endpoints and a positive height.");
    const auto repeat=[](float length) { return std::clamp(int(std::lround(length*Step/4.f)),1,127); };
    const auto u=repeat(std::hypot(float(c)-a,float(d)-b)),v=repeat(float(top-bottom));
    source.insert(scene.worldEnd,PolySource({{a,b,bottom,0,v},{c,d,bottom,u,v},{c,d,top,u,0},{a,b,top,0,0}},
        media,NewWallTag,0));
    return source;
}

std::string CompileWolfJ2meMap(std::string_view original,const Scene& scene,const J2meCollisionOverrides& overrides,
    const WolfCameraClips* cameras) {
    const auto map=Read(original);
    if (scene.entities.empty() || !scene.worldEnd) throw std::runtime_error("The Wolf RPG map has no worldspawn.");
    std::vector<std::optional<Polygon>> edited(map.polyCount);
    std::vector<Polygon> newPolys;
    std::vector<Edge> lines=map.lines;
    std::set<unsigned> usedMedia;
    for (const auto& shape:scene.shapes) {
        if (shape.entity!=0) throw std::runtime_error("Place Wolf RPG geometry in worldspawn.");
        const auto index=ReadTag(shape.source,PolyTag);
        const auto material=shape.surfaces.empty() ? std::string_view{} : std::string_view(shape.surfaces.begin()->first);
        auto points=AuthoredCorners(shape);
        if (material.empty() && (!index || *index>=map.polyCount))
            throw std::runtime_error("A new Wolf RPG wall needs a valid native material.");
        const auto media=material.empty() ? map.polygons[*index].media : MediaId(material);
        if (!index) {
            usedMedia.insert(media);
            if (!ReadTag(shape.source,NewWallTag)) throw std::runtime_error("Use Draw wall line for new Wolf RPG walls.");
            const auto ends=WallEnds(points);
            if (!ends) throw std::runtime_error("A new Wolf RPG wall must be vertical and straight.");
            const auto leaf=LeafForPosition(map,points);
            const auto [a,b]=*ends;
            lines.push_back({a.first,a.second,b.first,b.second,0,leaf});
            const auto flags=(unsigned(points.size())-2)|(media>=257 ? 32u : 0u);
            newPolys.push_back({media,flags,leaf,std::move(points)});
            continue;
        }
        if (*index>=map.polyCount || edited[*index]) throw std::runtime_error("Unknown or duplicate Wolf RPG polygon.");
        const auto& native=map.polygons[*index];
        if (native.media!=media) usedMedia.insert(media);
        const auto sameCorners=points==Corners(native);
        auto replacement=native;
        replacement.media=media;
        replacement.flags=(native.flags&~32u)|(media>=257 ? 32u : 0u);
        if (!sameCorners) {
            auto candidate=native;
            if (native.points.size()==2 && points.size()==4) candidate.points={points[0],points[2]};
            else candidate.points=points;
            if (Corners(candidate)==points && candidate.points.size()==native.points.size())
                replacement.points=std::move(candidate.points);
            else {
                replacement.flags=(replacement.flags&~7u)|(unsigned(points.size())-2);
                replacement.points=std::move(points);
            }
        }
        edited[*index]=std::move(replacement);
    }

    // A native collision edge can be shared by several panels of one wall.
    // Leave it anchored when an unchanged panel still occupies the original segment.
    std::map<std::pair<XY,XY>,std::vector<size_t>> wallFaces;
    for (size_t i=0;i<map.polygons.size();++i) {
        if (auto ends=WallEnds(Corners(map.polygons[i]))) {
            if (ends->second<ends->first) std::swap(ends->first,ends->second);
            wallFaces[*ends].push_back(i);
        }
    }
    for (size_t i=0;i<map.lines.size();++i) {
        auto& line=lines[i];
        if ((line.flags&7)!=0) continue;
        const XY a{line.x1,line.y1},b{line.x2,line.y2};
        const auto faces=wallFaces.find(std::minmax(a,b));
        if (faces==wallFaces.end()) continue;
        std::optional<std::pair<XY,XY>> target;
        bool stillOccupied=false;
        for (const auto index:faces->second) {
            if (!edited[index]) continue;
            auto next=WallEnds(Corners(*edited[index]));
            if (!next) continue;
            if (std::minmax(next->first,next->second)==std::minmax(a,b)) { stillOccupied=true; break; }
            const auto previous=WallEnds(Corners(map.polygons[index]));
            if (previous->first!=a) std::swap(next->first,next->second);
            if (target && *target!=*next)
                throw std::runtime_error("Adjacent Wolf RPG wall panels must move together to keep their collision.");
            target=next;
        }
        if (stillOccupied) continue;
        if (!target) { line.flags=(line.flags&8)|4; continue; }
        line.x1=target->first.first; line.y1=target->first.second;
        line.x2=target->second.first; line.y2=target->second.second;
    }

    std::string header(map.header);
    auto flags=TileEdits(map,overrides);
    if (scene.hasSpawn) {
        const auto x=unsigned(std::clamp(scene.spawn.x,0.f,2047.f))/Cell;
        const auto y=unsigned(std::clamp(-scene.spawn.y,0.f,2047.f))/Cell;
        const auto tile=y*Side+x;
        if (TileFlags(flags,tile)&1) throw std::runtime_error("The Wolf RPG player starts on a blocked tile.");
        PutWord(header,5,tile);
        header[7]=char((std::lround(scene.yaw/45.f)+8)&7);
    }

    auto sprites=map.sprites;
    std::vector<bool> seen(sprites.size());
    for (const auto& object:scene.objects) {
        if (object.entity>=scene.entities.size() || Field(scene.entities[object.entity],"classname")!="oe_wolf_sprite")
            throw std::runtime_error("Use native Wolf RPG sprites on this map.");
        const auto x=Coord(object.origin.x),y=Coord(-object.origin.y);
        if (!ValidMedia(unsigned(object.tile))) throw std::runtime_error("Invalid Wolf RPG sprite media ID.");
        const auto media=unsigned(object.tile);
        if (object.spriteIndex<0) {
            usedMedia.insert(media);
            const auto z=std::lround(object.origin.z-Height(map,x,y)+64);
            if (object.standing || z<0 || z>255 || sprites.size()>=255)
                throw std::runtime_error("A new Wolf RPG sprite needs a valid height and a free sprite slot.");
            sprites.push_back({x,y,media,(object.flags&~64u)|(media>=257 ? 64u : 0u),unsigned(z),object.frame});
            continue;
        }
        const auto index=unsigned(object.spriteIndex);
        if (index>=map.sprites.size() || seen[index]) throw std::runtime_error("Unknown or duplicate Wolf RPG sprite.");
        seen[index]=true;
        auto& sprite=sprites[index];
        if (sprite.media!=media) usedMedia.insert(media);
        const bool standing=index<map.standing;
        if (standing!=object.standing) throw std::runtime_error("Wolf RPG sprite height group cannot be changed.");
        if (!standing) {
            const auto z=std::lround(object.origin.z-Height(map,x,y)+64);
            if (z<0 || z>255) throw std::runtime_error("Wolf RPG sprite height is out of range.");
            sprite.z=unsigned(z);
            sprite.frame=object.frame;
        }
        sprite.x=x; sprite.y=y; sprite.media=media;
        sprite.flags=(object.flags&~64u)|(media>=257 ? 64u : 0u);
    }
    if (ManagesSprites(scene)) for (size_t i=0;i<seen.size();++i) if (!seen[i]) sprites[i].flags|=33;
    std::string spriteXY(sprites.size()*3,'\0'),spriteFlags,spriteZ,spriteFrames;
    for (size_t i=0;i<sprites.size();++i) {
        const auto& sprite=sprites[i];
        spriteXY[i]=char(sprite.x); spriteXY[sprites.size()+i]=char(sprite.y);
        spriteXY[sprites.size()*2+i]=char(sprite.media>=257 ? sprite.media-257 : sprite.media);
        AppendWord(spriteFlags,sprite.flags);
        if (i>=map.standing) { spriteZ.push_back(char(sprite.z)); spriteFrames.push_back(char(sprite.frame)); }
    }
    PutWord(header,25,unsigned(sprites.size()-map.standing));

    for (size_t i=0;i<map.media.size();i+=2) usedMedia.erase(Word(map.media,i));
    std::string media(map.media);
    for (const auto id:usedMedia) AppendWord(media,id);

    const bool polysChanged=!newPolys.empty() || !std::equal(map.polygons.begin(),map.polygons.end(),edited.begin(),
        [](const Polygon& a,const auto& b) { return b && a==*b; });
    const bool linesChanged=lines!=map.lines;
    std::string children(map.children),bounds(map.bounds),leafData(map.leafData),polyData(map.polyData),lineData(map.lineData);
    std::vector<Bounds> updatedBounds;
    for (unsigned i=0;i<map.nodes;++i) updatedBounds.push_back({Byte(bounds,i*2),Byte(bounds,2*map.nodes+i*2),
        Byte(bounds,i*2+1),Byte(bounds,2*map.nodes+i*2+1)});
    if (polysChanged) {
        std::vector<std::vector<const Polygon*>> byLeaf(map.leafCount);
        for (const auto& poly:edited) if (poly) byLeaf[poly->leaf].push_back(&*poly);
        for (const auto& poly:newPolys) byLeaf[poly.leaf].push_back(&poly);
        std::string textures,properties,x,y,z,u,v;
        for (unsigned i=0;i<map.leafCount;++i) {
            const auto& leaf=map.leaves[i];
            const auto& polygons=byLeaf[i];
            if (polygons.size()>127 || textures.size()>65535 || x.size()>65535)
                throw std::runtime_error("Wolf RPG BSP polygon storage is full in this leaf.");
            PutWord(leafData,i*2,unsigned(x.size()));
            PutWord(leafData,(map.leafCount+i)*2,unsigned(textures.size()));
            PutWord(children,leaf.node*2,i|(unsigned(polygons.size())<<9));
            for (const auto* poly:polygons) {
                textures.push_back(char(poly->media>=257 ? poly->media-257 : poly->media));
                properties.push_back(char(poly->flags));
                for (const auto& point:poly->points) {
                    x.push_back(char(point.x)); y.push_back(char(point.y)); z.push_back(char(point.z));
                    u.push_back(char(point.u)); v.push_back(char(point.v));
                    updatedBounds[leaf.node].Include(point.x,point.y);
                }
            }
        }
        if (textures.size()>65535 || x.size()>65535) throw std::runtime_error("Too much Wolf RPG geometry.");
        PutWord(header,19,unsigned(textures.size()));
        PutWord(header,21,unsigned(x.size()));
        polyData=textures+properties+x+y+z+u+v;
    }
    if (linesChanged) {
        if (lines.size()>1023) throw std::runtime_error("Wolf RPG supports at most 1023 collision lines.");
        std::vector<std::vector<Edge>> byLeaf(map.leafCount);
        for (const auto& line:lines) byLeaf[line.leaf].push_back(line);
        std::string packed((lines.size()+1)/2,'\0'),x,y;
        unsigned index=0;
        for (unsigned i=0;i<map.leafCount;++i) {
            const auto& leaf=map.leaves[i];
            const auto& edges=byLeaf[i];
            if (edges.size()>63) throw std::runtime_error("Wolf RPG BSP collision storage is full in this leaf.");
            PutWord(children,(map.nodes+leaf.node)*2,index|(unsigned(edges.size())<<10));
            for (const auto& edge:edges) {
                x.push_back(char(edge.x1)); x.push_back(char(edge.x2));
                y.push_back(char(edge.y1)); y.push_back(char(edge.y2));
                packed[index/2]=char(Byte(packed,index/2)|(edge.flags<<((index%2)*4)));
                updatedBounds[leaf.node].Include(edge.x1,edge.y1);
                updatedBounds[leaf.node].Include(edge.x2,edge.y2);
                ++index;
            }
        }
        PutWord(header,15,unsigned(lines.size()));
        lineData=packed+x+y;
    }
    if (polysChanged || linesChanged) {
        std::vector<unsigned char> state(map.nodes);
        const auto update=[&](auto& self,unsigned i) -> Bounds {
            if (state[i]==1) throw std::runtime_error("Wolf RPG BSP has a cycle.");
            if (state[i]==2) return updatedBounds[i];
            state[i]=1;
            auto& b=updatedBounds[i];
            if (Word(map.offsets,i*2)!=65535) {
                b.Include(self(self,Word(map.children,i*2)));
                b.Include(self(self,Word(map.children,(map.nodes+i)*2)));
            }
            bounds[i*2]=char(b.x1); bounds[i*2+1]=char(b.x2);
            bounds[2*map.nodes+i*2]=char(b.y1); bounds[2*map.nodes+i*2+1]=char(b.y2);
            state[i]=2;
            return b;
        };
        update(update,0);
    }

    std::string output=header;
    output+=MediaMarker;
    AppendWord(output,unsigned(media.size()/2));
    output+=media;
    output+=MediaMarker;
    for (const auto block:{map.normals,map.offsets,map.normalIds,std::string_view(children),std::string_view(bounds),
        std::string_view(leafData),std::string_view(polyData),std::string_view(lineData),map.heights,
        std::string_view(spriteXY),std::string_view(spriteFlags),std::string_view(spriteZ),std::string_view(spriteFrames),
        map.functions,map.events,map.bytecode}) AddBlock(output,block);
    if (cameras) output+=PatchCameras(map,*cameras);
    else output+=map.cameras;
    AddBlock(output,flags);
    if (output!=original) PutDword(output,1,MapRevision(output,Dword(map.header,1)));
    return output;
}
} // namespace oeedit
