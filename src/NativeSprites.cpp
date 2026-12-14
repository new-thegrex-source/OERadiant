#include "NativeSprites.h"
#include <stdexcept>
namespace oeedit {
std::vector<Sprite> ReadSprites(Game game, const uint8_t*& cursor, const uint8_t* end) {
    auto pos = cursor;
    auto read = [&](int bytes) {
        if (end - pos < bytes) throw std::runtime_error("Truncated map sprite record");
        unsigned value = 0;
        for (int i = 0; i < bytes; ++i) value |= unsigned(*pos++) << (8*i);
        return value;
    };
    unsigned standing = read(2);
    unsigned placed = read(2);
    std::vector<Sprite> result;
    for (unsigned i = 0; i < standing + placed; ++i) {
        Sprite s{};
        s.standing = i < standing;
        s.x = int(read(1))*8;
        s.y = int(read(1))*8;
        s.z = s.standing ? 32 : int(read(1)) - (game == Game::OE1 ? 0 : 32);
        if (game == Game::DS) {
            unsigned bits = read(4);
            s.tile = bits & 255;
            s.frame = (bits >> 8) & 15;
            s.flags = bits >> 12;
        } else {
            s.tile = read(1);
            s.frame = s.standing ? 0 : read(1);
            s.flags = read(2);
        }
        result.push_back(s);
    }
    cursor = pos;
    return result;
}
std::vector<uint8_t> WriteSprites(Game game, const std::vector<Sprite>& sprites) {
    size_t standing = 0;
    while (standing < sprites.size() && sprites[standing].standing) ++standing;
    if (standing > 65535 || sprites.size()-standing > 65535) throw std::range_error("Sprite count");
    std::vector<uint8_t> data;
    auto put = [&](unsigned value, int bytes) {
        for (int i = 0; i < bytes; ++i) data.push_back(uint8_t(value >> (8*i)));
    };
    put(unsigned(standing), 2);
    put(unsigned(sprites.size()-standing), 2);
    for (size_t i = 0; i < sprites.size(); ++i) {
        const Sprite& s = sprites[i];
        const int bias = game == Game::OE1 ? 0 : 32;
        if (s.standing != (i < standing) || unsigned(s.x)>2040 || unsigned(s.y)>2040 ||
            (s.x % 8) || (s.y % 8) || (s.standing ? s.z != 32 : s.z < -bias || s.z > 255-bias) ||
            s.tile > 255 || s.frame > (game == Game::DS ? 15u : s.standing ? 0u : 255u) ||
            s.flags > (game == Game::DS ? 0xfffffu : 0xffffu)) throw std::range_error("Unrepresentable native sprite");
        put(s.x/8,1);
        put(s.y/8,1);
        if (!s.standing) put(s.z+bias,1);
        if (game == Game::DS) put(s.tile | s.frame<<8 | s.flags<<12,4);
        else {
            put(s.tile,1);
            if (!s.standing) put(s.frame,1);
            put(s.flags,2);
        }
    }
    return data;
}
}
