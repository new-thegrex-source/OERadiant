#pragma once

#include "J2meWeapons.h"

#include <map>
#include <vector>

namespace oeedit {
constexpr unsigned FirstExtraJ2meWeapon=11;
constexpr unsigned ExtraJ2meWeaponCount=4;

struct ExtraJ2meWeapon {
    std::string name;
    unsigned base{};
    J2meWeaponStats stats;
};
using J2meWeaponExpansion=std::array<ExtraJ2meWeapon,ExtraJ2meWeaponCount>;

struct J2meWeaponPickup {
    unsigned map{},sprite{};
};
using J2meWeaponPickups=std::array<J2meWeaponPickup,ExtraJ2meWeaponCount>;
inline constexpr char J2meWeaponPickupEntry[]="oe-weapon-pickups.bin";

bool SupportsJ2meWeaponExpansion();
J2meWeaponExpansion ReadJ2meWeaponExpansion(std::string_view tables);
J2meWeaponPickups ReadJ2meWeaponPickups();
std::vector<uint8_t> EncodeJ2meWeaponPickups(const J2meWeaponPickups& pickups);
void PrepareJ2meWeaponExpansion(const J2meWeaponExpansion& weapons,
    std::map<std::string,std::vector<uint8_t>>& replacements,
    std::map<std::string,std::vector<uint8_t>>& additions);
}
