#pragma once
#include "EditorScene.h"
#include "NativeSprites.h"
#include <cstdint>

namespace oeedit {
struct NativeCommand {
    uint8_t opcode{};
    uint32_t argument{}, flags{};
};
struct NativeEvent {
    int tile{};
    uint32_t descriptor{};
    std::vector<NativeCommand> commands;
};
struct NativeLine {
    Vec3 a,b;
    int texture{};
    uint32_t flags{};
};
struct NativeScripts {
    Game game=Game::OE1;
    std::vector<Sprite> sprites;
    std::vector<NativeLine> lines;
    std::vector<NativeEvent> events;
    std::vector<uint16_t> eventTiles;
    std::vector<NativeCommand> commandTable;
    std::vector<std::string> strings;
    size_t spriteOffset{},sectionBegin{},sectionEnd{};
    int floor{},ceiling{};
    int spawnTile=-1,spawnDir{};
};
struct LevelExit {
    int tile{},slot{};
    int sourceTile=-1,sourceSlot=-1;
};
NativeScripts ReadNativeScripts(Game game,std::string_view bytes);
Vec3 NativeMapOffset(std::string_view bytes);
int NativeTile(Vec3 point,Vec3 offset);
bool UpdateLevelExits(NativeScripts& scripts,const std::vector<LevelExit>& exits,bool preserveConditions);
Vec3 NativeSpriteOffset(Game game,unsigned flags);
int WallSpriteAngle(Game game,unsigned flags);
unsigned WallSpriteFlags(Game game,int angle);
std::string WriteNativeScripts(std::string_view original,const NativeScripts& edited);
std::string WriteEventPayload(const NativeScripts& edited);
bool HasCamera(const NativeEvent& event,Game game);
bool IsCameraKey(const NativeCommand& command,Game game);
std::string EventLabel(const NativeEvent& event,Game game);
}
