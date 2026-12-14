#include "bar.h"
#include <cstring>
#include <cstdio>
#include <fstream>
#include <algorithm>
#include <zlib.h>

static uint16_t Rd16(const uint8_t* p) { return (uint16_t)(p[0] | (p[1] << 8)); }
static uint32_t Rd32(const uint8_t* p) { return (uint32_t)(p[0] | (p[1] << 8) | (p[2] << 16) | (uint32_t)p[3] << 24); }

static bool IsGzip(const uint8_t* p, int len) {
    return len >= 2 && p[0] == 0x1f && p[1] == 0x8b;
}

static int UncompressedSize(const uint8_t* data, int size) {
    if (!IsGzip(data, size)) return size;
    if (size < 8) return -1;
    const uint8_t* tail = data + size - 4;
    return (int)(tail[0] | (tail[1] << 8) | (tail[2] << 16) | (uint32_t)tail[3] << 24);
}

bool BarOpen(BarArchive& bar, const std::wstring& path) {
    BarClose(bar);
    std::ifstream f(path, std::ios::binary | std::ios::ate);
    if (!f) return false;
    auto len = f.tellg();
    if (len < 0x20) return false;
    bar.data.resize((size_t)len);
    f.seekg(0);
    if (!f.read(reinterpret_cast<char*>(bar.data.data()), len)) return false;

    uint16_t ntypes = Rd16(bar.data.data() + 6);
    uint32_t typedir = Rd32(bar.data.data() + 0x08);
    uint32_t tbl = Rd32(bar.data.data() + 0x10);
    uint32_t tblend = Rd32(bar.data.data() + 0x18);

    if ((uint64_t)typedir + (uint64_t)ntypes * 8 > bar.data.size()) return false;
    if (tbl >= tblend || tblend > bar.data.size()) return false;

    unsigned nent = (unsigned)((tblend - tbl) / 4);
    bar.entries.clear();
    bar.entries.reserve(nent ? nent : 1);

    for (unsigned k = 0; k < ntypes; k++) {
        const uint8_t* t = bar.data.data() + typedir + k * 8;
        unsigned type = Rd16(t), first = Rd16(t + 2), span = Rd16(t + 4), idx = Rd16(t + 6);
        if (type != 6 && type != 1) continue;
        for (unsigned j = 0; j <= span; j++) {
            if (idx + j >= nent || bar.entries.size() >= nent) break;
            uint32_t o = Rd32(bar.data.data() + tbl + 4 * (idx + j));
            uint32_t e = (idx + j + 1 < nent) ? Rd32(bar.data.data() + tbl + 4 * (idx + j + 1)) : (uint32_t)bar.data.size();
            if (bar.data.size() < 2 || o > bar.data.size() - 2 || e > bar.data.size() || e < o) continue;
            uint16_t hl = (type == 1) ? 1 : Rd16(bar.data.data() + o);
            if ((type != 1 && hl < 2) || hl > e - o) continue;
            BarEntry be;
            be.id = (int)(first + j);
            be.type = (int)type;
            be.offset = (int)(o + hl);
            be.size = (int)(e - o - hl);
            if (IsGzip(bar.data.data() + be.offset, be.size)) {
                be.gzip = true;
                be.uncompSize = UncompressedSize(bar.data.data() + be.offset, be.size);
                // gzip FNAME
                const uint8_t* g = bar.data.data() + be.offset;
                unsigned p = 10;
                if (g[3] & 4) p = (p + 2 <= (unsigned)be.size) ? p + 2 + Rd16(g + p) : (unsigned)be.size;
                if ((g[3] & 8) && p < (unsigned)be.size) {
                    int n = 0;
                    while (p + n < (unsigned)be.size && g[p + n] && n < (int)sizeof(be.name) - 1) n++;
                    be.name.assign((const char*)(g + p), n);
                }
            } else {
                be.uncompSize = be.size;
            }
            bar.entries.push_back(be);
        }
    }
    bar.loaded = true;
    return true;
}

const BarEntry* BarFind(const BarArchive& bar, int id) {
    for (auto& e : bar.entries)
        if (e.id == id && e.type == 6) return &e;
    return nullptr;
}

const BarEntry* BarFindByName(const BarArchive& bar, const char* name) {
    if (*name == '/') name++;
    for (auto& e : bar.entries)
        if (!e.name.empty() && !strcmp(e.name.c_str(), name)) return &e;
    return nullptr;
}

int BarRead(const BarArchive& bar, const BarEntry* e, uint8_t** out) {
    if (!e || !out) return -1;
    *out = nullptr;
    const uint8_t* src = bar.data.data() + e->offset;
    int isize = e->uncompSize;
    if (isize <= 0) return -1;

    if (!e->gzip) {
        uint8_t* buf = new uint8_t[(size_t)e->size];
        std::memcpy(buf, src, (size_t)e->size);
        *out = buf;
        return e->size;
    }

    uint8_t* buf = new uint8_t[(size_t)isize];
    z_stream zs{};
    if (inflateInit2(&zs, 16 + MAX_WBITS) != Z_OK) { delete[] buf; return -1; }
    zs.next_in = (Bytef*)src;
    zs.avail_in = (uInt)e->size;
    zs.next_out = buf;
    zs.avail_out = (uInt)isize;
    int rc = inflate(&zs, Z_FINISH);
    inflateEnd(&zs);
    if (rc != Z_STREAM_END || (int)zs.total_out != isize) { delete[] buf; return -1; }
    *out = buf;
    return isize;
}

void BarClose(BarArchive& bar) {
    bar.data.clear();
    bar.entries.clear();
    bar.loaded = false;
}

// ---------- writing (simplified: replace entry in place) ----------

// Записать gzip-контейнер со stored (несжатым) deflate блоком.
// Возвращает размер сжатых данных или -1 при ошибке.
static int GzipStore(const uint8_t* data, int size, uint8_t* out, int outCapacity) {
    // Gzip header: 1f 8b 08 00 <mtime:4> 00 03
    const uint8_t gzHeader[10] = {0x1f, 0x8b, 0x08, 0x00, 0, 0, 0, 0, 0x00, 0x03};
    int pos = 0;
    if (outCapacity < 10 + 5 + size + 8) return -1;
    std::memcpy(out + pos, gzHeader, 10);
    pos += 10;

    // Deflate stored block, BFINAL=1, BTYPE=00:
    //  1 bit BFINAL=1, 2 bits BTYPE=00, pad to byte -> byte = 0x01
    out[pos++] = 0x01;
    // LEN (2 bytes LE), NLEN = ~LEN (2 bytes LE)
    uint16_t len = (uint16_t)size;
    out[pos++] = (uint8_t)(len & 0xff);
    out[pos++] = (uint8_t)(len >> 8);
    uint16_t nlen = (uint16_t)~len;
    out[pos++] = (uint8_t)(nlen & 0xff);
    out[pos++] = (uint8_t)(nlen >> 8);
    // Raw data
    std::memcpy(out + pos, data, (size_t)size);
    pos += size;

    // Gzip footer: CRC32 + ISIZE
    uint32_t crc = crc32(0L, data, (uInt)size);
    uint32_t isize = (uint32_t)size;
    out[pos++] = (uint8_t)(crc & 0xff);
    out[pos++] = (uint8_t)((crc >> 8) & 0xff);
    out[pos++] = (uint8_t)((crc >> 16) & 0xff);
    out[pos++] = (uint8_t)((crc >> 24) & 0xff);
    out[pos++] = (uint8_t)(isize & 0xff);
    out[pos++] = (uint8_t)((isize >> 8) & 0xff);
    out[pos++] = (uint8_t)((isize >> 16) & 0xff);
    out[pos++] = (uint8_t)((isize >> 24) & 0xff);

    return pos;
}

bool BarReplaceEntry(BarArchive& bar, int id, const char* name, const uint8_t* data, int size, bool gzip) {
    // Найти существующую запись
    BarEntry* e = nullptr;
    for (auto& entry : bar.entries)
        if (entry.id == id && entry.type == 6) { e = &entry; break; }
    if (!e) return false;

    if (gzip) {
        // Сжимаем stored-блоком и пишем в старый слот, если влезает
        std::vector<uint8_t> comp(10 + 5 + size + 8);
        int compLen = GzipStore(data, size, comp.data(), (int)comp.size());
        if (compLen < 0 || compLen > e->size) return false; // не влезает
        std::memcpy(bar.data.data() + e->offset, comp.data(), (size_t)compLen);
        e->size = compLen;
        e->uncompSize = size;
        e->gzip = true;
    } else {
        // Несжатая запись
        if (size > e->size) return false; // не умеем расти архив
        std::memcpy(bar.data.data() + e->offset, data, (size_t)size);
        e->size = size;
        e->uncompSize = size;
        e->gzip = false;
    }
    return true;
}
