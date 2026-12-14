#pragma once

#include <array>
#include <cstdint>
#include <string>
#include <string_view>

namespace oeedit {
enum class Game;

struct J2meWeaponStats {
    int damageMin{},damageMax{};
    int rangeMin{},rangeMax{};
    int accuracy{},ammoType{},ammoCost{},armorScale{},attackCount{},attackDelay{};
};

using J2meWeaponRecord = std::array<std::uint8_t,10>;
J2meWeaponStats DecodeJ2meWeaponRecord(const J2meWeaponRecord& record);
J2meWeaponRecord EncodeJ2meWeaponRecord(Game game,const J2meWeaponStats& stats);

std::string_view J2meWeaponName(Game game,unsigned slot);
int J2meWeaponVariants(Game game,unsigned slot);
J2meWeaponStats ReadJ2meWeapon(std::string_view tables,Game game,unsigned slot,unsigned variant=0);
std::string WriteJ2meWeapon(std::string_view tables,Game game,unsigned slot,unsigned variant,
                           const J2meWeaponStats& stats);
}
