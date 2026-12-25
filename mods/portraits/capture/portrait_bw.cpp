// [Graphics] PortraitFix in Broken World: the HUD portrait's head is drawn at the right size on a screen wider than 1024 px.
//
// Broken World's 2.2 portrait generator (0x50089d; Steam's sub_4f25bb is a different, rewritten function and keeps its own fix in
// portrait_steam.cpp) draws the hero's head into the back buffer with the Go draw function at 0x444559 and then grabs a 256x256 rectangle
// around the screen centre (the rectangle: ui:config:character_camera portrait_rect_* of the 1024x768 layout, moved by half the
// difference between the UI shell's size [UIShell+0x78/+0x7c] and 1024x768). The draw function scales the camera offsets and the
// render scale by f = 2 - shellWidth/1024: exactly 1 at 1024 (the size the numbers were made for), 0.75 at 1280, 0.125 at 1920 (the
// head is a speck in the frame) and NEGATIVE from 2048 on (the camera flips: the head is drawn upside-up and far off the grab, the
// HUD frame shows a dark, garbled picture). Measured in a single-player Broken World at 1024x768, 1280x720, 1920x1080, 2560x1440
// and 3440x1440 (docs/handoff/bw-portrait.md).
//
// The head is drawn about 1.875x larger at 1440 px height than at 768 (the projection follows the screen height: measured head width
// 97 px at 1024x768, 140 at 1920x1080, about 186 at 2560x1440 = 768 / height), so f only has to be 768 / screenHeight to give the
// 1024x768 picture again at any size. The fix: while the head is drawn, [UIShell+0x78] reads 1024 * (2 - 768 / screenHeight)
// (screenHeight = the renderer's screen rectangle, not the HudScale-scaled shell). The call to the draw function (the one with the
// 13-dword camera parameter block pushed in front of it) goes through a stub that sets the width, calls the game's function and puts
// the width back; nothing else sees the changed value. The grab rectangle is computed after the call from the real shell width, so
// it still lands on the screen centre, where the head is drawn; DS2Widescreen's own site (the grab call, mods/portraits/portrait.cpp)
// adds the part a scaled HUD (HudScale) needs and works unchanged with this one: different patch sites, no shared bytes.
#include "../../common/patch.h"
#include <cstring>

namespace {

DWORD g_shellPtrAddr = 0;    // address of the pointer to the UI shell (+0x78 width, +0x7c height)
DWORD g_screenPtrAddr = 0;   // address of the pointer to the renderer's screen rectangle (+0xac/+0xb0 left/top, +0xb4/+0xb8 right/bottom)
DWORD g_return = 0;          // the generator's return address while the stub runs (the draw is not re-entered)
int g_savedWidth = 0;
bool g_overridden = false;

constexpr int kDesignWidth = 1024, kDesignHeight = 768;   // the layout the portrait numbers were made for

void __cdecl EnterHeadDraw() {
    g_overridden = false;
    const BYTE* screen = *reinterpret_cast<const BYTE* const*>(g_screenPtrAddr);
    BYTE* shell = *reinterpret_cast<BYTE* const*>(g_shellPtrAddr);
    if (!screen || !shell) return;
    int w = *reinterpret_cast<const int*>(screen + 0xb4) - *reinterpret_cast<const int*>(screen + 0xac);
    int h = *reinterpret_cast<const int*>(screen + 0xb8) - *reinterpret_cast<const int*>(screen + 0xb0);
    int sw = *reinterpret_cast<int*>(shell + 0x78);
    // f = 2 - width/1024 must be 768 / height: the game's own formula only does that at 1024x768 and for 4:3 / 5:4 up to 1280x1024
    if (w <= kDesignWidth || h < 400) return;
    int fixed = static_cast<int>(kDesignWidth * (2.0 - static_cast<double>(kDesignHeight) / h) + 0.5);
    if (sw == fixed) return;
    g_savedWidth = sw;
    *reinterpret_cast<int*>(shell + 0x78) = fixed;
    g_overridden = true;
    static bool logged = false;
    if (!logged) {
        logged = true;
        ds2::log().Detail("portrait: HUD portrait head drawn as for an interface width of %d instead of %d (screen %dx%d)", fixed, sw, w, h);
    }
}

void __cdecl LeaveHeadDraw() {
    if (!g_overridden) return;
    g_overridden = false;
    BYTE* shell = *reinterpret_cast<BYTE* const*>(g_shellPtrAddr);
    if (shell) *reinterpret_cast<int*>(shell + 0x78) = g_savedWidth;
}

}  // namespace

namespace gfx::tweaks {

bool InstallPortraitFixBw() {
    // "mov eax,[ebp-0x5c]; sub esp,0x34; push 13; pop ecx; mov edi,esp; push [eax+0x68]; lea esi,[ebp-0xcc]; rep movsd; call <head draw>"
    DWORD block = ds2::FindUnique("83 EC 34 6A 0D 59 8B FC FF 70 68 8D B5 34 FF FF FF F3 A5 E8 ?? ?? ?? ??");
    DWORD shell = ds2::FindUnique("A1 ?? ?? ?? ?? 8B 70 78 53 68 ?? ?? ?? ?? 8D 4D 94 E8");
    DWORD screen = ds2::FindUnique("8B 0D ?? ?? ?? ?? 8B D0 8B 81 B4 00 00 00 2B 42 68 2B 81 AC 00 00 00");
    if (!block || !shell || !screen) {
        ds2::log().Write("SKIP graphics: HUD portrait fix (Broken World) - head draw not found");
        return false;
    }
    g_shellPtrAddr = *reinterpret_cast<const DWORD*>(shell + 1);
    g_screenPtrAddr = *reinterpret_cast<const DWORD*>(screen + 2);
    const DWORD call = block + 19;
    const DWORD draw = call + 5 + *reinterpret_cast<const LONG*>(call + 1);
    BYTE* stub = static_cast<BYTE*>(VirtualAlloc(nullptr, 64, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE));
    if (!stub) return false;
    BYTE* c = stub;
    auto put32 = [&](DWORD v) { std::memcpy(c, &v, 4); c += 4; };
    auto rel = [&](DWORD target) { return target - (reinterpret_cast<DWORD>(c) + 4); };
    // The stub replaces the call: the generator's return address is on top of the stack, the draw's arguments above it.
    *c++ = 0x5A;                                                    // pop edx (the return address)
    *c++ = 0x89; *c++ = 0x15; put32(reinterpret_cast<DWORD>(&g_return));   // mov [g_return],edx
    *c++ = 0xE8; put32(rel(reinterpret_cast<DWORD>(&EnterHeadDraw)));      // call EnterHeadDraw
    *c++ = 0xE8; put32(rel(draw));                                         // call <head draw> (cdecl: the generator pops the arguments)
    *c++ = 0x50;                                                    // push eax
    *c++ = 0xE8; put32(rel(reinterpret_cast<DWORD>(&LeaveHeadDraw)));      // call LeaveHeadDraw
    *c++ = 0x58;                                                    // pop eax
    *c++ = 0xFF; *c++ = 0x25; put32(reinterpret_cast<DWORD>(&g_return));   // jmp [g_return]
    return ds2::RedirectCall(call, draw, reinterpret_cast<DWORD>(stub), "graphics: HUD portrait head drawn at any resolution (PortraitFix, Broken World)");
}

}  // namespace gfx::tweaks
