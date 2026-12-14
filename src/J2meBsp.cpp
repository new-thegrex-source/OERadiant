#include "J2meBsp.h"
#include "EditorNative.h"
#include "J2meScripts.h"

#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <locale>
#include <optional>
#include <sstream>
#include <stdexcept>

namespace oeedit {
namespace {

constexpr int MapSide=J2meCollisionSide, TileSize=J2meCollisionTileSize, CoordStep=8, MaxLines=750;
constexpr uint8_t NoWallOverride=255;
constexpr int RetailSpriteX=15, RetailSpriteY=16, RetailSpriteTile=17;
constexpr int RetailSpriteFlags=18, RetailSpriteZ=19, RetailSpriteFrame=20;
constexpr unsigned NativeSpriteHidden=0x0001u, NativeSpriteNoEntity=0x0020u;
constexpr int NativeHeaderSize=25;
constexpr auto LineTag=std::string_view("// j2me_line ");
constexpr auto NewWallTag=std::string_view("// j2me_wall ");
constexpr auto NewDoorTag=std::string_view("// j2me_door ");
constexpr auto FlatTag=std::string_view("// j2me_flat ");
constexpr auto WallMaterial=std::string_view("textures/oe2/wall_");
constexpr auto FlatMaterial=std::string_view("textures/oe2/flat_");
constexpr float Tolerance=0.01f;
using Tiles=J2meCollision;
using Point=std::array<int,2>;
using FlatIds=std::array<uint8_t,MapSide*MapSide>;

struct RetailLayout {
    Game game;
    size_t headerSize, spawn, angle, floor, ceiling, color;
    size_t nodes, lines, standing, placed;
};
constexpr RetailLayout RetailOe1{Game::OE1,56,32,34,37,38,21,40,42,44,46};
constexpr RetailLayout RetailOe2{Game::OE2,53,15,17,22,23,7,41,43,45,47};

struct Line {
    Point from{},to{};
    int front{},back{};
    unsigned flags{};
    std::array<uint8_t,2> wallOverride{NoWallOverride,NoWallOverride};
};
struct Geometry {
    std::vector<Line> lines;
    std::bitset<MaxLines> scriptedWalls;
    std::array<int,16> materials{};
    std::bitset<16> usedMaterials;
    std::array<FlatIds,2> flatIds{};
    std::array<unsigned,2> flatColors{};
    Tiles solid;
    int floor{},ceiling{},spawn{},direction{},lineStart{},lineEnd{};
    int defaultTexture{};
    Game game=Game::OE2;
    bool retail{},colorFlats{};
};

struct RetailSprite {
    Vec3 center;
    int tile;
    unsigned flags,frame;
    bool standing;
};

unsigned Little(const uint8_t* bytes,int count=2) {
    unsigned value=0;
    for (int i=0;i<count;++i) value|=unsigned(bytes[i])<<(i*8);
    return value;
}
void Put(std::string& dst,unsigned value,int count) {
    for (int i=0;i<count;++i) dst+=char(value>>(i*8));
}
void Put16(std::vector<uint8_t>& dst,size_t at,unsigned value) {
    dst[at]=uint8_t(value);
    dst[at+1]=uint8_t(value>>8);
}

void Put32(std::vector<uint8_t>& dst,size_t at,unsigned value) {
    Put16(dst,at,value);
    Put16(dst,at+2,value>>16);
}

void AdvanceWorldRevision(std::vector<uint8_t>& header) {
    Put16(header,1,Little(header.data()+1)%65535+1);
}

const RetailLayout& Layout(const J2meMapChunks& chunks) {
    const auto error=[] { return std::runtime_error("Expected a retail J2ME version 9 or 11 map with 25 sections."); };
    if (chunks.size()!=25 || chunks.front().empty()) throw error();
    const auto& header=chunks.front();
    if (header[0]==11 && header.size()==RetailOe1.headerSize+256) return RetailOe1;
    if (header[0]==9 && header.size()==RetailOe2.headerSize+256) return RetailOe2;
    throw error();
}

uint8_t SolidMask(size_t tile) {
    return uint8_t(1u<<(2*(tile%4)));
}

Tiles ReadSolid(const std::vector<uint8_t>& header,const RetailLayout& layout) {
    Tiles solid;
    for (size_t tile=0;tile<solid.size();++tile)
        solid[tile]=(header[layout.headerSize+tile/4]&SolidMask(tile))!=0;
    return solid;
}

std::vector<RetailSprite> ReadRetailSpriteTable(const J2meMapChunks& chunks) {
    const auto invalid=[] { return std::runtime_error("Invalid retail J2ME sprite data."); };
    const auto& layout=Layout(chunks);
    const auto* header=chunks.front().data();
    const size_t standing=Little(header+layout.standing), placed=Little(header+layout.placed);
    const size_t count=standing+placed;
    if (chunks[RetailSpriteX].size()!=count || chunks[RetailSpriteY].size()!=count ||
        chunks[RetailSpriteTile].size()!=count || chunks[RetailSpriteFlags].size()!=2*count ||
        chunks[RetailSpriteZ].size()!=placed || chunks[RetailSpriteFrame].size()!=placed) throw invalid();
    std::vector<RetailSprite> sprites;
    sprites.reserve(count);
    for (size_t i=0;i<count;++i) {
        const auto flags=Little(chunks[RetailSpriteFlags].data()+2*i);
        const bool atStandingHeight=i<standing;
        const int z=atStandingHeight ? 32 : int(chunks[RetailSpriteZ][i-standing])-(layout.game==Game::OE1 ? 0 : 32);
        const unsigned frame=atStandingHeight ? 0u : chunks[RetailSpriteFrame][i-standing]&15u;
        sprites.push_back({{float(chunks[RetailSpriteX][i]*CoordStep),float(-chunks[RetailSpriteY][i]*CoordStep),float(z)},
            chunks[RetailSpriteTile][i],flags,frame,atStandingHeight});
    }
    return sprites;
}

unsigned EditorSpriteFlags(unsigned flags) {
    // Translate native wall orientation, texture, mirroring and sidedness to the editor flags.
    return ((flags&0x1f00u)>>5)|((flags&0x40u)>>4)|((flags&0x2u)<<7)|
        ((flags&0x10u) ? J2meSpriteTwoSided : 0u);
}

bool Same(const Line& a,const Line& b) {
    return a.from==b.from && a.to==b.to && a.front==b.front && a.back==b.back &&
        a.flags==b.flags && a.wallOverride==b.wallOverride;
}

bool StaticTexture(int texture) {
    return texture!=18 && texture!=19 && texture!=24 && texture!=255;
}

bool LocalWallIds(const Geometry& map) { return map.retail && map.game==Game::OE2; }
int Material(const Geometry& map,int index) { return LocalWallIds(map) ? map.materials[index] : index; }
int WallMaterialId(const Geometry& map,int slot,uint8_t override) {
    return override==NoWallOverride ? Material(map,slot) : override;
}

bool IsWallCommand(unsigned opcode) { return opcode==12 || opcode==13 || opcode==15 || opcode==16; }

bool RetailWallEntity(const Geometry& map,const Line& line) {
    const auto texture=Material(map,line.back);
    if (map.game==Game::OE1) {
        if (line.flags&2u) return false;
        return (texture>=16 && texture<=26 && texture!=17) || (texture>=184 && texture<=186) ||
            (texture>=251 && texture<=254);
    }
    return (texture==2 && (line.flags&2u)) || texture==18 || texture==19 || texture==23 ||
        texture==24 || (texture>=27 && texture<=29) || (texture>=249 && texture<=254);
}

bool Interactive(const Geometry& map,const Line& line) {
    if (map.retail) {
        // OE1 also registers these lines as the geometry for separate wall-mounted sprites.
        return RetailWallEntity(map,line) || (map.game==Game::OE1 && (line.flags&2u)) ||
            Material(map,line.front)==24;
    }
    return (line.flags&0x20)!=0 || line.front==18 || line.front==19;
}

void PickDefaultTexture(Geometry& map) {
    std::array<int,256> counts{};
    for (const auto& line:map.lines)
        if (!Interactive(map,line) && line.from!=line.to) ++counts[line.front];
    const auto strongest=std::max_element(counts.begin(),counts.end());
    if (*strongest) map.defaultTexture=int(strongest-counts.begin());
    else if (LocalWallIds(map)) {
        const auto fallback=std::find_if(map.materials.begin(),map.materials.end(),StaticTexture);
        if (fallback==map.materials.end()) throw std::runtime_error("This J2ME map has no static wall texture.");
        map.defaultTexture=int(fallback-map.materials.begin());
    }
}

void ReadNativeFlats(Geometry& map,std::string_view bytes) {
    // Without tile data the port uses logical flat 0 for floors and 1 for ceilings.
    map.flatIds[1].fill(1);
    const auto* data=reinterpret_cast<const uint8_t*>(bytes.data());
    size_t offset=map.lineEnd;
    const size_t sprites=4+Little(data+offset)*5+Little(data+offset+2)*7;
    if (sprites+2>bytes.size()-offset) return;
    offset+=sprites;
    const size_t events=2+Little(data+offset)*6;
    if (events+2>bytes.size()-offset) return;
    offset+=events;
    const size_t commands=2+Little(data+offset)*9;
    constexpr size_t tileFlags=MapSide*MapSide/2;
    if (commands+tileFlags+2*MapSide*MapSide>bytes.size()-offset) return;
    offset+=commands+tileFlags;
    for (auto& ids:map.flatIds) {
        std::copy_n(data+offset,ids.size(),ids.begin());
        offset+=ids.size();
    }
}

Geometry ReadNative(std::string_view bytes) {
    const auto* data=reinterpret_cast<const uint8_t*>(bytes.data());
    if (bytes.size()<NativeHeaderSize+2 || data[0]!=10)
        throw std::runtime_error("Expected a J2ME version 10 BSP.");
    Geometry map;
    const auto nodes=Little(data+NativeHeaderSize);
    const size_t linesAt=NativeHeaderSize+2+nodes*10;
    if (nodes>400 || linesAt+2>bytes.size()) throw std::runtime_error("Invalid J2ME BSP nodes.");
    const auto count=Little(data+linesAt);
    const auto start=linesAt+2;
    if (count>MaxLines || start+count*10+4>bytes.size()) throw std::runtime_error("Invalid J2ME BSP lines.");
    map.lineStart=int(start);
    map.lineEnd=int(start+count*10);
    map.spawn=Little(data+17);
    map.direction=data[19];
    map.floor=data[22];
    map.ceiling=data[23];
    if (!map.ceiling || map.ceiling==128) map.ceiling=64;
    if (map.ceiling<=map.floor) map.ceiling=map.floor+64;
    for (unsigned i=0;i<count;++i) {
        const auto* line=data+start+i*10;
        map.lines.push_back({{line[0],line[1]},{line[2],line[3]},line[4],line[5],Little(line+6,4)});
    }
    ReadNativeFlats(map,bytes);
    PickDefaultTexture(map);
    return map;
}

Geometry ReadRetail(const J2meMapChunks& chunks,std::string_view externalFlats,
                    const J2meWallOverrides& walls={}) {
    const auto& layout=Layout(chunks);
    const auto* header=chunks.front().data();
    const auto nodes=Little(header+layout.nodes), lines=Little(header+layout.lines);
    if (!nodes || nodes>400 || lines>MaxLines) throw std::runtime_error("Invalid retail J2ME geometry counts.");
    if (!walls.empty() && (layout.game!=Game::OE2 || walls.size()!=lines))
        throw std::runtime_error("Extended wall textures do not match this J2ME map.");
    for (size_t section=1;section<=14;++section) {
        const size_t count=section<=8 ? nodes : lines;
        const size_t width=section==7 || section==8 || section==14 ? 2 : 1;
        if (chunks[section].size()!=count*width) throw std::runtime_error("Invalid retail J2ME geometry section size.");
    }
    Geometry map;
    map.game=layout.game;
    map.retail=true;
    map.colorFlats=externalFlats.empty();
    map.spawn=Little(header+layout.spawn);
    map.direction=header[layout.angle];
    map.floor=header[layout.floor];
    map.ceiling=header[layout.ceiling];
    if (map.ceiling<=map.floor) map.ceiling=map.floor+64;
    for (size_t i=0;i<map.flatColors.size();++i) {
        const auto* rgb=header+layout.color+i*3;
        map.flatColors[i]=(unsigned(rgb[0])<<16)|(unsigned(rgb[1])<<8)|rgb[2];
    }
    if (!map.colorFlats) {
        const auto size=map.flatIds.front().size();
        if (externalFlats.size()!=size*map.flatIds.size())
            throw std::runtime_error("Expected 32 x 32 floor and ceiling tile IDs for this J2ME level.");
        for (size_t i=0;i<map.flatIds.size();++i)
            std::copy_n(externalFlats.begin()+i*size,size,map.flatIds[i].begin());
    }
    if (LocalWallIds(map)) {
        for (size_t i=0;i<map.materials.size();++i) map.materials[i]=header[25+i];
        for (const auto texture:chunks[13]) {
            map.usedMaterials.set(texture>>4);
            map.usedMaterials.set(texture&15);
        }
    }
    map.solid=ReadSolid(chunks.front(),layout);
    for (unsigned i=0;i<lines;++i) {
        const auto tex=chunks[13][i];
        map.lines.push_back({{chunks[9][i],chunks[10][i]},{chunks[11][i],chunks[12][i]},
            LocalWallIds(map) ? tex>>4 : tex,LocalWallIds(map) ? tex&15 : tex,Little(chunks[14].data()+2*i)});
        if (!walls.empty()) map.lines.back().wallOverride=walls[i];
    }
    const size_t opcodes=map.game==Game::OE1 ? 21 : 22;
    const auto& commands=chunks[opcodes];
    const auto& arguments=chunks[opcodes+1];
    if (arguments.size()!=4*commands.size()) throw std::runtime_error("Invalid J2ME script arguments.");
    for (size_t i=0;i<commands.size();++i) {
        // Lock, unlock, open and close all address the original line ordinal.
        if (!IsWallCommand(commands[i])) continue;
        const auto line=Little(arguments.data()+4*i,4);
        if (line<map.lines.size()) map.scriptedWalls.set(line);
    }
    PickDefaultTexture(map);
    return map;
}

bool Close(float a,float b) { return std::abs(a-b)<Tolerance; }
bool SamePoint(Vec3 a,Vec3 b) {
    return Close(a.x,b.x) && Close(a.y,b.y) && Close(a.z,b.z);
}

std::string PlanePatch(Vec3 a,Vec3 b,Vec3 d,std::string_view material,std::string_view tag,int index,
                       float scaleS=1.f,float scaleT=1.f,float startS=0.f,float startT=0.f) {
    std::ostringstream text;
    text.imbue(std::locale::classic());
    text<<"{\npatchDef2 {\n"<<tag<<index<<"\n\""<<material<<"\"\n( 3 3 0 0 0 )\n(\n";
    for (int row=0;row<3;++row) {
        text<<"(";
        for (int col=0;col<3;++col) {
            const auto p=a+(b-a)*(col*0.5f)+(d-a)*(row*0.5f);
            text<<" ( "<<p.x<<' '<<p.y<<' '<<p.z<<' '
                <<startS+col*scaleS*0.5f<<' '<<startT+row*scaleT*0.5f<<" )";
        }
        text<<" )\n";
    }
    text<<")\n}\n}\n";
    return text.str();
}

struct FlatPatch {
    Vec3 a,b,d;
    std::string material;
    float scaleS{},scaleT{};
};

FlatPatch TileRectangle(int x0,int y0,int x1,int y1,float z,bool ceiling,std::string material) {
    const float left=float(x0*TileSize),right=float(x1*TileSize);
    const float nearY=float(-(ceiling ? y0 : y1)*TileSize), farY=float(-(ceiling ? y1 : y0)*TileSize);
    return {{left,nearY,z},{right,nearY,z},{left,farY,z},std::move(material),
        float(x1-x0),float(ceiling ? y1-y0 : y0-y1)};
}

std::string FlatColorMaterial(unsigned color) {
    constexpr char digits[]="0123456789abcdef";
    std::string name=std::string(FlatMaterial)+"rgb_000000";
    for (size_t i=0;i<6;++i) {
        name[name.size()-1-i]=digits[color&15];
        color>>=4;
    }
    return name;
}

std::vector<FlatPatch> Flats(const Geometry& map) {
    std::vector<FlatPatch> patches;
    for (size_t layer=0;layer<map.flatIds.size();++layer) {
        const bool ceiling=layer==1;
        const float z=float(ceiling ? map.ceiling : map.floor);
        if (map.colorFlats) {
            patches.push_back(TileRectangle(0,0,MapSide,MapSide,z,ceiling,FlatColorMaterial(map.flatColors[layer])));
            continue;
        }
        const auto& ids=map.flatIds[layer];
        Tiles visited;
        for (int y=0;y<MapSide;++y) for (int x=0;x<MapSide;++x) {
            const int tile=y*MapSide+x;
            if (visited[tile]) continue;
            const auto id=ids[tile];
            const auto matches=[&](int col,int row){
                const int index=row*MapSide+col;
                return !visited[index] && ids[index]==id;
            };
            int right=x+1;
            while (right<MapSide && matches(right,y)) ++right;
            int bottom=y+1;
            while (bottom<MapSide) {
                int col=x;
                while (col<right && matches(col,bottom)) ++col;
                if (col!=right) break;
                ++bottom;
            }
            for (int row=y;row<bottom;++row) for (int col=x;col<right;++col) visited.set(row*MapSide+col);
            patches.push_back(TileRectangle(x,y,right,bottom,z,ceiling,std::string(FlatMaterial)+std::to_string(id)));
        }
    }
    return patches;
}

Vec3 WorldPoint(Point p,int z) { return {float(p[0]*CoordStep),float(-p[1]*CoordStep),float(z)}; }

std::string Import(const Geometry& map,std::string_view stem) {
    if (stem.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_-")!=stem.npos)
        throw std::runtime_error("Invalid J2ME map name.");
    std::string source="Version 2\n{\n\"classname\" \"worldspawn\"\n\"oe_native_map\" \"";
    source+=stem;
    source+="\"\n";
    for (size_t i=0;i<map.lines.size();++i) {
        const auto& line=map.lines[i];
        if (line.from==line.to) continue;
        const auto a=WorldPoint(line.from,map.floor), b=WorldPoint(line.to,map.floor);
        const auto top=WorldPoint(line.from,map.ceiling);
        // The renderer interpolates along the major axis and repeats the image every 64 units.
        const float repeatS=std::max(std::abs(b.x-a.x),std::abs(b.y-a.y))/TileSize;
        const float repeatT=(top.z-a.z)/TileSize;
        const bool mirrored=(line.flags&0x8000)!=0;
        const int material=WallMaterialId(map,line.front,line.wallOverride[0]);
        source+=PlanePatch(a,b,top,std::string(WallMaterial)+std::to_string(material),LineTag,int(i),
            mirrored ? -repeatS : repeatS,-repeatT,mirrored ? repeatS : 0.f,repeatT);
    }
    const auto flats=Flats(map);
    for (size_t i=0;i<flats.size();++i) {
        const auto& flat=flats[i];
        source+=PlanePatch(flat.a,flat.b,flat.d,flat.material,FlatTag,int(i),flat.scaleS,flat.scaleT);
    }
    source+="}\n";
    if (map.spawn<1024) {
        constexpr int Direction[]={180,0,90,270,45,135,315,225};
        source+="{\n\"classname\" \"info_player_start\"\n\"oe_native_spawn\" \"1\"\n\"origin\" \""+
            std::to_string((map.spawn%MapSide)*TileSize+TileSize/2)+" "+
            std::to_string(-(map.spawn/MapSide)*TileSize-TileSize/2)+" "+
            std::to_string(map.floor)+"\"\n\"angle\" \""+std::to_string(Direction[map.direction&7])+"\"\n}\n";
    }
    return source;
}

std::optional<int> Number(std::string_view text) {
    int value{};
    const auto parsed=std::from_chars(text.data(),text.data()+text.size(),value);
    if (parsed.ec==std::errc{} && parsed.ptr==text.data()+text.size() && value>=0) return value;
    return std::nullopt;
}

std::optional<int> Tag(std::string_view source,std::string_view prefix) {
    const auto found=source.find(prefix);
    if (found==source.npos) return std::nullopt;
    const auto rest=source.substr(found+prefix.size());
    const auto number=Number(rest.substr(0,rest.find_first_of(" \n\r\t")));
    if (!number) throw std::runtime_error("A J2ME geometry reference is invalid.");
    return number;
}

int Coordinate(float value) {
    if (!std::isfinite(value) || value<-Tolerance || value>255*CoordStep+Tolerance ||
        !Close(value,std::round(value/CoordStep)*CoordStep))
        throw std::runtime_error("J2ME X/Y coordinates must fit the 0-2040 grid with an 8-unit snap.");
    return int(std::lround(value/CoordStep));
}
Point ToMap(Vec3 p) { return {Coordinate(p.x),Coordinate(-p.y)}; }

uint8_t PlacedSpriteHeight(Game game,float center) {
    const float height=center+(game==Game::OE1 ? 0 : 32);
    if (!std::isfinite(height) || height<0 || height>255 || !Close(height,std::round(height)))
        throw std::runtime_error("The J2ME sprite height is outside the native range or between whole units.");
    return uint8_t(std::lround(height));
}

unsigned AppendPlacedSprite(J2meMapChunks& chunks,const RetailLayout& layout,const RetailSprite& sprite) {
    const auto index=chunks[RetailSpriteX].size();
    if (index>=65535) throw std::runtime_error("The new sprite does not fit this J2ME map.");
    if (sprite.tile<0 || sprite.tile>255 || sprite.frame>15)
        throw std::runtime_error("Use a J2ME sprite tile from 0 to 255 and a frame from 0 to 15.");
    const auto xy=ToMap(sprite.center);
    const auto height=PlacedSpriteHeight(layout.game,sprite.center.z);
    const auto placed=Little(chunks.front().data()+layout.placed);
    chunks[RetailSpriteX].push_back(uint8_t(xy[0]));
    chunks[RetailSpriteY].push_back(uint8_t(xy[1]));
    chunks[RetailSpriteTile].push_back(uint8_t(sprite.tile));
    chunks[RetailSpriteFlags].push_back(uint8_t(sprite.flags));
    chunks[RetailSpriteFlags].push_back(uint8_t(sprite.flags>>8));
    chunks[RetailSpriteZ].push_back(height);
    chunks[RetailSpriteFrame].push_back(uint8_t(sprite.frame));
    Put16(chunks.front(),layout.placed,placed+1);
    return unsigned(index);
}

size_t ScriptOpcodeSection(Game game) {
    return game==Game::OE1 ? 21 : 22;
}

std::optional<unsigned> DirectSpriteTarget(Game game,unsigned opcode,unsigned argument) {
    switch (opcode) {
    case 7: case 60: case 79: case 89: case 98: return argument&65535u;
    case 18: if (!(argument&0x80000000u)) return argument; break;
    case 45: case 69: return argument;
    case 48: case 74: return (argument>>7)&1023u;
    case 66:
        // The high-bit form selects a cell. It can still affect other sprites there.
        if (!(argument&0x80000000u))
            return game==Game::OE1 ? (argument>>8)&65535u : argument>>16;
        break;
    case 67: return (argument>>21)&1023u;
    case 68: case 70: return argument&1023u;
    case 72: case 106: if (game==Game::OE2) return argument&65535u; break;
    case 81: return argument>>16;
    case 86: if (game==Game::OE2 && (argument>>16)!=65535u) return argument>>16; break;
    }
    return std::nullopt;
}

void UpdateDeletedSpriteScripts(J2meMapChunks& chunks,Game game,const std::vector<unsigned>& sprites) {
    const auto section=ScriptOpcodeSection(game);
    const auto& opcodes=chunks[section];
    const auto& arguments=chunks[section+1];
    auto& conditions=chunks[section+2];
    if (arguments.size()!=4*opcodes.size() || conditions.size()!=arguments.size())
        throw std::runtime_error("Invalid J2ME script arguments.");
    for (size_t i=0;i<opcodes.size();++i) {
        if (!Little(conditions.data()+4*i,4)) continue;
        const auto target=DirectSpriteTarget(game,opcodes[i],Little(arguments.data()+4*i,4));
        // A command with zero trigger flags is dormant. Keep all command and event indices.
        if (target && std::find(sprites.begin(),sprites.end(),*target)!=sprites.end()) Put32(conditions,4*i,0);
    }
}

void WriteRetailSpritePositions(J2meMapChunks& chunks,const Scene& scene) {
    const bool complete=!scene.entities.empty() && scene.entities.front().count("oe_sprites_authored")!=0;
    if (!complete && scene.objects.empty()) return;
    const auto& layout=Layout(chunks);
    const auto original=ReadRetailSpriteTable(chunks);
    const size_t standing=Little(chunks.front().data()+layout.standing);
    std::vector<bool> placed(original.size());
    for (const auto& object:scene.objects) {
        if (object.levelExit) continue;
        if (!object.rawSprite)
            throw std::runtime_error("Use the J2ME grid menu to add sprites to this map.");
        if (object.entity>=scene.entityLocations.size() || !scene.entityLocations[object.entity].hasPosition)
            throw std::runtime_error("The J2ME sprite needs an origin.");
        const auto center=object.origin-NativeSpriteOffset(layout.game,object.flags);
        const auto& keys=scene.entities.at(object.entity);
        const auto entry=keys.find("oe_new_sprite");
        if (entry!=keys.end()) {
            if (entry->second!="1" || object.spriteIndex>=0 || object.standing)
                throw std::runtime_error("A new J2ME sprite must be a placed sprite without an original ID.");
            if (object.flags&~EditorSpriteFlags(0xffffu))
                throw std::runtime_error("The new J2ME sprite uses unsupported rendering flags.");
            const auto flags=((object.flags&0xf8u)<<5)|((object.flags&4u)<<4)|((object.flags&0x100u)>>7)|
                ((object.flags&J2meSpriteTwoSided) ? 0x10u : 0u);
            AppendPlacedSprite(chunks,layout,{center,object.tile,flags,object.frame,false});
            continue;
        }
        if (object.spriteIndex<0 || size_t(object.spriteIndex)>=original.size())
            throw std::runtime_error("Invalid original J2ME sprite ID.");
        const auto index=size_t(object.spriteIndex);
        const auto& sprite=original[index];
        if ((sprite.flags&NativeSpriteHidden) || placed[index]) throw std::runtime_error("Invalid or duplicate original J2ME sprite ID.");
        placed[index]=true;

        const auto flags=EditorSpriteFlags(sprite.flags);
        constexpr unsigned wallDirection=0x78u;
        if (object.tile!=sprite.tile || object.frame!=sprite.frame || object.standing!=sprite.standing ||
            ((flags^object.flags)&~wallDirection)!=0)
            throw std::runtime_error("Keep the original J2ME sprite type, frame, and flags when moving it.");
        const auto before=flags&wallDirection, after=object.flags&wallDirection;
        if (before!=after && (!before || (before&(before-1)) || !after || (after&(after-1))))
            throw std::runtime_error("Only single-sided J2ME wall sprites can rotate.");
        const auto xy=ToMap(center);
        chunks[RetailSpriteX][index]=uint8_t(xy[0]);
        chunks[RetailSpriteY][index]=uint8_t(xy[1]);
        if (before!=after)
            Put16(chunks[RetailSpriteFlags],2*index,(sprite.flags&~0x0f00u)|(after<<5));
        if (sprite.standing) {
            if (!Close(center.z,sprite.center.z))
                throw std::runtime_error("A standing J2ME sprite can move in X/Y. Its height is fixed by the game.");
        } else chunks[RetailSpriteZ][index-standing]=PlacedSpriteHeight(layout.game,center.z);
    }
    if (!complete) return;
    std::vector<unsigned> deleted;
    for (size_t i=0;i<original.size();++i)
        if (!(original[i].flags&NativeSpriteHidden) && !placed[i]) deleted.push_back(unsigned(i));
    if (deleted.empty()) return;
    UpdateDeletedSpriteScripts(chunks,layout.game,deleted);
    // Both games read these bits as hidden and skip entity creation. Keep the
    // original position, tile and every later sprite ordinal in the archive.
    for (const auto index:deleted)
        Put16(chunks[RetailSpriteFlags],2*index,original[index].flags|NativeSpriteHidden|NativeSpriteNoEntity);
}

Line PatchLine(const Geometry& map,const MapShape& shape) {
    const auto error=[] { return std::runtime_error("J2ME walls must be straight, vertical and span the map's floor to ceiling."); };
    if (shape.controls.size()!=9) throw error();
    const auto a=shape.controls[0].value+shape.offset;
    const auto b=shape.controls[2].value+shape.offset;
    const auto top=shape.controls[6].value+shape.offset;
    if (!Close(a.z,map.floor) || !Close(b.z,map.floor) || !Close(top.z,map.ceiling) ||
        !Close(a.x,top.x) || !Close(a.y,top.y)) throw error();
    for (size_t i=0;i<shape.controls.size();++i) {
        const auto expected=a+(b-a)*(float(i%3)*0.5f)+(top-a)*(float(i/3)*0.5f);
        if (!SamePoint(shape.controls[i].value+shape.offset,expected)) throw error();
    }
    Line line{ToMap(a),ToMap(b)};
    if (line.from==line.to) throw error();
    return line;
}

std::optional<int> WallPaletteSlot(const Geometry& map,int texture) {
    if (!LocalWallIds(map)) return texture;
    std::optional<int> matching,empty,unused;
    for (int slot=0;slot<int(map.materials.size());++slot) {
        if (map.materials[slot]==texture) {
            if (map.usedMaterials[slot]) return slot;
            if (!matching) matching=slot;
        }
        if (!map.usedMaterials[slot]) {
            if (map.materials[slot]==255 && !empty) empty=slot;
            if (!unused) unused=slot;
        }
    }
    return matching ? matching : empty ? empty : unused;
}

int UseWallTexture(Geometry& map,int texture) {
    const auto slot=WallPaletteSlot(map,texture);
    if (!slot) throw std::runtime_error("This level already uses all 16 wall texture slots.");
    if (LocalWallIds(map)) {
        map.materials[*slot]=texture;
        map.usedMaterials.set(*slot);
    }
    return *slot;
}

int Texture(Geometry& map,std::string_view material,int fallback,uint8_t& override,bool allowExtended) {
    if (material.substr(0,WallMaterial.size())!=WallMaterial) return fallback;
    const auto number=Number(material.substr(WallMaterial.size()));
    if (!number || *number>255) throw std::runtime_error("Invalid J2ME wall texture number.");
    if (WallMaterialId(map,fallback,override)==*number) return fallback;
    if (allowExtended && LocalWallIds(map) && StaticTexture(*number) && !WallPaletteSlot(map,*number)) {
        override=uint8_t(*number);
        return fallback;
    }
    override=NoWallOverride;
    return UseWallTexture(map,*number);
}

void AddBrush(Geometry& map,const MapShape& shape,std::vector<Line>& lines,Tiles& solid,bool allowExtended) {
    if (!shape.brush) throw std::runtime_error("J2ME geometry supports straight wall patches and full-height brushes.");
    const auto error=[] { return std::runtime_error("A J2ME brush must have vertical sides from the map floor to its ceiling."); };
    int sides=0;
    for (const auto& face:shape.faces) {
        if (face.winding.empty()) continue;
        if (std::abs(face.normal.z)>1-Tolerance) {
            const float plane=face.winding.front().z+shape.offset.z;
            if (!Close(plane,map.floor) && !Close(plane,map.ceiling)) throw error();
            continue;
        }
        if (std::abs(face.normal.z)>Tolerance) throw error();
        std::vector<Vec3> bottom;
        for (const auto& vertex:face.winding) {
            const auto p=vertex+shape.offset;
            if (Close(p.z,map.floor)) bottom.push_back(p);
            else if (!Close(p.z,map.ceiling)) throw error();
        }
        if (bottom.size()!=2) throw error();
        uint8_t override=NoWallOverride;
        const int tex=Texture(map,face.material,map.defaultTexture,override,allowExtended);
        if ((map.retail && !StaticTexture(WallMaterialId(map,tex,override))) || (!map.retail && (tex==18 || tex==19)))
            throw std::runtime_error("Door and interactive textures cannot be used on a static J2ME brush.");
        Line line{ToMap(bottom[0]),ToMap(bottom[1]),tex,tex,map.retail ? 1u : 0u,{override,override}};
        if (line.from==line.to) throw error();
        if (map.retail) {
            const bool diagonal=line.from[0]!=line.to[0] && line.from[1]!=line.to[1];
            const auto onTile=[](Point p){return p[0]%(TileSize/CoordStep)==0 && p[1]%(TileSize/CoordStep)==0;};
            if (diagonal || !onTile(line.from) || !onTile(line.to))
                throw std::runtime_error("Retail J2ME collision uses full tiles. Draw an axis-aligned brush with a 64-unit snap.");
        }
        lines.push_back(line);
        ++sides;
    }
    if (sides<3) throw error();
    if (map.retail) for (size_t tile=0;tile<solid.size();++tile) {
        const Vec3 point{float((tile%MapSide)*TileSize+32),-float((tile/MapSide)*TileSize+32),
            float(map.floor+map.ceiling)*0.5f};
        if (std::all_of(shape.faces.begin(),shape.faces.end(),[&](const auto& face){
                return Dot(face.normal,point-shape.offset)+face.constant<=Tolerance;
            })) solid.set(tile);
    }
}

std::vector<int> AdjacentSolidTiles(const Geometry& map,const Line& line) {
    const int axis=line.from[0]==line.to[0] ? 0 : line.from[1]==line.to[1] ? 1 : -1;
    constexpr int units=TileSize/CoordStep;
    if (axis<0 || line.from[axis]%units) return {};
    const int edge=line.from[axis]/units;
    const auto bounds=std::minmax(line.from[1-axis],line.to[1-axis]);
    std::vector<int> cells;
    for (int along=bounds.first/units; along*units<bounds.second; ++along) {
        const auto tile=[&](int across) {
            if (across<0 || across>=MapSide) return -1;
            return axis==0 ? along*MapSide+across : across*MapSide+along;
        };
        const int before=tile(edge-1), after=tile(edge);
        const bool solidBefore=before>=0 && map.solid[before], solidAfter=after>=0 && map.solid[after];
        if (solidBefore!=solidAfter) cells.push_back(solidBefore ? before : after);
    }
    return cells;
}

constexpr int TileUnits=TileSize/CoordStep;
constexpr int DoorTexture=18;

// The engine derives door animation axes and the tile occupied by the wall
// entity independently of the BSP endpoints.
constexpr unsigned WallAxis=0x60, WallSide=0x0f00;
constexpr std::array<unsigned,4> SideFlag{0x400,0x200,0x800,0x100};
constexpr std::array<Point,4> Cardinal{{{1,0},{0,1},{-1,0},{0,-1}}};

int WallDirection(const Line& line) {
    const auto dx=line.to[0]-line.from[0],dy=line.to[1]-line.from[1];
    if (dx && !dy) return dx>0 ? 0 : 2;
    if (dy && !dx) return dy>0 ? 1 : 3;
    return -1;
}

void UpdateWallDirection(const Geometry& map,const Line& before,Line& after,bool isLinked) {
    const int oldDirection=WallDirection(before),newDirection=WallDirection(after);
    if (oldDirection==newDirection) return;
    if (oldDirection<0 || newDirection<0) {
        if (isLinked && (before.flags&WallAxis))
            throw std::runtime_error("Doors and sliding walls must stay horizontal or vertical. Rotate them by 90 degrees.");
        if (newDirection<0 && !isLinked) after.flags&=~(WallAxis|WallSide);
        return;
    }
    const int turn=(newDirection-oldDirection+4)%4;
    after.flags&=~WallSide;
    for (int direction=0;direction<4;++direction) if (before.flags&SideFlag[direction])
        after.flags|=SideFlag[(direction+turn)%4];
    if (turn&1) after.flags=(after.flags&~WallAxis)|((before.flags&0x20u)<<1)|((before.flags&0x40u)>>1);
    if (map.game==Game::OE1 && (before.flags&WallAxis) && (before.flags&0xcu)) {
        // OE1 stores an additional signed offset across the segment using bits 2 and 3.
        const int positiveNormal=(before.flags&0x40u) ? 0 : 1;
        const auto direction=(positiveNormal+turn)%4;
        if (direction>=2) after.flags=(after.flags&~0xcu)|((before.flags&4u)<<1)|((before.flags&8u)>>1);
    }
}

Point WallOffset(const Geometry& map,const Line& line) {
    if (!(line.flags&WallAxis)) return {};
    const int axis=(line.flags&0x40u) ? 0 : 1;
    Point result{};
    if (map.game==Game::OE1) {
        if (line.flags&4u) result[axis]=3;
        else if (line.flags&8u) result[axis]=-3;
    } else if (line.flags&4u) {
        if (line.flags&SideFlag[axis+2]) result[axis]=2;
        else if (line.flags&SideFlag[axis]) result[axis]=-2;
    }
    return result;
}

std::optional<int> WallCollisionTile(const Geometry& map,const Line& line,bool pushed) {
    const auto offset=WallOffset(map,line);
    for (size_t axis=0;axis<2;++axis) {
        if (line.from[axis]*CoordStep+offset[axis]<0 || line.to[axis]*CoordStep+offset[axis]<0) return {};
    }
    Point point{};
    for (size_t axis=0;axis<2;++axis) {
        const auto first=line.from[axis]*CoordStep+offset[axis],last=line.to[axis]*CoordStep+offset[axis];
        point[axis]=pushed ? (first/TileSize+last/TileSize)/2 : (first+last)/2;
    }
    if (!pushed) {
        // The entity is linked on the indicated side when the line lies on a tile boundary.
        for (int direction:{3,0,1,2}) if (line.flags&SideFlag[direction]) {
            for (size_t axis=0;axis<2;++axis) point[axis]+=Cardinal[direction][axis];
            break;
        }
        for (auto& coordinate:point) {
            if (coordinate<0) return {};
            coordinate/=TileSize;
        }
    }
    return point[1]*MapSide+point[0];
}

int Side(Point a,Point b,Point point) {
    return (b[0]-a[0])*(point[1]-a[1])-(b[1]-a[1])*(point[0]-a[0]);
}

Point TileCenter(int tile) {
    return {(tile%MapSide)*TileUnits+TileUnits/2,(tile/MapSide)*TileUnits+TileUnits/2};
}

// The retail game blocks cells. A directional offset picks one row when
// an authored wall lies precisely on a boundary between two rows.
Tiles RasterWall(const Line& line,int side) {
    const double dx=line.to[0]-line.from[0],dy=line.to[1]-line.from[1];
    const auto length=std::hypot(dx,dy);
    Tiles cells;
    if (!length) return cells;
    const std::array<double,2> step{dx,dy};
    const std::array<double,2> a{line.from[0]-side*dy/length*0.001,
                                 line.from[1]+side*dx/length*0.001};
    const auto bound=[&](size_t axis,bool last) {
        const double end=a[axis]+step[axis];
        return std::clamp(int(std::floor((last ? std::max(a[axis],end) : std::min(a[axis],end))/TileUnits)),
            0,MapSide-1);
    };
    for (int y=bound(1,false);y<=bound(1,true);++y) for (int x=bound(0,false);x<=bound(0,true);++x) {
        const Point tile{x,y};
        double first=0,last=1;
        bool intersects=true;
        for (size_t axis=0;axis<2;++axis) {
            const double left=tile[axis]*TileUnits,right=left+TileUnits;
            if (step[axis]==0) intersects=intersects && a[axis]>=left && a[axis]<right;
            else {
                const double enter=(left-a[axis])/step[axis],leave=(right-a[axis])/step[axis];
                first=std::max(first,std::min(enter,leave));
                last=std::min(last,std::max(enter,leave));
            }
        }
        if (intersects && last-first>1e-9) cells.set(y*MapSide+x);
    }
    return cells;
}

std::vector<int> CollisionCells(const Geometry& map,const Line& line) {
    auto cells=AdjacentSolidTiles(map,line);
    if (!cells.empty()) return cells;
    const auto aligned=(line.from[0]==line.to[0] && line.from[0]%TileUnits==0) ||
        (line.from[1]==line.to[1] && line.from[1]%TileUnits==0);
    if (aligned) return cells;
    const auto touched=(RasterWall(line,-1)|RasterWall(line,1))&map.solid;
    for (size_t tile=0;tile<touched.size();++tile)
        if (touched[tile]) cells.push_back(int(tile));
    return cells;
}

int CollisionSide(const std::vector<int>& cells,const Line& line) {
    int balance=0;
    for (const int cell:cells) {
        const auto side=Side(line.from,line.to,TileCenter(cell));
        balance+=(side>0)-(side<0);
    }
    return balance>0 ? 1 : -1;
}

struct TileBounds {
    int minX=MapSide,minY=MapSide,maxX=-1,maxY=-1;

    void Include(const Line& line) {
        minX=std::min(minX,std::min(line.from[0],line.to[0])/TileUnits-1);
        minY=std::min(minY,std::min(line.from[1],line.to[1])/TileUnits-1);
        maxX=std::max(maxX,std::max(line.from[0],line.to[0])/TileUnits+1);
        maxY=std::max(maxY,std::max(line.from[1],line.to[1])/TileUnits+1);
    }

    bool Contains(int tile) const {
        const int x=tile%MapSide,y=tile/MapSide;
        return x>=minX && x<=maxX && y>=minY && y<=maxY;
    }
};

bool Intersects(const Line& line,Point a,Point b) {
    if (line.from==line.to) return false;
    for (size_t axis=0;axis<2;++axis) {
        const auto segment=std::minmax(line.from[axis],line.to[axis]);
        const auto edge=std::minmax(a[axis],b[axis]);
        if (segment.first>edge.second || edge.first>segment.second) return false;
    }
    const int first=Side(line.from,line.to,a),second=Side(line.from,line.to,b);
    const int from=Side(a,b,line.from),to=Side(a,b,line.to);
    return ((first<=0 && second>=0) || (first>=0 && second<=0)) &&
        ((from<=0 && to>=0) || (from>=0 && to<=0));
}

std::array<int,4> Neighbors(int tile) {
    const int x=tile%MapSide,y=tile/MapSide;
    return {x ? tile-1 : -1,x+1<MapSide ? tile+1 : -1,
        y ? tile-MapSide : -1,y+1<MapSide ? tile+MapSide : -1};
}

// A moved boundary can open an entire closed region, even when the original
// collision grid marked every tile there as solid.
Tiles EnclosedOpenings(const Geometry& map,const std::vector<Line>& lines,const Tiles& removed,
                       const Tiles& newSolid,const TileBounds& bounds) {
    Tiles carved,visited;
    const auto crossesWall=[&](int first,int second) {
        const auto a=TileCenter(first),b=TileCenter(second);
        return std::any_of(lines.begin(),lines.end(),[&](const Line& line){return Intersects(line,a,b);});
    };
    for (size_t seed=0;seed<removed.size();++seed) {
        if (!removed[seed] || visited[seed] || newSolid[seed]) continue;
        const auto around=Neighbors(int(seed));
        if (std::none_of(around.begin(),around.end(),[&](int neighbor) {
            return neighbor>=0 && !map.solid[neighbor] && !newSolid[neighbor] &&
                !crossesWall(int(seed),neighbor);
        })) continue;
        std::vector<int> pending{int(seed)};
        visited[seed]=true;
        Tiles room;
        bool enclosed=true;
        for (size_t current=0;current<pending.size();++current) {
            const auto tile=pending[current];
            room.set(tile);
            for (const auto adjacent:Neighbors(tile)) {
                if (adjacent<0 || !map.solid[adjacent] || newSolid[adjacent] ||
                    visited[adjacent] || crossesWall(tile,adjacent)) continue;
                if (!bounds.Contains(adjacent)) {
                    enclosed=false;
                    continue;
                }
                visited[adjacent]=true;
                pending.push_back(adjacent);
            }
        }
        if (enclosed) carved|=room;
    }
    return carved;
}

struct Edits {
    std::vector<Line> lines;
    std::array<int,16> materials{};
    Tiles solid;
    int spawn{},direction{};
    struct MovedWall { unsigned line; int from,to,turn; };
    std::vector<MovedWall> movedWalls;
    struct Door { unsigned line; int tile; bool alongY; };
    std::vector<Door> newDoors;
};

bool RebuildMap(const Scene& scene) {
    if (scene.entities.empty()) return false;
    const auto& world=scene.entities.front();
    const auto marker=world.find("oe_rebuild_map");
    return marker!=world.end() && marker->second=="1";
}

Edits CollectEdits(Geometry map,const Scene& scene,const J2meCollisionOverrides& overrides={},
                   bool allowExtended=false) {
    if (scene.entities.empty()) throw std::runtime_error("J2ME map source has no world.");
    if (map.retail && RebuildMap(scene)) {
        map.lines.clear();
        map.scriptedWalls.reset();
        map.usedMaterials.reset();
        if (LocalWallIds(map)) map.usedMaterials.set(map.defaultTexture);
        map.solid.reset();
        // Movement commits the requested coordinates after a bounded trace.
        // Keep a solid rim so new maps cannot lead past the 32x32 grid.
        for (int i=0;i<MapSide;++i) {
            map.solid.set(i);
            map.solid.set((MapSide-1)*MapSide+i);
            map.solid.set(i*MapSide);
            map.solid.set(i*MapSide+MapSide-1);
        }
    }
    Edits edits{map.lines,map.materials,map.solid,map.spawn,map.direction};
    std::vector<std::vector<Line>> replacements(map.lines.size());
    std::vector<Line> added;
    Tiles solidAdded,wallAdded,remove,movedWallOldTiles,pushWallTiles,doorTiles;
    TileBounds collisionBounds;
    const auto flats=Flats(map);
    std::vector<bool> seenFlats(flats.size());
    for (const auto& shape:scene.shapes) {
        if (shape.entity>=scene.entities.size() || !scene.entities[shape.entity].count("classname") ||
            scene.entities[shape.entity].at("classname")!="worldspawn")
            throw std::runtime_error("Place J2ME geometry in worldspawn.");
        if (const auto flatIndex=Tag(shape.source,FlatTag)) {
            const auto error=[] { return std::runtime_error("Restore the original J2ME floor and ceiling before saving."); };
            const auto index=size_t(*flatIndex);
            if (index>=flats.size() || seenFlats[index] || shape.controls.size()!=9) throw error();
            const auto& flat=flats[index];
            if (!shape.surfaces.count(flat.material)) throw error();
            for (size_t i=0;i<shape.controls.size();++i) {
                const auto expected=flat.a+(flat.b-flat.a)*(float(i%3)*0.5f)+(flat.d-flat.a)*(float(i/3)*0.5f);
                if (!SamePoint(shape.controls[i].value+shape.offset,expected)) throw error();
            }
            seenFlats[index]=true;
            continue;
        }
        const auto index=Tag(shape.source,LineTag);
        if (!index && shape.brush) {
            AddBrush(map,shape,added,solidAdded,allowExtended);
            continue;
        }
        if (index && size_t(*index)>=map.lines.size()) throw std::runtime_error("Unknown J2ME wall index.");
        auto line=PatchLine(map,shape);
        const auto* original=index ? &map.lines[*index] : nullptr;
        if (shape.surfaces.empty()) throw std::runtime_error("J2ME wall is missing its texture.");
        const auto& material=shape.surfaces.begin()->first;
        if (!index && Tag(shape.source,NewDoorTag)) {
            if (!map.retail)
                throw std::runtime_error("Door editing requires a packed retail J2ME map.");
            if (material!=std::string(WallMaterial)+std::to_string(DoorTexture))
                throw std::runtime_error("New J2ME doors use the unlocked door texture.");
            const int direction=WallDirection(line);
            const bool alongY=(direction&1)!=0;
            if (direction<0) throw std::runtime_error("J2ME doors stay horizontal or vertical. Rotate in 90-degree steps.");
            const auto along=alongY ? 1 : 0;
            const auto start=std::min(line.from[along],line.to[along]);
            const auto fixed=line.from[1-along];
            if (std::abs(line.from[along]-line.to[along])!=TileUnits || start%TileUnits ||
                fixed%TileUnits!=TileUnits/2)
                throw std::runtime_error("A J2ME door must span one full tile through its center.");
            const int x=(line.from[0]+line.to[0])/(2*TileUnits);
            const int y=(line.from[1]+line.to[1])/(2*TileUnits);
            if ((alongY ? x : y)==0 || (alongY ? x : y)==MapSide-1)
                throw std::runtime_error("Leave room on both sides of the J2ME door.");
            const int tile=y*MapSide+x;
            if (doorTiles[tile]) throw std::runtime_error("A J2ME tile can hold only one new door.");
            doorTiles.set(tile);
            line.front=line.back=UseWallTexture(map,DoorTexture);
            // The axis bits drive the slide; bit 0x80 separately prevents the opener from running.
            line.flags=(alongY ? 0x41u : 0x21u)|(map.game==Game::OE2 ? 2u : 0u);
            edits.newDoors.push_back({unsigned(edits.lines.size()+added.size()),tile,alongY});
            added.push_back(line);
            continue;
        }
        if (original && material.rfind(WallMaterial,0)!=0)
            throw std::runtime_error("Choose a native J2ME wall texture for an existing wall.");
        if (original) line.wallOverride[0]=original->wallOverride[0];
        const bool extended=allowExtended && (!original || (!Interactive(map,*original) && !map.scriptedWalls[*index]));
        line.front=Texture(map,material,original ? original->front : map.defaultTexture,line.wallOverride[0],extended);
        if (original) {
            const bool materialChanged=line.front!=original->front || line.wallOverride[0]!=original->wallOverride[0];
            line.back=materialChanged ? line.front : original->back;
            line.wallOverride[1]=materialChanged ? line.wallOverride[0] : original->wallOverride[1];
            line.flags=original->flags;
            replacements[*index].push_back(line);
        } else {
            if ((map.retail && !StaticTexture(WallMaterialId(map,line.front,line.wallOverride[0]))) ||
                (!map.retail && (line.front==18 || line.front==19)))
                throw std::runtime_error("New walls need a static texture.");
            line.back=line.front;
            line.wallOverride[1]=line.wallOverride[0];
            if (map.retail) {
                if (!Tag(shape.source,NewWallTag))
                    throw std::runtime_error("Use the J2ME wall line or a full-height brush for new retail geometry.");
                line.flags=1; // The game renders both sides using the stored front/back textures.
                solidAdded|=RasterWall(line,-1);
                collisionBounds.Include(line);
            }
            added.push_back(line);
        }
    }
    if (std::find(seenFlats.begin(),seenFlats.end(),false)!=seenFlats.end())
        throw std::runtime_error("Restore the original J2ME floor and ceiling before saving.");
    for (size_t i=0;i<map.lines.size();++i) {
        const auto& old=map.lines[i];
        if (old.from==old.to && replacements[i].empty()) continue;
        auto& candidates=replacements[i];
        const auto match=std::find_if(candidates.begin(),candidates.end(),[&](const Line& line){return Same(old,line);});
        if (match!=candidates.end()) std::iter_swap(candidates.begin(),match);
        const bool moved=!candidates.empty() && (candidates.front().from!=old.from || candidates.front().to!=old.to);
        const bool changed=candidates.empty() || !Same(old,candidates.front());
        const bool linked=Interactive(map,old) || map.scriptedWalls[i];
        const bool pushed=map.game==Game::OE2 && (old.flags&0x16u)==0x14u && map.scriptedWalls[i];
        if (linked && !map.retail && (changed || candidates.size()>1))
            throw std::runtime_error("Door editing requires a packed retail J2ME map.");
        if (linked && (candidates.empty() || candidates.size()>1))
            throw std::runtime_error("This wall is used by the game. Move it or rotate it to retain its original ID.");
        if (map.retail && !candidates.empty()) {
            auto& line=candidates.front();
            if (line.front!=old.front || line.wallOverride[0]!=old.wallOverride[0]) {
                if (Interactive(map,old) && LocalWallIds(map) &&
                    StaticTexture(WallMaterialId(map,line.front,line.wallOverride[0])) &&
                    StaticTexture(WallMaterialId(map,old.front,old.wallOverride[0]))) {
                    line.back=old.back; // The back texture determines the OE2 wall entity's type.
                    line.wallOverride[1]=old.wallOverride[1];
                } else if (Interactive(map,line) || Interactive(map,old)) {
                    throw std::runtime_error("This texture is used by the wall's game behavior. Replace its image in the JAR texture list.");
                }
            }
            if (moved) UpdateWallDirection(map,old,line,linked);
            if (linked && moved) {
                const auto from=WallCollisionTile(map,old,pushed),to=WallCollisionTile(map,line,pushed);
                if (!from || !to) throw std::runtime_error("Move the door or scripted wall inside the map grid.");
                if (pushed || RetailWallEntity(map,old)) {
                    if (*from!=*to && map.solid[*from]) {
                        movedWallOldTiles.set(*from);
                        solidAdded.set(*to);
                    }
                    if (pushed && map.solid[*from]) pushWallTiles.set(*to);
                    const auto oldDirection=WallDirection(old),newDirection=WallDirection(line);
                    const auto turn=oldDirection>=0 && newDirection>=0 ? (newDirection-oldDirection+4)%4 : 0;
                    if (map.scriptedWalls[i] && (*from!=*to || turn))
                        edits.movedWalls.push_back({unsigned(i),*from,*to,turn});
                }
            } else if (pushed) {
                if (const auto tile=WallCollisionTile(map,old,true);tile && map.solid[*tile]) pushWallTiles.set(*tile);
            }
        }
        const bool needsCollision=map.retail && !(pushed || RetailWallEntity(map,old)) &&
            (moved || candidates.empty() || candidates.size()>1);
        const auto cells=needsCollision ? CollisionCells(map,old) : std::vector<int>{};
        const auto side=CollisionSide(cells,old);
        if (needsCollision) collisionBounds.Include(old);
        if (candidates.empty()) {
            edits.lines[i]={old.from,old.from,map.defaultTexture,map.defaultTexture,map.retail ? 0u : 0x05000001u};
        } else {
            edits.lines[i]=candidates.front();
            if (moved && map.retail) {
                collisionBounds.Include(candidates.front());
                if (!cells.empty()) wallAdded|=RasterWall(candidates.front(),side);
            }
            for (size_t j=1;j<candidates.size();++j) {
                if (map.retail) {
                    UpdateWallDirection(map,old,candidates[j],false);
                    collisionBounds.Include(candidates[j]);
                    if (!cells.empty()) wallAdded|=RasterWall(candidates[j],side);
                }
                added.push_back(candidates[j]);
            }
        }
        if (moved || candidates.empty())
            for (const auto cell:cells) remove.set(cell);
    }

    for (const auto& line:added) {
        if (map.retail) {
            // Original zero-length entries may still carry a script reference.
            edits.lines.push_back(line);
            continue;
        }
        const auto vacant=std::find_if(edits.lines.begin(),edits.lines.end(),
            [](const Line& entry){return entry.from==entry.to;});
        if (vacant==edits.lines.end()) edits.lines.push_back(line);
        else *vacant=line;
    }
    if (edits.lines.size()>MaxLines) throw std::runtime_error("J2ME levels can contain at most 750 wall segments.");
    const auto openings=remove.any() ? EnclosedOpenings(map,edits.lines,remove,solidAdded,collisionBounds) : Tiles{};
    edits.solid=(map.solid&~(remove|openings|movedWallOldTiles))|solidAdded|(wallAdded&~openings)|pushWallTiles;
    if (map.retail) {
        for (size_t tile=0;tile<overrides.size();++tile) {
            if (pushWallTiles[tile] && overrides[tile]==J2meCollisionOverride::Walkable)
                throw std::runtime_error("A scripted push wall needs its initial collision. Move the wall to open this tile.");
            if (overrides[tile]!=J2meCollisionOverride::Automatic)
                edits.solid[tile]=overrides[tile]==J2meCollisionOverride::Blocked;
        }
    }
    if (scene.hasSpawn) {
        const auto p=scene.spawn;
        if (!std::isfinite(p.x) || !std::isfinite(p.y) || p.x<0 || p.x>=2048 || p.y>0 || p.y<=-2048)
            throw std::runtime_error("The J2ME player start must be inside the 32 x 32 tile grid.");
        edits.spawn=int(p.x)/TileSize+MapSide*(int(-p.y)/TileSize);
        constexpr int directions[]={1,4,2,5,0,7,3,6};
        const int step=(int(std::lround(std::fmod(scene.yaw,360.f)/45.f))+8)%8;
        if (map.retail && (step&1)) throw std::runtime_error("Retail J2ME player starts must face a cardinal direction.");
        edits.direction=directions[step];
    }
    if ((edits.solid&doorTiles).any() || (edits.spawn>=0 && edits.spawn<int(doorTiles.size()) && doorTiles[edits.spawn]))
        throw std::runtime_error("Place a J2ME door on a walkable tile away from the player start.");
    if (doorTiles.any()) for (size_t i=0;i<map.lines.size();++i) {
        const auto& line=edits.lines[i];
        if (!RetailWallEntity(map,line)) continue;
        const auto tile=WallCollisionTile(map,line,false);
        if (tile && doorTiles[*tile]) throw std::runtime_error("This tile already contains an interactive J2ME wall.");
    }
    edits.materials=map.materials;
    return edits;
}

bool SameTopology(const Geometry& map,const Edits& edits) {
    return map.lines.size()==edits.lines.size() &&
        std::equal(map.lines.begin(),map.lines.end(),edits.lines.begin(),[](const Line& a,const Line& b){
            return a.from==b.from && a.to==b.to;
        });
}

unsigned RotateEventConditions(unsigned flags,int turn,Game game) {
    for (const int shift:{0,4,12,game==Game::OE1 ? 28 : 24}) {
        const auto directions=(flags>>shift)&15u;
        const auto rotated=((directions<<turn)|(directions>>(4-turn)))&15u;
        flags=(flags&~(15u<<shift))|(rotated<<shift);
    }
    return flags;
}

void RelocateWallEvents(J2meMapChunks& chunks,Game game,const std::vector<Edits::MovedWall>& moved) {
    if (moved.empty()) return;
    const bool oe1=game==Game::OE1;
    auto& descriptors=chunks[oe1 ? 24 : 21];
    auto& opcodes=chunks[oe1 ? 21 : 22];
    auto& arguments=chunks[oe1 ? 22 : 23];
    auto& conditions=chunks[oe1 ? 23 : 24];
    if (descriptors.size()%4 || arguments.size()!=4*opcodes.size() || conditions.size()!=arguments.size())
        throw std::runtime_error("Invalid J2ME events or script arguments.");

    struct Event { unsigned descriptor; int destination,turn; };
    std::vector<Event> events;
    std::vector<unsigned> owners(opcodes.size());
    std::array<int,MapSide*MapSide> relocation;
    relocation.fill(-1);
    constexpr unsigned tileMask=MapSide*MapSide-1;
    for (size_t offset=0;offset<descriptors.size();offset+=4) {
        const auto descriptor=Little(descriptors.data()+offset,4);
        const int tile=descriptor&tileMask;
        const auto start=(descriptor>>10)&1023u,count=(descriptor>>20)&127u;
        if (count && start+count>opcodes.size()) throw std::runtime_error("Invalid J2ME event command range.");
        int destination=tile,turn=0;
        for (unsigned i=start;i<start+count;++i) {
            ++owners[i];
            if (!IsWallCommand(opcodes[i])) continue;
            const auto line=Little(arguments.data()+4*i,4);
            for (const auto& wall:moved) {
                if (wall.line!=line) continue;
                Point offset{tile%MapSide-wall.from%MapSide,tile/MapSide-wall.from/MapSide};
                const auto distance=std::abs(offset[0])+std::abs(offset[1]);
                // Keep remote script calls in place. A single close command on a
                // neighboring tile is the door's automatic closing trigger.
                if (distance && !(distance==1 && count==1 && opcodes[i]==16)) continue;
                for (int step=0;step<wall.turn;++step) offset={-offset[1],offset[0]};
                const auto x=wall.to%MapSide+offset[0],y=wall.to/MapSide+offset[1];
                if (x<0 || x>=MapSide || y<0 || y>=MapSide)
                    throw std::runtime_error("The moved wall's trigger would be outside the map.");
                const int newTile=y*MapSide+x;
                if ((destination!=tile || turn) && (destination!=newTile || turn!=wall.turn))
                    throw std::runtime_error("Walls controlled by the same local event must move together.");
                destination=newTile;
                turn=wall.turn;
            }
        }
        if (destination!=tile) relocation[tile]=destination;
        events.push_back({descriptor,destination,turn});
    }
    std::sort(events.begin(),events.end(),[](const Event& a,const Event& b){return a.destination<b.destination;});
    if (std::adjacent_find(events.begin(),events.end(),[](const Event& a,const Event& b) {
        return a.destination==b.destination;
    })!=events.end()) throw std::runtime_error("The moved wall's trigger would overlap another event.");

    for (size_t index=0;index<events.size();++index) {
        const auto& event=events[index];
        auto descriptor=(event.descriptor&~tileMask)|unsigned(event.destination);
        const auto start=(descriptor>>10)&1023u,count=(descriptor>>20)&127u;
        if (event.turn && count) {
            const bool shared=std::any_of(owners.begin()+start,owners.begin()+start+count,[](unsigned uses){return uses>1;});
            if (shared) {
                const auto copy=opcodes.size();
                if (copy+count>1024) throw std::runtime_error("The J2ME script table is full.");
                descriptor=(descriptor&~(1023u<<10))|(unsigned(copy)<<10);
                for (unsigned i=start;i<start+count;++i) {
                    const auto opcode=opcodes[i];
                    const auto argument=Little(arguments.data()+i*4,4);
                    const auto condition=RotateEventConditions(Little(conditions.data()+i*4,4),event.turn,game);
                    opcodes.push_back(opcode);
                    arguments.resize(arguments.size()+4);
                    conditions.resize(conditions.size()+4);
                    Put32(arguments,arguments.size()-4,argument);
                    Put32(conditions,conditions.size()-4,condition);
                }
            } else for (unsigned i=start;i<start+count;++i)
                Put32(conditions,i*4,RotateEventConditions(Little(conditions.data()+i*4,4),event.turn,game));
        }
        Put32(descriptors,index*4,descriptor);
    }
    Put16(chunks.front(),oe1 ? 50 : 51,unsigned(opcodes.size()));

    for (size_t i=0;i<opcodes.size();++i) {
        switch (opcodes[i]) {
        case 3: case 75: // Execute a tile's event.
        case 11: case 19: case 20: case 49: { // Change the state of a tile's event.
            if (oe1 && opcodes[i]==49) break;
            const auto argument=Little(arguments.data()+i*4,4);
            const auto x=argument&255u,y=(argument>>8)&255u;
            if (x<MapSide && y<MapSide) {
                const auto destination=relocation[y*MapSide+x];
                if (destination>=0)
                    Put32(arguments,i*4,(argument&0xffff0000u)|unsigned(destination%MapSide+((destination/MapSide)<<8)));
            }
            break;
        }
        }
    }
}

} // namespace

std::string ImportJ2meBsp(std::string_view bsp,std::string_view stem) {
    return Import(ReadNative(bsp),stem);
}
std::string ImportJ2meBsp(const J2meMapChunks& chunks,std::string_view stem,std::string_view flatIds,
                         const J2meWallOverrides& walls) {
    return Import(ReadRetail(chunks,flatIds,walls),stem);
}

J2meCollision ReadJ2meCollision(const J2meMapChunks& chunks) {
    const auto& layout=Layout(chunks);
    return ReadSolid(chunks.front(),layout);
}

J2meCollision PreviewJ2meCollision(const J2meMapChunks& chunks,const Scene& scene,std::string_view flatIds,
                                    const J2meCollisionOverrides& overrides,
                                    const J2meWallOverrides& walls,bool allowExtendedWalls) {
    return CollectEdits(ReadRetail(chunks,flatIds,walls),scene,overrides,allowExtendedWalls).solid;
}

void ReconcileJ2meWorldRevision(J2meMapChunks& next,const J2meMapChunks& previouslySaved) {
    const auto& layout=Layout(next);
    if (layout.game!=Layout(previouslySaved).game)
        throw std::runtime_error("Cannot reconcile world revisions across J2ME games.");
    auto& header=next.front();
    const auto& previous=previouslySaved.front();
    const bool changed=Little(header.data()+layout.spawn)!=Little(previous.data()+layout.spawn) ||
        header[layout.angle]!=previous[layout.angle] || ReadSolid(header,layout)!=ReadSolid(previous,layout) ||
        !std::equal(next.begin()+9,next.begin()+13,previouslySaved.begin()+9) ||
        !std::equal(next.begin()+RetailSpriteX,next.begin()+RetailSpriteFrame+1,previouslySaved.begin()+RetailSpriteX);
    Put16(header,1,Little(previous.data()+1));
    if (changed) AdvanceWorldRevision(header);
}

std::string AddJ2meWallLine(std::string source,const Scene& scene,Vec3 first,Vec3 second,std::string_view material) {
    if (!scene.worldEnd || scene.worldEnd>=source.size())
        throw std::runtime_error("The J2ME source has no worldspawn.");
    std::optional<float> floor,ceiling;
    for (const auto& shape:scene.shapes) {
        if (!shape.nativeFlat || shape.controls.empty()) continue;
        const auto z=shape.controls.front().value.z+shape.offset.z;
        floor=floor ? std::min(*floor,z) : z;
        ceiling=ceiling ? std::max(*ceiling,z) : z;
    }
    if (!floor || !ceiling || *ceiling<=*floor)
        throw std::runtime_error("Open a J2ME map with a floor and ceiling before drawing a wall.");
    const auto applySnap=[](float value) { return std::round(value/CoordStep)*CoordStep; };
    const auto a=ToMap({applySnap(first.x),applySnap(first.y),0});
    const auto b=ToMap({applySnap(second.x),applySnap(second.y),0});
    if (a==b) throw std::runtime_error("Choose two different points for the J2ME wall.");

    const auto isStaticMaterial=[](std::string_view name) {
        if (name.substr(0,WallMaterial.size())!=WallMaterial) return false;
        const auto id=Number(name.substr(WallMaterial.size()));
        return id && *id<=255 && StaticTexture(*id);
    };
    if (!isStaticMaterial(material)) {
        if (material.substr(0,WallMaterial.size())==WallMaterial)
            throw std::runtime_error("Choose a static J2ME wall texture.");
        const auto fallback=std::find_if(scene.surfaces.begin(),scene.surfaces.end(),
            [&](const auto& surface){return isStaticMaterial(surface.first);});
        if (fallback==scene.surfaces.end()) throw std::runtime_error("This level has no static J2ME wall texture.");
        material=fallback->first;
    }
    const auto start=WorldPoint(a,int(*floor)),end=WorldPoint(b,int(*floor)),top=WorldPoint(a,int(*ceiling));
    const auto repeatS=std::max(std::abs(end.x-start.x),std::abs(end.y-start.y))/TileSize;
    const auto repeatT=(top.z-start.z)/TileSize;
    source.insert(scene.worldEnd,PlanePatch(start,end,top,material,NewWallTag,0,repeatS,-repeatT,0,repeatT));
    return source;
}

bool CanAddJ2meDoor(const J2meMapChunks& chunks) {
    const auto& layout=Layout(chunks);
    return Little(chunks.front().data()+layout.lines)<MaxLines &&
        WallPaletteSlot(ReadRetail(chunks,{}),DoorTexture).has_value();
}

std::string AddJ2meDoor(std::string source,const Scene& scene,const J2meMapChunks& chunks,Vec3 position,bool alongY) {
    if (!RebuildMap(scene) && !CanAddJ2meDoor(chunks))
        throw std::runtime_error("This J2ME map has no room for a door segment or door texture.");
    if (!scene.worldEnd || scene.worldEnd>=source.size())
        throw std::runtime_error("The J2ME source has no worldspawn.");
    constexpr float extent=MapSide*TileSize;
    if (!std::isfinite(position.x) || !std::isfinite(position.y) ||
        position.x<0 || position.x>=extent || position.y>0 || position.y<=-extent)
        throw std::runtime_error("Place the door on the 32 x 32 J2ME map.");
    const int x=int(position.x)/TileSize,y=int(-position.y)/TileSize;
    const auto along=alongY ? y : x;
    const auto across=alongY ? x : y;
    if (along==MapSide-1 || across==0 || across==MapSide-1)
        throw std::runtime_error("Place the door away from the edge of the J2ME map.");
    Point first{x*TileUnits,y*TileUnits};
    first[alongY ? 0 : 1]+=TileUnits/2;
    auto last=first;
    last[alongY ? 1 : 0]+=TileUnits;
    const auto& header=chunks.front();
    const auto& layout=Layout(chunks);
    const int floor=header[layout.floor];
    const int ceiling=header[layout.ceiling]>floor ? header[layout.ceiling] : floor+64;
    const auto a=WorldPoint(first,floor),b=WorldPoint(last,floor),top=WorldPoint(first,ceiling);
    const float height=float(ceiling-floor)/TileSize;
    source.insert(scene.worldEnd,PlanePatch(a,b,top,std::string(WallMaterial)+std::to_string(DoorTexture),
        NewDoorTag,0,1.f,-height,0.f,height));
    return source;
}

std::vector<PlacedObject> ReadJ2mePlacedObjects(const J2meMapChunks& chunks) {
    const auto& layout=Layout(chunks);
    const auto sprites=ReadRetailSpriteTable(chunks);
    std::vector<PlacedObject> objects;
    for (size_t i=0;i<sprites.size();++i) {
        const auto& sprite=sprites[i];
        if (sprite.flags&NativeSpriteHidden) continue;
        PlacedObject object;
        object.flags=EditorSpriteFlags(sprite.flags);
        object.origin=sprite.center+NativeSpriteOffset(layout.game,object.flags);
        object.tile=sprite.tile;
        object.frame=sprite.frame;
        object.standing=sprite.standing;
        object.spriteIndex=int(i);
        object.rawSprite=true;
        object.door=(object.flags&0x78u)!=0;
        if (object.door) object.angle=J2meWallSpriteAngle(layout.game,object.flags);
        objects.push_back(std::move(object));
    }
    return objects;
}

unsigned AppendJ2meWeaponSprite(J2meMapChunks& chunks,unsigned x,unsigned y) {
    const auto& layout=Layout(chunks);
    if (layout.game!=Game::OE2 || x>=MapSide || y>=MapSide)
        throw std::runtime_error("Choose a tile on an OE2 J2ME map.");
    auto& header=chunks.front();
    const auto tile=y*MapSide+x;
    if ((header[layout.headerSize+tile/4]>>(2*(tile%4)))&1)
        throw std::runtime_error("Choose a walkable tile for the weapon pickup.");
    ReadRetailSpriteTable(chunks);
    // Keep every original sprite ordinal. The runtime binds this final placed sprite to the new weapon.
    const Vec3 center{float(x*TileSize+TileSize/2),-float(y*TileSize+TileSize/2),float(header[layout.floor]+32)};
    const auto index=AppendPlacedSprite(chunks,layout,{center,102,0,0,false});
    // A saved world carries a sprite bitset sized to that revision of the map.
    // A new revision makes the stock loader rebuild the world while retaining the player save.
    AdvanceWorldRevision(header);
    return index;
}

int J2meWallSpriteAngle(Game game,unsigned flags) {
    return (WallSpriteAngle(game,flags)+(game==Game::OE1 ? 180 : 0))%360;
}

unsigned J2meWallSpriteFlags(Game game,int angle) {
    return WallSpriteFlags(game,angle+(game==Game::OE1 ? 180 : 0));
}

std::string CompileJ2meGeometry(std::string_view original,const Scene& scene) {
    const auto map=ReadNative(original);
    const auto edits=CollectEdits(map,scene);
    std::string result(original.substr(0,NativeHeaderSize));
    result[17]=char(edits.spawn);
    result[18]=char(edits.spawn>>8);
    result[19]=char(edits.direction);
    if (SameTopology(map,edits)) result+=original.substr(NativeHeaderSize,map.lineStart-NativeHeaderSize-2);
    else {
        Put(result,1,2);
        result.append("\0\0\xff\xff\0\0\0\0",8);
        Put(result,unsigned(edits.lines.size()),2);
    }
    Put(result,unsigned(edits.lines.size()),2);
    for (const auto& line:edits.lines) {
        Put(result,line.from[0],1);
        Put(result,line.from[1],1);
        Put(result,line.to[0],1);
        Put(result,line.to[1],1);
        Put(result,line.front,1);
        Put(result,line.back,1);
        Put(result,line.flags,4);
    }
    result+=original.substr(map.lineEnd);
    return result;
}

J2meMapChunks CompileJ2meGeometry(const J2meMapChunks& original,const Scene& scene,std::string_view flatIds,
                                 const J2meCollisionOverrides& overrides,const J2meWallOverrides& originalWalls,
                                 J2meWallOverrides* extendedWalls) {
    const auto& layout=Layout(original);
    if (!originalWalls.empty() && !extendedWalls)
        throw std::runtime_error("Preserve the extended wall textures when saving this map.");
    const auto map=ReadRetail(original,flatIds,originalWalls);
    const auto edits=CollectEdits(map,scene,overrides,extendedWalls!=nullptr);
    if (scene.hasSpawn && edits.solid[edits.spawn])
        throw std::runtime_error("The starting tile is blocked. Mark it walkable or move the player start.");
    auto result=original;
    auto& header=result.front();
    if (LocalWallIds(map)) for (size_t slot=0;slot<edits.materials.size();++slot)
        header[25+slot]=uint8_t(edits.materials[slot]);
    Put16(header,layout.spawn,edits.spawn);
    header[layout.angle]=uint8_t(edits.direction);
    if (RebuildMap(scene)) {
        std::fill(header.begin()+layout.headerSize,header.end(),0);
        for (int section=RetailSpriteX;section<=RetailSpriteFrame;++section)
            result[section].clear();
        Put16(header,layout.standing,0);
        Put16(header,layout.placed,0);
        if (layout.game==Game::OE2) {
            // The loader reapplies two map-specific tile flags from these coordinates.
            Put16(header,18,0);
            Put16(header,20,0);
        }
    }
    for (size_t i=0;i<edits.solid.size();++i) {
        const auto bit=SolidMask(i);
        auto& flags=header[layout.headerSize+i/4];
        if (edits.solid[i]) flags|=bit;
        else flags&=uint8_t(~bit);
    }
    const bool topologyChanged=!SameTopology(map,edits);
    if (topologyChanged) {
        // A full-map leaf covers both moved and new segments while retaining line IDs.
        Put16(header,layout.nodes,1);
        result[1]={0};
        result[2]={0};
        result[3]={32};
        result[4]={32};
        result[5]={0};
        result[6]={0};
        result[7]={0,0};
        result[8]={0,0};
        Put16(result[8],0,unsigned(edits.lines.size()));
    }
    Put16(header,layout.lines,unsigned(edits.lines.size()));
    for (int section=9;section<=14;++section)
        result[section].resize(edits.lines.size()*(section==14 ? 2 : 1));
    for (size_t i=0;i<edits.lines.size();++i) {
        const auto& line=edits.lines[i];
        result[9][i]=uint8_t(line.from[0]);
        result[10][i]=uint8_t(line.from[1]);
        result[11][i]=uint8_t(line.to[0]);
        result[12][i]=uint8_t(line.to[1]);
        result[13][i]=uint8_t(LocalWallIds(map) ? (line.front<<4)|line.back : line.front);
        Put16(result[14],2*i,line.flags);
    }
    WriteRetailSpritePositions(result,scene);
    RelocateWallEvents(result,layout.game,edits.movedWalls);
    std::map<int,std::vector<NativeCommand>> doorCommands;
    for (const auto& door:edits.newDoors) {
        const int across=door.alongY ? 1 : MapSide;
        doorCommands[door.tile].push_back({15,door.line,0xf000u});
        doorCommands[door.tile-across].push_back({16,door.line,door.alongY ? 0xd0u : 0xb0u});
        doorCommands[door.tile+across].push_back({16,door.line,door.alongY ? 0x70u : 0xe0u});
    }
    AppendJ2meMapCommands(result,doorCommands);
    ReconcileJ2meWorldRevision(result,original);
    if (extendedWalls) {
        extendedWalls->clear();
        if (std::any_of(edits.lines.begin(),edits.lines.end(),[](const Line& line) {
            return line.wallOverride[0]!=NoWallOverride || line.wallOverride[1]!=NoWallOverride;
        })) for (const auto& line:edits.lines) extendedWalls->push_back(line.wallOverride);
    }
    return result;
}
} // namespace oeedit
