#include <windows.h>
#include "host.h"

extern "C" int OE_OpenEditorV1(const oeToolsHost_t* host);
extern "C" void OE_SetInstance(HINSTANCE module);

int WINAPI WinMain(HINSTANCE instance, HINSTANCE, LPSTR, int) {
    InitHost(SourceKind::None, nullptr, {}, {}, {});
    OE_SetInstance(instance);
    const int result = OE_OpenEditorV1(&g_host);
    ShutdownHost();
    return result ? 0 : 1;
}
