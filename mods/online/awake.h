// The game goes on while its window is not the active one, as long as the player is in the MMO (awake.cpp).
#pragma once
#include "../common/plugin.h"
#include <d3d9.h>

namespace awake {

bool Install();                          // at start. False: the places in the game were not found; it stops in the background, as ever
void Keep(bool world, bool menus);       // in the world of the MMO; in the menus on the way there. Several times per frame, also while nothing is drawn
void Drawn(IDirect3DDevice9* dev);       // at every Present
bool Idle();                             // the game runs in the background without a picture: the MMO must be moved on by somebody else than Present

}  // namespace awake
