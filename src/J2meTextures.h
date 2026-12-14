#pragma once

#include <cstdint>
#include <map>
#include <string>
#include <string_view>
#include <vector>

namespace oeedit {
struct Image;

struct J2meTextureEdit {
    std::map<std::string, std::vector<uint8_t>> entries;
    std::vector<std::string> affectedMaterials;
    int width{};
    int height{};
};

struct J2meTextureAddition {
    std::string material;
    std::map<std::string, std::vector<uint8_t>> entries;
    std::map<std::string, std::vector<uint8_t>> additions;
    int width{};
    int height{};
};

// Encode a replacement in the active JAR's existing texture layout and palette.
J2meTextureEdit EncodeJ2meTexture(std::string_view material, const Image& source);
J2meTextureAddition EncodeNewJ2meWallTexture(const Image& source);
std::vector<uint8_t> PatchJ2meWallPageCapacity(std::vector<uint8_t> renderer);
bool SupportsJ2meExtendedWallRenderer(const std::vector<uint8_t>& renderer);
std::vector<uint8_t> PatchJ2meExtendedWallRenderer(std::vector<uint8_t> renderer);
}
