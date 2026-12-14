#pragma once
#include "EditorScene.h"
#include "NativeSprites.h"

namespace oeedit {
std::string CompileProc(const Scene& scene);
std::string CompileBsp(const Scene& scene);
std::string CompileNativeObjects(const Scene& scene, Game game, std::string_view original);
bool MapHasAuthoredSprites(const Scene& scene);
Entity NativeSpriteKeys(const PlacedObject& object,const std::string& nativeMap);
std::string MaterializeMapSprites(std::string source,const Scene& scene,const std::string& nativeMap,
                                  const std::vector<PlacedObject>& nativeObjects);
}
