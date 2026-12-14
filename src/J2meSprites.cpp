#include "J2meSprites.h"

#include <algorithm>
#include <charconv>
#include <limits>
#include <optional>
#include <set>
#include <utility>

namespace oeedit {
namespace {

constexpr unsigned SpriteSide = 64;
constexpr std::size_t ShapeHeaderSize = 12;
constexpr std::size_t PaletteSize = 16 * 2;
constexpr unsigned MissingFrame = 0x7fff;
constexpr std::string_view J2mePrefix = "*j2me-editor/";
constexpr std::string_view DsPrefix = "*ds-editor/";

struct SpriteImageKey {
    unsigned tile{},frame{};
};

std::optional<SpriteImageKey> ParseSpritePath(std::string_view path,std::string_view prefix) {
    if (path.substr(0,prefix.size())!=prefix) return std::nullopt;
    path.remove_prefix(prefix.size());
    const auto separator=path.find('/');
    if (separator==path.npos || !separator || separator+1==path.size()) return std::nullopt;
    SpriteImageKey key;
    const auto finish=path.data()+path.size();
    const auto tileEnd=path.data()+separator;
    const auto tile=std::from_chars(path.data(),tileEnd,key.tile);
    const auto frame=std::from_chars(tileEnd+1,finish,key.frame);
    if (tile.ec!=std::errc{} || tile.ptr!=tileEnd || frame.ec!=std::errc{} || frame.ptr!=finish)
        return std::nullopt;
    return key;
}

unsigned Byte(std::string_view bytes, std::size_t position) {
    return static_cast<unsigned char>(bytes[position]);
}

unsigned Word(std::string_view bytes, std::size_t position) {
    return Byte(bytes, position) | (Byte(bytes, position + 1) << 8);
}

unsigned MappingWord(std::string_view bytes, std::size_t position, unsigned size) {
    const auto low = Word(bytes, position);
    if (size == 2) return low;
    return low | (Word(bytes, position + 2) << 16);
}

std::vector<std::string> EntityNames(std::string_view bank) {
    std::vector<std::string> names;
    for (std::size_t begin=0;begin<bank.size();) {
        const auto end=bank.find('\0',begin);
        if (end==bank.npos) break;
        names.emplace_back(bank.substr(begin,end-begin));
        begin=end+1;
    }
    return names;
}

std::vector<std::string> Oe2EntityNames(const oeToolsHost_t& host,
    std::optional<std::size_t> russianLocale,bool& russian) {
    const auto index=ReadAsset(host,"strings.idx");
    if (index.size()<8 || (index.size()-2)%3) return {};
    // The entities are the second global string group. Multilingual archives
    // store five rows per group; the first is the archive's default language.
    const bool multilingual=Word(index,0)==60;
    const auto locales=multilingual ? 5u : 1u;
    russian=russianLocale && *russianLocale<locales;
    auto group=locales+(russian ? *russianLocale : 0u);
    for (std::size_t row=2;row+5<index.size();row+=3) {
        const auto bank=Byte(index,row),next=Byte(index,row+3);
        if (bank==255) continue;
        if (group) { --group; continue; }
        const auto first=Word(index,row+1),last=Word(index,row+4);
        if ((next!=bank && next!=255) || last<first) return {};
        const auto bytes=ReadAsset(host,"strings"+std::to_string(bank)+".bin");
        if (last>bytes.size()) return {};
        return EntityNames(std::string_view(bytes).substr(first,last-first));
    }
    return {};
}

std::vector<J2meEntityDefinition> ReadEntityDefinitions(const oeToolsHost_t& host,bool withNames,
    std::optional<std::size_t> russianLocale={}) {
    if (!host.readFile || !host.freeFile) return {};
    const bool oe1=host.game && std::string_view(host.game)=="oe";
    auto bytes=ReadAsset(host,"entities.bin");
    if (bytes.empty() && oe1) bytes=ReadAsset(host,"entities_en.bin");
    const auto size=bytes.size();
    if (size<2) return {};
    const auto count=Word(bytes,0);
    std::vector<J2meEntityDefinition> definitions;
    if (oe1) {
        if (size<8) return {};
        const auto split=Word(bytes,2),nameBytes=Word(bytes,6);
        const std::size_t column=8+nameBytes;
        if (split>count || column+std::size_t(count)*10>size) return {};
        const auto names=withNames ? EntityNames(std::string_view(bytes).substr(8,nameBytes))
            : std::vector<std::string>{};
        definitions.reserve(count);
        for (unsigned i=0;i<count;++i) {
            const auto tile=Byte(bytes,column+i)+(i>=split ? 257u : 0u);
            const auto type=Byte(bytes,column+7*count+i),subtype=Byte(bytes,column+8*count+i);
            const auto name=Word(bytes,column+count+2*i);
            definitions.push_back({tile,type,subtype,name<names.size() ? names[name] : std::string{}});
        }
    } else {
        constexpr std::size_t recordSize=8;
        if (count>(size-2)/recordSize) return {};
        bool russian=false;
        const auto names=withNames ? Oe2EntityNames(host,russianLocale,russian) : std::vector<std::string>{};
        definitions.reserve(count);
        for (unsigned i=0;i<count;++i) {
            const auto offset=2+i*recordSize;
            const auto name=Byte(bytes,offset+5);
            definitions.push_back({Word(bytes,offset),Byte(bytes,offset+2),Byte(bytes,offset+3),
                name<names.size() ? names[name] : std::string{},russian});
        }
    }
    return definitions;
}

} // namespace

std::vector<J2meEntityDefinition> ReadJ2meEntityPalette(const oeToolsHost_t& host,
    std::optional<std::size_t> russianLocale) {
    auto definitions=ReadEntityDefinitions(host,true,russianLocale);
    std::set<unsigned> seen;
    definitions.erase(std::remove_if(definitions.begin(),definitions.end(),[&](const auto& entry) {
        if (!entry.tile || entry.tile>255 || !seen.insert(entry.tile).second) return true;
        switch (entry.type) {
        case 7: return entry.subtype==2; // An exit needs a map event and a destination.
        case 2: case 3: case 6: case 11: case 12: return false;
        default: return true;
        }
    }),definitions.end());
    return definitions;
}

std::string J2meSpritePath(unsigned tile,unsigned frame) {
    return std::string(J2mePrefix)+std::to_string(tile)+"/"+std::to_string(frame);
}

std::vector<std::string> SpriteMaterials(const Scene& scene,bool wallSprites) {
    std::set<std::string> materials;
    for (const auto* objects:{&scene.objects,&scene.nativeObjects}) {
        for (const auto& object:*objects) {
            if (object.door==wallSprites && !object.levelExit && !object.image.empty())
                materials.insert(object.image);
        }
    }
    return {materials.begin(),materials.end()};
}

Image ReadDsSpriteImage(const oeToolsHost_t& host,std::string_view path) {
    const auto key=ParseSpritePath(path,DsPrefix);
    constexpr unsigned limit=(std::numeric_limits<int>::max)();
    if (!host.readDsImage || !key || key->tile>limit || key->frame>limit) return {};
    const auto tile=static_cast<int>(key->tile),frame=static_cast<int>(key->frame);
    Image image;
    float worldWidth=0,worldHeight=0;
    const int size=host.readDsImage(tile,frame,nullptr,0,&image.width,&image.height,&worldWidth,&worldHeight);
    if (image.width<=0 || image.height<=0 || image.width>4096 || image.height>4096 ||
        size!=image.width*image.height*4) return {};
    image.rgba.resize(size);
    int width=0,height=0;
    if (host.readDsImage(tile,frame,image.rgba.data(),size,&width,&height,&worldWidth,&worldHeight)!=size ||
        width!=image.width || height!=image.height) return {};
    return image;
}

std::vector<J2meSpriteAssets::IndexEntry> J2meSpriteAssets::ReadIndex(std::string_view index) {
    if (index.size() < 5 || (index.size() - 2) % 3 != 0) return {};
    const auto count = Word(index, 0);
    if (count > (index.size() - 2) / 3 || Byte(index, index.size() - 3) != 255) return {};

    std::vector<IndexEntry> records;
    records.reserve(count);
    // Bank byte 255 is a terminator. Its offset supplies the preceding record's end.
    for (std::size_t row = 2; row + 5 < index.size(); row += 3) {
        const auto bank = Byte(index, row);
        if (bank == 255) continue;
        const auto nextBank = Byte(index, row + 3);
        const auto start = Word(index, row + 1);
        const auto end = Word(index, row + 4);
        if ((nextBank != bank && nextBank != 255) || end < start || records.size() == count) return {};
        records.push_back({bank, start, end - start});
    }
    if (records.size() != count) return {};
    return records;
}

std::string_view J2meSpriteAssets::ReadRecord(const oeToolsHost_t& host, const char* prefix,
    const IndexEntry& entry, std::map<unsigned,std::string>& banks) {
    auto [bank, firstRead] = banks.try_emplace(entry.bank);
    if (firstRead) bank->second = ReadAsset(host, prefix + std::to_string(entry.bank) + ".bin");
    const std::string_view contents = bank->second;
    if (entry.start > contents.size() || entry.size > contents.size() - entry.start) return {};
    return contents.substr(entry.start, entry.size);
}

void J2meSpriteAssets::Load(const oeToolsHost_t& host) {
    loaded_ = true;
    if (!host.readFile || !host.freeFile) return;
    const auto mappings = ReadAsset(host, "mappings.bin");
    const unsigned wordSize = host.game && std::string_view(host.game) == "oe" ? 4 : 2;
    const unsigned headerSize = 4 * wordSize, recordSize = 2 * wordSize;
    if (mappings.size() < headerSize) return;
    const auto walls = MappingWord(mappings, 0, wordSize);
    const auto sprites = MappingWord(mappings, wordSize, wordSize);
    const auto wallRemap = MappingWord(mappings, 2 * wordSize, wordSize);
    const auto spriteRemap = MappingWord(mappings, 3 * wordSize, wordSize);
    if (walls > 4096 || sprites > 4096 || wallRemap > 256 || spriteRemap > 256) return;
    const std::size_t frameStart = headerSize + recordSize * walls;
    const std::size_t remapStart = frameStart + recordSize * sprites + 2 * wallRemap;
    if (remapStart + 2 * spriteRemap > mappings.size()) return;

    auto shapes = ReadIndex(ReadAsset(host, "shapes.idx"));
    auto texels = ReadIndex(ReadAsset(host, "stexels.idx"));
    auto palettes = ReadAsset(host, "palettes.bin");
    if (shapes.empty() || texels.empty() || palettes.size() < 2 ||
        Word(palettes, 0) > (palettes.size() - 2) / PaletteSize) return;

    frames_.reserve(sprites);
    for (unsigned i = 0; i < sprites; ++i) {
        const auto offset = frameStart + recordSize * i;
        frames_.push_back({MappingWord(mappings, offset, wordSize), MappingWord(mappings, offset + wordSize, wordSize)});
    }
    remap_.reserve(spriteRemap);
    for (unsigned i = 0; i < spriteRemap; ++i) {
        remap_.push_back(static_cast<std::uint16_t>(Word(mappings, remapStart + 2 * i)));
    }
    shapes_ = std::move(shapes);
    texels_ = std::move(texels);
    palettes_ = std::move(palettes);
}

Image J2meSpriteAssets::Decode(const oeToolsHost_t& host, const Mapping& mapping) {
    if (mapping.shape >= shapes_.size() || mapping.palette >= Word(palettes_, 0)) return {};
    const auto shape = ReadRecord(host, "shapes", shapes_[mapping.shape], shapeBanks_);
    if (shape.size() < ShapeHeaderSize) return {};
    const auto page = Word(shape, 0) | (Word(shape, 2) << 16);
    const auto x0 = Byte(shape, 8), x1 = Byte(shape, 9);
    const auto y0 = Byte(shape, 10), y1 = Byte(shape, 11);
    if (page >= texels_.size() || x0 > x1 || y0 > y1 || x1 >= SpriteSide || y1 >= SpriteSide) return {};

    const auto texels = ReadRecord(host, "stexels", texels_[page], texelBanks_);
    const auto maskStride = (y1 - y0 + 8) / 8;
    if (texels.empty() || Byte(texels, 0) != 4 ||
        ShapeHeaderSize + (x1 - x0 + 1) * maskStride > shape.size()) return {};

    Image result{SpriteSide, SpriteSide, std::vector<unsigned char>(SpriteSide * SpriteSide * 4)};
    const auto paletteOffset = 2 + mapping.palette * PaletteSize;
    std::size_t pixel = 0;
    // The mask and packed texels are column-major. Rows increase toward the bottom.
    for (auto x = x0; x <= x1; ++x) {
        const auto mask = ShapeHeaderSize + (x - x0) * maskStride;
        for (auto y = y0; y <= y1; ++y) {
            const auto row = y - y0;
            if ((Byte(shape, mask + row / 8) & (1u << (row % 8))) == 0) continue;
            const auto offset = 1 + pixel / 2;
            if (offset >= texels.size()) return {};
            const auto index = (Byte(texels, offset) >> (4 * (pixel % 2))) & 15;
            const auto color = Word(palettes_, paletteOffset + 2 * index);
            auto* rgba = result.rgba.data() + (y * SpriteSide + x) * 4;
            rgba[0] = static_cast<unsigned char>((color >> 8) & 0xf8);
            rgba[1] = static_cast<unsigned char>((color >> 3) & 0xfc);
            rgba[2] = static_cast<unsigned char>((color << 3) & 0xf8);
            rgba[3] = 255;
            ++pixel;
        }
    }
    return result;
}

const Image& J2meSpriteAssets::Read(const oeToolsHost_t& host, unsigned tile, unsigned frame) {
    static const Image missing;
    if (!loaded_) Load(host);
    if (tile >= remap_.size() || remap_[tile] >= MissingFrame || remap_[tile] >= frames_.size() ||
        frame >= frames_.size() - remap_[tile]) return missing;
    const auto index = remap_[tile] + frame;
    auto [image, firstRead] = images_.try_emplace(index);
    if (firstRead) image->second = Decode(host, frames_[index]);
    return image->second;
}

const Image& J2meSpriteAssets::Read(const oeToolsHost_t& host, std::string_view path) {
    static const Image missing;
    const auto key=ParseSpritePath(path,J2mePrefix);
    if (!key) return missing;
    const auto& image=Read(host,key->tile,key->frame);
    return image.rgba.empty() && key->frame ? Read(host,key->tile,0) : image;
}

bool J2meSpriteAssets::BillboardActor(const oeToolsHost_t& host, unsigned tile) {
    if (!loadedEntities_) {
        loadedEntities_ = true;
        // The runtime's tile lookup selects the first matching definition.
        for (const auto& entry:ReadEntityDefinitions(host,false))
            actorTiles_.try_emplace(entry.tile,entry.type==2);
    }
    const auto actor = actorTiles_.find(tile);
    return actor != actorTiles_.end() && actor->second;
}

} // namespace oeedit
