#include "j2me_host.h"
#include "host.h"
#include "bsp_compile.h"
#include "WolfBsp.h"
#include <unzip.h>
#include <ioapi.h>
#define MINIZ_NO_ZLIB_APIS
#define MINIZ_NO_MALLOC
#pragma warning(push)
#pragma warning(disable: 4334)
#include <miniz.h>
#pragma warning(pop)
#include <objbase.h>
#include <fcntl.h>
#include <io.h>
#include <algorithm>
#include <cstring>
#include <cstdio>
#include <filesystem>
#include <limits>
#include <map>
#include <memory>
#include <set>
#include <string_view>
#include <vector>
#include <string>

static unzFile g_jar = nullptr;
static std::wstring g_archivePath;
static unsigned g_packedMapVersion = 0;
static bool g_wolfArchive = false;
static std::string g_lastError;
using JarEntries = std::map<std::string, std::vector<uint8_t>>;
static JarEntries g_pendingEntries;
static std::set<std::string> g_pendingAdditions;

static void ClearPendingEntries() {
    g_pendingEntries.clear();
    g_pendingAdditions.clear();
}

using File = std::unique_ptr<FILE, decltype(&std::fclose)>;

static FILE* ArchiveStream(const wchar_t* path, bool writing = false) {
    HANDLE handle = CreateFileW(path, writing ? GENERIC_READ | GENERIC_WRITE : GENERIC_READ,
                               FILE_SHARE_READ | FILE_SHARE_DELETE, nullptr,
                               writing ? CREATE_NEW : OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (handle == INVALID_HANDLE_VALUE) return nullptr;
    const int descriptor = _open_osfhandle(reinterpret_cast<intptr_t>(handle),
                                           _O_BINARY | (writing ? _O_RDWR : _O_RDONLY));
    if (descriptor == -1) {
        CloseHandle(handle);
        if (writing) DeleteFileW(path);
        return nullptr;
    }
    FILE* stream = _fdopen(descriptor, writing ? "w+b" : "rb");
    if (!stream) {
        _close(descriptor);
        if (writing) DeleteFileW(path);
    }
    return stream;
}

static voidpf ZCALLBACK OpenZipFile(voidpf, const char* path, int) {
    // unzOpen2 передаёт путь напрямую в эту функцию.
    return ArchiveStream(reinterpret_cast<const wchar_t*>(path));
}

static unzFile OpenJar(const std::wstring& path) {
    zlib_filefunc_def fileFunctions{};
    fill_fopen_filefunc(&fileFunctions);
    fileFunctions.zopen_file = OpenZipFile;
    return unzOpen2(reinterpret_cast<const char*>(path.c_str()), &fileFunctions);
}

static bool Fail(std::string message) {
    g_lastError = std::move(message);
    return false;
}

// ---------- J2ME resource path mapping (from C:\oe2-j2me\src/Resource.java) ----------

static const char* J2meKnownName(int id) {
    switch (id) {
        case 5001:
        case 1000: return "entities.bin";
        case 1001: return "sintable.bin";
        case 1002: return "strings.bin";
        case 5005:
        case 1003: return "palettes.bin";
        case 5007:
        case 1004: return "mappings.bin";
        case 1005: return "bitshapes.bin";
        case 1006: return "stexels.bin";
        case 1007: return "wtexels.bin";
        case 1008: return "ftexels.bin";
        default: return nullptr;
    }
}

static std::vector<std::string> J2mePathsFor(int id) {
    std::vector<std::string> paths;
    const char* name = J2meKnownName(id);
    if (name) {
        paths.emplace_back(name);
        paths.push_back(std::to_string(id) + "_" + name);
        paths.push_back(std::to_string(id) + ".bin");
    } else if (id >= 2000 && id <= 2013) {
        int n = id - 1999;
        char map[16];
        std::snprintf(map, sizeof(map), n < 10 ? "m_0%d.bsp" : "m_%d.bsp", n);
        paths.emplace_back(map);
    } else if (id >= 3000 && id <= 3050) {
        paths.push_back(std::to_string(id) + ".bmp");
    } else if (id >= 4000 && id <= 4114) {
        paths.push_back(std::to_string(id) + ".wav");
    } else {
        paths.push_back(std::to_string(id) + ".bin");
    }
    return paths;
}

// ---------- ZIP reading helpers ----------

static bool ZipLocateEntry(unzFile jar, const char* name, int caseSensitivity = 2) {
    if (unzLocateFile(jar, name, caseSensitivity) == UNZ_OK) return true;
    const std::string alternate = name[0] == '/' ? name + 1 : std::string("/") + name;
    return unzLocateFile(jar, alternate.c_str(), caseSensitivity) == UNZ_OK;
}

static std::string ZipEntryName(unzFile jar) {
    unz_file_info info{};
    if (unzGetCurrentFileInfo(jar, &info, nullptr, 0, nullptr, 0, nullptr, 0) != UNZ_OK) return {};
    std::string name(info.size_filename, '\0');
    if (unzGetCurrentFileInfo(jar, nullptr, name.data(), info.size_filename,
                              nullptr, 0, nullptr, 0) != UNZ_OK) return {};
    return name;
}

static int ZipReadEntry(unzFile jar, const char* name, uint8_t** out,
                        std::size_t limit = std::numeric_limits<int>::max(), int caseSensitivity = 2) {
    if (!jar || !name || !out) return -1;
    *out = nullptr;
    if (!ZipLocateEntry(jar, name, caseSensitivity)) return -1;

    unz_file_info info{};
    if (unzGetCurrentFileInfo(jar, &info, nullptr, 0, nullptr, 0, nullptr, 0) != UNZ_OK ||
        info.uncompressed_size > limit ||
        info.uncompressed_size > static_cast<uLong>(std::numeric_limits<int>::max()))
        return -1;

    const int usize = static_cast<int>(info.uncompressed_size);
    std::unique_ptr<uint8_t[]> buf(new uint8_t[static_cast<std::size_t>(usize)]);
    if (unzOpenCurrentFile(jar) != UNZ_OK) return -1;

    int total = 0;
    while (total < usize) {
        int n = unzReadCurrentFile(jar, buf.get() + total, usize - total);
        if (n <= 0) break;
        total += n;
    }
    const int closeResult = unzCloseCurrentFile(jar);

    if (total != usize || closeResult != UNZ_OK) return -1;
    *out = buf.release();
    return usize;
}

// Gzip-распаковка (как Inflate.gunzip в J2ME): проверяем сигнатуру 1f 8b
static int GunzipIfNeeded(const uint8_t* data, int size, uint8_t** out,
                         int limit = std::numeric_limits<int>::max()) {
    if (size < 2 || data[0] != 0x1f || data[1] != 0x8b) {
        if (size > limit) return -1;
        *out = new uint8_t[(size_t)size];
        std::memcpy(*out, data, (size_t)size);
        return size;
    }
    if (size < 18) return -1;
    const uint8_t* tail = data + size - 4;
    const uint32_t length = uint32_t(tail[0]) | (uint32_t(tail[1]) << 8) |
        (uint32_t(tail[2]) << 16) | (uint32_t(tail[3]) << 24);
    if (length > static_cast<uint32_t>(limit)) return -1;
    auto buf = std::make_unique<uint8_t[]>(std::max<std::size_t>(1, length));
    z_stream zs{};
    if (inflateInit2(&zs, 16 + MAX_WBITS) != Z_OK) return -1;
    zs.next_in = (Bytef*)data;
    zs.avail_in = (uInt)size;
    zs.next_out = buf.get();
    zs.avail_out = static_cast<uInt>(std::max<std::size_t>(1, length));
    int rc = inflate(&zs, Z_FINISH);
    inflateEnd(&zs);
    if (rc != Z_STREAM_END || zs.total_out != length) return -1;
    *out = buf.release();
    return (int)zs.total_out;
}

// Retail maps contain 25 sections. A table maps a level and section to a
// row of maps.idx; 0xff rows hold the previous bank's final offset.
static constexpr size_t PackedMapSections = 25;
static constexpr size_t PackedOe1Levels = 8;

struct PackedRow {
    unsigned bank;
    unsigned begin;
    unsigned end;
    size_t indexOffset;
};

struct PackedBank {
    std::string name;
    std::vector<uint8_t> bytes;
    size_t endOffset = 0;
};

struct PackedMaps {
    std::string indexName;
    std::vector<uint8_t> index;
    std::vector<unsigned> mapping;
    std::vector<PackedRow> rows;
    std::map<unsigned, PackedBank> banks;
};

static unsigned ReadLe16(const std::vector<uint8_t>& bytes, size_t offset) {
    return unsigned(bytes[offset]) | (unsigned(bytes[offset + 1]) << 8);
}

static void WriteLe16(std::vector<uint8_t>& bytes, size_t offset, size_t value) {
    bytes[offset] = static_cast<uint8_t>(value);
    bytes[offset + 1] = static_cast<uint8_t>(value >> 8);
}

static bool ReadPackedEntry(unzFile jar, const char* name, std::vector<uint8_t>& bytes,
                            std::string* storedName = nullptr) {
    uint8_t* buffer = nullptr;
    const auto size = ZipReadEntry(jar, name, &buffer, 256 * 1024);
    const std::unique_ptr<uint8_t[]> data(buffer);
    if (size < 0) return false;
    bytes.assign(data.get(), data.get() + size);
    if (storedName) {
        *storedName = ZipEntryName(jar);
        if (storedName->empty()) return false;
    }
    return true;
}

static bool TryPackedMapping(const std::vector<uint8_t>& bytes, size_t directorySize,
                             size_t mapTable, size_t count, std::vector<unsigned>& mapping) {
    if (bytes.size() < directorySize) return false;
    const size_t table = directorySize + ReadLe16(bytes, 2 * mapTable);
    if (table + 2 > bytes.size()) return false;
    if (ReadLe16(bytes, table) != count || count > (bytes.size() - table - 2) / 2) return false;
    mapping.clear();
    mapping.reserve(count);
    std::vector<bool> seen(count);
    for (size_t i = 0; i < count; ++i) {
        const auto row = ReadLe16(bytes, table + 2 + i * 2);
        if (row >= count || seen[row]) return false;
        mapping.push_back(row);
        seen[row] = true;
    }
    return true;
}

static bool ReadPackedMapping(unzFile jar, size_t count, std::vector<unsigned>& mapping) {
    if (!count || count % PackedMapSections) return false;
    std::vector<uint8_t> bytes;
    if (!ReadPackedEntry(jar, "tables.bin", bytes)) return false;
    if (count == PackedOe1Levels * PackedMapSections &&
        (TryPackedMapping(bytes, 48, 17, count, mapping) || TryPackedMapping(bytes, 44, 17, count, mapping)))
        return true;
    return TryPackedMapping(bytes, 42, 15, count, mapping);
}

static bool ReadPackedMaps(unzFile jar, PackedMaps& maps) {
    if (!ReadPackedEntry(jar, "maps.idx", maps.index, &maps.indexName) || maps.index.size() < 5 ||
        (maps.index.size() - 2) % 3 != 0 || !ReadPackedMapping(jar, ReadLe16(maps.index, 0), maps.mapping))
        return false;

    constexpr unsigned endOfBank = 0xff;
    unsigned activeBank = endOfBank;
    for (size_t offset = 2; offset < maps.index.size(); offset += 3) {
        const unsigned bank = maps.index[offset];
        const unsigned begin = ReadLe16(maps.index, offset + 1);
        if (bank == endOfBank) {
            if (activeBank == endOfBank) return false;
            auto& current = maps.banks.at(activeBank);
            if (begin != current.bytes.size()) return false;
            current.endOffset = offset + 1;
            activeBank = endOfBank;
            continue;
        }

        if (offset + 3 >= maps.index.size() ||
            (maps.index[offset + 3] != bank && maps.index[offset + 3] != endOfBank)) return false;
        if (activeBank == endOfBank) {
            auto [pos, inserted] = maps.banks.try_emplace(bank);
            if (!inserted) return false;
            auto& current = pos->second;
            const auto name = "maps" + std::to_string(bank) + ".bin";
            if (!ReadPackedEntry(jar, name.c_str(), current.bytes, &current.name)) return false;
            activeBank = bank;
        }
        const unsigned end = ReadLe16(maps.index, offset + 4);
        if (bank != activeBank || end < begin || end > maps.banks.at(bank).bytes.size()) return false;
        maps.rows.push_back({bank, begin, end, offset + 1});
    }

    return activeBank == endOfBank && maps.rows.size() == maps.mapping.size();
}

bool J2meIsPackedArchive() {
    return g_jar && g_packedMapVersion != 0;
}

int J2mePackedMapCount() {
    std::vector<uint8_t> index;
    std::vector<unsigned> mapping;
    return J2meIsPackedArchive() && ReadPackedEntry(g_jar, "maps.idx", index) && index.size() >= 5 &&
        ReadPackedMapping(g_jar, ReadLe16(index, 0), mapping)
        ? static_cast<int>(mapping.size() / PackedMapSections) : 0;
}

bool J2meIsOe1Archive() {
    return g_jar && g_packedMapVersion == 11;
}

bool J2meIsWolfArchive() {
    return g_jar && g_wolfArchive;
}

std::string J2meWolfMapEntry(int slot) {
    if (!J2meIsWolfArchive() || slot<1 || slot>100) return {};
    char name[16];
    std::snprintf(name,sizeof(name),"map%02d.bin",slot-1);
    return ZipLocateEntry(g_jar,name) ? ZipEntryName(g_jar) : std::string{};
}

bool J2meReadPackedMap(int slot, std::vector<std::vector<uint8_t>>& chunks) {
    g_lastError.clear();
    chunks.clear();
    if (!J2meIsPackedArchive()) return false;
    PackedMaps maps;
    if (!ReadPackedMaps(g_jar, maps)) return Fail("The JAR's packed map index is invalid.");
    if (slot <= 0 || static_cast<size_t>(slot) > maps.mapping.size() / PackedMapSections)
        return Fail("The requested map does not exist in the JAR.");

    const auto first = static_cast<size_t>(slot - 1) * PackedMapSections;
    chunks.reserve(PackedMapSections);
    for (size_t i = 0; i < PackedMapSections; ++i) {
        const auto& row = maps.rows[maps.mapping[first + i]];
        const auto& bytes = maps.banks.at(row.bank).bytes;
        chunks.emplace_back(bytes.begin() + row.begin, bytes.begin() + row.end);
    }
    return true;
}

bool J2meSavePackedMap(int slot, const std::vector<std::vector<uint8_t>>& chunks, JarEntries extra,
                       JarEntries additions) {
    g_lastError.clear();
    ClearPendingEntries();
    PackedMaps maps;
    if (!g_jar || !ReadPackedMaps(g_jar, maps)) return Fail("The JAR's packed map index is invalid.");
    if (slot <= 0 || static_cast<size_t>(slot) > maps.mapping.size() / PackedMapSections ||
        chunks.size() != PackedMapSections)
        return Fail("The requested map or its replacement is invalid.");

    const auto first = static_cast<size_t>(slot - 1) * PackedMapSections;
    const auto& header = maps.rows[maps.mapping[first]];
    const auto& headerBytes = maps.banks.at(header.bank).bytes;
    const auto validVersion = [](size_t length, unsigned version) {
        return (length == 309 && version == 9) || (length == 312 && version == 11);
    };
    if (chunks.front().empty() || header.begin == header.end ||
        chunks.front().size() != header.end - header.begin ||
        chunks.front().front() != headerBytes[header.begin] ||
        !validVersion(chunks.front().size(), chunks.front().front()))
        return Fail("The replacement does not match this retail J2ME map format.");
    std::vector<const std::vector<uint8_t>*> replacements(maps.rows.size(), nullptr);
    for (size_t i = 0; i < PackedMapSections; ++i) replacements[maps.mapping[first + i]] = &chunks[i];

    JarEntries pending;
    for (const auto& [bank, original] : maps.banks) {
        std::vector<uint8_t> rebuilt;
        bool firstRow = true;
        for (size_t i = 0; i < maps.rows.size(); ++i) {
            const auto& row = maps.rows[i];
            if (row.bank != bank) continue;
            if (firstRow) {
                rebuilt.insert(rebuilt.end(), original.bytes.begin(), original.bytes.begin() + row.begin);
                firstRow = false;
            }

            WriteLe16(maps.index, row.indexOffset, rebuilt.size());
            const auto* section = replacements[i];
            const size_t size = section ? section->size() : row.end - row.begin;
            if (size > UINT16_MAX - rebuilt.size())
                return Fail("The edited map does not fit in its 16-bit J2ME map bank.");
            if (section) rebuilt.insert(rebuilt.end(), section->begin(), section->end());
            else rebuilt.insert(rebuilt.end(), original.bytes.begin() + row.begin, original.bytes.begin() + row.end);
        }
        WriteLe16(maps.index, original.endOffset, rebuilt.size());
        if (rebuilt != original.bytes) pending.emplace(original.name, std::move(rebuilt));
    }
    pending.emplace(std::move(maps.indexName), std::move(maps.index));
    pending.merge(extra);
    if (!extra.empty()) return Fail("Map and resource replacements overlap.");
    return J2meStageEntries(std::move(pending),std::move(additions));
}

// ---------- Публичные функции J2ME-хоста ----------

std::vector<std::string> J2meArchiveEntries() {
    std::vector<std::string> entries;
    if (!g_jar || unzGoToFirstFile(g_jar)!=UNZ_OK) return entries;
    do {
        auto name=ZipEntryName(g_jar);
        if (!name.empty() && name.back()!='/') entries.push_back(std::move(name));
    } while (unzGoToNextFile(g_jar)==UNZ_OK);
    std::sort(entries.begin(),entries.end());
    return entries;
}

int J2meListFiles(const char* directory, const char* extension, char*** outFiles) {
    if (!outFiles) return 0;
    *outFiles = nullptr;
    if (!g_jar) return 0;

    std::vector<std::string> matches;
    std::string prefix = directory ? directory : "";
    if (!prefix.empty() && prefix.front() == '/') prefix.erase(0, 1);
    if (!prefix.empty() && prefix.back() != '/') prefix += '/';
    std::string ext = extension ? extension : "";
    if (!ext.empty() && ext.front() != '.') ext.insert(0, 1, '.');

    unz_file_info info{};
    if (unzGoToFirstFile(g_jar) != UNZ_OK) return 0;
    do {
        if (unzGetCurrentFileInfo(g_jar, &info, nullptr, 0, nullptr, 0, nullptr, 0) != UNZ_OK)
            break;
        std::string filename(info.size_filename, '\0');
        if (unzGetCurrentFileInfo(g_jar, nullptr, filename.data(), info.size_filename,
                                  nullptr, 0, nullptr, 0) != UNZ_OK)
            break;
        if (!filename.empty() && filename.front() == '/') filename.erase(0, 1);
        if (_strnicmp(filename.c_str(), prefix.c_str(), prefix.size()) != 0) continue;
        filename.erase(0, prefix.size());
        if (filename.empty() || filename.find('/') != std::string::npos) continue;
        if (!ext.empty() && (filename.size() < ext.size() ||
            _stricmp(filename.c_str() + filename.size() - ext.size(), ext.c_str()) != 0))
            continue;
        matches.push_back(std::move(filename));
    } while (unzGoToNextFile(g_jar) == UNZ_OK);

    if (prefix.empty() && (ext.empty() || !_stricmp(ext.c_str(), ".bsp"))) {
        const auto count = J2mePackedMapCount();
        for (int slot = 1; slot <= count; ++slot) {
            char name[24];
            std::snprintf(name, sizeof(name), "m_%02d.bsp", slot);
            if (std::find(matches.begin(), matches.end(), name) == matches.end()) matches.emplace_back(name);
        }
    }
    if (J2meIsWolfArchive() && prefix.empty() && !_stricmp(ext.c_str(),".bsp")) {
        for (int slot=1;slot<=100;++slot) {
            auto name=J2meWolfMapEntry(slot);
            if (!name.empty()) matches.push_back(std::move(name));
        }
    }

    char** out = static_cast<char**>(calloc(matches.size() + 1, sizeof(char*)));
    if (!out) return 0;
    for (size_t i = 0; i < matches.size(); ++i) {
        out[i] = _strdup(matches[i].c_str());
        if (!out[i]) {
            for (size_t j = 0; j < i; ++j) free(out[j]);
            free(out);
            return 0;
        }
    }
    *outFiles = out;
    return (int)matches.size();
}

int J2meReadFile(const char* name, void** data) {
    if (data) *data = nullptr;
    if (!name || !g_jar) return -1;

    uint8_t* buf = nullptr;
    int len = ZipReadEntry(g_jar, name, &buf);
    if (len < 0 || !buf) return -1;

    uint8_t* out = nullptr;
    int usize = GunzipIfNeeded(buf, len, &out);
    delete[] buf;
    if (usize < 0 || !out) return -1;

    if (data) *data = out;
    else delete[] out;
    return usize;
}

bool J2meReadRawEntry(const char* name, std::vector<uint8_t>& bytes, std::size_t limit) {
    g_lastError.clear();
    bytes.clear();
    if (!g_jar || !name || !*name) return Fail("No valid JAR entry was requested.");
    uint8_t* buffer = nullptr;
    const auto size = ZipReadEntry(g_jar, name, &buffer, limit, 1);
    const std::unique_ptr<uint8_t[]> data(buffer);
    if (size < 0) return Fail("Cannot read JAR entry " + std::string(name) + " within the size limit.");
    bytes.assign(data.get(), data.get() + size);
    return true;
}

int J2meReadResource(int id, void* buffer, int capacity) {
    if (!g_jar) return -1;

    auto paths = J2mePathsFor(id);
    for (const auto& path : paths) {
        uint8_t* buf = nullptr;
        int len = ZipReadEntry(g_jar, path.c_str(), &buf);
        if (len < 0 || !buf) continue;

        uint8_t* out = nullptr;
        int usize = GunzipIfNeeded(buf, len, &out);
        delete[] buf;
        if (usize < 0 || !out) continue;

        if (buffer && capacity >= usize)
            std::memcpy(buffer, out, (size_t)usize);
        delete[] out;
        return usize;
    }
    return -1;
}

const char* J2meSpriteModel(unsigned texel) {
    static thread_local char path[128];
    std::snprintf(path, sizeof(path), "models/props/ds_%03x_0.md3", texel);
    if (g_jar) {
        uint8_t* buf = nullptr;
        int len = ZipReadEntry(g_jar, path, &buf);
        if (len > 0) { delete[] buf; return path; }
    }
    return nullptr;
}

int J2meBuildNativeBsp(const char* proc, const char* source, void* buffer, int capacity) {
    // J2ME использует тот же формат BSP, что и OE2 BREW
    return OER_CompileMapBSP(proc, source, true, false, buffer, capacity);
}

const char* J2meLevelStem(int slot) {
    static thread_local char stem[32];
    if (slot >= 1 && slot <= 14) {
        std::snprintf(stem, sizeof(stem), "m_%02d", slot);
        return stem;
    }
    return nullptr;
}

static unsigned PackedMapVersion(unzFile jar) {
    PackedMaps maps;
    if (!ReadPackedMaps(jar, maps)) return 0;
    unsigned version = 0;
    for (size_t slot = 0; slot < maps.mapping.size(); slot += PackedMapSections) {
        const auto& header = maps.rows[maps.mapping[slot]];
        const auto size = header.end - header.begin;
        if (size != 309 && size != 312) return 0;
        const auto value = maps.banks.at(header.bank).bytes[header.begin];
        if (value != (size == 309 ? 9 : 11) || (version && version != value)) return 0;
        version = value;
    }
    return version;
}

static bool HasLegacyMap(unzFile jar) {
    if (unzGoToFirstFile(jar) != UNZ_OK) return false;
    do {
        const auto name = ZipEntryName(jar);
        const auto path = std::string_view(name).substr(!name.empty() && name.front() == '/' ? 1 : 0);
        if (path.size() <= 4 || path.find('/') != path.npos || _stricmp(path.data() + path.size() - 4, ".bsp"))
            continue;
        constexpr int limit = 64 * 1024;
        uint8_t* bytes = nullptr;
        const auto size = ZipReadEntry(jar, name.c_str(), &bytes, limit, 1);
        std::unique_ptr<uint8_t[]> input(bytes);
        if (size < 0) continue;
        uint8_t* decoded = nullptr;
        const auto count = GunzipIfNeeded(input.get(), size, &decoded, limit);
        const std::unique_ptr<uint8_t[]> output(decoded);
        if (count >= 27 && output[0] == 10) return true;
    } while (unzGoToNextFile(jar) == UNZ_OK);
    return false;
}

static bool HasWolfMaps(unzFile jar) {
    std::vector<uint8_t> map;
    return ZipLocateEntry(jar,"newMappings.bin") && ZipLocateEntry(jar,"newPalettes.bin") &&
        ReadPackedEntry(jar,"map00.bin",map) && !map.empty() &&
        oeedit::IsWolfJ2meMap({reinterpret_cast<const char*>(map.data()),map.size()});
}

bool InitJ2meHost(const std::wstring& jarPath) {
    g_lastError.clear();
    auto path = jarPath;
    std::unique_ptr<void, decltype(&unzClose)> candidate(OpenJar(path), unzClose);
    if (!candidate) return Fail("Cannot open JAR file.");

    unsigned version = 0;
    bool wolf = false;
    if (ZipLocateEntry(candidate.get(), "maps.idx")) {
        version = PackedMapVersion(candidate.get());
        if (!version) return Fail("The JAR's packed maps are invalid or use an unsupported format.");
    } else {
        wolf=HasWolfMaps(candidate.get());
        if (!wolf && !HasLegacyMap(candidate.get()))
            return Fail("The JAR contains no supported Orcs & Elves or Wolfenstein RPG maps.");
    }

    J2meShutdownHost();
    g_jar = candidate.release();
    g_archivePath = std::move(path);
    g_packedMapVersion = version;
    g_wolfArchive = wolf;
    return true;
}

void J2meShutdownHost() {
    if (g_jar) { unzClose(g_jar); g_jar = nullptr; }
    g_archivePath.clear();
    g_packedMapVersion = 0;
    g_wolfArchive = false;
    ClearPendingEntries();
}

bool J2meSaveResource(int id, const void* data, int size) {
    ClearPendingEntries();
    if (g_jar) {
        for (const auto& path : J2mePathsFor(id)) {
            if (ZipLocateEntry(g_jar, path.c_str())) return J2meSaveFile(path.c_str(), data, size);
        }
    }
    return Fail("The resource is missing from the JAR.");
}

bool J2meSaveFile(const char* name, const void* data, int size) {
    g_lastError.clear();
    ClearPendingEntries();
    if (!g_jar || !name || !data || size <= 0) return Fail("No valid JAR replacement was provided.");
    if (!ZipLocateEntry(g_jar, name)) return Fail("The resource is missing from the JAR.");
    auto entry = ZipEntryName(g_jar);
    if (entry.empty()) return Fail("Cannot read the name of the JAR resource.");
    const auto* bytes = static_cast<const uint8_t*>(data);
    JarEntries replacements;
    replacements.emplace(std::move(entry), std::vector<uint8_t>(bytes, bytes + size));
    return J2meStageEntries(std::move(replacements));
}

bool J2meStageEntries(JarEntries entries, JarEntries additions) {
    g_lastError.clear();
    ClearPendingEntries();
    if (!g_jar || (entries.empty() && additions.empty())) return Fail("No valid JAR changes were provided.");

    JarEntries pending;
    for (auto& [name, bytes] : entries) {
        if (name.empty() || name.back() == '/' || name.find('\0') != name.npos ||
            bytes.size() > static_cast<std::size_t>(std::numeric_limits<int>::max()))
            return Fail("Invalid JAR replacement entry.");
        if (!ZipLocateEntry(g_jar, name.c_str(), 1))
            return Fail("The JAR entry is missing: " + name + ".");
        auto storedName = ZipEntryName(g_jar);
        if (storedName.empty()) return Fail("Cannot read the name of the JAR resource.");
        if (!pending.emplace(std::move(storedName), std::move(bytes)).second)
            return Fail("Duplicate JAR replacement entry: " + name + ".");
    }
    std::set<std::string> newNames;
    for (auto& [name, bytes] : additions) {
        if (name.empty() || name == "." || name == ".." ||
            name.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789-.$_") != name.npos ||
            bytes.size() > static_cast<std::size_t>(std::numeric_limits<int>::max()))
            return Fail("Invalid new JAR entry.");
        if (ZipLocateEntry(g_jar, name.c_str(), 2) ||
            std::any_of(newNames.begin(), newNames.end(), [&](const std::string& existing) {
                return _stricmp(existing.c_str(), name.c_str()) == 0;
            })) return Fail("The JAR already has an entry named " + name + ".");
        newNames.insert(name);
        pending.emplace(name, std::move(bytes));
    }
    g_pendingEntries = std::move(pending);
    g_pendingAdditions = std::move(newNames);
    return true;
}

static bool ZipSignatureFile(const std::string& name) {
    constexpr char prefix[] = "META-INF/";
    if (_strnicmp(name.c_str(), prefix, sizeof(prefix) - 1) != 0) return false;
    const auto basename = name.substr(sizeof(prefix) - 1);
    if (basename.find('/') != std::string::npos) return false;
    if (_strnicmp(basename.c_str(), "SIG-", 4) == 0) return true;
    const auto dot = basename.rfind('.');
    if (dot == std::string::npos) return false;
    const auto* ext = basename.c_str() + dot;
    return !_stricmp(ext, ".SF") || !_stricmp(ext, ".RSA") ||
           !_stricmp(ext, ".DSA") || !_stricmp(ext, ".EC");
}

static size_t ReadZipReplacement(void* opaque, mz_uint64 offset, void* buffer, size_t size) {
    const auto& bytes = *static_cast<const std::vector<uint8_t>*>(opaque);
    if (offset >= bytes.size()) return 0;
    size = (std::min)(size, bytes.size() - static_cast<size_t>(offset));
    std::memcpy(buffer, bytes.data() + static_cast<size_t>(offset), size);
    return size;
}

struct ZipReader {
    mz_zip_archive archive{};
    ZipReader();
    ~ZipReader() { if (archive.m_pState) mz_zip_reader_end(&archive); }
};

struct ZipWriter {
    mz_zip_archive archive{};
    ZipWriter();
    ~ZipWriter() { if (archive.m_pState) mz_zip_writer_end(&archive); }
};

static void InitZipAllocator(mz_zip_archive& archive) {
    archive.m_pAlloc = [](void*, size_t count, size_t size) { return std::calloc(count, size); };
    archive.m_pRealloc = [](void*, void* bytes, size_t count, size_t size) -> void* {
        if (size && count > SIZE_MAX / size) return nullptr;
        return std::realloc(bytes, count * size);
    };
    archive.m_pFree = [](void*, void* bytes) { std::free(bytes); };
}

ZipReader::ZipReader() { InitZipAllocator(archive); }
ZipWriter::ZipWriter() { InitZipAllocator(archive); }

static bool RewriteJar(FILE* output) {
    File input(ArchiveStream(g_archivePath.c_str()), std::fclose);
    ZipReader source;
    ZipWriter destination;
    if (!input || !mz_zip_reader_init_cfile(&source.archive, input.get(), 0, 0))
        return Fail("Cannot read the source JAR directory.");
    if (!mz_zip_writer_init_cfile(&destination.archive, output,
                                  mz_zip_is_zip64(&source.archive) ? MZ_ZIP_FLAG_WRITE_ZIP64 : 0))
        return Fail("Cannot write the temporary JAR.");

    std::set<std::string_view> replaced;
    const auto count = mz_zip_reader_get_num_files(&source.archive);
    for (mz_uint i = 0; i < count; ++i) {
        const auto nameSize = mz_zip_reader_get_filename(&source.archive, i, nullptr, 0);
        if (!nameSize) return Fail("Cannot read a JAR entry name.");
        std::string name(nameSize, '\0');
        mz_zip_reader_get_filename(&source.archive, i, name.data(), nameSize);
        name.pop_back();
        if (ZipSignatureFile(name)) return Fail("The JAR is signed. Saving would invalidate its signature.");

        const auto entry = g_pendingEntries.find(name);
        if (entry == g_pendingEntries.end()) {
            if (!mz_zip_writer_add_from_zip_reader(&destination.archive, &source.archive, i))
                return Fail("Cannot copy JAR entry " + name + ".");
            continue;
        }
        if (g_pendingAdditions.count(name)) return Fail("The JAR now contains the new entry " + name + ".");
        if (!replaced.insert(entry->first).second)
            return Fail("The JAR contains a duplicate replacement entry: " + name + ".");

        mz_zip_archive_file_stat info{};
        if (!mz_zip_reader_file_stat(&source.archive, i, &info) ||
            (info.m_method != 0 && info.m_method != MZ_DEFLATED) || (info.m_bit_flag & 1))
            return Fail("Unsupported compression or encryption for JAR entry " + name + ".");
        unsigned flags = info.m_method == 0 ? 0 : 6;
        if (!(info.m_bit_flag & 0x0800)) flags |= MZ_ZIP_FLAG_ASCII_FILENAME;
        if (!(info.m_bit_flag & 0x0008)) flags |= MZ_ZIP_FLAG_WRITE_HEADER_SET_SIZE;
        if (!mz_zip_writer_add_read_buf_callback(&destination.archive, name.c_str(), ReadZipReplacement,
                &entry->second, entry->second.size(), &info.m_time, info.m_comment, info.m_comment_size,
                flags, info.m_external_attr, nullptr, 0, nullptr, 0))
            return Fail("Cannot write replacement for JAR entry " + name + ".");
    }
    if (replaced.size() + g_pendingAdditions.size() != g_pendingEntries.size())
        return Fail("The JAR has missing replacement entries.");
    for (const auto& name : g_pendingAdditions) {
        auto& bytes = g_pendingEntries.at(name);
        if (!mz_zip_writer_add_read_buf_callback(&destination.archive, name.c_str(), ReadZipReplacement,
                &bytes, bytes.size(), nullptr, nullptr, 0,
                6 | MZ_ZIP_FLAG_ASCII_FILENAME | MZ_ZIP_FLAG_WRITE_HEADER_SET_SIZE,
                0, nullptr, 0, nullptr, 0))
            return Fail("Cannot add JAR entry " + name + ".");
    }
    if (!mz_zip_writer_finalize_archive(&destination.archive)) return Fail("Cannot finish the temporary JAR.");

    unz_global_info original{};
    if (unzGetGlobalInfo(g_jar, &original) != UNZ_OK) return Fail("Cannot read the source JAR comment size.");
    if (original.size_comment) {
        std::vector<char> comment(original.size_comment);
        if (unzGetGlobalComment(g_jar, comment.data(), original.size_comment) != static_cast<int>(comment.size()))
            return Fail("Cannot read the source JAR comment.");
        const uint8_t size[] = {static_cast<uint8_t>(comment.size()), static_cast<uint8_t>(comment.size() >> 8)};
        // miniz ends the archive with the empty ZIP end-of-central-directory comment field.
        if (_fseeki64(output, -2, SEEK_END) || std::fwrite(size, 1, sizeof(size), output) != sizeof(size) ||
            std::fwrite(comment.data(), 1, comment.size(), output) != comment.size())
            return Fail("Cannot preserve the source JAR comment.");
    }
    return true;
}

struct TemporaryJar {
    std::wstring path;
    bool owned = false;
    ~TemporaryJar() { if (owned) DeleteFileW(path.c_str()); }
};

static std::wstring TemporaryJarPath(const std::wstring& destination) {
    GUID id{};
    wchar_t identifier[40]{};
    if (FAILED(CoCreateGuid(&id)) || !StringFromGUID2(id, identifier, ARRAYSIZE(identifier))) return {};
    return (std::filesystem::path(destination).parent_path() /
            (std::wstring(L".oeradiant-") + identifier + L".tmp")).wstring();
}

bool J2meSaveJarToFile(const std::wstring& path) {
    g_lastError.clear();
    if (!g_jar || g_pendingEntries.empty() || path.empty()) return Fail("No JAR changes are ready to save.");
    auto destination = path;
    TemporaryJar temp{TemporaryJarPath(destination)};
    if (temp.path.empty()) return Fail("Cannot create a temporary JAR path.");
    {
        File output(ArchiveStream(temp.path.c_str(), true), std::fclose);
        if (!output) return Fail("Cannot create a temporary JAR alongside the destination.");
        temp.owned = true;
        if (!RewriteJar(output.get())) return false;
        if (std::fflush(output.get()) || _commit(_fileno(output.get())))
            return Fail("Cannot flush the temporary JAR to disk.");
    }

    std::unique_ptr<void, decltype(&unzClose)> candidate(OpenJar(temp.path), unzClose);
    if (!candidate) return Fail("Cannot verify the temporary JAR.");
    for (const auto& [name, expected] : g_pendingEntries) {
        uint8_t* bytes = nullptr;
        const auto size = ZipReadEntry(candidate.get(), name.c_str(), &bytes, expected.size(), 1);
        const std::unique_ptr<uint8_t[]> verified(bytes);
        if (size < 0 || static_cast<size_t>(size) != expected.size() ||
            (size != 0 && std::memcmp(verified.get(), expected.data(), expected.size()) != 0))
            return Fail("Cannot verify the contents of JAR entry " + name + ".");
    }
    // Windows will not replace an archive while it is still open as the destination.
    unzClose(g_jar);
    g_jar = nullptr;
    if (!MoveFileExW(temp.path.c_str(), destination.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        const auto error = GetLastError();
        g_jar = OpenJar(g_archivePath);
        return Fail("Cannot replace the destination JAR (Windows error " + std::to_string(error) + ").");
    }
    temp.owned = false;
    g_jar = candidate.release();
    g_archivePath = std::move(destination);
    ClearPendingEntries();
    return true;
}

bool J2meSaveJarEntriesToFile(const std::wstring& path,JarEntries replacements,JarEntries additions) {
    struct PreviousStage {
        JarEntries entries;
        std::set<std::string> additions;

        PreviousStage() {
            entries.swap(g_pendingEntries);
            additions.swap(g_pendingAdditions);
        }
        ~PreviousStage() {
            entries.swap(g_pendingEntries);
            additions.swap(g_pendingAdditions);
        }
    } previous;

    return J2meStageEntries(std::move(replacements),std::move(additions)) && J2meSaveJarToFile(path);
}

const char* J2meGetLastError() { return g_lastError.empty() ? nullptr : g_lastError.c_str(); }
