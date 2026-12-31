// In a multiplayer game nobody but the host can pause, and the keys for the speed of the game do nothing. The game asks "is this a multiplayer game?" for that, and the MMO's world
// is a single player one: the space bar stopped the monsters for as long as one liked, also those of an event that others were fighting just then, and Ctrl and = made everything
// a fifth faster (Ctrl and - down to a fifth of the speed). So here both are as in company: the world goes on, also behind the game's menu.
//
// One pause stays: a hint of the Adventurer's Handbook. It opens by itself, over whatever the player is doing, and each of them only once.
#include "fair.h"
#include "chat.h"
#include "engine.h"
#include "mmo.h"
#include "../common/patch.h"

namespace fair {
namespace {

// MohawkGame::RSUserPause(bool, const PlayerId_*): the request; UIMenuManager::GuiPause(bool), right after it: the button, and the word over the picture.
constexpr BYTE kStart[] = {0x55, 0x8B, 0xEC, 0x83, 0xEC, 0x18}, kShowPauseStart[] = {0x55, 0x8B, 0xEC, 0x83, 0xEC, 0x24};
void(__thiscall* g_pause)(void* game, bool on, const void* player);
void(__thiscall* g_showPause)(void* menus, bool on);
void(__thiscall* g_speed)(void* options, float speed);                    // WorldOptions::RSSetGameSpeed: only the keys ask for it
void(__thiscall* g_setSpeed)(void* options, float speed);
float(__thiscall* g_getSpeed)(void* options);
void*(__cdecl* g_options)();
bool g_told;

bool Refused(bool on) { return on && mmo::InWorld() && !eng::InterfaceVisible("world_tip"); }

void __fastcall Pause(void* game, void*, bool on, const void* player) {
    if (!Refused(on)) { g_pause(game, on, player); return; }
    if (g_told) return;
    g_told = true;
    ds2::log().Write("mmo: the player wanted to pause");
    chat::Show("The online world does not pause. It goes on while a menu is open.", chat::kInfo);
}
void __fastcall ShowPause(void* menus, void*, bool on) { g_showPause(menus, on && !Refused(on)); }
void __fastcall Speed(void* options, void*, float speed) { if (!mmo::InWorld()) g_speed(options, speed); }

}  // namespace

bool Install() {
    g_setSpeed = eng::Export<decltype(g_setSpeed)>("?SetGameSpeed@WorldOptions@@QAEXM@Z");
    g_getSpeed = eng::Export<decltype(g_getSpeed)>("?GetGameSpeed@WorldOptions@@QAEMXZ");
    g_options = eng::Export<decltype(g_options)>("?FUBI_GetClassSingleton@WorldOptions@@CAPAV1@XZ");
    // Written out one by one, each with its address as a number: that is how tools/bwmap.py sees that Broken World's table needs the start of the function.
    g_pause = reinterpret_cast<decltype(g_pause)>(eng::Hook(0x42a089, kStart, sizeof(kStart), reinterpret_cast<void*>(Pause), "mmo: no pause"));
    g_showPause = reinterpret_cast<decltype(g_showPause)>(eng::Hook(0x494e04, kShowPauseStart, sizeof(kShowPauseStart), reinterpret_cast<void*>(ShowPause), "mmo: no pause shown"));
    g_speed = reinterpret_cast<decltype(g_speed)>(eng::Hook(0x810b3b, kStart, sizeof(kStart), reinterpret_cast<void*>(Speed), "mmo: one speed for all"));
    if (g_pause && g_showPause && g_speed) return true;
    ds2::log().Write("mmo: the pause or the speed of the game is not where it should be - off");
    return false;
}

void Entered() {                                                            // the speed that somebody had chosen in single player before
    void* const options = g_options && g_setSpeed && g_getSpeed ? g_options() : nullptr;
    if (!options || g_getSpeed(options) == 1.0f) return;
    ds2::log().Write("mmo: the speed of the game was %.1f", g_getSpeed(options));
    g_setSpeed(options, 1.0f);
}

}  // namespace fair
