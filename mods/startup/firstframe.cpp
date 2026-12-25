// DS2Fixes: the first world frame after a load is not shown (no party in a T-pose for a moment).
//
// Evidence (docs/handoff/tpose.md, measured on the unmodified game): when a save or a multiplayer game has loaded, the game
// draws its first world frame BEFORE the first animation update, so that one frame shows every character in the bind pose with
// the arms spread. The next frame is animated. Normally the T-pose is on the screen for one frame (17-37 ms); when the next
// frame is slow (the first frame that draws the world's effects compiles its pipelines on a cold DXVK shader cache, Mesa on
// Linux) the T-pose stays for 0.4 s and more.
//
// The fix is in what is presented, not in the game: the d3d hub (common/d3dhub.h) asks SkipPresent at every Present. The first
// Present at which the WorldState has changed from "not in the world" (a loading state, the menus, the teleport state) to
// ws_sp_ingame / ws_mp_ingame / ws_mp_ingame_jip is the T-posed frame: it is dropped, the screen keeps the loading screen's last
// picture, and the next frame (animated) is shown. A pause menu, the defeat screen and a victory are "in the world" already and
// never hide anything. The hiding is bounded: at most kMaxSkip Presents and kMaxSkipMs after the transition, whatever happens.
//
// [Fixes] HideFirstWorldFrame = 1 (default), 0 = off. Needs the d3d hub (any of the plugins can own it); an older hub ignores
// the SkipPresent member of the registration and the frame is shown as before.
#include "../common/plugin.h"
#include "../common/d3dhub.h"

namespace {

using Singleton_t = void*(__cdecl*)();
using GetState_t = int(__thiscall*)(void*);

// eWorldState values (tools/ds2state.py WS_NAMES; the Steam v2.3 and Broken World tables are the same).
constexpr int kWsTeleport = 19, kWsSpIngameMenu = 22, kWsSpIngame = 29, kWsSpDefeat = 30, kWsSpVictory = 31;
constexpr int kWsMpIngame = 42, kWsMpIngameJip = 43;
constexpr int kMaxSkip = 1;          // Presents dropped per transition (the first world frame; the next one is animated)
constexpr ULONGLONG kMaxSkipMs = 1000;

Singleton_t g_worldState;
GetState_t g_getCurrentState;
int g_prev = -1;                     // the state at the previous Present
bool g_armed = false;
int g_skipped = 0;
ULONGLONG g_armedAt = 0;
long g_hidden = 0;
bool g_hideOn = false;               // [Fixes] HideFirstWorldFrame
bool g_registered = false;           // the hub callback is in (it cannot be taken out: off = it returns at once)

bool IsWorld(int s) { return s == kWsSpIngame || s == kWsMpIngame || s == kWsMpIngameJip; }
// States that are the world already (their frames are animated): a way into the world from them is not a load.
bool WasInWorld(int s) { return IsWorld(s) || s == kWsSpIngameMenu || s == kWsSpDefeat || s == kWsSpVictory; }

int CurrentState() {
    __try {
        void* ws = g_worldState();
        return ws ? g_getCurrentState(ws) : -1;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return -1;
    }
}

bool SkipPresent(IDirect3DDevice9*) {
    if (!g_hideOn) return false;
    const int cur = CurrentState();
    const ULONGLONG now = GetTickCount64();
    if (cur >= 0 && cur != g_prev) {
        if (IsWorld(cur) && g_prev >= 0 && !WasInWorld(g_prev)) {
            g_armed = true;
            g_skipped = 0;
            g_armedAt = now;
        } else if (!IsWorld(cur)) {
            g_armed = false;
        }
        if (g_armed) ds2::log().Detail("HideFirstWorldFrame: world state %d -> %d", g_prev, cur);
        g_prev = cur;
    }
    if (!g_armed) return false;
    if (cur < 0 || !IsWorld(cur) || g_skipped >= kMaxSkip || now - g_armedAt > kMaxSkipMs) {
        g_armed = false;
        return false;
    }
    ++g_skipped;
    if (g_skipped >= kMaxSkip) g_armed = false;
    ++g_hidden;
    ds2::log().Write("HideFirstWorldFrame: first world frame after a load (state %d) not presented (%ld so far)", cur, g_hidden);
    return true;
}

// --- Steady camera drag: the device cursor -------------------------------------------------------------------
// In exclusive fullscreen the game calls IDirect3DDevice9::SetCursorPosition every frame, drag or not, and on current Windows that moves
// the real pointer. During a drag the steady camera drag (fixes.cpp) needs the real pointer left alone: the pointer is hidden, and each
// move cancelled the mouse movement of the frame before (slow turns did nothing, owner's Mode=fullscreen). Those calls are dropped then.
using SetCursorPosition_t = void(STDMETHODCALLTYPE*)(IDirect3DDevice9*, int, int, DWORD);
bool (*g_mouseLookActive)();
void (*g_setExclusive)(bool);   // fixes.cpp: the game's view of the display mode (exclusive fullscreen = no steady drag)
void STDMETHODCALLTYPE HookSetCursorPosition(IDirect3DDevice9* dev, int x, int y, DWORD flags);
ds2::VtableHook g_setCursorPositionHook(11, reinterpret_cast<void*>(HookSetCursorPosition));
void STDMETHODCALLTYPE HookSetCursorPosition(IDirect3DDevice9* dev, int x, int y, DWORD flags) {
    if (g_mouseLookActive()) return;
    g_setCursorPositionHook.Original<SetCursorPosition_t>(dev)(dev, x, y, flags);
}
void OnCursorDevice(IDirect3DDevice9* dev, const D3DPRESENT_PARAMETERS* game, bool) {
    g_setCursorPositionHook.Install(dev);
    if (game && g_setExclusive) g_setExclusive(!game->Windowed);
}
void OnCursorFrame(IDirect3DDevice9* dev) { g_setCursorPositionHook.Install(dev); }   // AMD drivers rewrite a new device's table

}  // namespace

void InstallSteadyDeviceCursor(bool (*mouseLookActive)(), void (*setExclusive)(bool)) {
    const ds2::d3dhub::Api* hub = ds2::d3dhub::Connect("DS2Fixes");
    if (!hub) {
        ds2::log().Write("SKIP input: steady camera drag device cursor: no usable d3d hub");
        return;
    }
    g_mouseLookActive = mouseLookActive;
    g_setExclusive = setExclusive;
    ds2::d3dhub::Callbacks cb;
    cb.name = "DS2Fixes steady camera drag";
    cb.priority = 50;
    cb.Created = OnCursorDevice;
    cb.AfterReset = OnCursorDevice;
    cb.Frame = OnCursorFrame;
    hub->Register(&cb);
}

void InstallHideFirstWorldFrame() {
    HMODULE exe = GetModuleHandleA(nullptr);
    g_worldState = reinterpret_cast<Singleton_t>(GetProcAddress(exe, "?FUBI_GetClassSingleton@WorldState@@CAPAV1@XZ"));
    g_getCurrentState = reinterpret_cast<GetState_t>(GetProcAddress(exe, "?GetCurrentState@WorldState@@QBE?AW4eWorldState@@XZ"));
    if (!g_worldState || !g_getCurrentState) {
        ds2::log().Write("SKIP HideFirstWorldFrame: a WorldState export is missing");
        return;
    }
    const ds2::d3dhub::Api* hub = ds2::d3dhub::Connect("DS2Fixes");
    if (!hub) {
        ds2::log().Write("SKIP HideFirstWorldFrame: no usable d3d hub");
        return;
    }
    ds2::d3dhub::Callbacks cb;
    cb.name = "DS2Fixes";
    cb.priority = 50;
    cb.SkipPresent = SkipPresent;
    g_hideOn = true;
    DWORD have = hub->Register(&cb);
    g_registered = (have & ds2::d3dhub::kHavePresent) != 0;
    if (!g_registered)
        ds2::log().Write("SKIP HideFirstWorldFrame: the Present hook is not available");
    else
        ds2::log().Detail("HideFirstWorldFrame: on (the first world frame after a load is dropped)");
}

int ApplyHideFirstWorldFrame(bool on) {
    static bool tried = false;   // (callbacks cannot be taken out: never register twice)
    if (on && !g_registered && !tried) tried = true, InstallHideFirstWorldFrame();
    g_hideOn = on;
    g_prev = -1;   // the state at the last Present is unknown after a pause: nothing is hidden before the next change
    g_armed = false;
    return !on || g_registered ? 1 : -1;
}
