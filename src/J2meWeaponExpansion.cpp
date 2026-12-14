#include "J2meWeaponExpansion.h"
#include "EditorWeaponsResource.h"
#include "NativeSprites.h"
#include "j2me_host.h"

#include <windows.h>
#include <bcrypt.h>
#include <algorithm>
#include <set>
#include <stdexcept>

namespace oeedit {
namespace {
using Bytes=std::vector<uint8_t>;
using Entries=std::map<std::string,Bytes>;
using Digest=std::array<uint8_t,32>;
constexpr char WeaponEntry[]="oe-weapons.bin";
constexpr size_t MaxClassSize=1024*1024;

struct Reader {
    std::string_view data;

    std::string_view Take(size_t length) {
        if (length>data.size()) throw std::runtime_error("Truncated J2ME weapon data.");
        const auto value=data.substr(0,length);
        data.remove_prefix(length);
        return value;
    }
    unsigned Byte() { return static_cast<uint8_t>(Take(1).front()); }
    uint32_t Word() {
        uint32_t result=0;
        for (unsigned i=0;i<4;++i) result|=uint32_t(Byte())<<(8*i);
        return result;
    }
    Digest Hash() {
        Digest result{};
        const auto bytes=Take(result.size());
        std::copy(bytes.begin(),bytes.end(),result.begin());
        return result;
    }
    void Magic(std::string_view expected) {
        if (Take(expected.size())!=expected) throw std::runtime_error("Unknown J2ME weapon data format.");
    }
    void Finish() const {
        if (!data.empty()) throw std::runtime_error("Unexpected data after the J2ME weapon table.");
    }
};

std::string_view View(const Bytes& bytes) {
    return {reinterpret_cast<const char*>(bytes.data()),bytes.size()};
}

Digest Sha256(const Bytes& bytes) {
    BCRYPT_ALG_HANDLE handle{};
    if (BCryptOpenAlgorithmProvider(&handle,BCRYPT_SHA256_ALGORITHM,nullptr,0)<0)
        throw std::runtime_error("Could not check the J2ME renderer fingerprint.");
    Digest result{};
    const auto status=BCryptHash(handle,nullptr,0,const_cast<PUCHAR>(bytes.data()),
        static_cast<ULONG>(bytes.size()),result.data(),static_cast<ULONG>(result.size()));
    BCryptCloseAlgorithmProvider(handle,0);
    if (status<0) throw std::runtime_error("Could not hash the J2ME renderer.");
    return result;
}

std::string_view RuntimePatch() {
    const auto executable=GetModuleHandleW(nullptr);
    const auto resource=FindResourceW(executable,MAKEINTRESOURCEW(ID_WEAPON_RUNTIME_DELTA),MAKEINTRESOURCEW(10));
    if (!resource) return {};
    const auto handle=LoadResource(executable,resource);
    const auto* data=handle ? static_cast<const char*>(LockResource(handle)) : nullptr;
    return data ? std::string_view(data,SizeofResource(executable,resource)) : std::string_view{};
}

bool Load(std::string_view entry,Bytes& bytes,size_t limit) {
    return J2meReadRawEntry(std::string(entry).c_str(),bytes,limit);
}

void StageEntry(const std::string& name,Bytes bytes,Entries& replacements,Entries& additions) {
    Bytes old;
    if (Load(name,old,MaxClassSize)) {
        if (old!=bytes) replacements.emplace(name,std::move(bytes));
    } else additions.emplace(name,std::move(bytes));
}

void ApplyRuntimePatch(Entries& replacements,Entries& additions) {
    Reader reader{RuntimePatch()};
    if (reader.data.empty()) throw std::runtime_error("This editor build has no OE2 v481 weapon expansion.");
    reader.Magic("OWD1");
    const auto count=reader.Byte();
    if (!count) throw std::runtime_error("The OE2 v481 runtime patch is empty.");

    std::set<std::string> names;
    for (unsigned i=0;i<count;++i) {
        const std::string name(reader.Take(reader.Byte()));
        const auto oldSize=reader.Word(),newSize=reader.Word(),deltaSize=reader.Word();
        const auto originalHash=reader.Hash(),patchedHash=reader.Hash();
        Reader delta{reader.Take(deltaSize)};
        if (name.size()<=6 || name.substr(name.size()-6)!=".class" ||
            name.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789.$_")!=name.npos ||
            !names.insert(name).second || oldSize>MaxClassSize || !newSize || newSize>MaxClassSize)
            throw std::runtime_error("Invalid class in the OE2 v481 runtime patch.");

        Bytes source;
        const bool present=Load(name,source,MaxClassSize);
        if (present && source.size()==newSize && Sha256(source)==patchedHash) continue;
        if (present!=bool(oldSize) || (present && (source.size()!=oldSize || Sha256(source)!=originalHash)))
            throw std::runtime_error("The weapon expansion requires the supported OE2 v481 bytecode ("+name+").");

        Bytes result;
        result.reserve(newSize);
        while (!delta.data.empty()) {
            const auto operation=delta.Byte();
            const auto length=delta.Word();
            if (!length || length>newSize-result.size()) throw std::runtime_error("Invalid OE2 v481 runtime delta length.");
            if (operation==0) {
                const auto offset=delta.Word();
                if (offset>source.size() || length>source.size()-offset)
                    throw std::runtime_error("Invalid OE2 v481 runtime delta offset.");
                result.insert(result.end(),source.begin()+offset,source.begin()+offset+length);
            } else if (operation==1) {
                const auto literal=delta.Take(length);
                result.insert(result.end(),literal.begin(),literal.end());
            } else throw std::runtime_error("Unknown OE2 v481 runtime delta instruction.");
        }
        if (result.size()!=newSize || Sha256(result)!=patchedHash)
            throw std::runtime_error("Could not verify the patched game class "+name+".");
        (present ? replacements : additions).emplace(name,std::move(result));
    }
    reader.Finish();
}

void CheckName(std::string_view name) {
    if (name.size()>31 || name.find_first_not_of(
        " ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_'.,!?")!=name.npos)
        throw std::runtime_error("Use up to 31 English letters, digits, spaces or basic punctuation in the weapon name.");
}

Bytes EncodeWeapons(const J2meWeaponExpansion& weapons) {
    Bytes bytes{'O','E','W','1'};
    for (const auto& weapon:weapons) {
        CheckName(weapon.name);
        if (weapon.base>=FirstExtraJ2meWeapon) throw std::runtime_error("Invalid base weapon.");
        const auto record=EncodeJ2meWeaponRecord(Game::OE2,weapon.stats);
        bytes.push_back(!weapon.name.empty());
        bytes.push_back(uint8_t(weapon.base));
        bytes.insert(bytes.end(),record.begin(),record.end());
        bytes.push_back(uint8_t(weapon.name.size()));
        bytes.insert(bytes.end(),weapon.name.begin(),weapon.name.end());
    }
    return bytes;
}
}

bool SupportsJ2meWeaponExpansion() {
    if (RuntimePatch().empty() || !J2meIsPackedArchive() || J2meIsOe1Archive()) return false;
    try {
        Entries replacements,additions;
        ApplyRuntimePatch(replacements,additions);
        return true;
    } catch (const std::runtime_error&) { return false; }
}

J2meWeaponExpansion ReadJ2meWeaponExpansion(std::string_view tables) {
    J2meWeaponExpansion weapons{};
    Bytes bytes;
    if (!Load(WeaponEntry,bytes,1024)) {
        for (auto& weapon:weapons) weapon.stats=ReadJ2meWeapon(tables,Game::OE2,0);
        return weapons;
    }
    Reader reader{View(bytes)};
    reader.Magic("OEW1");
    for (auto& weapon:weapons) {
        const auto enabled=reader.Byte();
        weapon.base=reader.Byte();
        J2meWeaponRecord record{};
        const auto encoded=reader.Take(record.size());
        std::copy(encoded.begin(),encoded.end(),record.begin());
        weapon.stats=DecodeJ2meWeaponRecord(record);
        weapon.name=reader.Take(reader.Byte());
        if (enabled>1 || bool(enabled)!=!weapon.name.empty() || weapon.base>=FirstExtraJ2meWeapon)
            throw std::runtime_error("Invalid OE2 v481 custom weapon record.");
        CheckName(weapon.name);
        EncodeJ2meWeaponRecord(Game::OE2,weapon.stats);
    }
    reader.Finish();
    return weapons;
}

J2meWeaponPickups ReadJ2meWeaponPickups() {
    J2meWeaponPickups result{};
    Bytes bytes;
    if (!Load(J2meWeaponPickupEntry,bytes,1024)) return result;
    Reader reader{View(bytes)};
    reader.Magic("OEP1");
    for (auto& pickup:result) {
        pickup.map=reader.Byte();
        pickup.sprite=reader.Byte();
        pickup.sprite|=reader.Byte()<<8;
    }
    reader.Finish();
    EncodeJ2meWeaponPickups(result);
    return result;
}

Bytes EncodeJ2meWeaponPickups(const J2meWeaponPickups& pickups) {
    Bytes bytes{'O','E','P','1'};
    std::set<std::pair<unsigned,unsigned>> taken;
    for (const auto& pickup:pickups) {
        if (pickup.map>7 || pickup.sprite>65535 || (!pickup.map && pickup.sprite) ||
            (pickup.map && !taken.emplace(pickup.map,pickup.sprite).second))
            throw std::runtime_error("Invalid or duplicate OE2 v481 weapon pickup binding.");
        bytes.push_back(uint8_t(pickup.map));
        bytes.push_back(uint8_t(pickup.sprite));
        bytes.push_back(uint8_t(pickup.sprite>>8));
    }
    return bytes;
}

void PrepareJ2meWeaponExpansion(const J2meWeaponExpansion& weapons,Entries& replacements,Entries& additions) {
    ApplyRuntimePatch(replacements,additions);
    StageEntry(WeaponEntry,EncodeWeapons(weapons),replacements,additions);
    StageEntry(J2meWeaponPickupEntry,EncodeJ2meWeaponPickups(ReadJ2meWeaponPickups()),replacements,additions);
}
}
