// Dedicated host switch ([Dedicated] Enabled=1 in DS2Online.ini; formerly [Multiplayer] Dedicated of DS2Multiplayer): a multiplayer server that has no hero of its own and does not burn a core on a screen
// nobody looks at. Stage A1 of docs/mmo/design.md; the recipe, the evidence and the list of guarded sites: docs/multiplayer/dedicated-host.md
// and docs/multiplayer/hostless-server.md.
//
// What it does, only when this machine is the multiplayer server (IsMultiPlayer and IsServerLocal) and the world state is ws_mp_ingame:
//  1. kDedicatedSettleMs after entering the world it removes the host's own party members through the party's own removal path
//     (GoParty::RSRemoveMemberNow) and then marks each one for deletion (GoDb::SMarkForDeletion): the same two exported calls a script makes.
//  2. the per-frame UI code that reads the screen party without testing it gets a guard: an early return when the party is null
//     (sub_46fdd0, the UI pass over the party's children) and a skip of a null Go in the UIPartyManager slot loop (sub_4af57c).
//  3. the frame rate is limited ([Dedicated] Fps) by sleeping at the start of the application frame (sub_5efd3e), which also
//     runs the message pump and the simulation: they keep running, the host just stops running them 150 times a second.
// Nothing is installed with [Dedicated] Enabled=0 (the default), so the game behaves byte for byte as before. Single player never takes any of
// these paths (the frame hook looks at IsMultiPlayer first, and is not even installed unless [Dedicated] Enabled=1). Part of DS2Online.asi (mods/online), not of DS2Multiplayer.
#include "../common/plugin.h"
#include <mmsystem.h>
#include <cstring>
#include "online.h"
#pragma comment(lib, "winmm.lib")

namespace {

// ---- Steam v2.3 addresses (this feature is Steam-only; every site is byte-checked before it is patched) ----------------------------------
constexpr DWORD kFrameFn = 0x5efd3e;        // the application frame function (this = the MohawkGame; waits for maxfps, pumps, updates, draws)
constexpr BYTE kFrameHead[15] = {0x55, 0x8B, 0xEC, 0x81, 0xEC, 0xE0, 0x01, 0x00, 0x00, 0x89, 0x8D, 0x28, 0xFE, 0xFF, 0xFF};
constexpr DWORD kUiPartyPass = 0x46fdd0;    // UIGame per-frame pass over the screen party's children (hover / selection drawing state)
constexpr BYTE kUiPartyPassHead[11] = {0x55, 0x8B, 0xEC, 0x83, 0xEC, 0x2C, 0xA1, 0x40, 0x8B, 0xBC, 0x00};
constexpr DWORD kSlotLoopBranch = 0x4af5bb; // sub_4af57c: "je" taken when a member slot's goid no longer resolves to a Go
constexpr BYTE kSlotLoopOrig[2] = {0x74, 0x5F};     // je 0x4af61c: which calls Go::GetLifeState on the null Go (the crash at 0x4af61f)
constexpr BYTE kSlotLoopPatch[2] = {0x74, 0x6F};    // je 0x4af62c: the loop's increment, i.e. "if (!go) continue;"
constexpr DWORD kServerPtr = 0xbcb290, kWorldStatePtr = 0xbcb21c;
constexpr int kWsMpIngame = 42;             // eWorldState ws_mp_ingame (tools/ds2state.py)
constexpr DWORD kDedicatedSettleMs = 8000;  // wait this long in ws_mp_ingame so the party and the UI slots exist before removing

using Frame_t = BOOL(__fastcall*)(void*, DWORD);
using UiPass_t = void(__fastcall*)(void*, DWORD);
using GetScreenParty_t = void*(__fastcall*)(void*, DWORD);
using GetParty_t = void*(__fastcall*)(void*, DWORD);
using RemoveMember_t = void(__fastcall*)(void*, DWORD, void*);
using MarkForDeletion_t = void(__fastcall*)(void*, DWORD, void*);
using Singleton_t = void*(__cdecl*)();
using Bool_t = bool(__cdecl*)();

Bool_t g_isMultiPlayer, g_isServerLocal;   // ?IsMultiPlayer@@YA_NXZ, ?IsServerLocal@@YA_NXZ (resolved by export name)
Frame_t g_origFrame;
UiPass_t g_origUiPass;
GetScreenParty_t g_getScreenParty;
GetParty_t g_getParty;
RemoveMember_t g_removeMember;
MarkForDeletion_t g_markForDeletion;
Singleton_t g_goDbSingleton;
int g_fps = 30;

void* Server() { return *reinterpret_cast<void**>(kServerPtr); }

// The host's own screen party (a Go), 0 when there is none.
void* ScreenParty() {
    void* server = Server();
    return server ? g_getScreenParty(server, 0) : nullptr;
}

int WorldState() {
    void* ws = *reinterpret_cast<void**>(kWorldStatePtr);
    return ws ? *reinterpret_cast<int*>(static_cast<char*>(ws) + 0x1c) : -1;
}

// This process is a multiplayer server in a running multiplayer world. Single player and clients are never "the dedicated host".
bool DedicatedHostNow() {
    if (WorldState() != kWsMpIngame) return false;
    return g_isMultiPlayer() && g_isServerLocal();
}

// ---- guard 1: the UI pass over the screen party ---------------------------------------------------------------------------------
// The original reads the party's child list without testing the party (fault at 0x46fe85 on a hero-less host). The guard tests the
// party and leaves before the function changes any render state, so there is nothing to undo.
void __fastcall HookUiPartyPass(void* self, DWORD) {
    if (!ScreenParty()) return;
    g_origUiPass(self, 0);
}

// ---- the hero removal -------------------------------------------------------------------------------------------------------------
void RemoveHostParty() {
    char* party = static_cast<char*>(ScreenParty());
    if (!party) return;
    void* goParty = g_getParty(party, 0);
    void* members[32];   // a party holds at most 8 heroes plus pets and hirelings; 32 leaves room
    int n = 0;
    void** it = *reinterpret_cast<void***>(party + 0xa8);
    void** end = *reinterpret_cast<void***>(party + 0xac);
    for (; it != end && n < 32; ++it) members[n++] = *it;
    void* db = g_goDbSingleton();
    if (!goParty || !db || !n) return;
    for (int i = 0; i < n; ++i) {
        g_removeMember(goParty, 0, members[i]);   // the party's own path: observers and the UI party manager's slot are told
        g_markForDeletion(db, 0, members[i]);     // then the hero itself goes
    }
    ds2::log().Write("dedicated host: removed the host's own party (%d member%s); the world runs without a hero", n, n == 1 ? "" : "s");
}

// ---- the frame limiter ------------------------------------------------------------------------------------------------------------
double NowMs() {
    static LARGE_INTEGER freq = [] { LARGE_INTEGER f; QueryPerformanceFrequency(&f); return f; }();
    LARGE_INTEGER t;
    QueryPerformanceCounter(&t);
    return 1000.0 * static_cast<double>(t.QuadPart) / static_cast<double>(freq.QuadPart);
}

void LimitFrameRate() {
    static double last = 0;
    if (g_fps <= 0) return;
    const double period = 1000.0 / g_fps;
    double now = NowMs();
    if (last > 0 && now - last < period) {
        Sleep(static_cast<DWORD>(period - (now - last)));
        now = NowMs();
    }
    last = now;
}

BOOL __fastcall HookFrame(void* self, DWORD) {
    static DWORD enteredAt = 0;
    static bool removed = false;
    if (DedicatedHostNow()) {
        LimitFrameRate();
        if (!enteredAt) enteredAt = GetTickCount();
        if (!removed && GetTickCount() - enteredAt >= kDedicatedSettleMs && ScreenParty()) {
            RemoveHostParty();
            removed = true;
        }
    } else {
        enteredAt = 0;       // left the world (or never in it): the next multiplayer world starts a new settle period
        removed = false;
    }
    return g_origFrame(self, 0);
}

}  // namespace

namespace online {

void InstallDedicated(const ds2::Ini& ini) {
    if (!ini.Bool("Dedicated", "Enabled", false)) return;   // off = no hook, no patch, no log line
    if (ds2::ExeKind() != ds2::Exe::Steam23) {
        ds2::log().Write("SKIP dedicated host: only the Steam v2.3 exe is supported");
        return;
    }
    g_fps = ini.Int("Dedicated", "Fps", 30);
    HMODULE game = GetModuleHandleA(nullptr);
    g_getScreenParty = reinterpret_cast<GetScreenParty_t>(GetProcAddress(game, "?GetScreenParty@Server@@QAEPAVGo@@XZ"));
    g_getParty = reinterpret_cast<GetParty_t>(GetProcAddress(game, "?GetParty@Go@@QAEPAVGoParty@@XZ"));
    g_removeMember = reinterpret_cast<RemoveMember_t>(GetProcAddress(game, "?RSRemoveMemberNow@GoParty@@QAEXPAVGo@@@Z"));
    g_markForDeletion = reinterpret_cast<MarkForDeletion_t>(GetProcAddress(game, "?SMarkForDeletion@GoDb@@QAEXPAVGo@@@Z"));
    g_goDbSingleton = reinterpret_cast<Singleton_t>(GetProcAddress(game, "?FUBI_GetClassSingleton@GoDb@@CAPAV1@XZ"));
    g_isMultiPlayer = reinterpret_cast<Bool_t>(GetProcAddress(game, "?IsMultiPlayer@@YA_NXZ"));
    g_isServerLocal = reinterpret_cast<Bool_t>(GetProcAddress(game, "?IsServerLocal@@YA_NXZ"));
    if (!g_isMultiPlayer || !g_isServerLocal || !g_getScreenParty || !g_getParty || !g_removeMember || !g_markForDeletion || !g_goDbSingleton) {
        ds2::log().Write("SKIP dedicated host: a game export was not found");
        return;
    }
    // Install the guards first, the frame hook (which removes the hero) last: a failed guard leaves the game as it was.
    g_origUiPass = reinterpret_cast<UiPass_t>(
        ds2::Detour(kUiPartyPass, kUiPartyPassHead, sizeof(kUiPartyPassHead), reinterpret_cast<void*>(HookUiPartyPass),
                    "dedicated host: UI party pass guard (null screen party)"));
    bool slot = ds2::PatchBytes(kSlotLoopBranch, kSlotLoopOrig, kSlotLoopPatch, sizeof(kSlotLoopOrig),
                                "dedicated host: UIPartyManager slot loop skips a null Go");
    if (!g_origUiPass || !slot) {
        ds2::log().Write("SKIP dedicated host: a guard could not be installed; the host keeps its hero");
        return;
    }
    g_origFrame = reinterpret_cast<Frame_t>(
        ds2::Detour(kFrameFn, kFrameHead, sizeof(kFrameHead), reinterpret_cast<void*>(HookFrame),
                    "dedicated host: frame hook (hero removal, frame limit)"));
    if (!g_origFrame) return;
    timeBeginPeriod(1);   // so the limiter's Sleep is accurate to a millisecond
    ds2::log().Write("dedicated host: on (multiplayer server only), %d fps limit, hero removed %lu s after entering the world",
                     g_fps, kDedicatedSettleMs / 1000);
}

}  // namespace online
