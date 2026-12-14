#pragma once

#include <string>
#include <string_view>
#include <vector>

namespace oeedit {
struct WolfJ2meEvent {
    unsigned ordinal{},tile{},triggerBits{},bytecodeOffset{};
    bool disabled{};
};

std::vector<WolfJ2meEvent> ReadWolfJ2meEvents(std::string_view map);
std::string SetWolfJ2meEventEnabled(std::string_view map,unsigned ordinal,bool enabled);
std::string MoveWolfJ2meEventGroup(std::string_view map,unsigned ordinal,unsigned tile);
}
