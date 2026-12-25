// The Revival main-menu button and menu (menu.cpp). revivalui.cpp calls Init once from DllMain and OnFrame once per game frame.
#pragma once
#include "../common/plugin.h"

namespace revmenu {
bool Init(ds2::Plugin* plugin);   // false: an engine export is missing; nothing else is called then
int Apply(bool on);               // [RevivalUI] MainMenu while the game runs: 1 = applied, -1 = at the next start
void OnFrame();                   // from the game's main thread (the window procedure message revivalui.cpp posts per frame)
}  // namespace revmenu
