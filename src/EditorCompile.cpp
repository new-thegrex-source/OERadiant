#include "EditorCompile.h"
#include "EditorNative.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <iomanip>
#include <locale>
#include <sstream>
#include <stdexcept>

namespace oeedit {
namespace {
bool TexturePath(const std::string& name) {
    return name.size()>=9 && !_strnicmp(name.c_str(),"textures/",9);
}
void ValidateWord(const std::string& value) {
    if (value.find_first_of("\"\r\n")!=value.npos)
        throw std::runtime_error("An exported material or entity has a quote or newline.");
}
std::string EntityText(const Scene& scene) {
    std::string out;
    for (const auto& entity : scene.entities) {
        out+="{\n";
        for (const auto& [name,value] : entity) {
            ValidateWord(name);
            ValidateWord(value);
            out+='"'+name+"\" \""+value+"\"\n";
        }
        out+="}\n";
    }
    return out;
}
void CheckScene(const Scene& scene) {
    if (!scene.worldEnd || scene.surfaces.empty()) throw std::runtime_error("The map needs worldspawn and geometry.");
}
struct Binary {
    std::string data;
    template<class T> void Write(const T& value) {
        data.append(reinterpret_cast<const char*>(&value),sizeof(T));
    }
    template<class... T> void Put(const T&... values) { (Write(values),...); }
};
static_assert(sizeof(float)==4 && sizeof(int)==4 && sizeof(Vec3)==12);
struct Bounds {
    Vec3 lo{1e8f,1e8f,1e8f},hi{-1e8f,-1e8f,-1e8f};
    void Add(Vec3 p) {
        lo={std::min(lo.x,p.x),std::min(lo.y,p.y),std::min(lo.z,p.z)};
        hi={std::max(hi.x,p.x),std::max(hi.y,p.y),std::max(hi.z,p.z)};
    }
};
}

bool MapHasAuthoredSprites(const Scene& scene) {
    return !scene.entities.empty() && scene.entities.front().count("oe_sprites_authored")!=0;
}

Entity NativeSpriteKeys(const PlacedObject& object,const std::string& nativeMap) {
    std::ostringstream origin;
    origin.imbue(std::locale::classic());
    origin<<std::setprecision(9)<<object.origin.x<<' '<<object.origin.y<<' '<<object.origin.z;
    return {{"classname","oe_sprite"},{"origin",origin.str()},{"oe_tile",std::to_string(object.tile)},
        {"oe_frame",std::to_string(object.frame)},{"oe_flags",std::to_string(object.flags)},
        {"oe_standing",object.standing ? "1" : "0"},{"oe_native_index",std::to_string(object.spriteIndex)},
        {"oe_native_map",nativeMap}};
}

std::string MaterializeMapSprites(std::string source,const Scene& scene,const std::string& nativeMap,
                                  const std::vector<PlacedObject>& nativeObjects) {
    if (nativeMap.empty() || scene.entities.empty() || MapHasAuthoredSprites(scene)) return source;
    auto world=scene.entities.front();
    const auto classname=world.find("classname");
    if (classname==world.end() || classname->second!="worldspawn") return source;
    world.try_emplace("oe_native_map",nativeMap);
    world["oe_sprites_authored"]="1";
    source=ReplaceEntityKeys(std::move(source),scene.entityLocations.front(),world);
    std::set<int> edited;
    for (const auto& object:scene.objects)
        if (object.rawSprite && object.spriteIndex>=0) edited.insert(object.spriteIndex);
    for (const auto& object:nativeObjects)
        if (object.rawSprite && !edited.count(object.spriteIndex))
            source+="\n{\n"+EntitySource(NativeSpriteKeys(object,nativeMap))+"}\n";
    return source;
}

std::string CompileProc(const Scene& scene) {
    CheckScene(scene);
    std::ostringstream out;
    out.imbue(std::locale::classic());
    int surfaces=0;
    for (const auto& [name,vertices] : scene.surfaces)
        if (!vertices.empty() && name!="textures/common/caulk" && name!="common/caulk") ++surfaces;
    if (surfaces==0) throw std::runtime_error("The map has no visible surfaces.");
    out << std::setprecision(9) << "mapProcFile003\nmodel { \"_area0\" " << surfaces << "\n";
    for (const auto& [name,vertices] : scene.surfaces) {
        if (vertices.empty() || name=="textures/common/caulk" || name=="common/caulk") continue;
        ValidateWord(name);
        const auto material=TexturePath(name) || scene.id4 ? name : "textures/"+name;
        out << "{ \"" << material << "\" " << vertices.size() << ' ' << vertices.size() << '\n';
        for (const auto& v : vertices)
            out << "( " << v.p.x << ' ' << v.p.y << ' ' << v.p.z << ' ' << v.s << ' ' << v.t
                << ' ' << v.n.x << ' ' << v.n.y << ' ' << v.n.z << " )\n";
        for (size_t i=0;i<vertices.size();i+=3) out << i << ' ' << i+1 << ' ' << i+2 << '\n';
        out << "}\n";
    }
    out << "}\ninterAreaPortals { 1 0 }\nnodes { 0 }\n";
    return out.str();
}

std::string CompileBsp(const Scene& scene) {
    CheckScene(scene);
    enum { Entities, Shaders, Planes, Nodes, Leafs, LeafSurfaces, LeafBrushes, Models, Brushes, BrushSides,
        DrawVerts, DrawIndexes, Fogs, Surfaces, Lightmaps, LightGrid, Visibility, Count };
    std::array<Binary,Count> lumps{};
    auto& l=lumps;
    l[Entities].data=EntityText(scene);
    l[Entities].data.push_back(0);
    std::map<std::string,int> shaders;
    auto shader=[&](const std::string& name,int surfaceFlags,int contentFlags) {
        auto found=shaders.find(name);
        if (found!=shaders.end()) return found->second;
        if (name.size()>=64) throw std::runtime_error("An IBSP shader name exceeds 63 bytes.");
        const int index=static_cast<int>(shaders.size());
        shaders.emplace(name,index);
        l[Shaders].data+=name;
        l[Shaders].data.append(64-name.size(),0);
        l[Shaders].Put(surfaceFlags,contentFlags);
        return index;
    };
    constexpr int ContentsSolid=1, SurfaceNoDraw=0x80;
    const int caulk=shader("textures/common/caulk",SurfaceNoDraw,ContentsSolid);
    Bounds bounds;
    int surfaceCount=0, first=0;
    for (const auto& [name,vertices] : scene.surfaces) {
        for (const auto& v : vertices) bounds.Add(v.p);
        if (vertices.empty() || name=="textures/common/caulk" || name=="common/caulk") continue;
        const auto material=TexturePath(name) ? name : "textures/"+name;
        const int index=shader(material,0,0);
        for (size_t i=0;i<vertices.size();i+=900) {
            const int n=static_cast<int>(std::min<size_t>(900,vertices.size()-i));
            for (int j=0;j<n;++j) {
                const auto& v=vertices[i+j];
                l[DrawVerts].Put(v.p,v.s,v.t,0.f,0.f,v.n,uint32_t(0xffffffff));
                l[DrawIndexes].Write(j);
            }
            const std::array<int,12> ints{index,-1,3,first,n,first,n,-1,0,0,0,0};
            l[Surfaces].Put(ints,std::array<float,12>{},0,0);
            l[LeafSurfaces].Write(surfaceCount++);
            first+=n;
        }
    }
    if (!surfaceCount) throw std::runtime_error("The map has no visible surfaces.");
    int planeCount=0;
    const auto plane=[&](Vec3 n,float dist) {
        const int index=planeCount;
        l[Planes].Put(n,dist,n*(-1),-dist);
        planeCount+=2;
        return index;
    };
    const int root=plane({1,0,0},0);
    int sideCount=0, brushCount=0;
    for (const auto& brush : scene.collision) {
        const int before=sideCount;
        for (const auto& face : brush.planes) {
            l[BrushSides].Put(plane(face.normal,face.distance),caulk);
            ++sideCount;
        }
        l[Brushes].Put(before,sideCount-before,caulk);
        l[LeafBrushes].Write(brushCount++);
    }
    const std::array<int,3> lo{int(std::floor(bounds.lo.x))-32,int(std::floor(bounds.lo.y))-32,
        int(std::floor(bounds.lo.z))-32}, hi{int(std::ceil(bounds.hi.x))+32,int(std::ceil(bounds.hi.y))+32,
        int(std::ceil(bounds.hi.z))+32};
    l[Nodes].Put(root,-1,-1,lo,hi);
    l[Leafs].Put(0,0,lo,hi,0,surfaceCount,0,brushCount);
    l[Models].Put(Vec3{float(lo[0]),float(lo[1]),float(lo[2])},Vec3{float(hi[0]),float(hi[1]),float(hi[2])},
        0,surfaceCount,0,brushCount);
    l[Visibility].Put(1,1,uint8_t(1));
    Binary header;
    header.data="IBSP";
    header.Write(46);
    size_t offset=8+Count*8;
    for (const auto& lump : l) {
        offset=(offset+3)&~size_t(3);
        if (offset+lump.data.size()>=0x7fffffff) throw std::runtime_error("IBSP exceeds the file size limit.");
        header.Put(static_cast<int>(offset),static_cast<int>(lump.data.size()));
        offset+=lump.data.size();
    }
    for (const auto& lump : l) {
        header.data.append((4-header.data.size()%4)%4,0);
        header.data+=lump.data;
    }
    return std::move(header.data);
}

std::string CompileNativeObjects(const Scene& scene, Game game, std::string_view original) {
    // Retain native BSP nodes, geometry, and executable events. Line indices must not change.
    const bool oe1=game==Game::OE1;
    const size_t header=oe1 ? 39 : 25;
    const size_t lineSize=oe1 ? 9 : 10;
    const auto error=[] { return std::runtime_error("Invalid or truncated native BSP template."); };
    if (original.size()<header+2 || uint8_t(original.front())!=(game==Game::OE2 ? 10 : 7))
        throw error();
    const auto u16=[&](size_t offset) {
        if (offset+2>original.size()) throw error();
        return unsigned(uint8_t(original[offset])) | unsigned(uint8_t(original[offset+1]))<<8;
    };
    const size_t lineCountPos=header+2+10*u16(header);
    const size_t lines=u16(lineCountPos), firstLine=lineCountPos+2;
    const size_t spriteStart=firstLine+lines*lineSize;
    if (spriteStart+4>original.size()) throw error();
    const auto* data=reinterpret_cast<const uint8_t*>(original.data());
    const auto* tail=data+spriteStart;
    auto sprites=ReadSprites(game,tail,data+original.size());
    const auto originalSpriteCount=sprites.size();
    std::string result(original.substr(0,spriteStart));
    for (size_t i=0;i<scene.entities.size();++i) {
        const auto& keys=scene.entities[i];
        if (!keys.count("oe_native_spawn") || !scene.entityLocations[i].hasPosition) continue;
        const auto pos=scene.entityLocations[i].position;
        if (pos.x<0 || pos.x>=2048 || pos.y>0 || pos.y<=-2048)
            throw std::runtime_error("The native start must be inside the 32x32 tile grid.");
        const auto yaw=keys.find("angle");
        const double angle=yaw==keys.end() ? 0 : std::stod(yaw->second);
        if (!std::isfinite(angle)) throw std::runtime_error("Invalid native start angle.");
        constexpr int directions[]={1,4,2,5,0,7,3,6};
        const int step=(int(std::lround(std::fmod(angle,360.)/45.))+8)%8;
        const int tile=int(pos.x)/64 + int(-pos.y)/64*32;
        const size_t start=oe1 ? 31 : 17;
        result[start]=char(tile);
        result[start+1]=char(tile>>8);
        result[start+2]=char(directions[step]);
    }
    std::map<size_t,bool> modifiedLines;
    std::set<size_t> modifiedSprites;
    for (const auto& object : scene.objects) {
        if (object.levelExit) continue;
        const auto origin=object.rawSprite ? object.origin-NativeSpriteOffset(game,object.flags) : object.origin;
        if (origin.x<0 || origin.x>2040 || origin.y>0 || origin.y<-2040 ||
            std::fmod(origin.x,8.f)!=0 || std::fmod(origin.y,8.f)!=0)
            throw std::runtime_error("Native object coordinates must fit the 32x32 grid in +X/-Y on an 8-unit snap.");
        const int x=int(origin.x),y=-int(origin.y);
        if (object.rawSprite) {
            const int bias=oe1 ? 0 : 32;
            if (origin.z<-bias || origin.z>255-bias || std::floor(origin.z)!=origin.z)
                throw std::runtime_error("Sprite height cannot be stored in the native BSP.");
            Sprite sprite{x,y,int(origin.z),unsigned(object.tile),object.frame,object.flags,false};
            if (object.spriteIndex>=0) {
                const auto index=size_t(object.spriteIndex);
                if (index>=originalSpriteCount || !modifiedSprites.insert(index).second)
                    throw std::runtime_error("The map has an invalid or duplicate original BSP sprite index.");
                sprite.standing=object.standing && sprites[index].standing && sprite.z==32 &&
                    (game==Game::DS || sprite.frame==0);
                sprites[index]=sprite;
            } else {
                if (sprites.size()>=700) throw std::runtime_error("Native sprite limit reached.");
                sprites.push_back(sprite);
            }
        } else if (object.door) {
            if (object.tile!=16 && object.tile!=18)
                throw std::runtime_error("Native door tiles supported here are 16 (ordinary) and 18 (locked).");
            const bool alongY=object.angle%180!=0;
            size_t match=result.npos;
            for (size_t i=0;i<lines;++i) {
                const size_t p=firstLine+i*lineSize;
                const int ax=8*data[p], ay=8*data[p+1], bx=8*data[p+2], by=8*data[p+3];
                const bool atDoor=alongY ? ax==x && bx==x && ay+by==2*y && std::abs(ay-by)==64
                                         : ay==y && by==y && ax+bx==2*x && std::abs(ax-bx)==64;
                if (!atDoor) continue;
                if (match!=result.npos) throw std::runtime_error("More than one native line matches this door.");
                match=p;
            }
            if (match==result.npos || !modifiedLines.emplace(match,true).second)
                throw std::runtime_error("Center each door on a different existing 64-unit native line with the correct axis.");
            result[match+4]=char(object.tile);
            if (game==Game::OE2) result[match+5]=char(object.tile);
            const size_t flag=match+lineSize-4;
            // Original interactive door segments use axis bits and the wall-face orientation.
            result[flag]=char(uint8_t(result[flag]) | 5u);
            result[flag+1]=char((uint8_t(result[flag+1]) & ~7u) |
                (alongY ? 2u : 1u) | (object.tile==18 ? 4u : 0u));
            if (game==Game::OE2) result[flag+2]=char(uint8_t(result[flag+2]) | 1u);
        } else {
            if (sprites.size()>=700) throw std::runtime_error("Native sprite limit reached.");
            // Placed records follow existing sprites. Keep every old index used by bytecode.
            const float z=origin.z+32;
            const int bias=oe1 ? 0 : 32;
            if (z<-bias || z>255-bias || std::floor(z)!=z)
                throw std::runtime_error("Object height cannot be stored in the native BSP.");
            sprites.push_back({x,y,int(z),unsigned(object.tile),0,0,false});
        }
    }
    // Floor-height records are one prefix. Convert the necessary suffix in place to keep event indices.
    auto placed=std::find_if(sprites.begin(),sprites.end(),[](const Sprite& s) { return !s.standing; });
    for (;placed!=sprites.end();++placed) placed->standing=false;
    const auto block=WriteSprites(game,sprites);
    result.append(reinterpret_cast<const char*>(block.data()),block.size());
    result.append(original.substr(static_cast<size_t>(tail-data)));
    return result;
}
}
