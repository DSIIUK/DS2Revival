//   PortraitFix=1 (default; 0 = the game's own): black HUD portraits in multiplayer above 1280 pixels wide. The game makes
//     a hero's HUD portrait in the world by drawing the head into the back buffer at the screen centre and grabbing 64x64
//     pixels at (0.475 x width, 0.4617 x height) - exact at 800x600 - with hand-made corrections for 640x480, 1024x768
//     and 1280x1024 only (Steam 0x4f2adc..0x4f2be6, GoActor portrait generator). Elsewhere the grab misses the head
//     (at 1920x1080 it holds the face 28 px right and 18 px low of where it belongs; the HUD then shows only the black
//     around it). The head stays at the centre plus a fixed offset, so for any other size the grab is moved to
//     (width/2 - 20, height/2 - 23), which is what the 800x600 numbers mean. Single-player Continue can also call
//     the generator in the world (Steam 0x4f25bb, Greilyn).
//     Broken World (2.2 exe) has a different generator (0x50089d): one grab of 256x256 pixels at the screen centre, and a draw
//     of the head whose scale is 2 - shellWidth/1024, right only at 1024x768 (portrait_bw.cpp: the width reads as 768/height
//     scaled for the draw, so the head is the 1024x768 picture at any size, single player and multiplayer).
#include "../../common/patch.h"
#include <cstdlib>
#include <cstring>

namespace {

// ---- HUD portrait grab ----------------------------------------------------------------------------------
// At 0x4f2be6 the grab rectangle (int left, top, right, bottom at [ebp-0x6c]) is final: "sub eax,[ebp-0x6c]; push eax;
// call <size check>" follows. A stub calls FixPortraitRect(rect) first, then runs those three instructions itself.
DWORD g_screenPtrAddr = 0;   // address of the pointer to the renderer's screen rectangle (+0xac/+0xb0 left/top, +0xb4/+0xb8 right/bottom)
bool g_portraitLogged = false;

void __cdecl FixPortraitRect(int* r) {
    const BYTE* screen = *reinterpret_cast<const BYTE* const*>(g_screenPtrAddr);
    if (!screen) return;
    int w = *reinterpret_cast<const int*>(screen + 0xb4) - *reinterpret_cast<const int*>(screen + 0xac);
    int h = *reinterpret_cast<const int*>(screen + 0xb8) - *reinterpret_cast<const int*>(screen + 0xb0);
    // the sizes the game corrects by hand (and 800x600, where the proportional formula is exact): leave them alone
    if ((w == 640 && h == 480) || (w == 800 && h == 600) || (w == 1024 && h == 768) || (w == 1280 && h == 1024)) return;
    r[0] = w / 2 - 20;
    r[1] = h / 2 - 23;
    r[2] = r[0] + 64;
    r[3] = r[1] + 64;
    if (!g_portraitLogged) {
        g_portraitLogged = true;
        ds2::log().Detail("graphics: HUD portrait grab for %dx%d moved to %d,%d", w, h, r[0], r[1]);
    }
}

}  // namespace

namespace gfx::tweaks {

bool InstallPortraitFix() {
    DWORD site = ds2::FindUnique("2B 45 94 50 E8 ?? ?? ?? ?? 85 C0 59 0F 84 ?? ?? ?? ?? 2B 7D 98 57 E8");
    DWORD screen = ds2::FindUnique("8B 35 ?? ?? ?? ?? 8B 86 B4 00 00 00 2B 86 AC 00 00 00 89 45 8C DB 45 8C D8 0D");
    if (!site || !screen) {
        ds2::log().Write("SKIP graphics: HUD portrait fix - grab code not found");
        return false;
    }
    g_screenPtrAddr = *reinterpret_cast<const DWORD*>(screen + 2);
    const DWORD sizeCheck = site + 9 + *reinterpret_cast<const LONG*>(site + 5);   // target of the call at site+4
    BYTE expect[9];
    std::memcpy(expect, reinterpret_cast<void*>(site), sizeof(expect));
    BYTE* stub = static_cast<BYTE*>(VirtualAlloc(nullptr, 64, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE));
    if (!stub) return false;
    BYTE* c = stub;
    auto rel = [&](DWORD target, BYTE* at) { return static_cast<LONG>(target - (reinterpret_cast<DWORD>(at) + 4)); };
    *c++ = 0x60;                                   // pushad
    *c++ = 0x8D; *c++ = 0x45; *c++ = 0x94;         // lea eax,[ebp-0x6c]
    *c++ = 0x50;                                   // push eax
    *c++ = 0xE8; { LONG v = rel(reinterpret_cast<DWORD>(&FixPortraitRect), c); std::memcpy(c, &v, 4); c += 4; }
    *c++ = 0x83; *c++ = 0xC4; *c++ = 0x04;         // add esp,4
    *c++ = 0x61;                                   // popad
    *c++ = 0x8B; *c++ = 0x45; *c++ = 0x9C;         // mov eax,[ebp-0x64]
    *c++ = 0x8B; *c++ = 0x7D; *c++ = 0xA0;         // mov edi,[ebp-0x60]
    *c++ = 0x2B; *c++ = 0x45; *c++ = 0x94;         // sub eax,[ebp-0x6c]
    *c++ = 0x50;                                   // push eax
    *c++ = 0xE8; { LONG v = rel(sizeCheck, c); std::memcpy(c, &v, 4); c += 4; }
    *c++ = 0xE9; { LONG v = rel(site + 9, c); std::memcpy(c, &v, 4); c += 4; }
    BYTE patch[9];
    std::memset(patch, 0x90, sizeof(patch));
    patch[0] = 0xE9;
    LONG jmp = rel(reinterpret_cast<DWORD>(stub), patch + 1);
    jmp = static_cast<LONG>(reinterpret_cast<DWORD>(stub) - (site + 5));
    std::memcpy(patch + 1, &jmp, 4);
    return ds2::PatchBytes(site, expect, patch, sizeof(patch), "graphics: HUD portrait grab at any resolution (PortraitFix)");
}

}  // namespace gfx::tweaks
