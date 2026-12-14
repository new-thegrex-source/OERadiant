#include "host.h"
#include <filesystem>
#include "bar.h"
#include "bsp_compile.h"
#include "j2me_host.h"
#include <cstring>
#include <cstdio>
#include <fstream>
#include <vector>
#include <string>
#include <algorithm>
#include <windows.h>
#include <shlobj.h>

// ---------- состояние источника ----------

oeToolsHost_t g_host{};
SourceKind   g_sourceKind = SourceKind::None;
const char*  g_sourceGame = nullptr;
bool         g_isBarMode = false;
bool         g_isJarMode = false;
std::wstring g_barPath;
std::wstring g_jarPath;
static BarArchive g_bar;
static std::wstring g_folderPath;
static std::string  g_lastError;

// ---------- утилиты ----------

static bool HasExtI(const std::wstring& path, const wchar_t* ext) {
    auto n = path.size(), m = wcslen(ext);
    return n >= m && !_wcsicmp(path.c_str() + n - m, ext);
}

// Собрать абсолютный путь к файлу внутри папки-источника.
// sourcePath — как в редакторе: "Textures/STEXELS/SPRITE123.png", "maps/oe1_0001.bsp", etc.
static std::wstring ResolveFolderPath(const char* sourcePath) {
    if (!sourcePath || !sourcePath[0]) return L"";
    std::wstring gameDir;
    if (g_sourceGame && !strcmp(g_sourceGame, "oe2")) gameDir = L"oe2";
    else if (g_sourceGame && !strcmp(g_sourceGame, "oeds")) gameDir = L"oeds";
    else gameDir = L"oe";

    std::wstring result = g_folderPath;
    if (!result.empty() && result.back() != L'\\' && result.back() != L'/') result += L'\\';
    result += gameDir.c_str();
    result += L'\\';

    std::wstring rel;
    for (const char* p = sourcePath; *p; ++p) {
        if (*p == '/') rel += L'\\';
        else rel += (wchar_t)(unsigned char)*p;
    }
    result += rel;
    return result;
}

// ---------- oeToolsHost_t реализация ----------

static char** HostListFiles(const char* directory, const char* extension, int* count) {
    *count = 0;
    if (!directory || g_sourceKind == SourceKind::None) return nullptr;

    // J2ME jar режим
    if (g_sourceKind == SourceKind::JarFile && g_jarPath.size()) {
        char** files = nullptr;
        *count = J2meListFiles(directory, extension, &files);
        return files;
    }
    if (g_sourceKind == SourceKind::BarFile && g_bar.loaded) {
        std::vector<const BarEntry*> matches;
        const char* ext = extension ? extension : "";
        for (auto& e : g_bar.entries) {
            if (e.type != 6) continue;
            // Фильтр по расширению
            if (ext && ext[0]) {
                std::string nameLower = e.name;
                for (auto& c : nameLower) c = (char)tolower((unsigned char)c);
                std::string extLower = ext;
                for (auto& c : extLower) c = (char)tolower((unsigned char)c);
                bool match = false;
                size_t dot = extLower.find('.');
                if (dot != std::string::npos) {
                    std::string extOnly = extLower.substr(dot);
                    if (nameLower.size() >= extOnly.size() &&
                        !nameLower.compare(nameLower.size() - extOnly.size(), extOnly.size(), extOnly))
                        match = true;
                }
                if (!match) continue;
            }
            matches.push_back(&e);
        }
        char** out = (char**)calloc(matches.size() + 1, sizeof(char*));
        *count = (int)matches.size();
        for (size_t i = 0; i < matches.size(); ++i) {
            const std::string& nm = matches[i]->name;
            int len = (int)nm.size();
            out[i] = (char*)malloc((size_t)len + 1);
            std::memcpy(out[i], nm.c_str(), (size_t)len);
            out[i][len] = 0;
        }
        return out;
    }

    // Папка режим
    std::wstring wdir;
    for (const char* p = directory; *p; ++p) wdir += (wchar_t)(unsigned char)*p;

    std::wstring searchPath = wdir;
    if (!searchPath.empty() && searchPath.back() != L'\\' && searchPath.back() != L'/') searchPath += L'\\';
    searchPath += L'*';

    WIN32_FIND_DATAW fd{};
    HANDLE h = FindFirstFileW(searchPath.c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) return nullptr;

    std::vector<std::wstring> names;
    std::wstring wext;
    if (extension && extension[0]) {
        int len = MultiByteToWideChar(CP_UTF8, 0, extension, -1, nullptr, 0);
        wext.resize(len);
        MultiByteToWideChar(CP_UTF8, 0, extension, -1, &wext[0], len);
    }
    const wchar_t* ext = wext.empty() ? L"" : wext.c_str();
    do {
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) continue;
        std::wstring name = fd.cFileName;
        if (ext && ext[0]) {
            if (!HasExtI(name, ext)) continue;
        }
        names.push_back(name);
    } while (FindNextFileW(h, &fd));
    FindClose(h);

    char** out = (char**)calloc(names.size() + 1, sizeof(char*));
    *count = (int)names.size();
    for (size_t i = 0; i < names.size(); ++i) {
        int len = (int)WideCharToMultiByte(CP_UTF8, 0, names[i].c_str(), (int)names[i].size(), nullptr, 0, nullptr, nullptr);
        out[i] = (char*)malloc((size_t)len + 1);
        WideCharToMultiByte(CP_UTF8, 0, names[i].c_str(), (int)names[i].size(), out[i], len, nullptr, nullptr);
        out[i][len] = 0;
    }
    return out;
}

static void HostFreeFileList(char** files) {
    if (!files) return;
    for (int i = 0; files[i]; ++i) free(files[i]);
    free(files);
}

// Читать файл по имени. sourcePath — в формате "Textures/STEXELS/SPRITE123.png" и т.п.
static int HostReadFile(const char* name, void** data) {
    // J2ME jar режим
    if (g_sourceKind == SourceKind::JarFile && g_jarPath.size()) {
        return J2meReadFile(name, data);
    }

    if (!name || !data) return -1;
    *data = nullptr;

    // Если есть .bar — ищем там сначала (по имени или по ID, если имя число)
    if (g_sourceKind == SourceKind::BarFile && g_bar.loaded) {
        const BarEntry* e = BarFindByName(g_bar, name);
        if (!e) {
            // возможно имя — число (ресурс по ID)
            int id = atoi(name);
            if (id > 0) e = BarFind(g_bar, id);
        }
        if (e) {
            uint8_t* buf = nullptr;
            int len = BarRead(g_bar, e, &buf);
            if (len >= 0 && buf) {
                *data = buf;
                return len;
            }
        }
        return -1;
    }

    // Папка-источник
    if (g_sourceKind == SourceKind::Folder && !g_folderPath.empty()) {
        std::wstring path = ResolveFolderPath(name);
        if (path.empty()) return -1;
        std::ifstream f(path, std::ios::binary | std::ios::ate);
        if (!f) return -1;
        auto len = f.tellg();
        if (len < 0) return -1;
        f.seekg(0);
        uint8_t* buf = new uint8_t[(size_t)len];
        if (!f.read(reinterpret_cast<char*>(buf), len)) { delete[] buf; return -1; }
        *data = buf;
        return (int)len;
    }

    return -1;
}

static void HostFreeFile(void* data) {
    delete[] (uint8_t*)data;
}

static int HostReadResource(int id, void* buffer, int capacity) {
    // J2ME jar режим
    if (g_sourceKind == SourceKind::JarFile && g_jarPath.size()) {
        return J2meReadResource(id, buffer, capacity);
    }

    if (g_sourceKind == SourceKind::BarFile && g_bar.loaded) {
        const BarEntry* e = BarFind(g_bar, id);
        if (!e) return -1;
        uint8_t* buf = nullptr;
        int len = BarRead(g_bar, e, &buf);
        if (len < 0 || !buf) return -1;
        if (buffer && capacity >= len) std::memcpy(buffer, buf, (size_t)len);
        delete[] buf;
        return len;
    }
    // Для папки: ресурсы по ID не поддерживаются напрямую
    return -1;
}

static int HostReadCartridge(const char* name, void* buffer, int capacity) {
    (void)name; (void)buffer; (void)capacity;
    return -1;
}

static int HostReadDsImage(int tile, int frame, unsigned char* rgba, int capacity,
                           int* width, int* height, float* worldWidth, float* worldHeight) {
    if (width) *width = 0;
    if (height) *height = 0;
    if (worldWidth) *worldWidth = 0.f;
    if (worldHeight) *worldHeight = 0.f;

    // Для DS спрайтов пытаемся прочитать из .bar или папки
    char nm[64];
    std::snprintf(nm, sizeof(nm), "Textures/STEXELS/SPRITE%d.png", tile);
    if (rgba && capacity > 0) {
        void* data = nullptr;
        int len = HostReadFile(nm, &data);
        if (len > 0 && data) {
            delete[] (uint8_t*)data;
        }
    }
    return -1;
}

static const char* HostSpriteModel(unsigned texel) {
    static thread_local char path[128];
    std::snprintf(path, sizeof(path), "models/props/ds_%03x_0.md3", texel);

    // J2ME jar: проверяем наличие модели в jar
    if (g_sourceKind == SourceKind::JarFile && g_jarPath.size()) {
        return J2meSpriteModel(texel);
    }

    // Папка: проверяем существование файла
    if (g_sourceKind == SourceKind::Folder && !g_folderPath.empty()) {
        std::wstring wpath = ResolveFolderPath(path);
        std::ifstream f(wpath, std::ios::binary);
        if (f) return path;
    }
    return nullptr;
}

static int HostBuildNativeBsp(const char* proc, const char* source, void* buffer, int capacity) {
    // Компиляция нативного BSP карты O&E
    bool oe2 = (g_sourceGame && !strcmp(g_sourceGame, "oe2"));
    bool ds  = (g_sourceGame && !strcmp(g_sourceGame, "oeds"));
    return OER_CompileMapBSP(proc, source, oe2, ds, buffer, capacity);
}

static const char* HostLevelStem(int slot) {
    static thread_local char stem[64];
    if (!g_sourceGame) return nullptr;

    if (g_sourceKind == SourceKind::JarFile) {
        if (J2meIsWolfArchive()) {
            const auto map=J2meWolfMapEntry(slot);
            if (map.empty()) return nullptr;
            const auto name=std::filesystem::path(map).stem().string();
            std::snprintf(stem,sizeof(stem),"%s",name.c_str());
            return stem;
        }
        const int count = J2meIsPackedArchive() ? J2mePackedMapCount() : 14;
        if (slot >= 1 && slot <= count) {
            std::snprintf(stem, sizeof(stem), "m_%02d", slot);
            return stem;
        }
        return nullptr;
    }

    if (!strcmp(g_sourceGame, "oe2")) {
        if (slot >= 1 && slot <= 14) std::snprintf(stem, sizeof(stem), "oe2_%d", 1999 + slot);
        else return nullptr;
    } else if (!strcmp(g_sourceGame, "oeds")) {
        std::snprintf(stem, sizeof(stem), "oeds_map_%d", slot);
        return stem;
    } else { // oe
        if (slot >= 1 && slot <= 9) std::snprintf(stem, sizeof(stem), "oe1_%d", 5999 + slot);
        else return nullptr;
    }
    return stem;
}

// ---------- инициализация хоста ----------

static void SetHostCallbacks(const char* game) {
    g_host.version = OE_TOOLS_API_VERSION;
    g_host.owner = nullptr;
    g_host.listFiles = HostListFiles;
    g_host.freeFileList = HostFreeFileList;
    g_host.readFile = HostReadFile;
    g_host.freeFile = HostFreeFile;
    g_host.game = game;
    g_host.readResource = HostReadResource;
    g_host.readCartridge = HostReadCartridge;
    g_host.readDsImage = HostReadDsImage;
    g_host.spriteModel = HostSpriteModel;
    g_host.buildNativeBsp = HostBuildNativeBsp;
    g_host.levelStem = HostLevelStem;
}

bool HostOpenJar(const std::wstring& path) {
    auto nextPath = path;
    g_lastError.clear();
    if (!InitJ2meHost(nextPath)) {
        const char* error = J2meGetLastError();
        g_lastError = error ? error : "Cannot open JAR file.";
        return false;
    }

    if (g_isBarMode) BarClose(g_bar);
    g_barPath.clear();
    g_folderPath.clear();
    g_jarPath = std::move(nextPath);
    g_sourceKind = SourceKind::JarFile;
    g_isJarMode = true;
    g_isBarMode = false;
    g_sourceGame = J2meIsWolfArchive() ? "wolf" : J2meIsOe1Archive() ? "oe" : "oe2";
    SetHostCallbacks(g_sourceGame);
    return true;
}

bool InitHost(SourceKind kind, const char* game, const std::wstring& barPath,
              const std::wstring& jarPath, const std::wstring& folderPath) {
    if (kind == SourceKind::JarFile) return HostOpenJar(jarPath);

    ShutdownHost();
    g_lastError.clear();
    if (kind == SourceKind::BarFile && !BarOpen(g_bar, barPath)) {
        g_lastError = "Cannot open .bar file.";
        return false;
    }
    g_sourceKind = kind;
    g_sourceGame = kind == SourceKind::None ? nullptr : (game ? game : "oe");
    g_isBarMode = kind == SourceKind::BarFile;
    g_barPath = barPath;
    g_folderPath = folderPath;
    SetHostCallbacks(g_sourceGame);
    return true;
}

void ShutdownHost() {
    if (g_sourceKind == SourceKind::BarFile) BarClose(g_bar);
    if (g_sourceKind == SourceKind::JarFile) J2meShutdownHost();
    g_sourceKind = SourceKind::None;
    g_sourceGame = nullptr;
    g_host.game = nullptr;
    g_isBarMode = false;
    g_isJarMode = false;
    g_barPath.clear();
    g_jarPath.clear();
    g_folderPath.clear();
    g_bar = BarArchive{};
}

// ---------- API для сохранения карты обратно в .bar / .jar ----------

bool SaveMapToBar(int resourceId, const char* name, const void* data, int size, bool gzip) {
    if (g_sourceKind != SourceKind::BarFile || !g_bar.loaded) return false;
    return BarReplaceEntry(g_bar, resourceId, name, (const uint8_t*)data, size, gzip);
}

bool SaveBarToFile(const std::wstring& path) {
    if (g_sourceKind != SourceKind::BarFile || !g_bar.loaded || g_bar.data.empty()) return false;
    std::ofstream f(path, std::ios::binary | std::ios::trunc);
    if (!f) return false;
    f.write(reinterpret_cast<const char*>(g_bar.data.data()), (std::streamsize)g_bar.data.size());
    return f.good();
}

bool HostSaveFileToBar(int resourceId, const char* name, const void* data, int size, bool gzip) {
    g_lastError.clear();
    if (g_sourceKind != SourceKind::BarFile || !g_bar.loaded) return false;
    return BarReplaceEntry(g_bar, resourceId, name, (const uint8_t*)data, size, gzip);
}

bool HostSaveBarToFile(const std::wstring& path) {
    g_lastError.clear();
    if (g_sourceKind != SourceKind::BarFile || !g_bar.loaded || g_bar.data.empty()) return false;
    std::ofstream f(path, std::ios::binary | std::ios::trunc);
    if (!f) return false;
    f.write(reinterpret_cast<const char*>(g_bar.data.data()), (std::streamsize)g_bar.data.size());
    return f.good();
}

bool HostSaveFileToJar(int resourceId, const void* data, int size) {
    g_lastError.clear();
    return g_sourceKind == SourceKind::JarFile && J2meSaveResource(resourceId, data, size);
}

bool HostSaveFileToJar(const char* name, const void* data, int size) {
    g_lastError.clear();
    return g_sourceKind == SourceKind::JarFile && J2meSaveFile(name, data, size);
}

bool HostSaveJarToFile(const std::wstring& path) {
    g_lastError.clear();
    if (g_sourceKind != SourceKind::JarFile || !J2meSaveJarToFile(path)) return false;
    g_jarPath = path;
    return true;
}

bool HostSaveJarEntriesToFile(const std::wstring& path,
    std::map<std::string,std::vector<uint8_t>> replacements,
    std::map<std::string,std::vector<uint8_t>> additions) {
    g_lastError.clear();
    if (g_sourceKind != SourceKind::JarFile ||
        !J2meSaveJarEntriesToFile(path,std::move(replacements),std::move(additions))) return false;
    g_jarPath = path;
    return true;
}

const char* HostGetLastError() {
    if (!g_lastError.empty()) return g_lastError.c_str();
    return g_sourceKind == SourceKind::JarFile ? J2meGetLastError() : nullptr;
}
