#pragma once
#include "../common/plugin.h"

namespace fixes {
inline DWORD Rel32Target(DWORD callAt) { return callAt + 5 + *reinterpret_cast<const LONG*>(callAt + 1); }
}  // namespace fixes
