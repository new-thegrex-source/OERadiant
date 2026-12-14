#include "J2meWeapons.h"
#include "NativeSprites.h"
#include <algorithm>
#include <array>
#include <optional>
#include <stdexcept>

namespace oeedit {
namespace {
constexpr size_t RecordSize=10;
constexpr unsigned SlotCount=11;
constexpr std::array<std::string_view,SlotCount> Oe1Names{
    "Wand","Sword","Flaming Sword","Vorpal Sword","Crossbow","Heavy Crossbow",
    "War Bow","Phoenix Eggs","Medusa Scroll","Dragon Breath","War Hammer"
};
constexpr std::array<std::string_view,SlotCount> Oe2Names{
    "Wand","Staff","Dagger","Poison Dagger","Bob","Fire Bow","Kinetic Bow",
    "Flame Sword","Shrink","Mold","Freeze"
};

unsigned Word(std::string_view data,size_t offset) {
    return static_cast<unsigned char>(data[offset]) | (unsigned(static_cast<unsigned char>(data[offset+1]))<<8);
}

std::optional<size_t> Table(std::string_view data,size_t header,unsigned index,size_t length) {
    if (data.size()<header || (index+1)*2>header) return std::nullopt;
    const auto start=header+Word(data,index*2);
    if (start>data.size() || data.size()-start<2 || Word(data,start)!=length) return std::nullopt;
    size_t end=data.size();
    for (size_t i=0;i<header;i+=2) {
        const auto candidate=header+Word(data,i);
        if (candidate>start) end=std::min(end,candidate);
    }
    if (end-start!=length+2) return std::nullopt;
    return start+2;
}

size_t WeaponOffset(std::string_view data,Game game,unsigned slot,unsigned variant) {
    if (variant>=static_cast<unsigned>(J2meWeaponVariants(game,slot)))
        throw std::runtime_error("Invalid J2ME weapon slot or wand variant.");
    if (game==Game::OE1) {
        for (const size_t header:{48u,44u}) {
            const auto weapons=Table(data,header,2,46*RecordSize);
            if (weapons) return *weapons+(slot==0 ? variant : slot+8)*RecordSize;
        }
    } else {
        const auto weapons=Table(data,42,2,34*RecordSize);
        const auto wand=Table(data,42,3,8*RecordSize);
        if (weapons && wand) return slot==0 ? *wand+variant*RecordSize : *weapons+slot*RecordSize;
    }
    throw std::runtime_error("This J2ME archive has an unsupported weapon table layout.");
}

void Validate(const J2meWeaponStats& stats,Game game) {
    if (stats.damageMin<0 || stats.damageMax>127 || stats.damageMin>stats.damageMax)
        throw std::runtime_error("Damage must be an ordered range between 0 and 127.");
    if (stats.rangeMin<0 || stats.rangeMax>15 || stats.rangeMin>stats.rangeMax)
        throw std::runtime_error("Distance must be an ordered range between 0 and 15 tiles.");
    if (stats.accuracy<0 || stats.accuracy>127 || stats.armorScale<0 || stats.armorScale>127)
        throw std::runtime_error("Accuracy and armor scaling must be between 0 and 127 percent.");
    const int ammoLimit=game==Game::OE1 ? 4 : 6;
    if (stats.ammoType<0 || stats.ammoType>ammoLimit)
        throw std::runtime_error(game==Game::OE1 ? "Ammo type must be between 0 and 4." :
                                                  "Ammo type must be between 0 and 6.");
    if (stats.ammoCost<0 || stats.ammoCost>99)
        throw std::runtime_error("Ammo cost must be between 0 and 99.");
    if (stats.attackCount<1 || stats.attackCount>127 || stats.attackDelay<0 || stats.attackDelay>127)
        throw std::runtime_error("Attack count must be 1 to 127 and delay must be 0 to 127.");
}
}

std::string_view J2meWeaponName(Game game,unsigned slot) {
    if (slot>=SlotCount) return {};
    if (game==Game::OE1) return Oe1Names[slot];
    if (game==Game::OE2) return Oe2Names[slot];
    return {};
}

int J2meWeaponVariants(Game game,unsigned slot) {
    if (J2meWeaponName(game,slot).empty()) return 0;
    if (slot!=0) return 1;
    return game==Game::OE1 ? 9 : 8;
}

J2meWeaponStats ReadJ2meWeapon(std::string_view tables,Game game,unsigned slot,unsigned variant) {
    const auto offset=WeaponOffset(tables,game,slot,variant);
    J2meWeaponRecord record{};
    std::copy_n(tables.begin()+offset,record.size(),record.begin());
    return DecodeJ2meWeaponRecord(record);
}

J2meWeaponStats DecodeJ2meWeaponRecord(const J2meWeaponRecord& record) {
    const auto read=[&](size_t field) {
        const int value=record[field];
        return value<128 ? value : value-256;
    };
    return {read(0),read(1),read(2),read(3),read(4),read(5),read(6),read(7),read(8),read(9)};
}

J2meWeaponRecord EncodeJ2meWeaponRecord(Game game,const J2meWeaponStats& stats) {
    Validate(stats,game);
    return {uint8_t(stats.damageMin),uint8_t(stats.damageMax),uint8_t(stats.rangeMin),uint8_t(stats.rangeMax),
        uint8_t(stats.accuracy),uint8_t(stats.ammoType),uint8_t(stats.ammoCost),uint8_t(stats.armorScale),
        uint8_t(stats.attackCount),uint8_t(stats.attackDelay)};
}

std::string WriteJ2meWeapon(std::string_view tables,Game game,unsigned slot,unsigned variant,
                           const J2meWeaponStats& stats) {
    const auto offset=WeaponOffset(tables,game,slot,variant);
    const auto fields=EncodeJ2meWeaponRecord(game,stats);
    std::string updated(tables);
    for (size_t i=0;i<fields.size();++i) updated[offset+i]=static_cast<char>(fields[i]);
    return updated;
}
}
