#ifndef OE_J2ME_HOST_H
#define OE_J2ME_HOST_H

#include "ToolsAPI.h"
#include <cstddef>
#include <cstdint>
#include <map>
#include <string>
#include <vector>

// J2ME (jar/zip) ресурсы: доступ по ID, пути вида /m_01.bsp, /1000_entities.bin и т.п.

// Open a supported JAR. A failed open leaves the current archive active.
bool InitJ2meHost(const std::wstring& jarPath);

// Завершить J2ME-хост
void J2meShutdownHost();

// Прочитать ресурс по ID из jar
int J2meReadResource(int id, void* buffer, int capacity);

// Retail J2ME maps are split into indexed banks, with 25 sections per level.
bool J2meIsPackedArchive();
bool J2meIsOe1Archive();
bool J2meIsWolfArchive();
std::string J2meWolfMapEntry(int slot);
int J2mePackedMapCount();
bool J2meReadPackedMap(int slot, std::vector<std::vector<uint8_t>>& chunks);
bool J2meSavePackedMap(int slot, const std::vector<std::vector<uint8_t>>& chunks,
    std::map<std::string, std::vector<uint8_t>> extra = {},
    std::map<std::string, std::vector<uint8_t>> additions = {});

// Список файлов jar по расширению
int J2meListFiles(const char* directory, const char* extension, char*** outFiles);
std::vector<std::string> J2meArchiveEntries();

// Прочитать файл из jar по имени
int J2meReadFile(const char* name, void** data);

// Read the exact ZIP member, without unpacking any gzip wrapper inside it.
bool J2meReadRawEntry(const char* name, std::vector<uint8_t>& bytes, std::size_t limit);

// Найти модель спрайта в jar
const char* J2meSpriteModel(unsigned texel);

// Подготовить замену существующей записи для J2meSaveJarToFile.
bool J2meSaveResource(int id, const void* data, int size);
bool J2meSaveFile(const char* name, const void* data, int size);

// Stage replacements and explicitly named new ZIP members as one transaction.
bool J2meStageEntries(std::map<std::string, std::vector<uint8_t>> entries,
    std::map<std::string, std::vector<uint8_t>> additions = {});

// Сохранить jar-файл на диск
bool J2meSaveJarToFile(const std::wstring& path);
bool J2meSaveJarEntriesToFile(const std::wstring& path,
    std::map<std::string,std::vector<uint8_t>> replacements,
    std::map<std::string,std::vector<uint8_t>> additions);

const char* J2meGetLastError();

#endif
