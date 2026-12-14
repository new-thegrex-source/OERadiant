#pragma once

#include "EditorViewport.h"
#include "J2meTextures.h"

#include <map>
#include <string>
#include <string_view>

namespace oeedit {

std::map<std::string,Image> ReadWolfTextures(const oeToolsHost_t& host);
J2meTextureEdit EncodeWolfTexture(std::string_view material,const Image& source);

}
