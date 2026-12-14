#pragma once
#include <cstdint>
#include <vector>
namespace oeedit {
enum class Game { OE1, OE2, DS };
struct Sprite {
    int x, y, z;
    unsigned tile, frame, flags;
    bool standing;
};
std::vector<Sprite> ReadSprites(Game game, const uint8_t*& cursor, const uint8_t* end);
std::vector<uint8_t> WriteSprites(Game game, const std::vector<Sprite>& sprites);
}
