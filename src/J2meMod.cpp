#include "J2meMod.h"
#include "WolfBsp.h"
#include "Core.h"
#include <windows.h>
#include <bcrypt.h>
#include <objbase.h>
#include <zlib.h>

#include <algorithm>
#include <array>
#include <cstring>
#include <fstream>
#include <stdexcept>
#include <string_view>
#include <unordered_map>

namespace oeedit {
namespace {
using Bytes=std::vector<std::uint8_t>;
using Entries=std::map<std::string,Bytes>;
using Digest=std::array<std::uint8_t,32>;
constexpr size_t MaxFileSize=64*1024*1024;
constexpr size_t MaxEntries=4096;
constexpr size_t AnchorSize=8;
constexpr size_t AnchorLimit=1u<<18;
constexpr char ContainerEntry[]="patch.bin";

enum class GameId : uint8_t { OE1=1, OE2=2, Wolf=3 };
enum class EntryKind : uint8_t { Replace, Add };
enum class Op : uint8_t { Copy, Data };

uint32_t Word(const Bytes& data,size_t position,unsigned width=2) {
    uint32_t value=0;
    for (unsigned i=0;i<width;++i) value|=uint32_t(data[position+i])<<(i*8);
    return value;
}

void Put(Bytes& bytes,uint32_t value,unsigned width=4) {
    for (unsigned i=0;i<width;++i) bytes.push_back(uint8_t(value>>(i*8)));
}

void Put(Bytes& bytes,std::string_view text) {
    bytes.insert(bytes.end(),text.begin(),text.end());
}

struct Reader {
    const uint8_t* position;
    size_t remaining;

    Reader(const uint8_t* bytes,size_t length):position(bytes),remaining(length) {}
    explicit Reader(const Bytes& bytes):Reader(bytes.data(),bytes.size()) {}

    const uint8_t* Take(size_t length) {
        if (length>remaining) throw std::runtime_error("Truncated OE mod data.");
        const auto* begin=position;
        if (length) position+=length;
        remaining-=length;
        return begin;
    }

    uint32_t Number(unsigned width) {
        const auto* bytes=Take(width);
        uint32_t value=0;
        for (unsigned i=0;i<width;++i) value|=uint32_t(bytes[i])<<(i*8);
        return value;
    }

    Digest Hash() {
        const auto* bytes=Take(Digest{}.size());
        Digest result;
        std::copy_n(bytes,result.size(),result.begin());
        return result;
    }

    std::string_view Text(size_t length) {
        return {reinterpret_cast<const char*>(Take(length)),length};
    }

    Reader Slice(size_t length) {
        const auto* bytes=Take(length);
        return Reader(bytes,length);
    }
};

Digest Sha256(const Bytes& bytes) {
    BCRYPT_ALG_HANDLE algorithm{};
    if (BCryptOpenAlgorithmProvider(&algorithm,BCRYPT_SHA256_ALGORITHM,nullptr,0)<0)
        throw std::runtime_error("Cannot initialize SHA-256 for the OE mod.");
    Digest output;
    uint8_t empty=0;
    auto* input=bytes.empty() ? &empty : const_cast<PUCHAR>(bytes.data());
    const auto status=BCryptHash(algorithm,nullptr,0,input,static_cast<ULONG>(bytes.size()),
        output.data(),static_cast<ULONG>(output.size()));
    BCryptCloseAlgorithmProvider(algorithm,0);
    if (status<0) throw std::runtime_error("Cannot fingerprint the OE mod resources.");
    return output;
}

const Bytes* FindEntry(const Entries& entries,const std::string& name) {
    const auto exact=entries.find(name);
    if (exact!=entries.end()) return &exact->second;
    const auto withSlash=entries.find("/"+name);
    return withSlash==entries.end() ? nullptr : &withSlash->second;
}

struct MapSection {
    unsigned bank,begin,end;
};

std::vector<MapSection> ReadMapSections(const Bytes& index) {
    std::vector<MapSection> sections;
    if (index.size()<8 || (index.size()-2)%3) return sections;
    for (size_t i=2;i+5<index.size();i+=3) {
        const unsigned bank=index[i];
        if (bank==255) continue;
        const auto begin=Word(index,i+1);
        const auto end=Word(index,i+4);
        if ((index[i+3]!=bank && index[i+3]!=255) || end<begin) return {};
        sections.push_back({bank,begin,end});
    }
    return sections;
}

bool PackedGame(const Entries& entries,const Bytes& tables,const std::vector<MapSection>& sections,
                size_t directory,size_t tableIndex,GameId game) {
    if (tables.size()<directory || sections.empty() || sections.size()%25 || sections.size()>14*25)
        return false;
    const auto table=directory+Word(tables,2*tableIndex);
    if (table+2>tables.size() || Word(tables,table)!=sections.size() ||
        sections.size()>(tables.size()-table-2)/2) return false;
    std::vector<bool> used(sections.size());
    const unsigned headerSize=game==GameId::OE1 ? 312 : 309;
    const unsigned version=game==GameId::OE1 ? 11 : 9;
    for (size_t logical=0;logical<sections.size();++logical) {
        const auto row=Word(tables,table+2+2*logical);
        if (row>=sections.size() || used[row]) return false;
        used[row]=true;
        if (logical%25) continue;
        const auto& section=sections[row];
        const auto* bank=FindEntry(entries,"maps"+std::to_string(section.bank)+".bin");
        if (!bank || section.end-section.begin!=headerSize || section.end>bank->size() ||
            (*bank)[section.begin]!=version) return false;
    }
    return true;
}

std::string LowerAscii(std::string_view value) {
    std::string result(value);
    for (auto& ch:result) if (ch>='A' && ch<='Z') ch=char(ch-'A'+'a');
    return result;
}

GameId IdentifyGame(const Entries& entries) {
    const auto* wolfMap=FindEntry(entries,"map00.bin");
    if (wolfMap && !wolfMap->empty() && FindEntry(entries,"newMappings.bin") && FindEntry(entries,"newPalettes.bin") &&
        IsWolfJ2meMap({reinterpret_cast<const char*>(wolfMap->data()),wolfMap->size()}))
        return GameId::Wolf;
    if (const auto* index=FindEntry(entries,"maps.idx")) {
        const auto* tables=FindEntry(entries,"tables.bin");
        const auto rows=ReadMapSections(*index);
        if (tables && index->size()>=2 && Word(*index,0)==rows.size()) {
            if (rows.size()==8*25 && (PackedGame(entries,*tables,rows,48,17,GameId::OE1) ||
                                     PackedGame(entries,*tables,rows,44,17,GameId::OE1)))
                return GameId::OE1;
            if (PackedGame(entries,*tables,rows,42,15,GameId::OE2)) return GameId::OE2;
        }
    } else {
        for (const auto& [name,bytes]:entries) {
            auto path=std::string_view(name);
            if (path.front()=='/') path.remove_prefix(1);
            if (path.size()<=4 || path.find('/')!=path.npos ||
                LowerAscii(path.substr(path.size()-4))!=".bsp") continue;
            if (bytes.size()>=27 && bytes[0]==10) return GameId::OE2;
            if (bytes.size()<18 || bytes[0]!=0x1f || bytes[1]!=0x8b) continue;
            try {
                const auto decoded=oe::InflateGzip(bytes,64*1024);
                if (decoded.size()>=27 && decoded[0]==10) return GameId::OE2;
            } catch (const std::runtime_error&) {}
        }
    }
    throw std::runtime_error("The JAR does not contain a supported game map format.");
}

bool IsDirectory(std::string_view name) {
    return !name.empty() && name.back()=='/';
}

void CheckEntryName(std::string_view name,EntryKind kind) {
    if (name.empty() || name.size()>255 || IsDirectory(name) || name.find('\\')!=name.npos ||
        name.find(':')!=name.npos || name.find('\0')!=name.npos)
        throw std::runtime_error("Invalid resource name in the OE mod.");
    if (kind==EntryKind::Add &&
        name.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789-.$_")!=name.npos)
        throw std::runtime_error("New mod resources must have a plain JAR entry name.");
    auto path=name;
    if (path.front()=='/') path.remove_prefix(1);
    if (kind==EntryKind::Add && LowerAscii(path)=="oe-flats.bin")
        throw std::runtime_error("The base JAR must already contain the floor and ceiling textures. The mod cannot include a full donor texture pack.");
    while (!path.empty()) {
        const auto separator=path.find('/');
        const auto part=path.substr(0,separator);
        if (part.empty() || part=="." || part=="..")
            throw std::runtime_error("Invalid resource path in the OE mod.");
        if (separator==path.npos) break;
        path.remove_prefix(separator+1);
    }
}

std::unordered_map<uint64_t,uint32_t> BuildAnchors(const Bytes& bytes) {
    std::unordered_map<uint64_t,uint32_t> index;
    if (bytes.size()<AnchorSize) return index;
    const size_t stride=std::max(AnchorSize,(bytes.size()+AnchorLimit-1)/AnchorLimit);
    index.reserve(bytes.size()/stride);
    for (size_t pos=0;pos<=bytes.size()-AnchorSize;pos+=stride) {
        uint64_t word;
        std::memcpy(&word,bytes.data()+pos,AnchorSize);
        index.try_emplace(word,static_cast<uint32_t>(pos));
    }
    return index;
}

size_t Match(const Bytes& base,size_t offset,const Bytes& edited,size_t position) {
    if (offset>base.size()) return 0;
    const auto length=std::min(base.size()-offset,edited.size()-position);
    size_t matched=0;
    while (matched<length && base[offset+matched]==edited[position+matched]) ++matched;
    return matched;
}

void AppendData(Bytes& packets,const Bytes& target,size_t start,size_t end) {
    if (start==end) return;
    Put(packets,uint32_t(Op::Data),1);
    Put(packets,uint32_t(end-start));
    packets.insert(packets.end(),target.begin()+start,target.begin()+end);
}

Bytes MakeDelta(const Bytes& base,const Bytes& edited) {
    Bytes packets;
    if (base.size()<AnchorSize) {
        AppendData(packets,edited,0,edited.size());
        return packets;
    }
    const auto anchors=BuildAnchors(base);
    size_t literal=0;
    size_t expected=0;
    for (size_t position=0;edited.size()-position>=AnchorSize;) {
        size_t offset=position;
        auto length=Match(base,offset,edited,position);
        const auto relative=Match(base,expected,edited,position);
        if (relative>length) {
            offset=expected;
            length=relative;
        }
        if (length<AnchorSize) {
            uint64_t key;
            std::memcpy(&key,edited.data()+position,AnchorSize);
            const auto anchor=anchors.find(key);
            if (anchor!=anchors.end()) {
                offset=anchor->second;
                length=Match(base,offset,edited,position);
            }
        }
        if (length<AnchorSize) {
            ++position;
            ++expected;
            continue;
        }
        auto begin=position;
        while (begin>literal && offset && edited[begin-1]==base[offset-1]) {
            --begin;
            --offset;
            ++length;
        }
        AppendData(packets,edited,literal,begin);
        Put(packets,uint32_t(Op::Copy),1);
        Put(packets,uint32_t(length));
        Put(packets,uint32_t(offset));
        expected=offset+length;
        position=begin+length;
        literal=position;
    }
    AppendData(packets,edited,literal,edited.size());
    return packets;
}

Bytes ApplyDelta(const Bytes& base,Reader packets,size_t size) {
    Bytes result;
    result.reserve(size);
    while (packets.remaining) {
        const auto op=packets.Number(1);
        const auto length=packets.Number(4);
        if (!length || length>size-result.size())
            throw std::runtime_error("Invalid mod resource delta length.");
        if (op==uint32_t(Op::Copy)) {
            const auto offset=packets.Number(4);
            if (offset>base.size() || length>base.size()-offset)
                throw std::runtime_error("Invalid mod resource source range.");
            result.insert(result.end(),base.begin()+offset,base.begin()+offset+length);
        } else if (op==uint32_t(Op::Data)) {
            const auto* data=packets.Take(length);
            result.insert(result.end(),data,data+length);
        } else throw std::runtime_error("Unknown mod resource delta operation.");
    }
    if (result.size()!=size) throw std::runtime_error("Incomplete mod resource delta.");
    return result;
}

void AddRecord(Bytes& payload,const std::string& name,EntryKind kind,const Bytes& before,const Bytes& after) {
    CheckEntryName(name,kind);
    const auto delta=MakeDelta(before,after);
    const auto hash=Sha256(after);
    constexpr size_t RecordHeader=43;
    if (RecordHeader+name.size()+delta.size()>MaxFileSize-payload.size())
        throw std::runtime_error("The OE mod is too large.");
    Put(payload,uint32_t(kind),1);
    Put(payload,uint32_t(name.size()),2);
    Put(payload,uint32_t(after.size()));
    Put(payload,uint32_t(delta.size()));
    payload.insert(payload.end(),hash.begin(),hash.end());
    Put(payload,name);
    payload.insert(payload.end(),delta.begin(),delta.end());
}

Bytes MakePayload(const Bytes& original,const Entries& base,const Entries& target) {
    const auto game=IdentifyGame(base);
    if (game!=IdentifyGame(target))
        throw std::runtime_error("The original and edited JARs belong to different games.");
    for (const auto& [name,bytes]:base) {
        if (!IsDirectory(name) && target.find(name)==target.end())
            throw std::runtime_error("The edited JAR removed a resource. OE mods currently support replacements and additions.");
    }
    Bytes payload{'O','E','M','1',uint8_t(game),0,0,0};
    const auto fingerprint=Sha256(original);
    payload.insert(payload.end(),fingerprint.begin(),fingerprint.end());
    unsigned count=0;
    for (const auto& [name,bytes]:target) {
        if (IsDirectory(name)) continue;
        const auto old=base.find(name);
        if (old!=base.end() && old->second==bytes) continue;
        if (count>=MaxEntries) throw std::runtime_error("The OE mod contains too many changed resources.");
        if (old!=base.end()) AddRecord(payload,name,EntryKind::Replace,old->second,bytes);
        else AddRecord(payload,name,EntryKind::Add,{},bytes);
        ++count;
    }
    if (!count) throw std::runtime_error("The edited JAR has no resource changes to export.");
    payload[6]=uint8_t(count);
    payload[7]=uint8_t(count>>8);
    return payload;
}

J2meModChanges ApplyPayload(const Bytes& original,const Entries& base,const Bytes& payload) {
    Reader reader(payload);
    if (reader.Text(4)!="OEM1") throw std::runtime_error("Unsupported OE mod version.");
    const auto game=reader.Number(1);
    const auto flags=reader.Number(1);
    const auto count=reader.Number(2);
    const auto requiredBase=reader.Hash();
    if ((game!=uint32_t(GameId::OE1) && game!=uint32_t(GameId::OE2) && game!=uint32_t(GameId::Wolf)) ||
        flags!=0 || !count || count>MaxEntries)
        throw std::runtime_error("Invalid OE mod header.");
    if (uint32_t(IdentifyGame(base))!=game)
        throw std::runtime_error("The mod was made for a different game.");
    if (Sha256(original)!=requiredBase)
        throw std::runtime_error("The mod requires the exact original JAR it was exported from.");

    J2meModChanges changes;
    size_t total=0;
    for (unsigned i=0;i<count;++i) {
        const auto rawKind=reader.Number(1);
        const auto nameSize=reader.Number(2);
        const auto outputSize=reader.Number(4);
        const auto deltaSize=reader.Number(4);
        const auto outputHash=reader.Hash();
        if (rawKind>uint32_t(EntryKind::Add) || !nameSize || outputSize>MaxFileSize-total)
            throw std::runtime_error("Invalid OE mod resource header.");
        total+=outputSize;
        const auto kind=static_cast<EntryKind>(rawKind);
        const std::string name(reader.Text(nameSize));
        CheckEntryName(name,kind);
        const auto source=base.find(name);
        if ((kind==EntryKind::Replace)!=(source!=base.end()) ||
            changes.replacements.count(name) || changes.additions.count(name))
            throw std::runtime_error("The mod contains an invalid or duplicate resource replacement.");
        const Bytes empty;
        const auto& before=source!=base.end() ? source->second : empty;
        auto result=ApplyDelta(before,reader.Slice(deltaSize),outputSize);
        if (Sha256(result)!=outputHash) throw std::runtime_error("The mod resource checksum is invalid.");
        (kind==EntryKind::Replace ? changes.replacements : changes.additions).emplace(name,std::move(result));
    }
    if (reader.remaining) throw std::runtime_error("Unexpected extra data in the OE mod.");
    return changes;
}

Bytes Package(const Bytes& payload) {
    constexpr size_t ContainerOverhead=30+46+22+2*(sizeof(ContainerEntry)-1);
    if (payload.size()>MaxFileSize-ContainerOverhead) throw std::runtime_error("The OE mod is too large.");
    const auto crc=crc32(crc32(0,Z_NULL,0),payload.data(),static_cast<uInt>(payload.size()));
    constexpr uint32_t nameSize=sizeof(ContainerEntry)-1;
    const auto size=uint32_t(payload.size());
    Bytes archive;
    archive.reserve(size+ContainerOverhead);
    Bytes fields;
    Put(fields,10,2);    // Minimum ZIP version for a stored member.
    Put(fields,0,2);     // Flags
    Put(fields,0,2);     // Stored
    Put(fields,0,2);     // DOS time
    Put(fields,33,2);    // DOS date, 1980-01-01
    Put(fields,crc);
    Put(fields,size);
    Put(fields,size);
    Put(fields,nameSize,2);
    Put(fields,0,2);     // Extra bytes

    Put(archive,0x04034b50);
    archive.insert(archive.end(),fields.begin(),fields.end());
    Put(archive,ContainerEntry);
    archive.insert(archive.end(),payload.begin(),payload.end());

    const auto start=uint32_t(archive.size());
    Put(archive,0x02014b50);
    Put(archive,20,2);
    archive.insert(archive.end(),fields.begin(),fields.end());
    Put(archive,0,2);    // Comment bytes
    Put(archive,0,2);    // Disk number
    Put(archive,0,2);    // Internal attributes
    Put(archive,0);      // External attributes
    Put(archive,0);      // Local header offset
    Put(archive,ContainerEntry);

    const auto directorySize=uint32_t(archive.size())-start;
    Put(archive,0x06054b50);
    Put(archive,0,2);    // Single-disk archive
    Put(archive,0,2);
    Put(archive,1,2);
    Put(archive,1,2);
    Put(archive,directorySize);
    Put(archive,start);
    Put(archive,0,2);    // Comment bytes
    return archive;
}

struct TemporaryFile {
    std::filesystem::path path;
    HANDLE handle=INVALID_HANDLE_VALUE;
    bool owned=false;

    ~TemporaryFile() {
        if (handle!=INVALID_HANDLE_VALUE) CloseHandle(handle);
        if (owned) DeleteFileW(path.c_str());
    }
};

void SavePackage(const std::filesystem::path& path,const Bytes& bytes) {
    GUID id{};
    wchar_t suffix[40]{};
    if (FAILED(CoCreateGuid(&id)) || !StringFromGUID2(id,suffix,ARRAYSIZE(suffix)))
        throw std::runtime_error("Cannot name the temporary OE mod file.");
    TemporaryFile temporary{path.parent_path()/(std::wstring(L".oemod-")+suffix+L".tmp")};
    temporary.handle=CreateFileW(temporary.path.c_str(),GENERIC_WRITE,0,nullptr,CREATE_NEW,
        FILE_ATTRIBUTE_NORMAL,nullptr);
    if (temporary.handle==INVALID_HANDLE_VALUE)
        throw std::runtime_error("Cannot create the temporary OE mod file.");
    temporary.owned=true;
    DWORD written=0;
    if (!WriteFile(temporary.handle,bytes.data(),static_cast<DWORD>(bytes.size()),&written,nullptr) ||
        written!=bytes.size() || !FlushFileBuffers(temporary.handle))
        throw std::runtime_error("Cannot write the OE mod file.");
    CloseHandle(temporary.handle);
    temporary.handle=INVALID_HANDLE_VALUE;
    if (!MoveFileExW(temporary.path.c_str(),path.c_str(),MOVEFILE_REPLACE_EXISTING|MOVEFILE_WRITE_THROUGH))
        throw std::runtime_error("Cannot replace the selected OE mod file.");
    temporary.owned=false;
}
}

std::vector<std::uint8_t> ReadJ2meModFile(const std::filesystem::path& path) {
    std::ifstream input(path,std::ios::binary|std::ios::ate);
    if (!input) throw std::runtime_error("Cannot open the selected JAR or OE mod file.");
    const auto length=input.tellg();
    if (length<0 || length>static_cast<std::streamoff>(MaxFileSize))
        throw std::runtime_error("The selected JAR or OE mod exceeds 64 MiB.");
    Bytes bytes(static_cast<size_t>(length));
    input.seekg(0);
    if (!input || (!bytes.empty() && !input.read(reinterpret_cast<char*>(bytes.data()),length)))
        throw std::runtime_error("Cannot read the selected JAR or OE mod file.");
    return bytes;
}

void ExportJ2meMod(const Bytes& original,const Bytes& modified,const std::filesystem::path& output) {
    if (original.size()>MaxFileSize || modified.size()>MaxFileSize)
        throw std::runtime_error("The selected JAR exceeds 64 MiB.");
    const auto base=oe::ReadArchive(original);
    const auto target=oe::ReadArchive(modified);
    SavePackage(output,Package(MakePayload(original,base,target)));
}

J2meModChanges ReadJ2meMod(const Bytes& original,const std::filesystem::path& mod) {
    if (original.size()>MaxFileSize) throw std::runtime_error("The selected JAR exceeds 64 MiB.");
    const auto package=oe::ReadArchive(ReadJ2meModFile(mod));
    const auto payload=package.find(ContainerEntry);
    if (package.size()!=1 || payload==package.end())
        throw std::runtime_error("The ZIP file is not an OE mod package.");
    return ApplyPayload(original,oe::ReadArchive(original),payload->second);
}
}
