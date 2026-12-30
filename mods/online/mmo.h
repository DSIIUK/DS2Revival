// The way into the MMO and out of it (docs/mmo/design.md): the button under Multiplayer, the game's own GameSpy sign-in, the choice of the character, dropping in
// at the place where it was left, saving it back, and the way back to the menu. One state machine on the game's main thread (mmo.cpp).
#pragma once
#include "../common/plugin.h"

namespace mmo {

// From DllMain, or later when the player switches the MMO on in Options > Revival. False: something is missing, the log says what, and the MMO stays away.
// `settings` is the path of DS2Revival.ini: for Broken World the main game's, one folder above its own.
bool Install(HMODULE self, const ds2::Ini& ini, const char* settings);

// The button under Multiplayer: there from the next time the page is shown, or gone from it.
void Offer(bool on);

// In the world of the MMO right now: its ghosts, its chat and its events are on. False in single player, ordinary multiplayer and the menus.
bool Inside();                            // from the choice of a character until the main menu, whatever went wrong meanwhile
bool InWorld();

}  // namespace mmo
