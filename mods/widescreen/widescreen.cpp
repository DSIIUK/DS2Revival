// DS2Widescreen.asi - Dungeon Siege II (Steam v2.3) and Broken World in a borderless window at the desktop
// resolution (ultrawide included), menus scaled to fit, and a failed device reset retried instead of ending
// the game (display.cpp), camera options (camera.cpp). Delete the .asi to turn it off.
#include "../common/plugin.h"

namespace widescreen {
void InstallDisplay(const ds2::Ini& ini);
void InstallCamera(const ds2::Ini& ini);
}

BOOL WINAPI DllMain(HMODULE self, DWORD reason, LPVOID) {
    if (reason != DLL_PROCESS_ATTACH) return TRUE;
    DisableThreadLibraryCalls(self);
    ds2::Plugin plugin;
    if (!ds2::StartPlugin(self, "DS2Widescreen", plugin)) return TRUE;
    widescreen::InstallDisplay(ds2::Ini(plugin.ini));
    widescreen::InstallCamera(ds2::Ini(plugin.ini));
    return TRUE;
}
