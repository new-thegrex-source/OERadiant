#pragma once

#include <cstddef>
#include <cstdint>
#include <map>
#include <string>
#include <vector>

namespace oeedit {

using WolfStringEdits=std::map<std::size_t,std::vector<std::string>>;

std::size_t WolfLanguageCount();
std::vector<std::string> ReadWolfMapStrings(int slot,std::size_t language);
std::map<std::string,std::vector<uint8_t>> EncodeWolfMapStrings(int slot,const WolfStringEdits& edits);

}
