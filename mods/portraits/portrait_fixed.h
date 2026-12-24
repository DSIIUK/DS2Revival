#pragma once
#include <cstdint>

namespace widescreen::fixed {
// 64-square BC3 level zero (pitch in bytes) to 256-square straight ARGB (stride in pixels).
const char* Identify(const uint8_t* data, int pitch);
bool Reconstruct(const uint8_t* data, int pitch, uint32_t* dst, int stride);
}
