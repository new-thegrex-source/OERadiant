#ifndef OE_HOST_H
#define OE_HOST_H

#include "ToolsAPI.h"
#include <cstdint>
#include <map>
#include <string>
#include <vector>
#include <windows.h>

// Результат выбора источника ресурсов
enum class SourceKind {
    None,           // нет источника (заглушка)
    Folder,         // папка PC port с oe/, oe2/, oeds/
    BarFile,        // один .bar файл
    JarFile,        // Orcs & Elves J2ME .jar
};

// Глобальный хост (заполняется перед открытием редактора)
extern oeToolsHost_t g_host;
extern SourceKind   g_sourceKind;
extern const char*  g_sourceGame;   // "oe", "oe2", "oeds" или NULL
extern bool         g_isBarMode;    // true, если источник — .bar
extern bool         g_isJarMode;    // true, если источник — .jar (J2ME)
extern std::wstring g_barPath;      // путь к открытому .bar
extern std::wstring g_jarPath;      // путь к открытому .jar

// Инициализировать хост выбранным источником
bool InitHost(SourceKind kind, const char* game, const std::wstring& barPath,
              const std::wstring& jarPath, const std::wstring& folderPath);

// Open a supported JAR and switch the current source on success.
bool HostOpenJar(const std::wstring& path);

// Завершить хост (освободить .bar/.jar и т.п.)
void ShutdownHost();

// Сохранить (заменить) запись в открытом .bar.
// resourceId — ID ресурса в .bar (для карт: 6000+ для OE1, 2000+ для OE2).
// name — исходное имя записи (для gzip заголовка), data — новые байты, gzip — сжимать ли результат.
bool HostSaveFileToBar(int resourceId, const char* name, const void* data, int size, bool gzip);

// Сохранить открытый .bar в файл (перезаписать исходный .bar или записать новый).
bool HostSaveBarToFile(const std::wstring& path);

// J2ME: подготовить замену существующей записи для HostSaveJarToFile.
bool HostSaveFileToJar(int resourceId, const void* data, int size);
bool HostSaveFileToJar(const char* name, const void* data, int size);

// J2ME: сохранить jar-файл на диск
bool HostSaveJarToFile(const std::wstring& path);
bool HostSaveJarEntriesToFile(const std::wstring& path,
    std::map<std::string,std::vector<uint8_t>> replacements,
    std::map<std::string,std::vector<uint8_t>> additions);

const char* HostGetLastError();

#endif
