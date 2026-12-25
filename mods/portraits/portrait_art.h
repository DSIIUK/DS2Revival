#pragma once
#include <cstdint>

namespace widescreen::fixed {
// The regenerated picture of a recognised portrait (`name` from Identify) out of the installed HD pack: 256-square straight ARGB, no gaps
// between rows. False = there is none, or the file is not one of ours: the caller draws the game's own picture enlarged.
bool LoadArt(const char* name, uint32_t* dst);
}
