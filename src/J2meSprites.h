#pragma once

#include "EditorViewport.h"

#include <cstdint>
#include <optional>
#include <string_view>

namespace oeedit {

std::string J2meSpritePath(unsigned tile,unsigned frame);
std::vector<std::string> SpriteMaterials(const Scene& scene,bool wallSprites);
Image ReadDsSpriteImage(const oeToolsHost_t& host,std::string_view path);

struct J2meEntityDefinition {
    unsigned tile,type,subtype;
    std::string name; // The game's original text bytes.
    bool russian{};
};
std::vector<J2meEntityDefinition> ReadJ2meEntityPalette(const oeToolsHost_t& host,
    std::optional<std::size_t> russianLocale={});

// Retail J2ME archives store masks, texels and palette mappings in separate banks.
class J2meSpriteAssets {
public:
    const Image& Read(const oeToolsHost_t& host, unsigned tile, unsigned frame);
    const Image& Read(const oeToolsHost_t& host, std::string_view path);
    bool BillboardActor(const oeToolsHost_t& host, unsigned tile);

private:
    struct IndexEntry {
        unsigned bank;
        std::size_t start, size;
    };
    struct Mapping {
        unsigned shape, palette;
    };

    static std::vector<IndexEntry> ReadIndex(std::string_view index);
    static std::string_view ReadRecord(const oeToolsHost_t& host, const char* prefix,
        const IndexEntry& entry, std::map<unsigned,std::string>& banks);
    void Load(const oeToolsHost_t& host);
    Image Decode(const oeToolsHost_t& host, const Mapping& mapping);

    bool loaded_{};
    bool loadedEntities_{};
    std::vector<IndexEntry> shapes_, texels_;
    std::vector<Mapping> frames_;
    std::vector<std::uint16_t> remap_;
    std::string palettes_;
    std::map<unsigned,std::string> shapeBanks_, texelBanks_;
    std::map<unsigned,Image> images_;
    std::map<unsigned,bool> actorTiles_;
};

} // namespace oeedit
