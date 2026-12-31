// The walking keys and the key of the camera behind the hero, taken from the messages of the game's window.
//
// While the feature is off every message goes to the game untouched. While it is on, a walking key that goes down when the world has the keyboard (panels.cpp) is
// ours until it comes up again: the game sees neither the press nor the repeats, the characters nor the release (its own use of W, A, S and D is turning the
// camera). A press the game did see stays the game's, release included, so no key can stay stuck in it. With Ctrl or Alt held the key is always the
// game's (Ctrl+S saves, Ctrl+D disbands).
#include "movement.h"
#include <cctype>
#include <cstdlib>
#include <cstring>

namespace widescreen::movement {
namespace {

struct Key {
    int vk = 0;           // the letter, or 0 when the key is found by its place on the keyboard
    int scan = 0;         // its place (scan code; + 0x100 = the extended keys)
    bool held = false;    // pressed for walking
    bool ours = false;    // the press was kept from the game: everything of it is, until the release
    int pressed = 0;      // the virtual key of that press
    DWORD upSince = 0;    // Windows says it is up, but no release arrived
};
Key g_key[4];
bool g_want = false, g_test[4] = {};
HWND g_wnd = nullptr;
WNDPROC g_orig = nullptr;
unsigned g_dropped = 0;

using CreateWindowExA_t = HWND(WINAPI*)(DWORD, LPCSTR, LPCSTR, DWORD, int, int, int, int, HWND, HMENU, HINSTANCE, LPVOID);
using KeyState_t = SHORT(WINAPI*)(int);
CreateWindowExA_t g_CreateWindowExA = nullptr;
KeyState_t g_GetKeyState = nullptr, g_GetAsyncKeyState = nullptr;

int ScanOf(WPARAM vk, LPARAM lp) {
    const int scan = (lp >> 16) & 0x1FF;
    return scan & 0xFF ? scan : static_cast<int>(MapVirtualKeyA(static_cast<UINT>(vk), 0 /* MAPVK_VK_TO_VSC */));   // (a message somebody made without one)
}
int Which(WPARAM vk, LPARAM lp) {
    const int scan = ScanOf(vk, lp);
    for (int i = 0; i < 4; ++i)
        if (g_key[i].vk ? g_key[i].vk == static_cast<int>(vk) : g_key[i].scan == scan) return i;
    return -1;
}

void LetGo(const char* why) {
    for (Key& k : g_key) {
        if (k.held) ++g_dropped, ds2::log().Detail("movement: held key let go (%s)", why);
        k.held = false;
    }
}

bool OnMessage(UINT msg, WPARAM wp, LPARAM lp) {   // true = the game does not get it
    const bool down = msg == WM_KEYDOWN, repeat = down && (lp & 0x40000000);
    switch (msg) {
        case WM_KEYDOWN:
        case WM_KEYUP: {
            if (tp::OnKey(static_cast<int>(wp), down, repeat)) return true;
            const int i = Which(wp, lp);
            if (i < 0) return false;
            Key& k = g_key[i];
            if (!down) {
                const bool ours = k.ours;
                k.held = k.ours = false;
                return ours;
            }
            if (k.ours && repeat) return true;
            k.ours = false;   // (a fresh press: the release before it went to another window)
            if (!g_want || repeat || Modifier(VK_CONTROL) || Modifier(VK_MENU) || !WorldHasKeys()) return false;
            k.held = k.ours = true;
            k.pressed = static_cast<int>(wp);
            k.upSince = 0;
            SwingDrop();
            return true;
        }
        case WM_CHAR: {   // made from the WM_KEYDOWN before it, with the same scan code
            const int scan = (lp >> 16) & 0x1FF;
            for (const Key& k : g_key)
                if (k.ours && scan && ScanOf(static_cast<WPARAM>(k.pressed), 0) == (scan & 0xFF)) return true;
            return false;
        }
        case WM_KILLFOCUS:
        case WM_ENTERSIZEMOVE:
            LetGo("the window lost the keyboard");
            return false;
        case WM_ACTIVATE:
            if (LOWORD(wp) == WA_INACTIVE) LetGo("the window is not active any more");
            return false;
        default:
            return false;
    }
}

LRESULT CALLBACK Proc(HWND h, UINT msg, WPARAM wp, LPARAM lp) { return OnMessage(msg, wp, lp) ? 0 : CallWindowProcA(g_orig, h, msg, wp, lp); }

// In front of the game's window procedure when the window is made, as photo.cpp does (and not later: see the comment there on Direct3D's own procedure). Always, so that the
// feature can be switched on while the game runs.
HWND WINAPI HookCreateWindowExA(DWORD ex, LPCSTR cls, LPCSTR title, DWORD style, int x, int y, int w, int h, HWND parent, HMENU menu, HINSTANCE inst, LPVOID param) {
    HWND const wnd = g_CreateWindowExA(ex, cls, title, style, x, y, w, h, parent, menu, inst, param);
    if (wnd && !parent && !g_wnd && reinterpret_cast<ULONG_PTR>(cls) > 0xFFFF && _strnicmp(cls, "gpgwndclass_", 12) == 0) {
        g_orig = reinterpret_cast<WNDPROC>(SetWindowLongA(wnd, GWL_WNDPROC, reinterpret_cast<LONG>(Proc)));
        if (g_orig) g_wnd = wnd;
    }
    return wnd;
}

bool Hidden(int vk) {
    for (const Key& k : g_key)
        if (k.ours && k.pressed == vk) return true;
    return false;
}
SHORT WINAPI HookGetKeyState(int vk) { return Hidden(vk) ? 0 : g_GetKeyState(vk); }
SHORT WINAPI HookGetAsyncKeyState(int vk) { return Hidden(vk) ? 0 : g_GetAsyncKeyState(vk); }

}  // namespace

// wasd (or empty) = the places of W, A, S and D, whatever is printed on them (Z, Q, S, D on a French keyboard); "arrows"; or four letters: forward, left, back, right.
int ApplyLiveKeys(const char* v) {
    static const int kPlace[4] = {0x11, 0x1F, 0x1E, 0x20};                          // forward, back, left, right
    static const int kArrow[4] = {VK_UP, VK_DOWN, VK_LEFT, VK_RIGHT};
    static const int kOrder[4] = {0, 2, 1, 3};                                      // forward, left, back, right -> our order
    Key set[4];
    while (*v == ' ') ++v;
    if (!_stricmp(v, "arrows")) {
        for (int i = 0; i < 4; ++i) set[i].vk = kArrow[i];
    } else if (std::strlen(v) == 4 && std::isalnum(static_cast<BYTE>(v[0])) && std::isalnum(static_cast<BYTE>(v[1])) && std::isalnum(static_cast<BYTE>(v[2])) &&
               std::isalnum(static_cast<BYTE>(v[3])) && _stricmp(v, "WASD") != 0) {
        for (int i = 0; i < 4; ++i) set[kOrder[i]].vk = std::toupper(static_cast<BYTE>(v[i]));
    } else {
        for (int i = 0; i < 4; ++i) set[i].scan = kPlace[i];
    }
    for (int i = 0; i < 4; ++i) {   // a key that is down now is forgotten for walking; its release still belongs to whoever saw the press
        set[i].ours = g_key[i].ours;
        set[i].pressed = g_key[i].pressed;
        g_key[i] = set[i];
    }
    return 1;
}

void InstallKeys(const ds2::Ini& ini) {
    char v[32];
    ini.String("Movement", "Keys", "wasd", v, sizeof(v));
    ApplyLiveKeys(v);
    g_CreateWindowExA = static_cast<CreateWindowExA_t>(
        ds2::HookImport("USER32.dll", "CreateWindowExA", reinterpret_cast<void*>(HookCreateWindowExA), "movement: CreateWindowExA (keys)"));
    if (!g_CreateWindowExA) ds2::log().Write("SKIP movement: CreateWindowExA could not be hooked: no walking with the keyboard");
}

void WantKeys(bool on) {
    if (on == g_want) return;
    g_want = on;
    if (!on) LetGo("switched off");
    static bool hooked = false;
    if (!on || hooked) return;
    hooked = true;   // the game's own polls must not see a key that walks
    g_GetKeyState = static_cast<KeyState_t>(ds2::HookImport("USER32.dll", "GetKeyState", reinterpret_cast<void*>(HookGetKeyState), "movement: GetKeyState"));
    g_GetAsyncKeyState = static_cast<KeyState_t>(ds2::HookImport("USER32.dll", "GetAsyncKeyState", reinterpret_cast<void*>(HookGetAsyncKeyState), "movement: GetAsyncKeyState"));
}

bool Held(int i) { return g_key[i].held || g_test[i]; }
bool AnyHeld() { return Held(0) || Held(1) || Held(2) || Held(3); }
void TestKey(int i, bool down) {
    if (down && !g_test[i]) SwingDrop();
    g_test[i] = down;
}

// Asked the way the game asks (through its own import), so that a hidden test game does not see what is held on the real keyboard.
bool Modifier(int vk) {
    static DWORD const slot = ds2::ImportSlot("USER32.dll", "GetKeyState");
    return ((slot ? (*reinterpret_cast<SHORT(WINAPI**)(int)>(slot))(vk) : GetKeyState(vk)) & 0x8000) != 0;
}

// A release can get lost (another window took the focus in the middle of the press, a remote session): with our window in front Windows' own key state is asked.
void CheckKeys() {
    if (!g_key[0].held && !g_key[1].held && !g_key[2].held && !g_key[3].held) return;
    if (!g_wnd || GetForegroundWindow() != g_wnd) return;
    const DWORD now = GetTickCount();
    for (Key& k : g_key) {
        if (!k.held || (GetAsyncKeyState(k.pressed) & 0x8000)) { k.upSince = 0; continue; }
        if (!k.upSince) k.upSince = now ? now : 1;
        else if (now - k.upSince > 150) {
            k.held = k.ours = false;
            ++g_dropped;
            ds2::log().Detail("movement: held key let go (its release never arrived)");
        }
    }
}

}  // namespace widescreen::movement
