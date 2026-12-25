// Private cache interchange between DS2ModLoader and DS2Graphics. All values little-endian.
// Identify actual level-zero texels, independent of actor, mesh, draw count and D3D row padding.
#pragma once
#include <cstdint>
#include <cstring>

namespace hd {
struct Surface {
    uint32_t version = 2, width = 0, height = 0, bgra = 0;
    uint32_t a = 2166136261u, b = 5381;
    uint32_t mapWidth = 0, mapHeight = 0;
    uint32_t emitWidth = 0, emitHeight = 0;   // optional second RGBA8 chain, linear RGB

    void Identify(const uint8_t* src, uint32_t pitch) {
        const uint32_t rows = bgra ? height : (height + 3) / 4;
        const uint32_t bytes = bgra ? width * 4 : ((width + 3) / 4) * 16;
        for (uint32_t y = 0; y < rows; ++y) {
            for (uint32_t x = 0; x < bytes; x += 4) {
                uint32_t v;
                std::memcpy(&v, src + y * pitch + x, 4);
                a = (a ^ v) * 16777619u;
                b = (b * 33u) ^ (v + a);
            }
        }
    }
};
static_assert(sizeof(Surface) == 40);
}  // namespace hd
