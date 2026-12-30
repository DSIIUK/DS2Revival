#pragma once
#include "../common/plugin.h"

namespace bw {
const char* SetupInstallPaths(const ds2::Ini& ini, const ds2::Plugin& plugin);
void SetupBrokenWorldLauncher(const ds2::Ini& ini);
void PrepareBrokenWorld();   // before Broken World starts: old copies of the plugins in its folder are put away
}  // namespace bw
