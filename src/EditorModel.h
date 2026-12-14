#pragma once
#include "EditorScene.h"

namespace oeedit {
Scene ReadPreviewMD3(std::string_view bytes,bool useModelMaterials=false);
}
