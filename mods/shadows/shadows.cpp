//   ShadowSize=game (default; or 512, 1024, 2048, 4096): the size of the shadow textures. The game takes it from
//     system_detail.gas (shadow_tex_size of the video-memory class closest to the card's, 256 on modern cards: soft,
//     blocky shadows). The device set-up (Steam 0x50e1b0 region, "best matching video mode record") copies the
//     record's shadow size into the renderer (+0x784) that the shadow code later reads; our stub puts the chosen
//     size in the register just before that store, so system_detail.gas stays untouched.
#include "../common/patch.h"
#include <cstdlib>
#include <cstring>

namespace {

// ---- shadow texture size ------------------------------------------------------------------------------
// "push eax; lea ecx,[edi+0x798]; mov [edi+0x784],edx; call ..." in the video-mode selection: edx = the chosen
// record's shadow_tex_size. The stub replaces edx when a size is configured, then runs the original two instructions.
DWORD g_shadowSize = 0;   // 0 = leave the game's value
DWORD g_shadowTramp = 0;  // the original lea + mov, then back

}  // namespace

namespace gfx::tweaks {

// The stub reads g_shadowSize at each video-mode selection, so a new size is used the next time the renderer is set up.
void SetShadowSize(const char* value) {
    DWORD size = static_cast<DWORD>(std::atoi(value));
    if (_stricmp(value, "game") != 0 && value[0] && (size < 64 || size > 4096 || (size & (size - 1)))) {
        ds2::log().Write("SKIP graphics: ShadowSize=%s is not a power of two from 64 to 4096", value);
        size = 0;
    }
    g_shadowSize = size;
    if (size) ds2::log().Write("graphics: shadow textures %lux%lu (ShadowSize)", size, size);
}

void InstallShadowSize() {
    DWORD site = ds2::FindUnique("50 8D 8F 98 07 00 00 89 97 84 07 00 00 E8 ?? ?? ?? ??");
    if (!site) {
        ds2::log().Write("SKIP graphics: shadow size - video mode selection not found");
        return;
    }
    // cmp dword ptr [g_shadowSize], 0 / je +6 / mov edx, [g_shadowSize] / jmp dword ptr [g_shadowTramp]
    BYTE code[24];
    BYTE* c = code;
    auto put32 = [&](DWORD v) { std::memcpy(c, &v, 4); c += 4; };
    *c++ = 0x83; *c++ = 0x3D; put32(reinterpret_cast<DWORD>(&g_shadowSize)); *c++ = 0x00;
    *c++ = 0x74; *c++ = 0x06;
    *c++ = 0x8B; *c++ = 0x15; put32(reinterpret_cast<DWORD>(&g_shadowSize));
    *c++ = 0xFF; *c++ = 0x25; put32(reinterpret_cast<DWORD>(&g_shadowTramp));
    void* stub = VirtualAlloc(nullptr, 64, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
    if (!stub) return;
    std::memcpy(stub, code, c - code);
    const BYTE expect[12] = {0x8D, 0x8F, 0x98, 0x07, 0x00, 0x00, 0x89, 0x97, 0x84, 0x07, 0x00, 0x00};
    void* tramp = ds2::Detour(site + 1, expect, sizeof(expect), stub, "graphics: shadow texture size (ShadowSize)");
    if (tramp) g_shadowTramp = reinterpret_cast<DWORD>(tramp);
}

}  // namespace gfx::tweaks
