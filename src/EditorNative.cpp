#include "EditorNative.h"
#include <algorithm>
#include <cmath>
#include <cstring>
#include <stdexcept>

namespace oeedit {
namespace {
class Cursor {
public:
    explicit Cursor(std::string_view bytes) : data(bytes) {}
    size_t offset{};
    uint32_t Read(int bytes) {
        if (offset+bytes>data.size()) throw std::runtime_error("Truncated native map.");
        uint32_t value=0;
        for (int i=0;i<bytes;++i) value|=uint32_t(uint8_t(data[offset++]))<<(i*8);
        return value;
    }
    std::string String(size_t len) {
        if (offset+len>data.size()) throw std::runtime_error("Truncated native map string.");
        auto value=std::string(data.substr(offset,len));
        offset+=len;
        return value;
    }
private:
    std::string_view data;
};
unsigned Shift(Game game) { return game==Game::OE1 ? 10 : 9; }
constexpr uint32_t PtrMask=0xfffff;
constexpr uint32_t CountMask=0x07f00000;
size_t Start(uint32_t descriptor,Game game) { return (descriptor&PtrMask)>>Shift(game); }
size_t Count(uint32_t descriptor) { return (descriptor&CountMask)>>20; }
void Put(std::string& out,uint32_t value,int len) {
    for (int i=0;i<len;++i) out+=char(value>>(8*i));
}
bool Same(const NativeCommand& a,const NativeCommand& b) {
    return a.opcode==b.opcode && a.argument==b.argument && a.flags==b.flags;
}
}

Vec3 NativeSpriteOffset(Game game,unsigned flags) {
    Vec3 offset{0,0,game==Game::DS && (flags&0x4000) ? 32.f : -32.f};
    if (game!=Game::DS && (flags&0x80)) {
        const auto axes=(flags>>3)&15;
        if (axes&1) ++offset.y;
        else if (axes&2) --offset.y;
        else if (axes&4) ++offset.x;
        else if (axes&8) --offset.x;
    }
    return offset;
}

int WallSpriteAngle(Game game,unsigned flags) {
    const unsigned direction=(flags>>3)&15;
    if (game==Game::DS)
        return direction&1 ? 180 : direction&2 ? 0 : direction&8 ? 270 : 90;
    return direction&1 ? 0 : direction&2 ? 180 : direction&8 ? 270 : 90;
}

unsigned WallSpriteFlags(Game game,int angle) {
    constexpr unsigned brew[]={0x08,0x20,0x10,0x40};
    constexpr unsigned ds[]={0x10,0x20,0x08,0x40};
    const int step=((angle/90)%4+4)%4;
    return game==Game::DS ? ds[step] : brew[step];
}

Vec3 NativeMapOffset(std::string_view bytes) {
    if (bytes.size()<23 || bytes.substr(bytes.size()-23,8)!=std::string_view("OEBSP\x01\0\0",8)) return {};
    Vec3 offset;
    static_assert(sizeof(offset)==12);
    std::memcpy(&offset,bytes.data()+bytes.size()-12,sizeof(offset));
    return offset;
}

int NativeTile(Vec3 point,Vec3 offset) {
    const auto p=point-offset;
    if (!std::isfinite(p.x) || !std::isfinite(p.y) || p.x<0 || p.x>=2048 || p.y>0 || p.y<=-2048)
        return -1;
    return int(p.x/64)+32*int(-p.y/64);
}

bool UpdateLevelExits(NativeScripts& scripts,const std::vector<LevelExit>& exits,bool preserveConditions) {
    constexpr uint8_t changeLevel=2;
    std::map<std::pair<int,int>,size_t> bindings;
    std::map<int,int> tiles;
    for (size_t i=0;i<exits.size();++i) {
        const auto& exit=exits[i];
        if (exit.tile<0 || exit.tile>=1024 || exit.slot<1 || exit.slot>256)
            throw std::runtime_error("Level Exit must fit the native 32 x 32 grid and have a destination.");
        if (!tiles.emplace(exit.tile,exit.sourceTile).second &&
            (exit.sourceTile<0 || tiles.at(exit.tile)!=exit.sourceTile))
            throw std::runtime_error("Two independent Level Exits occupy the same tile.");
        if (exit.sourceTile>=0 && !bindings.emplace(std::pair{exit.sourceTile,exit.sourceSlot},i).second)
            throw std::runtime_error("Two Level Exits reference the same original transition.");
    }
    std::vector<bool> matched(exits.size());
    std::map<int,NativeEvent> additions;
    const auto retarget=[&](NativeCommand command,int slot) {
        // The original arrival coordinates only apply to the original destination.
        if (int(command.argument&255)+1!=slot)
            command.argument=(command.argument&0xc0000000u)|uint32_t(slot-1);
        // Zero is the engine's "no pending transition" sentinel.
        if (!(command.argument&~0x40000000u)) command.argument|=0x80000000u;
        return command;
    };
    const auto add=[&](int tile,uint32_t descriptor,NativeCommand command) {
        auto& event=additions[tile];
        event.tile=tile;
        event.descriptor=descriptor&0xf8000000u;
        event.commands.push_back(command);
    };
    bool changed=false;
    for (auto& event:scripts.events) {
        std::vector<NativeCommand> kept;
        kept.reserve(event.commands.size());
        for (auto command:event.commands) {
            if (command.opcode!=changeLevel) { kept.push_back(command); continue; }
            const auto key=std::pair{event.tile,int(command.argument&255)+1};
            const auto match=bindings.find(key);
            if (!preserveConditions || match==bindings.end()) { changed=true; continue; }
            const auto index=match->second;
            const auto& exit=exits[index];
            matched[index]=true;
            const auto next=retarget(command,exit.slot);
            if (exit.tile==event.tile) {
                kept.push_back(next);
                changed=changed || next.argument!=command.argument;
            } else {
                add(exit.tile,event.descriptor,next);
                changed=true;
            }
        }
        event.commands=std::move(kept);
    }
    const auto initial=scripts.game==Game::OE2 ? 0x1f40fu : 0xf40fu;
    for (size_t i=0;i<exits.size();++i) if (!matched[i]) {
        const auto& exit=exits[i];
        add(exit.tile,0,retarget({changeLevel,0,initial},exit.slot));
        changed=true;
    }
    if (!changed) return false;
    for (auto& [tile,addition]:additions) {
        const auto event=std::find_if(scripts.events.begin(),scripts.events.end(),
            [tile](const NativeEvent& row) { return row.tile==tile; });
        if (event==scripts.events.end()) {
            scripts.events.push_back(std::move(addition));
            continue;
        }
        if ((event->descriptor&0xf8000000u)!=addition.descriptor)
            throw std::runtime_error("Level Exit would share a tile with a trigger in a different script state.");
        event->commands.insert(event->commands.end(),addition.commands.begin(),addition.commands.end());
    }
    const auto limit=scripts.game==Game::OE2 ? 400u : 250u;
    if (scripts.events.size()>limit) throw std::runtime_error("Native map event limit reached.");
    std::stable_sort(scripts.events.begin(),scripts.events.end(),
        [](const NativeEvent& a,const NativeEvent& b) { return a.tile<b.tile; });
    scripts.eventTiles.clear();
    for (size_t i=0;i<scripts.events.size();++i) {
        auto& event=scripts.events[i];
        const bool oe1=scripts.game==Game::OE1;
        event.descriptor=(event.descriptor&~((1u<<Shift(scripts.game))-1))|
            (oe1 ? uint32_t(event.tile) : uint32_t(i));
        if (!oe1) scripts.eventTiles.push_back(uint16_t(event.tile));
    }
    return true;
}

NativeScripts ReadNativeScripts(Game game,std::string_view bytes) {
    Cursor read(bytes);
    const bool oe1=game==Game::OE1, oe2=game==Game::OE2;
    if (read.Read(1)!=(oe2 ? 10u : 7u)) throw std::runtime_error("Unexpected native BSP version.");
    NativeScripts result;
    result.game=game;
    read.offset=oe1 ? 31 : 17;
    result.spawnTile=read.Read(2);
    result.spawnDir=read.Read(1);
    read.Read(2);
    result.floor=read.Read(1);
    result.ceiling=read.Read(1);
    read.Read(1);
    const auto nodes=read.Read(2);
    read.offset+=nodes*10;
    const auto count=read.Read(2);
    if (count>4096) throw std::runtime_error("Invalid native line count.");
    for (size_t i=0;i<count;++i) {
        const Vec3 a={8.f*read.Read(1),-8.f*read.Read(1),float(result.floor)};
        const Vec3 b={8.f*read.Read(1),-8.f*read.Read(1),float(result.floor)};
        const auto tile=read.Read(1);
        if (!oe1) read.Read(1);
        const auto flags=read.Read(4);
        result.lines.push_back({a,b,int(tile),flags});
    }
    result.spriteOffset=read.offset;
    const auto* begin=reinterpret_cast<const uint8_t*>(bytes.data());
    const auto* tail=begin+read.offset;
    result.sprites=ReadSprites(game,tail,begin+bytes.size());
    read.offset=tail-begin;
    if (game==Game::DS) {
        size_t emitters=read.Read(4);
        if (emitters>(bytes.size()-read.offset)/8) throw std::runtime_error("Invalid DS particle emitters.");
        read.offset+=emitters*8;
    }
    result.sectionBegin=read.offset;
    const auto events=read.Read(2);
    if (events>1024) throw std::runtime_error("Invalid native event count.");
    auto& eventTiles=result.eventTiles;
    if (!oe1) for (size_t i=0;i<events;++i) eventTiles.push_back(static_cast<uint16_t>(read.Read(2)));
    for (size_t i=0;i<events;++i) {
        const auto descriptor=read.Read(4);
        const auto ref=descriptor & (oe1 ? 1023u : 511u);
        const int tile=oe1 ? int(ref) : ref<eventTiles.size() ? int(eventTiles[ref]&1023) : -1;
        result.events.push_back({tile,descriptor,{}});
    }
    const auto numCommands=read.Read(2);
    if (numCommands>4096) throw std::runtime_error("Invalid native command count.");
    result.commandTable.reserve(numCommands);
    for (size_t i=0;i<numCommands;++i)
        result.commandTable.push_back({uint8_t(read.Read(1)),read.Read(4),read.Read(4)});
    for (auto& event:result.events) {
        const auto first=Start(event.descriptor,game), len=Count(event.descriptor);
        if (len && (first+len>result.commandTable.size() || event.tile<0))
            throw std::runtime_error("Invalid native event command range.");
        if (len) event.commands.assign(result.commandTable.begin()+first,result.commandTable.begin()+first+len);
    }
    if (oe1) {
        const auto strings=read.Read(2);
        for (size_t i=0;i<strings;++i) result.strings.push_back(read.String(read.Read(2)));
    }
    result.sectionEnd=read.offset;
    return result;
}

bool IsCameraKey(const NativeCommand& command,Game game) {
    return command.opcode==0x36 ||
        (game==Game::DS && command.opcode==0x37);
}
bool HasCamera(const NativeEvent& event,Game game) {
    return std::any_of(event.commands.begin(),event.commands.end(),[&](NativeCommand cmd) { return IsCameraKey(cmd,game); });
}
std::string EventLabel(const NativeEvent& event,Game game) {
    if (event.tile<0) return "Invalid event";
    std::string type="Trigger";
    if (HasCamera(event,game)) type="Cutscene";
    if (std::any_of(event.commands.begin(),event.commands.end(),[](auto cmd) { return cmd.opcode==2; })) type="Level exit";
    else if (type=="Trigger" && std::any_of(event.commands.begin(),event.commands.end(),[](auto cmd) { return cmd.opcode==8; }))
        type="Dialogue";
    return type+" "+std::to_string(event.tile%32)+","+std::to_string(event.tile/32);
}

static std::string EncodeEventPayload(const NativeScripts& edited,bool compact) {
    const auto game=edited.game;
    const auto maxStart=PtrMask>>Shift(game);
    const size_t limit=game==Game::OE1 ? 1000 : game==Game::OE2 ? 1200 : 2048;
    std::vector<NativeCommand> table=compact ? std::vector<NativeCommand>{} : edited.commandTable;
    std::string out;
    Put(out,static_cast<uint32_t>(edited.events.size()),2);
    if (game!=Game::OE1) {
        // Recreate the tile lookup without changing the lookup indices held in descriptors.
        if (edited.eventTiles.size()!=edited.events.size()) throw std::runtime_error("Invalid event tile lookup.");
        for (auto tile:edited.eventTiles) Put(out,tile,2);
    }
    for (const auto& e:edited.events) {
        const auto old=Start(e.descriptor,game), count=Count(e.descriptor);
        size_t offset=old;
        const bool unchanged=e.commands.size()==count && (count==0 ||
            (old+count<=table.size() && std::equal(e.commands.begin(),e.commands.end(),table.begin()+old,Same)));
        if (e.commands.size()>127) throw std::runtime_error("An event can hold at most 127 commands.");
        if (compact) {
            offset=e.commands.empty() ? 0 : table.size();
            if (offset>maxStart || offset+e.commands.size()>limit)
                throw std::runtime_error("Native script command table is full.");
            table.insert(table.end(),e.commands.begin(),e.commands.end());
        } else if (!unchanged) {
            if (e.commands.empty()) offset=0;
            else if (count==e.commands.size() && old+count<=table.size() &&
                std::count_if(edited.events.begin(),edited.events.end(),[&](const NativeEvent& other){
                    const auto start=Start(other.descriptor,game),end=start+Count(other.descriptor);
                    return start<old+count && old<end;
                })==1) {
                std::copy(e.commands.begin(),e.commands.end(),table.begin()+old);
            } else {
                offset=table.size();
                if (offset>maxStart || offset+e.commands.size()>limit) return EncodeEventPayload(edited,true);
                table.insert(table.end(),e.commands.begin(),e.commands.end());
            }
        }
        const uint32_t descriptor=(e.descriptor&(0xf8000000u | ((1u<<Shift(game))-1))) |
            (static_cast<uint32_t>(offset)<<Shift(game)) | (static_cast<uint32_t>(e.commands.size())<<20);
        Put(out,descriptor,4);
    }
    Put(out,static_cast<uint32_t>(table.size()),2);
    for (auto cmd:table) {
        Put(out,cmd.opcode,1);
        Put(out,cmd.argument,4);
        Put(out,cmd.flags,4);
    }
    if (game==Game::OE1) {
        if (edited.strings.size()>0x7fff) throw std::runtime_error("Map string table is full.");
        Put(out,static_cast<uint32_t>(edited.strings.size()),2);
        for (const auto& string:edited.strings) {
            if (string.size()>32767) throw std::runtime_error("A native map string exceeds 32767 bytes.");
            Put(out,static_cast<uint32_t>(string.size()),2);
            out+=string;
        }
    }
    return out;
}
std::string WriteEventPayload(const NativeScripts& edited) {
    return EncodeEventPayload(edited,false);
}

std::string WriteNativeScripts(std::string_view original,const NativeScripts& edited) {
    auto layout=ReadNativeScripts(edited.game,original);
    std::string result(original.substr(0,layout.sectionBegin));
    result+=WriteEventPayload(edited);
    result+=original.substr(layout.sectionEnd);
    return result;
}
}
