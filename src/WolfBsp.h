#pragma once

#include "J2meBsp.h"

namespace oeedit {
// XYZ use native world units (+Y south). Angles use 1024 units per turn and
// duration uses milliseconds. Editable order is X, Y, Z, pitch, yaw, roll.
struct WolfCameraKey {
    int16_t x{},y{},z{},pitch{},yaw{},roll{};
    uint16_t duration{};
    std::array<bool,6> editable{};
};
struct WolfCameraClip {
    int16_t samplePeriod{};
    std::vector<WolfCameraKey> keys;
};
using WolfCameraClips=std::vector<WolfCameraClip>;

bool IsWolfJ2meMap(std::string_view bytes);
std::string ImportWolfJ2meMap(std::string_view bytes, std::string_view stem);
WolfCameraClips ReadWolfJ2meCameras(std::string_view bytes);
std::string CompileWolfJ2meMap(std::string_view original,const Scene& scene,
    const J2meCollisionOverrides& overrides={}, const WolfCameraClips* cameras=nullptr);
J2meCollision ReadWolfJ2meCollision(std::string_view bytes);
J2meCollision PreviewWolfJ2meCollision(std::string_view original,const Scene& scene,
    const J2meCollisionOverrides& overrides={});
std::string AddWolfJ2meWall(std::string source,const Scene& scene,Vec3 first,Vec3 second,
    float low,float high,std::string_view material);
}
