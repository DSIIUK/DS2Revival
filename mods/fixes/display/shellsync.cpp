// [Display] Mode=window: keep the UI shell the size of the screen (DS2Widescreen).
//
// In the game's own windowed mode the interface is laid out for the window size the game reads when it enters the world. Under
// Wine/Proton (reported on Linux/KDE, reproduced in the Linux test container with only DS2BrokenWorld and DS2Fixes loaded, i.e. the
// unmodified windowed game) that read still gives the front end's 1024x768 while the world's device and back buffer are the
// configured 1280x720: the UI shell stays 1024x768 (the HUD laid out for the old size, the bottom bar missing, the portrait head
// drawn for the wrong width, the pause menu without its labels, the party invisible). Fix: while the game's windowed world runs,
// the shell's size ([UIShell+0x78/+0x7c], the same in Steam v2.3 and Broken World) is compared with the back buffer once per
// frame at the hub's world-finished point; when they differ the game's own UIShell resize function (thiscall(width, height);
// Steam sub_73d500, BW sub_741e50, the one DS2Widescreen's HUD scale hooks in borderless mode) is called with the back
// buffer's size, which re-anchors every interface window. Nothing happens where they agree (Windows, borderless, exclusive).
#include "../../common/d3dhub.h"
#include "../../common/patch.h"
#include <d3d9.h>
#include <cstring>

namespace {

using Resize_t = void(__fastcall*)(void* shell, void* edx, int w, int h);
Resize_t g_resize = nullptr;
void* g_shell = nullptr;    // the UI shell, as last seen by its resize function
int g_lastW = 0, g_lastH = 0;   // the size we last forced, so a game that insists is not fought every frame
int g_forced = 0;

void __fastcall HookResize(void* shell, void* edx, int w, int h) {
    g_shell = shell;
    g_resize(shell, edx, w, h);
}

}  // namespace

namespace widescreen::shellsync {

bool Install() {
    DWORD at = ds2::FindUnique("55 8B EC 83 EC 0C 8B 55 0C 53 8B D9 8B 43 78 8B 4B 7C 57 89 45 F8 8B 45 08 52 89 4D FC 50 8B CB E8");
    if (!at) {
        ds2::log().Write("SKIP display: window-mode UI shell sync - the UI shell resize was not found");
        return false;
    }
    BYTE expect[6];
    std::memcpy(expect, reinterpret_cast<const void*>(at), 6);
    g_resize = static_cast<Resize_t>(ds2::Detour(at, expect, 6, reinterpret_cast<void*>(HookResize), "display: UI shell sync (window mode)"));
    return g_resize != nullptr;
}

void WorldFinished(IDirect3DDevice9* dev) {
    if (!g_resize || !g_shell || !dev) return;
    BYTE* shell = static_cast<BYTE*>(g_shell);
    IDirect3DSurface9* bb = nullptr;
    if (FAILED(dev->GetBackBuffer(0, 0, D3DBACKBUFFER_TYPE_MONO, &bb)) || !bb) return;
    D3DSURFACE_DESC d{};
    bb->GetDesc(&d);
    bb->Release();
    int w = static_cast<int>(d.Width), h = static_cast<int>(d.Height);
    int sw = *reinterpret_cast<int*>(shell + 0x78), sh = *reinterpret_cast<int*>(shell + 0x7c);
    if (w < 400 || h < 300 || (sw == w && sh == h)) return;
    if (w == g_lastW && h == g_lastH && g_forced >= 3) return;   // the game keeps putting its own size back: leave it
    ++g_forced;
    g_lastW = w;
    g_lastH = h;
    ds2::log().Write("display: window mode - the UI shell is %dx%d but the screen is %dx%d, resizing the interface to the screen (#%d)", sw, sh, w, h,
                     g_forced);
    g_resize(g_shell, nullptr, w, h);
}

}  // namespace widescreen::shellsync
