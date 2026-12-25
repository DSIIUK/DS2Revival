#pragma once
#include "../common/plugin.h"

namespace bw {
void RestoreMouse(const ds2::Ini& ini);
int ApplyLiveMouse(const char* value);   // [BrokenWorld] RestoreMouse changed while the game runs
}  // namespace bw
