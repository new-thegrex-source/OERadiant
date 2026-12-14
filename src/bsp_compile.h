#ifndef OERADIANT_BSP_COMPILE_H
#define OERADIANT_BSP_COMPILE_H

#include <cstddef>

// Компилирует нативный BSP карты Orcs & Elves.
//
// proc     — обработанная геометрия карты (формат .proc, начинается с "mapProcFile003",
//            либо обычный .map источник)
// source   — источники сущностей (.map формат с сущностями)
// oe2      — true для O&E II (формат 2), false для O&E (формат 1)
// ds       — true для Orcs & Elves DS (формат 3)
// buffer   — выходной буфер (может быть nullptr для запроса размера)
// capacity — размер буфера
//
// Возвращает размер скомпилированного BSP в байтах, или -1 при ошибке.
int OER_CompileMapBSP(const char* proc, const char* source, bool oe2, bool ds,
                      void* buffer, int capacity);

#endif
