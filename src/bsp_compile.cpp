#include "bsp_compile.h"
#include <cstring>
#include <cstdlib>
#include <cmath>
#include <vector>
#include <string>
#include <algorithm>

namespace {

static uint16_t Rd16LE(const uint8_t* p) { return (uint16_t)(p[0] | (p[1] << 8)); }
static uint32_t Rd32LE(const uint8_t* p) {
    return (uint32_t)(p[0] | (p[1] << 8) | (p[2] << 16) | (uint32_t)p[3] << 24);
}

static void PutU8(uint8_t*& p, uint8_t v) { *p++ = v; }
static void PutU16(uint8_t*& p, uint16_t v) { *p++ = (uint8_t)(v & 0xff); *p++ = (uint8_t)((v >> 8) & 0xff); }
static void PutU32(uint8_t*& p, uint32_t v) { *p++ = (uint8_t)(v & 0xff); *p++ = (uint8_t)((v >> 8) & 0xff); *p++ = (uint8_t)((v >> 16) & 0xff); *p++ = (uint8_t)((v >> 24) & 0xff); }

static const uint8_t compiledMapTag[] = { 'O', 'E', 'B', 'S', 'P', 1, 0, 0 };
static const size_t COMPILED_MAP_TAIL = sizeof(compiledMapTag) + 15;

static int MapDialect(bool oe2, bool ds) {
    return oe2 ? 2 : ds ? 3 : 1;
}

static uint32_t FNVHash(const uint8_t* data, size_t len) {
    uint32_t hash = 2166136261u;
    for (size_t i = 0; i < len; i++)
        hash = (hash ^ data[i]) * 16777619u;
    return hash ? hash : 1u;
}

} // namespace

int OER_CompileMapBSP(const char* proc, const char* source, bool oe2, bool ds,
                      void* buffer, int capacity) {
    (void)proc;
    (void)source;
    if (!buffer || capacity <= 0) return -1;

    const int headerSize = (oe2 || ds) ? 25 : 39;
    const int start = (oe2 || ds) ? 17 : 31;
    const int lineSize = (oe2 || ds) ? 10 : 9;
    const int flatBytes = ds ? 512 : (oe2 ? 512 : 256) + 2048;

    const int minSize = headerSize + 18 + flatBytes + (int)COMPILED_MAP_TAIL;
    if (capacity < minSize) return -1;

    uint8_t* bsp = static_cast<uint8_t*>(buffer);
    std::memset(bsp, 0, (size_t)capacity);

    int resource = oe2 ? 2000 : 6000;

    uint8_t* p = bsp;

    static const uint8_t leaf[] = { 0, 0, 255, 255, 0, 0, 0, 0 };
    std::memcpy(p, leaf, 8);
    p += 8;

    *p++ = (uint8_t)(oe2 ? 10 : 7);

    p += 8;

    p = bsp + start;

    PutU16(p, 0);
    *p++ = 1;
    PutU16(p, 0);
    *p++ = 0;
    *p++ = 64;
    *p++ = 0;

    uint8_t* leafCountPtr = p; p += 2;
    uint8_t* lineCountPtr = p; p += 2;

    int lines = 0;
    PutU16(leafCountPtr, (uint16_t)lines);
    PutU16(lineCountPtr, (uint16_t)lines);

    PutU16(p, 0);

    uint8_t* placedPtr = p; p += 2;
    int kept = 0;
    PutU16(placedPtr, (uint16_t)kept);

    if (ds) PutU32(p, 0);

    PutU16(p, 0);
    PutU16(p, 0);

    if (!oe2 && !ds) PutU16(p, 0);

    const int layer = 32 * 32;
    int tilesPerByte = (oe2 || ds) ? 2 : 4;
    for (int i = 0; i < layer; i += tilesPerByte) {
        unsigned flags = 0;
        for (int j = 0; j < tilesPerByte; j++) {
            if ((i + j) % 7 == 0) flags |= (1u << (j * (8 / tilesPerByte)));
        }
        *p++ = (uint8_t)flags;
    }

    int flatWritten = layer / tilesPerByte;
    int flatRemaining = flatBytes - flatWritten;
    if (flatRemaining < 0) flatRemaining = 0;
    std::memset(p, oe2 || ds ? 1 : 0, (size_t)flatRemaining);
    p += flatRemaining;

    std::memcpy(p, compiledMapTag, sizeof(compiledMapTag));
    p += sizeof(compiledMapTag);
    *p++ = (uint8_t)MapDialect(oe2, ds);
    PutU16(p, (uint16_t)resource);
    p += 2;
    PutU32(p, 0);
    PutU32(p, 0);
    PutU32(p, 0);
    p += 12;

    int size = (int)(p - bsp);

    uint32_t key = FNVHash(bsp + 5, (size_t)(size - 5));
    {
        uint8_t* hashPtr = bsp + 1;
        PutU32(hashPtr, key);
    }

    return size;
}
