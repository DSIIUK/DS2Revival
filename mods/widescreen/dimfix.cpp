// The dim behind the pause menu and the defeat menu covers the whole screen (DS2Widescreen).
//
// The interfaces that darken the world are windows with a fixed rectangle in their gas files: Broken World's multiplayer pause menu
// (in_game_menu.gas, window_bk_overlay: rect 0,0,1311,983, normalize_resize) and defeat menu (defeat_background: 800x600), Steam's
// teleport and defeat menus (defeat_background: 3051x2286 / 3054x2288, stretch_x / stretch_y). A fixed rectangle only covers screens up to
// its size: at 1920x1080 and beyond the dim stopped at x = 1311, y = 983 (report v1.5.1, a 1920x1080 screenshot) and the rest of the world
// stayed bright. Because of normalize_resize the window keeps its rectangle as fractions of the UI shell, so the HUD scale (a smaller
// shell) shrinks it again: at 3440x1440 with HudScale=2 the dim was 655x491 layout pixels.
//
// Fix, once per activation: the game's UIShell::ActivateInterface (the 3-argument implementation, exported; the 2-argument export only
// pushes 0.0f and calls it) is detoured. When it returns true for one of the interfaces below (the name is a path,
// "ui:interfaces:multiplayer:in_game_menu"; the game activates every in-world interface once when the world loads, and the pause menu
// is shown later without another activation), the dim window is looked up with UIShell::FindUIWindow and, if it is smaller than the UI
// shell, given the shell's size by the game's own UIWindow::SetRect (virtual slot 16 of the window; left, right, top, bottom, normalise).
// With normalise on the window keeps the new size as fractions of the shell (more than 1): the activation comes before the HUD scale
// shrinks the shell at the first world frame, and the shrunk shell, a window change or the HUD scale's own resize test all keep the dim
// covering the screen (checked in game: docs/roadmap/bug-fixes.md R31). The
// window's position, the menu's own windows and the mouse hit-testing are not touched; nothing runs per frame and nothing hooks
// Direct3D. The game's functions are found by their exported, decorated names (the exe exports them in both versions); the
// detour's prologue bytes are the same in Steam v2.3 (0x748340) and Broken World (0x74d860).
#include "../common/patch.h"
#include <cstring>

namespace {

using Find_t = void*(__fastcall*)(void* shell, void* edx, const char* windowName, const char* interfaceName);
using Size_t = int(__fastcall*)(void* self, void* edx);
using SetRect_t = void(__fastcall*)(void* window, void* edx, int left, int right, int top, int bottom, bool normalise);
using Activate_t = bool(__fastcall*)(void* shell, void* edx, const void* name, bool flag, float seconds);

Find_t g_find = nullptr;
Size_t g_screenW = nullptr, g_screenH = nullptr, g_width = nullptr, g_height = nullptr;
Activate_t g_activate = nullptr;

struct Target {
    const char* interfaceName;
    const char* windowName;
    int fixed;   // how often the window was enlarged (logged the first times)
};
Target g_targets[] = {
    {"in_game_menu", "window_bk_overlay", 0},   // Broken World: multiplayer pause menu
    {"defeat_menu", "defeat_background", 0},    // Broken World 800x600, Steam 3054x2288
    {"teleport", "defeat_background", 0},       // Steam 3051x2286 (the teleporter's dim)
    {"mp_messagebox", "window_bk_overlay", 0},  // Broken World 1024x768
};

template <class T>
T Export(const char* name) {
    return reinterpret_cast<T>(GetProcAddress(GetModuleHandleA(nullptr), name));
}

void Fix(void* shell, Target& t) {
    void* win = g_find(shell, nullptr, t.windowName, t.interfaceName);
    if (!win) return;
    const int sw = g_screenW(shell, nullptr), sh = g_screenH(shell, nullptr);
    const int w = g_width(win, nullptr), h = g_height(win, nullptr);
    if (sw < 400 || sh < 300 || (w >= sw && h >= sh)) return;
    (*static_cast<SetRect_t**>(win))[16](win, nullptr, 0, sw + 1, 0, sh + 1, true);
    if (++t.fixed <= 3)
        ds2::log().Write("display: dim of %s/%s was %dx%d on a %dx%d interface, enlarged to the whole interface (#%d)", t.interfaceName, t.windowName, w, h, sw, sh,
                         t.fixed);
}

// UIShell::ActivateInterface(const gpbstring& name, bool, float): a gpbstring's first member points at its characters.
bool __fastcall HookActivate(void* shell, void* edx, const void* name, bool flag, float seconds) {
    const bool shown = g_activate(shell, edx, name, flag, seconds);
    if (shown && name) {
        const char* s = *static_cast<const char* const*>(name);   // "ui:interfaces:multiplayer:in_game_menu": the interface's own name is the last part
        const char* colon = s ? std::strrchr(s, ':') : nullptr;
        if (s) {
            const char* own = colon ? colon + 1 : s;
            for (Target& t : g_targets)
                if (std::strcmp(own, t.interfaceName) == 0) Fix(shell, t);
        }
    }
    return shown;
}

}  // namespace

namespace widescreen::dimfix {

bool Install() {
    if (GetEnvironmentVariableA("DS2_NODIMFIX", nullptr, 0)) return false;   // test only: the unfixed game, for before / after pictures
    g_find = Export<Find_t>("?FindUIWindow@UIShell@@QAEPAVUIWindow@@PBD0@Z");
    g_screenW = Export<Size_t>("?GetScreenWidth@UIShell@@QBEHXZ");
    g_screenH = Export<Size_t>("?GetScreenHeight@UIShell@@QBEHXZ");
    g_width = Export<Size_t>("?GetWidth@UIWindow@@QBEHXZ");
    g_height = Export<Size_t>("?GetHeight@UIWindow@@QBEHXZ");
    const DWORD at = reinterpret_cast<DWORD>(Export<void*>("?ActivateInterface@UIShell@@QAE_NABV?$gpbstring@D@@_NM@Z"));
    if (!g_find || !g_screenW || !g_screenH || !g_width || !g_height || !at) {
        ds2::log().Write("SKIP display: full-screen dim - the game's UI shell functions are not exported");
        return false;
    }
    // push ebp; mov ebp, esp; sub esp, 8; push esi; mov esi, [ebp+8]  (Steam v2.3 0x748340 and Broken World 0x74d860: the same ten bytes)
    static const BYTE expect[10] = {0x55, 0x8B, 0xEC, 0x83, 0xEC, 0x08, 0x56, 0x8B, 0x75, 0x08};
    g_activate = reinterpret_cast<Activate_t>(ds2::DetourOrChain(at, expect, sizeof(expect), reinterpret_cast<void*>(HookActivate),
                                                                 "display: full-screen dim (UIShell::ActivateInterface)"));
    return g_activate != nullptr;
}

}  // namespace widescreen::dimfix
