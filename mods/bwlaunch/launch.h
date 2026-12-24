#pragma once
#include "../common/plugin.h"

namespace bw {
const char* SetupInstallPaths(const ds2::Ini& ini, const ds2::Plugin& plugin);
void SetupBrokenWorldLauncher(const ds2::Ini& ini);
}  // namespace bw
