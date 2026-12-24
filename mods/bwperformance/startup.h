#pragma once
#include "../common/plugin.h"

namespace bw {
void BindSlots(const ds2::Ini& ini, const char* baseDir);
void FastCpuid(const ds2::Ini& ini);
}  // namespace bw
