#ifndef OE_BAR_H
#define OE_BAR_H

#include <string>
#include <vector>
#include <cstdint>
#include <memory>

// ---------- .bar (BREW resource archive) reader / writer ----------

struct BarEntry {
    int  id = 0;
    int  type = 0;          // 6 = data, 1 = string
    int  offset = 0;        // payload offset (after MIME header)
    int  size = 0;          // compressed payload size
    int  uncompSize = 0;    // uncompressed size (for gzip)
    bool gzip = false;
    std::string name;       // original file name from gzip header
    std::string mime;
};

struct BarArchive {
    std::vector<uint8_t> data;   // raw .bar file bytes (owned)
    std::vector<BarEntry> entries;
    bool loaded = false;
};

// Открыть .bar файл. Возвращает false при ошибке.
bool BarOpen(BarArchive& bar, const std::wstring& path);

// Найти запись по ID (type == 6)
const BarEntry* BarFind(const BarArchive& bar, int id);

// Найти запись по имени (без ведущего '/')
const BarEntry* BarFindByName(const BarArchive& bar, const char* name);

// Прочитать запись в malloc'ируемый буфер (распаковывает gzip).
// Возвращает размер или -1.
int BarRead(const BarArchive& bar, const BarEntry* e, uint8_t** out);

// Сохранить (перезаписать) .bar файл, заменив данные записи по id.
// Если записи нет — добавляет новую (type=6).
bool BarReplaceEntry(BarArchive& bar, int id, const char* name, const uint8_t* data, int size, bool gzip);

// Закрыть / освободить
void BarClose(BarArchive& bar);

#endif
