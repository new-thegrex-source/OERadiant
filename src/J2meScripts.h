#pragma once

#include "EditorNative.h"
#include "J2meBsp.h"

namespace oeedit {
void AppendJ2meMapCommands(J2meMapChunks& chunks,const std::map<int,std::vector<NativeCommand>>& commands);
std::vector<std::string> J2meDialogueLocales(const J2meMapChunks& chunks,int slot);
NativeScripts ReadJ2meScripts(const J2meMapChunks& chunks,int slot,size_t locale=0);
std::map<std::string,std::vector<uint8_t>> WriteJ2meScripts(J2meMapChunks& chunks,int slot,
    const NativeScripts& edited,size_t locale=0);
size_t NewJ2meDialogue(NativeScripts& scripts,int tile,std::string text);
}
