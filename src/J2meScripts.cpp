#include "J2meScripts.h"
#include "j2me_host.h"

#include <algorithm>
#include <array>
#include <iterator>
#include <optional>
#include <stdexcept>

namespace oeedit {
namespace {
using Bytes=std::vector<uint8_t>;
using Entries=std::map<std::string,Bytes>;
using Strings=std::vector<std::string>;
constexpr size_t MaxCommands=1024;
constexpr size_t MaxBankSize=65535;
constexpr size_t MaxStringGroupSize=32767;
constexpr uint32_t TileMask=1023;
constexpr uint32_t EventStateMask=0xf8000000u;

struct Layout {
    Game game;
    size_t descriptors, opcodes, arguments, flags;
    size_t eventsCount, commandsCount, spawnTile, spawnDir, floor;
};

Layout GetLayout(const J2meMapChunks& chunks) {
    if (chunks.size()==25 && chunks[0].size()==312 && chunks[0][0]==11)
        return {Game::OE1,24,21,22,23,48,50,32,34,37};
    if (chunks.size()==25 && chunks[0].size()==309 && chunks[0][0]==9)
        return {Game::OE2,21,22,23,24,49,51,15,17,22};
    throw std::runtime_error("Unsupported retail J2ME script layout.");
}

uint32_t ReadWord(const Bytes& data,size_t offset,size_t width) {
    uint32_t value=0;
    for (size_t i=0;i<width;++i) value|=uint32_t(data[offset+i])<<(8*i);
    return value;
}

void WriteWord(Bytes& data,size_t offset,uint32_t value,size_t width) {
    for (size_t i=0;i<width;++i) data[offset+i]=static_cast<uint8_t>(value>>(8*i));
}

bool SameCommand(const NativeCommand& a,const NativeCommand& b) {
    return a.opcode==b.opcode && a.argument==b.argument && a.flags==b.flags;
}

size_t CommandStart(uint32_t descriptor) { return (descriptor>>10)&1023; }
size_t CommandCount(uint32_t descriptor) { return (descriptor>>20)&127; }

NativeScripts ReadCommands(const J2meMapChunks& chunks,const Layout& layout) {
    const auto& header=chunks[0];
    const auto& descriptors=chunks[layout.descriptors];
    const auto& opcodes=chunks[layout.opcodes];
    const auto& arguments=chunks[layout.arguments];
    const auto& flags=chunks[layout.flags];
    const auto eventCount=ReadWord(header,layout.eventsCount,2);
    const auto commandCount=ReadWord(header,layout.commandsCount,2);
    if (eventCount>1024 || commandCount>MaxCommands || descriptors.size()!=4*eventCount ||
        opcodes.size()!=commandCount || arguments.size()!=4*commandCount || flags.size()!=4*commandCount)
        throw std::runtime_error("Invalid retail J2ME script section sizes.");

    NativeScripts result;
    result.game=layout.game;
    result.spawnTile=ReadWord(header,layout.spawnTile,2);
    result.spawnDir=header[layout.spawnDir];
    result.floor=header[layout.floor];
    result.ceiling=header[layout.floor+1];
    for (size_t i=0;i<commandCount;++i)
        result.commandTable.push_back({opcodes[i],ReadWord(arguments,4*i,4),ReadWord(flags,4*i,4)});
    for (size_t i=0;i<eventCount;++i) {
        const auto descriptor=ReadWord(descriptors,4*i,4);
        const auto first=CommandStart(descriptor);
        const auto count=CommandCount(descriptor);
        if (count && first+count>commandCount)
            throw std::runtime_error("Invalid retail J2ME event command range.");
        NativeEvent row{int(descriptor&TileMask),descriptor,{}};
        if (count) row.commands.assign(result.commandTable.begin()+first,result.commandTable.begin()+first+count);
        result.events.push_back(std::move(row));
    }
    return result;
}

struct EncodedCommands {
    Bytes descriptors,opcodes,arguments,flags;
};

std::optional<EncodedCommands> EncodeCommands(const NativeScripts& edited,
    const std::vector<const NativeEvent*>& ordered,bool compact) {
    auto table=compact ? std::vector<NativeCommand>{} : edited.commandTable;
    EncodedCommands result;
    result.descriptors.resize(ordered.size()*4);
    for (size_t i=0;i<ordered.size();++i) {
        const auto& event=*ordered[i];
        const auto count=event.commands.size();
        const auto oldCount=CommandCount(event.descriptor);
        auto first=CommandStart(event.descriptor);
        const bool matches=!compact && count==oldCount && (!count ||
            (first+count<=table.size() &&
             std::equal(event.commands.begin(),event.commands.end(),table.begin()+first,SameCommand)));
        if (!matches) {
            if (!count) first=0;
            else if (!compact && count==oldCount && first+count<=table.size() &&
                std::count_if(ordered.begin(),ordered.end(),[&](const NativeEvent* other) {
                    const auto begin=CommandStart(other->descriptor);
                    return CommandCount(other->descriptor) && begin<first+count &&
                        first<begin+CommandCount(other->descriptor);
                })==1)
                std::copy(event.commands.begin(),event.commands.end(),table.begin()+first);
            else {
                first=table.size();
                if (first+count>MaxCommands) return std::nullopt;
                table.insert(table.end(),event.commands.begin(),event.commands.end());
            }
        }
        const uint32_t word=(event.descriptor&EventStateMask)|uint32_t(event.tile)|
            (uint32_t(first)<<10)|(uint32_t(count)<<20);
        WriteWord(result.descriptors,4*i,word,4);
    }
    result.opcodes.resize(table.size());
    result.arguments.resize(table.size()*4);
    result.flags.resize(table.size()*4);
    for (size_t i=0;i<table.size();++i) {
        result.opcodes[i]=table[i].opcode;
        WriteWord(result.arguments,4*i,table[i].argument,4);
        WriteWord(result.flags,4*i,table[i].flags,4);
    }
    return result;
}

EncodedCommands WriteCommands(const NativeScripts& edited,const NativeScripts& original) {
    if (edited.game!=original.game || edited.commandTable.size()>MaxCommands ||
        edited.events.size()>1024)
        throw std::runtime_error("Unsupported retail J2ME script counts or game.");
    std::vector<const NativeEvent*> ordered;
    for (const auto& event:edited.events) {
        if (event.tile<0 || event.tile>int(TileMask) || event.commands.size()>127)
            throw std::runtime_error("A J2ME event must fit the 32 x 32 grid and hold at most 127 commands.");
        ordered.push_back(&event);
    }
    std::stable_sort(ordered.begin(),ordered.end(),[](const NativeEvent* a,const NativeEvent* b) {
        return a->tile<b->tile;
    });
    if (std::adjacent_find(ordered.begin(),ordered.end(),[](const NativeEvent* a,const NativeEvent* b) {
        return a->tile==b->tile;
    })!=ordered.end())
        throw std::runtime_error("A retail J2ME tile can hold only one event.");
    auto encoded=EncodeCommands(edited,ordered,false);
    if (!encoded) encoded=EncodeCommands(edited,ordered,true);
    if (!encoded) throw std::runtime_error("The retail J2ME script command table is full.");
    return std::move(*encoded);
}

Bytes RequireEntry(const std::string& name,size_t limit) {
    Bytes bytes;
    if (!J2meReadRawEntry(name.c_str(),bytes,limit))
        throw std::runtime_error("Cannot read JAR dialogue resource "+name+".");
    return bytes;
}

Strings SplitStrings(const Bytes& bytes,size_t begin,size_t size) {
    if (begin>bytes.size() || size>bytes.size()-begin || size>MaxStringGroupSize)
        throw std::runtime_error("Invalid J2ME dialogue bank range.");
    const auto end=begin+size;
    Strings strings;
    for (size_t i=begin;i<end;++i) {
        if (bytes[i]!=0) continue;
        strings.emplace_back(reinterpret_cast<const char*>(bytes.data()+begin),i-begin);
        begin=i+1;
    }
    if (begin!=end) throw std::runtime_error("Unterminated J2ME dialogue string.");
    return strings;
}

Bytes JoinStrings(const Strings& strings) {
    Bytes bytes;
    for (const auto& line:strings) {
        if (line.find('\0')!=line.npos || line.size()>=MaxStringGroupSize ||
            line.size()+1>MaxStringGroupSize-bytes.size())
            throw std::runtime_error("J2ME dialogue groups must fit within 32767 bytes without embedded NULs.");
        bytes.insert(bytes.end(),line.begin(),line.end());
        bytes.push_back(0);
    }
    return bytes;
}

struct Oe1Bank {
    std::string name;
    std::string locale;
    Bytes bytes;
};

constexpr std::array<const char*,5> Oe1Locales{"en","de","es","fr","it"};
constexpr size_t Oe1Rows=9, Oe1RowSize=6, Oe1Directory=Oe1Rows*Oe1RowSize;

std::vector<Oe1Bank> ReadOe1Banks() {
    std::vector<Oe1Bank> banks;
    Bytes legacy;
    if (J2meReadRawEntry("mapstrings.bin",legacy,MaxBankSize)) {
        banks.push_back({"mapstrings.bin","en",std::move(legacy)});
    } else {
        for (const auto* locale:Oe1Locales) {
            const auto name=std::string("mapstrings_")+locale+".bin";
            Bytes bytes;
            if (J2meReadRawEntry(name.c_str(),bytes,MaxBankSize))
                banks.push_back({name,locale,std::move(bytes)});
        }
    }
    if (banks.empty() || std::any_of(banks.begin(),banks.end(),[](const Oe1Bank& bank) {
        return bank.bytes.size()<Oe1Directory;
    }))
        throw std::runtime_error("The Orcs & Elves map string directory is missing or truncated.");
    return banks;
}

size_t Oe1Row(int slot) {
    if (slot<1 || slot>8) throw std::runtime_error("Invalid Orcs & Elves map slot.");
    // Physical JAR maps omit the Labyrinth entry from the game’s nine-map numbering.
    return size_t(slot-(slot<=3 ? 1 : 0))*Oe1RowSize;
}

Strings ReadOe1Strings(const Oe1Bank& bank,size_t row,size_t count) {
    const auto& bytes=bank.bytes;
    const auto begin=ReadWord(bytes,row+4,2);
    if (begin<Oe1Directory || ReadWord(bytes,row,2)!=count)
        throw std::runtime_error("The Orcs & Elves map string count does not match the BSP.");
    auto strings=SplitStrings(bytes,begin,ReadWord(bytes,row+2,2));
    if (strings.size()!=count)
        throw std::runtime_error("Invalid Orcs & Elves map string directory.");
    return strings;
}

Bytes UpdateOe1Bank(const Oe1Bank& bank,size_t row,size_t count,const Bytes& replacement) {
    auto bytes=bank.bytes;
    const size_t begin=ReadWord(bytes,row+4,2);
    const size_t length=ReadWord(bytes,row+2,2);
    if (replacement.size()>MaxBankSize-(bytes.size()-length))
        throw std::runtime_error("The edited dialogues do not fit in the Orcs & Elves string bank.");
    for (size_t other=0;other<Oe1Directory;other+=Oe1RowSize) {
        if (other==row || ReadWord(bytes,other,2)==0) continue;
        const auto offset=ReadWord(bytes,other+4,2);
        if (offset>=begin+length)
            WriteWord(bytes,other+4,uint32_t(offset-length+replacement.size()),2);
        else if (offset>=begin)
            throw std::runtime_error("Overlapping Orcs & Elves map string groups.");
    }
    bytes.erase(bytes.begin()+begin,bytes.begin()+begin+length);
    bytes.insert(bytes.begin()+begin,replacement.begin(),replacement.end());
    WriteWord(bytes,row,uint32_t(count),2);
    WriteWord(bytes,row+2,uint32_t(replacement.size()),2);
    return bytes;
}

struct Oe2Row {
    unsigned bank;
    size_t position, begin, end;
};

struct Oe2Banks {
    Bytes index;
    std::vector<Oe2Row> rows;
    std::map<unsigned,Bytes> banks;
    std::map<unsigned,size_t> sentinels;
    size_t first{},locales{};
};

std::string BankName(unsigned bank) { return "strings"+std::to_string(bank)+".bin"; }

Oe2Banks ReadOe2Banks(int slot) {
    if (slot<1 || slot>7) throw std::runtime_error("Invalid Orcs & Elves II map slot.");
    Oe2Banks result;
    result.index=RequireEntry("strings.idx",1024);
    const auto& index=result.index;
    if (index.size()<8 || (index.size()-2)%3)
        throw std::runtime_error("Invalid Orcs & Elves II dialogue bank index.");
    const auto count=ReadWord(index,0,2);
    unsigned active=255;
    for (size_t i=2;i<index.size();i+=3) {
        const unsigned bank=index[i];
        const size_t begin=ReadWord(index,i+1,2);
        if (bank==255) {
            if (active==255 || begin!=result.banks.at(active).size())
                throw std::runtime_error("Invalid Orcs & Elves II dialogue bank terminator.");
            result.sentinels.emplace(active,i+1);
            active=255;
            continue;
        }
        if (active==255) {
            if (result.banks.count(bank))
                throw std::runtime_error("Duplicate Orcs & Elves II dialogue bank.");
            result.banks.emplace(bank,RequireEntry(BankName(bank),MaxBankSize));
            active=bank;
        }
        if (active!=bank || i+3>=index.size())
            throw std::runtime_error("Invalid Orcs & Elves II dialogue bank order.");
        const auto end=ReadWord(index,i+4,2);
        if (end<begin || end>result.banks.at(bank).size())
            throw std::runtime_error("Invalid Orcs & Elves II dialogue bank range.");
        result.rows.push_back({bank,i+1,begin,end});
    }
    if (active!=255 || result.rows.size()!=count)
        throw std::runtime_error("Invalid Orcs & Elves II dialogue table size.");

    // The single-language builds have three or four global groups before the map groups.
    result.locales=count==60 ? 5 : 1;
    if (count!=60 && count!=11 && count!=12)
        throw std::runtime_error("Unsupported Orcs & Elves II dialogue group layout.");
    const size_t base=count==60 ? 15 : count==11 ? 4 : 3;
    result.first=base+result.locales*size_t(slot-1);
    return result;
}

Strings ReadOe2Strings(const Oe2Banks& banks,size_t locale) {
    if (locale>=banks.locales) throw std::runtime_error("Unknown Orcs & Elves II dialogue language.");
    const auto& row=banks.rows[banks.first+locale];
    return SplitStrings(banks.banks.at(row.bank),row.begin,row.end-row.begin);
}

std::vector<std::string> Oe2LocaleNames(size_t locales) {
    if (locales==1) return {"en"};
    Bytes canvas;
    if (J2meReadRawEntry("a.class",canvas,256*1024)) {
        const std::array<uint8_t,5> portuguese{1,0,2,'p','t'};
        const std::array<uint8_t,5> english{1,0,2,'e','n'};
        if (std::search(canvas.begin(),canvas.end(),portuguese.begin(),portuguese.end())!=canvas.end())
            return {"pt","cs","pl","ru","tr"};
        if (std::search(canvas.begin(),canvas.end(),english.begin(),english.end())!=canvas.end())
            return {"en","de","es","fr","it"};
    }
    return {"Default","2","3","4","5"};
}

Strings SynchronizedStrings(const Strings& selected,const Strings& translated,const Strings& edited) {
    if (translated.size()!=selected.size())
        throw std::runtime_error("The J2ME map languages disagree on string IDs.");
    auto strings=translated;
    strings.insert(strings.end(),edited.begin()+selected.size(),edited.end());
    return strings;
}

void ValidateStringEdits(const Strings& original,const Strings& edited) {
    if (edited.size()<original.size() || edited.size()>32767)
        throw std::runtime_error("Existing J2ME string IDs must be kept and new IDs appended.");
}

Entries UpdateOe2Strings(Oe2Banks banks,size_t locale,const Strings& edited) {
    const auto original=ReadOe2Strings(banks,locale);
    if (original==edited) return {};
    ValidateStringEdits(original,edited);
    std::map<size_t,Bytes> replacements;
    for (size_t i=0;i<banks.locales;++i) {
        if (i!=locale && edited.size()==original.size()) continue;
        const auto id=banks.first+i;
        replacements.emplace(id,JoinStrings(i==locale ? edited :
            SynchronizedStrings(original,ReadOe2Strings(banks,i),edited)));
    }

    Entries result;
    for (const auto& [bank,bytes]:banks.banks) {
        const auto affected=std::any_of(replacements.begin(),replacements.end(),[&](const auto& entry) {
            return banks.rows[entry.first].bank==bank;
        });
        if (!affected) continue;
        Bytes updated;
        for (size_t i=0;i<banks.rows.size();++i) {
            const auto& row=banks.rows[i];
            if (row.bank!=bank) continue;
            if (updated.empty() && row.begin>0)
                updated.insert(updated.end(),bytes.begin(),bytes.begin()+row.begin);
            const auto replacement=replacements.find(i);
            const auto size=replacement==replacements.end() ? row.end-row.begin : replacement->second.size();
            if (size>MaxBankSize-updated.size())
                throw std::runtime_error("The edited dialogues do not fit in the Orcs & Elves II string bank.");
            WriteWord(banks.index,row.position,uint32_t(updated.size()),2);
            if (replacement==replacements.end())
                updated.insert(updated.end(),bytes.begin()+row.begin,bytes.begin()+row.end);
            else
                updated.insert(updated.end(),replacement->second.begin(),replacement->second.end());
        }
        WriteWord(banks.index,banks.sentinels.at(bank),uint32_t(updated.size()),2);
        if (updated!=bytes) result.emplace(BankName(bank),std::move(updated));
    }
    if (!result.empty()) result.emplace("strings.idx",std::move(banks.index));
    return result;
}

Entries UpdateOe1Strings(Bytes& header,int slot,size_t locale,const Strings& edited) {
    const auto banks=ReadOe1Banks();
    if (locale>=banks.size()) throw std::runtime_error("Unknown Orcs & Elves dialogue language.");
    const auto row=Oe1Row(slot);
    const auto original=ReadOe1Strings(banks[locale],row,ReadWord(header,52,2));
    if (original==edited) return {};
    ValidateStringEdits(original,edited);
    size_t maximum=0;
    Entries result;
    for (size_t i=0;i<banks.size();++i) {
        const auto& bank=banks[i];
        if (i!=locale && edited.size()==original.size()) {
            maximum=std::max(maximum,size_t(ReadWord(bank.bytes,row+2,2)));
            continue;
        }
        const auto packed=JoinStrings(i==locale ? edited :
            SynchronizedStrings(original,ReadOe1Strings(bank,row,original.size()),edited));
        maximum=std::max(maximum,packed.size());
        result.emplace(bank.name,UpdateOe1Bank(bank,row,edited.size(),packed));
    }
    WriteWord(header,52,uint32_t(edited.size()),2);
    WriteWord(header,54,uint32_t(maximum),2);
    return result;
}
}

void AppendJ2meMapCommands(J2meMapChunks& chunks,const std::map<int,std::vector<NativeCommand>>& commands) {
    if (commands.empty()) return;
    const auto layout=GetLayout(chunks);
    const auto original=ReadCommands(chunks,layout);
    auto edited=original;
    for (const auto& [tile,insert]:commands) {
        auto event=std::find_if(edited.events.begin(),edited.events.end(),[tile](const NativeEvent& row) {
            return row.tile==tile;
        });
        if (event==edited.events.end()) {
            edited.events.push_back({tile,0,{}});
            event=std::prev(edited.events.end());
        }
        const bool oe2=layout.game==Game::OE2;
        const auto state=(event->descriptor>>27)&(oe2 ? 7u : 15u);
        if (!oe2 && state>9) throw std::runtime_error("This J2ME event state cannot accept a door.");
        for (auto command:insert) {
            command.flags|=oe2 ? 1u<<(16+state) : state ? 1u<<(15+state) : 0u;
            event->commands.insert(event->commands.begin(),command);
        }
    }
    auto encoded=WriteCommands(edited,original);
    auto& header=chunks[0];
    WriteWord(header,layout.eventsCount,uint32_t(encoded.descriptors.size()/4),2);
    WriteWord(header,layout.commandsCount,uint32_t(encoded.opcodes.size()),2);
    chunks[layout.descriptors]=std::move(encoded.descriptors);
    chunks[layout.opcodes]=std::move(encoded.opcodes);
    chunks[layout.arguments]=std::move(encoded.arguments);
    chunks[layout.flags]=std::move(encoded.flags);
}

std::vector<std::string> J2meDialogueLocales(const J2meMapChunks& chunks,int slot) {
    if (GetLayout(chunks).game==Game::OE2) return Oe2LocaleNames(ReadOe2Banks(slot).locales);
    std::vector<std::string> result;
    for (const auto& bank:ReadOe1Banks()) result.push_back(bank.locale);
    return result;
}

NativeScripts ReadJ2meScripts(const J2meMapChunks& chunks,int slot,size_t locale) {
    const auto layout=GetLayout(chunks);
    auto result=ReadCommands(chunks,layout);
    if (layout.game==Game::OE2) result.strings=ReadOe2Strings(ReadOe2Banks(slot),locale);
    else {
        const auto banks=ReadOe1Banks();
        if (locale>=banks.size()) throw std::runtime_error("Unknown Orcs & Elves dialogue language.");
        result.strings=ReadOe1Strings(banks[locale],Oe1Row(slot),ReadWord(chunks[0],52,2));
    }
    return result;
}

Entries WriteJ2meScripts(J2meMapChunks& chunks,int slot,const NativeScripts& edited,size_t locale) {
    const auto layout=GetLayout(chunks);
    const auto original=ReadCommands(chunks,layout);
    auto encoded=WriteCommands(edited,original);
    auto header=chunks[0];
    auto entries=layout.game==Game::OE2 ? UpdateOe2Strings(ReadOe2Banks(slot),locale,edited.strings) :
        UpdateOe1Strings(header,slot,locale,edited.strings);
    WriteWord(header,layout.eventsCount,uint32_t(encoded.descriptors.size()/4),2);
    WriteWord(header,layout.commandsCount,uint32_t(encoded.opcodes.size()),2);
    chunks[0]=std::move(header);
    chunks[layout.descriptors]=std::move(encoded.descriptors);
    chunks[layout.opcodes]=std::move(encoded.opcodes);
    chunks[layout.arguments]=std::move(encoded.arguments);
    chunks[layout.flags]=std::move(encoded.flags);
    return entries;
}

size_t NewJ2meDialogue(NativeScripts& scripts,int tile,std::string text) {
    if (tile<0 || tile>int(TileMask) || text.empty() || text.find('\0')!=text.npos ||
        scripts.strings.size()>=32767)
        throw std::runtime_error("The new J2ME dialogue needs valid text and a tile on the map.");
    auto event=std::find_if(scripts.events.begin(),scripts.events.end(),[tile](const NativeEvent& row) {
        return row.tile==tile;
    });
    if (event!=scripts.events.end() && event->commands.size()>=127)
        throw std::runtime_error("The J2ME event command list is full.");
    const auto descriptor=event==scripts.events.end() ? 0u : event->descriptor;
    const bool oe2=scripts.game==Game::OE2;
    const auto state=(descriptor>>27)&(oe2 ? 7u : 15u);
    if (!oe2 && state>9)
        throw std::runtime_error("This J2ME event state cannot accept a dialogue.");
    if (event==scripts.events.end()) {
        scripts.events.push_back({tile,0,{}});
        event=std::prev(scripts.events.end());
    }
    // Use advances a dialogue facing any of the four cardinal directions.
    const auto stateFlag=oe2 ? 1u<<(16+state) : state ? 1u<<(15+state) : 0u;
    const auto flags=0xf000u|stateFlag;
    event->commands.push_back({8,(uint32_t(scripts.strings.size())<<16)|0x101,flags});
    scripts.strings.push_back(std::move(text));
    return size_t(event-scripts.events.begin());
}
}
