#pragma once

#include "EditorScene.h"
#include <array>
#include <bitset>
#include <cstdint>

namespace oeedit {
enum class Game;
using J2meMapChunks = std::vector<std::vector<uint8_t>>;
using J2meWallOverrides = std::vector<std::array<uint8_t,2>>;
constexpr unsigned J2meSpriteTwoSided=0x200;
constexpr int J2meCollisionSide=32, J2meCollisionTileSize=64;
enum class J2meCollisionOverride : uint8_t { Automatic, Walkable, Blocked };
using J2meCollision=std::bitset<J2meCollisionSide*J2meCollisionSide>;
using J2meCollisionOverrides=std::array<J2meCollisionOverride,J2meCollisionSide*J2meCollisionSide>;

std::string ImportJ2meBsp(std::string_view bsp, std::string_view stem);
std::string ImportJ2meBsp(const J2meMapChunks& chunks, std::string_view stem, std::string_view flatIds={},
                          const J2meWallOverrides& walls={});
std::string AddJ2meWallLine(std::string source,const Scene& scene,Vec3 first,Vec3 second,std::string_view material);
bool CanAddJ2meDoor(const J2meMapChunks& chunks);
std::string AddJ2meDoor(std::string source,const Scene& scene,const J2meMapChunks& chunks,Vec3 position,bool alongY);
std::vector<PlacedObject> ReadJ2mePlacedObjects(const J2meMapChunks& chunks);
unsigned AppendJ2meWeaponSprite(J2meMapChunks& chunks,unsigned x,unsigned y);
int J2meWallSpriteAngle(Game game, unsigned flags);
unsigned J2meWallSpriteFlags(Game game, int angle);

J2meCollision ReadJ2meCollision(const J2meMapChunks& chunks);
J2meCollision PreviewJ2meCollision(const J2meMapChunks& chunks,const Scene& scene,std::string_view flatIds,
                                    const J2meCollisionOverrides& overrides={},
                                    const J2meWallOverrides& walls={},bool allowExtendedWalls=false);
void ReconcileJ2meWorldRevision(J2meMapChunks& next,const J2meMapChunks& previouslySaved);
std::string CompileJ2meGeometry(std::string_view original, const Scene& scene);
J2meMapChunks CompileJ2meGeometry(const J2meMapChunks& original,const Scene& scene,std::string_view flatIds={},
                                 const J2meCollisionOverrides& overrides={},
                                 const J2meWallOverrides& originalWalls={},
                                 J2meWallOverrides* extendedWalls=nullptr);
}
