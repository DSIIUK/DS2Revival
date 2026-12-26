// DS2Fixes: [Fixes] KeepRunningInBackground (default 0, opt-in): the game keeps simulating while its window is not the active one.
//
// The unmodified game stops completely when its window loses the focus (alt-tab, a click on another window, minimise): the main loop
// waits for a window message and runs no frame at all, so the world clock stands still (measured with tools/bgrun_proof.py: 0.0 s of
// world time in 6 s, no frame, no processor time; docs/handoff/sprint1-mp-bg.md). The command line option "always_active" does NOT
// change that (measured: the same stop with the option on); the test harness only seems to run in the background because its window
// procedure hides the deactivation from the game.
//
// What the game has for it (Steam v2.3; AppModule = the object the export ?FUBI_GetClassSingleton@AppModule@@ returns): the option
// word at +0x3c has a bit, value 2, the engine's ALWAYS_MINIMALLY_ACTIVE option (like always active, but try to use little processor time while inactive;
// the stock game sets it in every multiplayer game through sub_825780 = Server::Init(multiplayer), and sub_423071 clears it by calling that
// with 0 when a single-player game starts). With it set
//   - the main loop (sub_5f2551) goes on with its frame function although the active counter (+0x64) is 0, and
//   - the activation handler (sub_5ebc6f, thiscall(app, bool active)) skips its pause step (sub_5ec6a1) at a deactivation and at the
//     activation that belongs to it.
// The counter itself still goes down and up with the focus, so everything that follows the counter stays as it is: the game does not
// draw while inactive (the UI render gate), its keyboard hook is off, and the frame limiter uses its 10 fps for an inactive game.
// So the world, the AI, fights and timers run in the background; nothing is drawn until the window is active again.
//
// Only a bit this plugin set is ever cleared again (after the activation, whatever the setting is by then): the game sets the same bit
// itself in multiplayer (the engine's ALWAYS_MINIMALLY_ACTIVE option, Server::Init(multiplayer)), and that one is left alone.
//
// The handler must see the same bit at a deactivation and at its activation (a skipped pause step must not be undone, an executed one
// must), and the bit does not survive the front end (the handler above clears it), so it is not set once at start: this hook of the
// handler sets it at the deactivation, remembers that it did, and sets it again at the activation that belongs to it. While the
// window is inactive a small thread puts the bit back if a state change cleared it (the loop would pause otherwise).
// The game's frame limiter waits out the rest of every frame by spinning on Sleep(0) (a full core, also in the front end and while
// active: the "one core" of a slow PC); while the game runs inactive that wait is a sleep instead, so the background run costs
// about nothing. While the window is active nothing here changes.
#include "../common/plugin.h"

namespace {

using Singleton_t = void*(__cdecl*)();
using Activate_t = unsigned(__fastcall*)(void* self, void* edx, char active);
using FrameWait_t = void(__cdecl*)(float seconds);

constexpr DWORD kRunInBackgroundBit = 2;   // AppModule +0x3c
constexpr DWORD kFlagsOffset = 0x3c;

// sub_5ebc6f: push ebp; mov ebp,esp; sub esp,0Ch; mov [ebp-0Ch],ecx; mov ecx,[ebp-0Ch]; call <sub_5eb7af>; movzx eax,al; test eax,eax; jnz +5; jmp ...
constexpr char kActivatePattern[] = "55 8B EC 83 EC 0C 89 4D F4 8B 4D F4 E8 ?? ?? ?? ?? 0F B6 C0 85 C0 75 05 E9 ?? ?? ?? ?? 0F B6 45 08 85 C0 0F 84";
constexpr BYTE kActivatePrologue[12] = {0x55, 0x8B, 0xEC, 0x83, 0xEC, 0x0C, 0x89, 0x4D, 0xF4, 0x8B, 0x4D, 0xF4};
// sub_604901(float seconds): the frame limiter's spin wait (the same signature the test harness uses; in every build)
constexpr char kFrameWaitPattern[] =
    "55 8B EC 83 EC 28 D9 7D E4 66 8B 45 E4 66 89 45 E8 ?? ?? ?? ?? ?? 0F 66 ?? ?? ?? ?? 0F 0F B7 45 EC 0F B7 4D FC 23 C8 66 89 4D FC 0F B7 45 E8 0F";
constexpr BYTE kFrameWaitPrologue[6] = {0x55, 0x8B, 0xEC, 0x83, 0xEC, 0x28};

Activate_t g_origActivate;
FrameWait_t g_origFrameWait;
BYTE* g_app;                          // the application object, seen by the hook
volatile LONG g_want;                 // [Fixes] KeepRunningInBackground (live)
volatile LONG g_inactiveWithBit;      // 1 = the last deactivation was handled with the bit set (cleared again by the activation)
volatile LONG g_bitOurs;              // 1 = this plugin set the bit (the game did not have it): only then does the plugin ever clear it
volatile LONG g_threadStarted;
volatile LONG g_loggedBackground;     // the first background period is logged once

void SetBit(bool on) {
    if (!g_app) return;
    volatile LONG* word = reinterpret_cast<volatile LONG*>(g_app + kFlagsOffset);
    if (on) InterlockedOr(word, static_cast<LONG>(kRunInBackgroundBit));
    else InterlockedAnd(word, ~static_cast<LONG>(kRunInBackgroundBit));
}

bool BitSet() { return g_app && (*reinterpret_cast<volatile LONG*>(g_app + kFlagsOffset) & kRunInBackgroundBit) != 0; }

// While the window is inactive: a world-state change (the front end) clears the bit; the loop would stop. Put it back.
DWORD WINAPI KeepBit(LPVOID) {
    for (;;) {
        Sleep(200);
        if (g_inactiveWithBit && g_want && !BitSet()) {
            SetBit(true);
            ds2::log().Write("background: a state change cleared the run-in-background bit while the window was inactive; set again");
        }
    }
}

unsigned __fastcall HookActivate(void* self, void* edx, char active) {
    g_app = static_cast<BYTE*>(self);
    if (!g_origActivate) return 0;
    if (!active) {
        if (g_want) {
            if (InterlockedCompareExchange(&g_inactiveWithBit, 0, 0) == 0) g_bitOurs = BitSet() ? 0 : 1;   // the game's own bit (multiplayer) stays the game's
            SetBit(true);
            if (InterlockedExchange(&g_inactiveWithBit, 1) == 0 && InterlockedCompareExchange(&g_loggedBackground, 1, 0) == 0)
                ds2::log().Write("background: the window is not active; the game keeps running (first time this session)");
            if (InterlockedCompareExchange(&g_threadStarted, 1, 0) == 0)
                if (HANDLE t = CreateThread(nullptr, 0, KeepBit, nullptr, 0, nullptr)) CloseHandle(t);
        }
    } else if (g_inactiveWithBit) {
        SetBit(true);   // the deactivation skipped its pause step: so must the activation
    }
    const unsigned r = g_origActivate(self, edx, active);
    if (active && InterlockedExchange(&g_inactiveWithBit, 0) == 1 && InterlockedExchange(&g_bitOurs, 0) == 1) SetBit(false);   // whatever g_want is now: the bit is only set while inactive
    return r;
}

// The frame limiter: inactive and running in the background = sleep; otherwise the game's own wait.
void __cdecl HookFrameWait(float seconds) {
    if (!(g_inactiveWithBit && g_want) || seconds <= 0 || seconds > 5.0f) {
        g_origFrameWait(seconds);
        return;
    }
    LARGE_INTEGER f, t0, t;
    QueryPerformanceFrequency(&f);
    QueryPerformanceCounter(&t0);
    const LONGLONG until = t0.QuadPart + static_cast<LONGLONG>(seconds * static_cast<float>(f.QuadPart));
    for (;;) {
        QueryPerformanceCounter(&t);
        const LONGLONG left = until - t.QuadPart;
        if (left <= 0) break;
        Sleep(left * 1000 > 2 * f.QuadPart ? 1 : 0);
    }
}

}  // namespace

namespace {

DWORD g_activateSite, g_waitSite;   // found at start, before another plugin can put a jump over the bytes they are found by

void InstallHooks() {
    const DWORD site = g_activateSite;
    if (!site) {
        ds2::log().Write("SKIP background: the activation handler was not found");
        return;
    }
    g_origActivate = static_cast<Activate_t>(ds2::DetourOrChain(site, kActivatePrologue, sizeof(kActivatePrologue),
                                                                reinterpret_cast<void*>(HookActivate), "background run (activation handler)"));
    if (!g_origActivate) return;
    if (DWORD wait = g_waitSite) {
        g_origFrameWait = static_cast<FrameWait_t>(ds2::DetourOrChain(wait, kFrameWaitPrologue, sizeof(kFrameWaitPrologue),
                                                                      reinterpret_cast<void*>(HookFrameWait), "background run (frame limiter sleeps while inactive)"));
    } else {
        ds2::log().Write("SKIP background frame limiter: signature not found (the background run spins one core)");
    }
}

}  // namespace

void InstallKeepRunningInBackground(const ds2::Ini& ini) {
    g_activateSite = ds2::FindUnique(kActivatePattern);
    g_waitSite = ds2::FindUnique(kFrameWaitPattern);
    if (!ini.Bool("Fixes", "KeepRunningInBackground", false)) return;   // off: nothing is hooked, the game is as before
    InstallHooks();
    if (g_origActivate) g_want = 1;
}

// The settings page: 1 = applied, -1 = the game's code was not found. The hooks go in the first time it is switched on; the window is active then
// (the player is on the page), so the first deactivation the hook sees is a whole one.
int ApplyLiveBackground(const char* value) {
    const bool on = value && (value[0] == '1' || _stricmp(value, "true") == 0 || _stricmp(value, "yes") == 0 || _stricmp(value, "on") == 0);
    if (on && !g_origActivate) ds2::live::InstallNow([] { InstallHooks(); });
    if (on && !g_origActivate) return -1;
    g_want = on ? 1 : 0;
    ds2::log().Write("background: %s (live)", g_want ? "on" : "off");
    return 1;
}
