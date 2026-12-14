#pragma once

#include <cstdint>
#include <filesystem>
#include <map>
#include <string>
#include <vector>

namespace oeedit {

struct J2meModChanges {
    std::map<std::string,std::vector<std::uint8_t>> replacements;
    std::map<std::string,std::vector<std::uint8_t>> additions;
};

std::vector<std::uint8_t> ReadJ2meModFile(const std::filesystem::path& path);
void ExportJ2meMod(const std::vector<std::uint8_t>& original,
                   const std::vector<std::uint8_t>& modified,
                   const std::filesystem::path& output);
J2meModChanges ReadJ2meMod(const std::vector<std::uint8_t>& original,
                          const std::filesystem::path& mod);

}
