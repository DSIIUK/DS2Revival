// The shared Direct3D 9 hook layer of the DS2 plugins (DS2Widescreen: display, DS2Graphics: picture quality).
//
// The patches that cannot be shared by chaining - the Direct3DCreate9 import, the three Present calls and the "3D world
// finished" call of the interface pass - must exist once per process, however many plugins want them. This header is
// compiled into every plugin that needs them; the first of them to connect (plugins load in any order, all in DllMain)
// becomes the OWNER and installs the hooks from its copy of this code. Every later plugin finds the owner through a
// named mapping (per process) and only REGISTERS callbacks with it. A hook is installed only when some plugin registers a
// callback that needs it, so a plugin that needs none (nothing wanted) leaves the game's Direct3D alone, and a game with
// only one of the plugins behaves exactly as if that plugin had its own hooks.
//
//   stage              installed by the hub                                   used for
//   device events      Direct3DCreate9 import -> CreateDevice / Reset slots   BeforeCreate, AdjustParams, Created,
//                                                                              BeforeReset, AfterReset
//   per-frame          the three Present calls of the renderer                Frame (every plugin re-installs its own
//                                                                              vtable hooks: the native Direct3D 9 on AMD
//                                                                              rewrites a new device's table), Present
//                                                                              (one plugin may replace the call itself)
//   world finished     the radar call at +0x19 of the interface pass          WorldFinished (in priority order: HUD scale
//                                                                              0, anti-aliasing 100, photo 200), then the
//                                                                              interface layer (BindInterface/Unbind), and
//                                                                              RadarCall (begin/end, every registrant)
//
// Callbacks run in ascending priority. Version skew: the API carries a version and every Callbacks a size; a plugin that
// finds an older/newer incompatible owner logs it and goes without D3D features instead of crashing.
#pragma once
#include "patch.h"
#include "vtable_hook.h"
#include "d3dflip.h"
#include <d3d9.h>
#include <tlhelp32.h>
#include <cstddef>
#include <intrin.h>
#include <cstring>
#include <cstdlib>
#include <string>

namespace ds2::d3dhub {

constexpr DWORD kApiVersion = 1;
// What Register() reports as available (the hooks the registered callbacks need and could be installed).
constexpr DWORD kHaveDevice = 1, kHavePresent = 2, kHaveWorld = 4;
constexpr int kPrioHud = 0, kPrioGraphics = 100, kPrioPhoto = 200;

using PresentFn = HRESULT(__stdcall*)(void* device, const RECT*, const RECT*, HWND, const void*);

struct Callbacks {
    DWORD size = sizeof(Callbacks);   // of the registrant's struct (older plugins have fewer members)
    const char* name = "";
    int priority = 0;
    // The game is about to replace its device (front end <-> world).
    void (*BeforeCreate)() = nullptr;
    // May change `mine` (a copy of the game's presentation parameters) for CreateDevice/Reset, e.g. a larger back buffer;
    // true = changed. If the call succeeds the game's own block keeps the back-buffer size it asked for.
    bool (*AdjustParams)(D3DPRESENT_PARAMETERS* mine, const D3DPRESENT_PARAMETERS* game) = nullptr;
    // After a successful CreateDevice / Reset. `game` is the game's view of the parameters; adjusted = AdjustParams applied.
    void (*Created)(IDirect3DDevice9* dev, const D3DPRESENT_PARAMETERS* game, bool adjusted) = nullptr;
    void (*BeforeReset)(IDirect3DDevice9* dev) = nullptr;
    void (*AfterReset)(IDirect3DDevice9* dev, const D3DPRESENT_PARAMETERS* game, bool adjusted) = nullptr;
    // Once per frame at Present, before the Present itself.
    void (*Frame)(IDirect3DDevice9* dev) = nullptr;
    // Replaces the Present call (one plugin only: the first to register wins). real = the device's Present.
    HRESULT (*Present)(IDirect3DDevice9* dev, PresentFn real) = nullptr;
    // The 3D world is finished and the interface not drawn yet (the back buffer holds only the world).
    void (*WorldFinished)(IDirect3DDevice9* dev) = nullptr;
    // Around the radar call of the interface pass (one plugin only): returns true when it bound something to undo.
    bool (*BindInterface)(IDirect3DDevice9* dev) = nullptr;
    void (*UnbindInterface)() = nullptr;
    // Like BindInterface, but also gets the radar object (the call's `this`); preferred over BindInterface when set. A hub of an
    // older build ignores this member (it copies only the members it knows) and calls BindInterface.
    bool (*BindRadar)(IDirect3DDevice9* dev, void* radar) = nullptr;
    // Once per frame at Present, after the Frame callbacks: true = this frame is not presented (the screen keeps what it shows;
    // every registrant is asked, one "true" is enough). The picture of the frame is simply dropped (the back buffer is
    // discarded at the next Present), so it must be used rarely and for a bounded number of frames. A hub of an older build
    // ignores this member (it copies only the members it knows): the frame is presented as before.
    bool (*SkipPresent)(IDirect3DDevice9* dev) = nullptr;
    // A Reset (or the Reset of a reused device) the driver refused. After the hub's own fallback to the game's parameters. A hub of an
    // older build ignores this member.
    void (*ResetFailed)(IDirect3DDevice9* dev, HRESULT hr) = nullptr;
    // Around the radar call of the interface pass, for EVERY registrant that sets it (BindInterface / BindRadar are for one plugin only):
    // begin = true just before the call (`radar` = the UIRadar), false right after it (after the interface layer was unbound). A plugin that
    // only wants to know "the radar is being drawn" (to look at its draw calls) uses this. A hub of an older build ignores this member.
    void (*RadarCall)(IDirect3DDevice9* dev, void* radar, bool begin) = nullptr;
    // Around the frame's Present, for every registrant that sets it: begin = true after the Frame callbacks, just before the Present (with what the
    // plugin that replaces the call draws for it), false when it has returned. No plugin of ours hooks the device's Present slot for this: a slot
    // hook is put back every frame, over an overlay's own hook. A hub of an older build ignores this member.
    void (*PresentCall)(IDirect3DDevice9* dev, bool begin) = nullptr;
};

struct Api {
    DWORD version;
    DWORD size;
    DWORD (*Register)(const Callbacks* cb);
    void (*SetRevalidate)(bool on);
    const char* owner;
    // Reuse the device instead of replacing it (see HookCreateDevice). Check `size` before calling: an older owner lacks it.
    void (*SetReuseDevice)(bool on);
    // Flip-model presentation: a Direct3D 9Ex device with D3DSWAPEFFECT_FLIPEX (d3dflip.h). Must be set before the game creates its
    // Direct3D object. Check `size` before calling.
    void (*SetFlipModel)(bool on);
    // The game's device without D3DCREATE_MULTITHREADED ([Fixes] SkipDeviceLock). Only for the plugin that keeps the game's texture loader thread off the
    // device (mods/performance/texfill.cpp), after its own hooks are registered. Check `size` before calling.
    void (*SetSingleThread)(bool on);
    // [Display] DeviceThread and its probe (d3dthread.h): 1 = done, 2 = it has no effect on this PC, -1 = not now. Check `size` before calling.
    int (*DeviceThread)(const char* key, const char* value);
    // For the texture loader's gate (texfill.cpp): stops and continues the second thread; its id (0 = none).
    void (*HoldDeviceThread)(bool on);
    const volatile DWORD* deviceThreadId;
};
inline bool HasReuse(const Api* api) { return api && api->size >= offsetof(Api, SetReuseDevice) + sizeof(void*) && api->SetReuseDevice; }
inline bool HasFlip(const Api* api) { return api && api->size >= offsetof(Api, SetFlipModel) + sizeof(void*) && api->SetFlipModel; }
inline bool HasSingleThread(const Api* api) { return api && api->size >= offsetof(Api, SetSingleThread) + sizeof(void*) && api->SetSingleThread; }

inline bool HasHold(const Api* api) { return api && api->size >= offsetof(Api, deviceThreadId) + sizeof(void*) && api->HoldDeviceThread && api->deviceThreadId; }
inline bool HasDeviceThread(const Api* api) { return api && api->size >= offsetof(Api, DeviceThread) + sizeof(void*) && api->DeviceThread; }

namespace impl {

constexpr int kMax = 32;   // (the core plugins register up to 15; was 8: the default plugin set registers ten callbacks, so the last ones - photo mode's world-finished point - were dropped)
inline Callbacks g_cb[kMax];
inline int g_n = 0;
inline bool g_revalidate = true;
inline IDirect3DDevice9* g_device = nullptr;   // the device the game created last
// ReuseDevice: the device we keep alive with a reference of our own, and what it was created with.
inline bool g_reuse = false;
// [Fixes] SkipDeviceLock: the game asks for D3DCREATE_MULTITHREADED (behavior flags 0x46); with the flag Direct3D 9 / DXVK take a
// lock around every device call, 10-20% of the main thread (docs/analysis/main-thread-profile.md). The flag is only safe to drop with the texture-fill
// marshalling of DS2Fixes (texfill.cpp): one game thread locks textures while the main thread draws (docs/analysis/single-thread-device.md). So nothing
// but that module sets this, once its hooks are registered, and it needs the per-frame hook check (RevalidateHooks): a lost hook would be a race.
inline bool g_singleThread = false;
struct Kept {
    IDirect3DDevice9* dev = nullptr;
    IDirect3D9* d3d = nullptr;
    UINT adapter = 0;
    D3DDEVTYPE type = D3DDEVTYPE_HAL;
    HWND focus = nullptr;
    DWORD flags = 0;
};
inline Kept g_kept;

// ---- watchdog (diagnostics, owner only) -------------------------------------------------------------------------------------------------
// ([Logging] Detail=1 only; off for players.) A report of a game that freezes for ever on a transition picture after a window resize (docs/handoff/proton-window.md) could not be
// reproduced; this thread makes the player's own log answer it. It logs every change of the world state (current / pending) and, when the
// game has not presented a frame for 20 s, writes the top of every thread's stack (module+offset), how much CPU each used in the last second, the
// window's state and the last device events. It never touches the game's data except two reads of the world state (guarded).
inline volatile DWORD g_lastPresent = 0, g_mainThread = 0;
inline volatile LONG g_presentCount = 0, g_devices = 0, g_presentsOnDevice = 0;
inline volatile DWORD g_lastDeviceTick = 0;
inline bool g_watchdogStarted = false;

inline const char* WorldStateName(int v) {
    static const char* const n[] = {"invalid", "any", "init", "intro", "logo", "main_menu", "preload_intro", "load_map", "loading_map", "loaded_map",
        "loaded_intro", "wait_for_begin", "loading_save_game", "credits", "options", "deinit", "reloading", "game_ended", "ingame_movie", "teleport",
        "nis", "sp_main_menu", "sp_ingame_menu", "sp_character_select", "sp_map_select", "sp_difficulty_select", "sp_victory_screen",
        "sp_load_game_screen", "sp_save_game_screen", "sp_ingame", "sp_defeat", "sp_victory", "sp_outro", "mp_provider_select", "mp_internet_game",
        "mp_lan_game", "mp_match_maker", "mp_staging_area_server", "mp_staging_area_client", "mp_character_select", "mp_map_select",
        "mp_save_game_screen", "mp_ingame", "mp_ingame_jip", "mp_session_lost"};
    return v >= 0 && v < static_cast<int>(sizeof(n) / sizeof(n[0])) ? n[v] : "?";
}

// The states in which the loading code draws its picture straight onto the back buffer: load_map, loading_map, loaded_map, wait_for_begin (multiplayer: a few
// frames, or until the other players have loaded; left out until R70, so the small picture showed in the corner) and loading_save_game.
inline bool ShowsLoadingPicture(int state) { return state == 7 || state == 8 || state == 9 || state == 11 || state == 12; }

// WorldState* of the Steam v2.3 exe and of Broken World (the same table as tools/ds2state.py, keyed by the PE timestamp).
inline bool ReadWorldState(int* cur, int* pend) {
    __try {
        const BYTE* base = reinterpret_cast<const BYTE*>(0x400000);
        DWORD lfanew = *reinterpret_cast<const DWORD*>(base + 0x3C);
        DWORD ts = *reinterpret_cast<const DWORD*>(base + lfanew + 8);
        DWORD ptr = ts == 0x4D2E4863 ? 0xBCB21C : ts == 0x449B02B3 ? 0xD015D8 : 0;
        if (!ptr) return false;
        const BYTE* ws = *reinterpret_cast<BYTE* const*>(ptr);
        if (!ws) return false;
        *cur = *reinterpret_cast<const int*>(ws + 0x1C);
        *pend = *reinterpret_cast<const int*>(ws + 0x24);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

struct ThreadSnap {
    DWORD tid = 0;
    bool got = false;
    DWORD eip = 0, esp = 0, ebp = 0;
    DWORD frames[24];
    int nframes = 0;
    DWORD words[40];
    int nwords = 0;
    ULONGLONG cpu0 = 0, cpu1 = 0;
};

inline ULONGLONG ThreadCpuMs(HANDLE h) {
    FILETIME c, e, k, u;
    if (!GetThreadTimes(h, &c, &e, &k, &u)) return 0;
    return (((static_cast<ULONGLONG>(k.dwHighDateTime) << 32) | k.dwLowDateTime) + ((static_cast<ULONGLONG>(u.dwHighDateTime) << 32) | u.dwLowDateTime)) / 10000;
}

inline bool IsCodeAddress(DWORD a) {
    MEMORY_BASIC_INFORMATION m;
    if (a < 0x10000 || !VirtualQuery(reinterpret_cast<void*>(a), &m, sizeof(m))) return false;
    return m.State == MEM_COMMIT && (m.Protect & (PAGE_EXECUTE | PAGE_EXECUTE_READ | PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY));
}

inline void Where(DWORD a, char* out, size_t cap) {
    HMODULE mod = nullptr;
    char path[MAX_PATH] = "?";
    if (GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, reinterpret_cast<LPCSTR>(a), &mod) && mod) {
        GetModuleFileNameA(mod, path, MAX_PATH);
        const char* base = std::strrchr(path, '\\');
        sprintf_s(out, cap, "%s+%lX", base ? base + 1 : path, static_cast<unsigned long>(a - reinterpret_cast<DWORD>(mod)));
    } else {
        sprintf_s(out, cap, "%08lX", static_cast<unsigned long>(a));
    }
}

inline BOOL CALLBACK DumpWindow(HWND w, LPARAM) {
    DWORD pid = 0;
    GetWindowThreadProcessId(w, &pid);
    if (pid != GetCurrentProcessId()) return TRUE;
    char cls[64] = "", title[64] = "";
    GetClassNameA(w, cls, sizeof(cls));
    GetWindowTextA(w, title, sizeof(title));
    RECT r{}, c{};
    GetWindowRect(w, &r);
    GetClientRect(w, &c);
    ds2::log().Detail("watchdog: window %p class %s \"%s\" win %ld,%ld %ldx%ld client %ldx%ld visible %d iconic %d hung %d", static_cast<void*>(w), cls, title, r.left, r.top,
                     r.right - r.left, r.bottom - r.top, c.right, c.bottom, IsWindowVisible(w) ? 1 : 0, IsIconic(w) ? 1 : 0, IsHungAppWindow(w) ? 1 : 0);
    return TRUE;
}

inline void CollectStack(ThreadSnap& t, DWORD ebp, DWORD esp) {
    __try {
        DWORD bp = ebp;
        for (int k = 0; k < 24 && bp > esp && bp < esp + 0x100000 && !(bp & 3); ++k) {
            DWORD ret = reinterpret_cast<const DWORD*>(bp)[1];
            if (IsCodeAddress(ret)) t.frames[t.nframes++] = ret;
            bp = reinterpret_cast<const DWORD*>(bp)[0];
        }
        const DWORD* sp = reinterpret_cast<const DWORD*>(esp & ~3UL);
        for (int k = 0; k < 2048 && t.nwords < 40; ++k)
            if (IsCodeAddress(sp[k])) t.words[t.nwords++] = sp[k];
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
}

inline void DumpThreads(DWORD stalledMs) {
    static ThreadSnap snaps[96];
    int n = 0;
    const DWORD pid = GetCurrentProcessId(), self = GetCurrentThreadId();
    HANDLE hs[96] = {};
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
    if (snap == INVALID_HANDLE_VALUE) return;
    THREADENTRY32 te{sizeof(te)};
    for (BOOL ok = Thread32First(snap, &te); ok && n < 96; ok = Thread32Next(snap, &te)) {
        if (te.th32OwnerProcessID != pid || te.th32ThreadID == self) continue;
        snaps[n] = ThreadSnap();
        snaps[n].tid = te.th32ThreadID;
        hs[n] = OpenThread(THREAD_SUSPEND_RESUME | THREAD_GET_CONTEXT | THREAD_QUERY_INFORMATION, FALSE, te.th32ThreadID);
        if (hs[n]) snaps[n].cpu0 = ThreadCpuMs(hs[n]);
        ++n;
    }
    CloseHandle(snap);
    Sleep(1000);   // CPU used in this second tells a spinning thread from a waiting one
    // Collect with the thread stopped, with no allocation and no lock (a stopped thread may hold the heap or the log).
    for (int i = 0; i < n; ++i) {
        if (!hs[i]) continue;
        snaps[i].cpu1 = ThreadCpuMs(hs[i]);
        if (SuspendThread(hs[i]) == static_cast<DWORD>(-1)) continue;
        CONTEXT ctx{};
        ctx.ContextFlags = CONTEXT_CONTROL | CONTEXT_INTEGER;
        if (GetThreadContext(hs[i], &ctx)) {
            ThreadSnap& t = snaps[i];
            t.got = true;
            t.eip = ctx.Eip;
            t.esp = ctx.Esp;
            t.ebp = ctx.Ebp;
            CollectStack(t, ctx.Ebp, ctx.Esp);
        }
        ResumeThread(hs[i]);
    }
    char w[160];
    ds2::log().Detail("watchdog: ---- no Present for %lu ms: %d other threads (the presenting thread is %lu), %ld Presents, %ld devices ----", stalledMs, n,
                     g_mainThread, g_presentCount, g_devices);
    for (int i = 0; i < n; ++i) {
        ThreadSnap& t = snaps[i];
        if (hs[i]) CloseHandle(hs[i]);
        if (!t.got) {
            ds2::log().Detail("watchdog: thread %lu: no context", t.tid);
            continue;
        }
        Where(t.eip, w, sizeof(w));
        std::string line = "watchdog: thread " + std::to_string(t.tid) + (t.tid == g_mainThread ? " (MAIN/presenting)" : "") + " cpu " +
                           std::to_string(t.cpu1 - t.cpu0) + " ms/s at " + w;
        if (t.nframes) {
            line += " | frames:";
            for (int k = 0; k < t.nframes; ++k) {
                Where(t.frames[k], w, sizeof(w));
                line += std::string(" ") + w;
            }
        }
        ds2::log().Detail("%s", line.c_str());
        if (t.nwords && (t.tid == g_mainThread || t.cpu1 - t.cpu0 > 20)) {   // (the stack words of the main thread and of busy threads)
            std::string sl = "watchdog:   stack words:";
            for (int k = 0; k < t.nwords; ++k) {
                Where(t.words[k], w, sizeof(w));
                sl += std::string(" ") + w;
            }
            ds2::log().Detail("%s", sl.c_str());
        }
    }
    int cur = -1, pend = -1;
    if (ReadWorldState(&cur, &pend)) ds2::log().Detail("watchdog: world state current=%s pending=%s", WorldStateName(cur), WorldStateName(pend));
    ds2::log().Detail("watchdog: last device event %lu ms ago, %ld Presents on the current device", GetTickCount() - g_lastDeviceTick, g_presentsOnDevice);
    EnumWindows(DumpWindow, 0);
}

inline DWORD WINAPI WatchdogMain(LPVOID) {
    Sleep(5000);
    char tmp[16];
    const DWORD limit = GetEnvironmentVariableA("DS2_WATCHDOG_MS", tmp, sizeof(tmp)) ? static_cast<DWORD>(atoi(tmp)) : 20000;   // (the variable is for tests)
    int prevCur = -999, prevPend = -999, dumps = 0;
    DWORD lastDump = 0;
    bool stalled = false;
    for (;;) {
        Sleep(250);
        int cur = 0, pend = 0;
        if (ReadWorldState(&cur, &pend) && (cur != prevCur || pend != prevPend)) {
            prevCur = cur;
            prevPend = pend;
            ds2::log().Detail("watchdog: world state current=%s pending=%s (%ld Presents, %ld devices)", WorldStateName(cur), WorldStateName(pend), g_presentCount, g_devices);
        }
        const DWORD now = GetTickCount(), lp = g_lastPresent;
        if (!lp) continue;
        if (now - lp >= limit) {
            stalled = true;
            if (dumps < 4 && ds2::log().detail() && (!dumps || now - lastDump >= 60000)) {
                ++dumps;
                lastDump = now;
                DumpThreads(now - lp);
            }
        } else if (stalled) {
            stalled = false;
            ds2::log().Detail("watchdog: presenting again");
        }
    }
}

inline void StartWatchdog() {
    if (g_watchdogStarted) return;
    g_watchdogStarted = true;
    if (HANDLE h = CreateThread(nullptr, 0, WatchdogMain, nullptr, 0, nullptr)) CloseHandle(h);
}

// "push 0 x4; push eax; call [ecx+0x44]" = device->Present(NULL, NULL, NULL, NULL) in the renderer (end of frame and two
// loading-screen paths). Located by signature (same code in Steam v2.3 at 0x50702e/0x509e1d/0x509e8a and Broken World at
// 0x5152fe/0x5180ed/0x51815a); each pattern starts 16 bytes before the "push 0" sequence.
inline const char* const kPresentPatterns[] = {
    "84 C0 75 29 8B 86 C0 06 00 00 85 C0 74 1F 8B 08 6A 00 6A 00 6A 00 6A 00 50 FF 51 44 8A 86 F8 06 00 00",
    "C3 07 00 00 84 C0 74 31 8B 86 C0 06 00 00 8B 08 6A 00 6A 00 6A 00 6A 00 50 FF 51 44 8A 86 F8 06 00 00",
    "E8 ?? ?? ?? ?? 02 B3 01 8B 86 C0 06 00 00 8B 08 6A 00 6A 00 6A 00 6A 00 50 FF 51 44 84 DB 5B 74 14",
};
constexpr DWORD kPresentPatternOffset = 16;
inline const BYTE kPresentOrig[12] = {0x6A, 0x00, 0x6A, 0x00, 0x6A, 0x00, 0x6A, 0x00, 0x50, 0xFF, 0x51, 0x44};

// "mov ecx,[esi+0x4c]; call <radar>" at +0x19 of the interface pass (Steam sub_4783cf / BW sub_480348).
inline const char* const kPassPattern = "A1 ?? ?? ?? ?? 83 78 1C 2C 56 8B F1 74 ?? 8B 4E 3C E8 ?? ?? ?? ?? 8B 4E 4C E8 ?? ?? ?? ?? A1";

using Direct3DCreate9_t = IDirect3D9*(WINAPI*)(UINT);
using CreateDevice_t = HRESULT(STDMETHODCALLTYPE*)(IDirect3D9*, UINT, D3DDEVTYPE, HWND, DWORD, D3DPRESENT_PARAMETERS*,
                                                   IDirect3DDevice9**);
using Reset_t = HRESULT(STDMETHODCALLTYPE*)(IDirect3DDevice9*, D3DPRESENT_PARAMETERS*);
using Radar_t = void(__fastcall*)(void* self, void* edx);

inline HRESULT STDMETHODCALLTYPE HookCreateDevice(IDirect3D9* d3d, UINT adapter, D3DDEVTYPE type, HWND focus, DWORD flags,
                                                  D3DPRESENT_PARAMETERS* pp, IDirect3DDevice9** out);
inline HRESULT STDMETHODCALLTYPE HookReset(IDirect3DDevice9* dev, D3DPRESENT_PARAMETERS* pp);
inline HRESULT __stdcall HubPresent(void* device);
inline void __fastcall HookRadar(void* self, void* edx);
inline IDirect3D9* WINAPI HookDirect3DCreate9(UINT sdk);

// IDirect3D9::CreateDevice and IDirect3DDevice9::Reset (the ds2dev harness hooks the same slots; see vtable_hook.h)
inline ds2::VtableHook g_createDeviceHook(16, reinterpret_cast<void*>(HookCreateDevice));
inline ds2::VtableHook g_resetHook(16, reinterpret_cast<void*>(HookReset));

// IDirect3D9::GetAdapterModeCount. At its start the game lists the display modes with `for (n = 0; n < GetAdapterModeCount(...); ++n)`, and Direct3D
// asks the driver for the whole list at every call: 187 modes of a 3440x1440 screen, 1.1 ms each, 0.25 s in all. The answer is kept for a moment.
using GetAdapterModeCount_t = UINT(STDMETHODCALLTYPE*)(IDirect3D9*, UINT, D3DFORMAT);
inline UINT STDMETHODCALLTYPE HookGetAdapterModeCount(IDirect3D9* d3d, UINT adapter, D3DFORMAT format);
inline ds2::VtableHook g_modeCountHook(6, reinterpret_cast<void*>(HookGetAdapterModeCount));
inline UINT STDMETHODCALLTYPE HookGetAdapterModeCount(IDirect3D9* d3d, UINT adapter, D3DFORMAT format) {
    static thread_local struct { IDirect3D9* d3d; UINT adapter; D3DFORMAT format; DWORD tick; UINT count; } last;
    const DWORD now = GetTickCount();
    if (last.d3d != d3d || last.adapter != adapter || last.format != format || now - last.tick > 200)
        last = {d3d, adapter, format, now, g_modeCountHook.Original<GetAdapterModeCount_t>(d3d)(d3d, adapter, format)};
    return last.count;
}
inline Direct3DCreate9_t g_Direct3DCreate9 = nullptr;
inline Radar_t g_radar = nullptr;
inline bool g_haveDevice = false, g_havePresent = false, g_haveWorld = false;
inline bool g_triedDevice = false, g_triedPresent = false, g_triedWorld = false;

template <class Call>
inline HRESULT WithAdjustedParams(D3DPRESENT_PARAMETERS* pp, Call call, bool* adjusted) {
    *adjusted = false;
    D3DPRESENT_PARAMETERS mine = *pp;
    for (int i = 0; i < g_n; ++i)
        if (g_cb[i].AdjustParams && g_cb[i].AdjustParams(&mine, pp)) *adjusted = true;
    if (*adjusted) {
        HRESULT hr = call(&mine);
        if (SUCCEEDED(hr)) {   // the game keeps the back-buffer size it asked for (it reads it back)
            UINT w = pp->BackBufferWidth, h = pp->BackBufferHeight;
            *pp = mine;
            pp->BackBufferWidth = w;
            pp->BackBufferHeight = h;
            return hr;
        }
        ds2::log().Write("d3dhub: adjusted presentation parameters refused (0x%08lX), the game's own are used",
                         static_cast<unsigned long>(hr));
        *adjusted = false;
    }
    return call(pp);
}

// One line per Reset (and the first failures in detail): what the game asked for, how long it took and what came back. A Reset that
// fails while default-pool resources are alive answers D3DERR_INVALIDCALL; the retry in DS2Widescreen then repeats the frame.
inline void LogReset(const char* who, const D3DPRESENT_PARAMETERS* pp, HRESULT hr, DWORD ms) {
    static int n = 0, failed = 0;
    ++n;
    if (FAILED(hr)) ++failed;
    if (SUCCEEDED(hr) && n > 40) return;   // (a long session of working resets is not interesting)
    if (FAILED(hr) && failed > 12 && failed % 100 != 0) return;
    ds2::log().Write("d3dhub: %s #%d: %ux%u %s fmt=%d ms=%d -> 0x%08lX%s (%lu ms)", who, n, pp->BackBufferWidth, pp->BackBufferHeight,
                     pp->Windowed ? "windowed" : "fullscreen", static_cast<int>(pp->BackBufferFormat), static_cast<int>(pp->MultiSampleType),
                     static_cast<unsigned long>(hr), FAILED(hr) ? " FAILED" : "", static_cast<unsigned long>(ms));
}

// The device's own Reset - a flip-model (Ex) device is reset with ResetEx and its flip parameters.
inline HRESULT CallReset(IDirect3DDevice9* dev, D3DPRESENT_PARAMETERS* p) {
    {   // Test only (the ds2dev harness command "failreset hub N" sets the variable): the next N Resets are refused as if the device were lost,
        // for the Reset paths the harness's own device-table hook does not see (the flip-model device is reset through ResetEx).
        char v[16];
        if (GetEnvironmentVariableA("DS2_HUB_FAILRESET", v, sizeof(v)) > 0) {
            const int n = std::atoi(v);
            if (n > 0) {
                _snprintf_s(v, sizeof(v), _TRUNCATE, "%d", n - 1);
                SetEnvironmentVariableA("DS2_HUB_FAILRESET", v);
                ds2::log().Write("d3dhub: test: this Reset is refused (DS2_HUB_FAILRESET), %d more", n - 1);
                return static_cast<HRESULT>(0x88760868);
            }
        }
    }
    return flip::IsFlipDevice(dev) ? flip::Reset(dev, p) : g_resetHook.Original<Reset_t>(dev)(dev, p);
}

// Detail log: who called Reset / CreateDevice (the return address and the code addresses of the game's exe found on the stack above it, as
// module+offset). Used to see which game function drives a device change (docs/handoff/live-settings-audit.md section 8).
inline int StackCode(const DWORD* sp, DWORD* out, int cap) {
    int found = 0;
    __try {
        for (int k = 0; k < 600 && found < cap; ++k)
            if (sp[k] >= 0x401000 && sp[k] < 0xD00000 && IsCodeAddress(sp[k])) out[found++] = sp[k];
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
    return found;
}

inline void LogCaller(const char* what, void* returnAddress, const DWORD* sp) {
    if (!ds2::log().detail()) return;
    char w[128];
    Where(reinterpret_cast<DWORD>(returnAddress), w, sizeof(w));
    DWORD code[14];
    const int n = StackCode(sp, code, 14);
    std::string line = std::string("d3dhub: ") + what + " called from " + w + "; exe code on the stack:";
    for (int i = 0; i < n; ++i) {
        char t[32];
        sprintf_s(t, " %06lX", static_cast<unsigned long>(code[i]));
        line += t;
    }
    ds2::log().Detail("%s", line.c_str());
}

inline HRESULT STDMETHODCALLTYPE HookReset(IDirect3DDevice9* dev, D3DPRESENT_PARAMETERS* pp) {
    LogCaller("Reset", _ReturnAddress(), static_cast<const DWORD*>(_AddressOfReturnAddress()));
    for (int i = 0; i < g_n; ++i)
        if (g_cb[i].BeforeReset) g_cb[i].BeforeReset(dev);
    bool adjusted = false;
    DWORD t0 = GetTickCount();
    HRESULT hr = WithAdjustedParams(pp, [&](D3DPRESENT_PARAMETERS* p) { return CallReset(dev, p); }, &adjusted);
    LogReset("Reset", pp, hr, GetTickCount() - t0);
    if (FAILED(hr))
        for (int i = 0; i < g_n; ++i)
            if (g_cb[i].ResetFailed) g_cb[i].ResetFailed(dev, hr);
    if (SUCCEEDED(hr))
        for (int i = 0; i < g_n; ++i)
            if (g_cb[i].AfterReset) g_cb[i].AfterReset(dev, pp, adjusted);
    return hr;
}

// One line per device the game creates: the process's thread count and free address space. The game is a 32-bit process with 2 GB of
// address space and replaces its Direct3D device at every menu <-> world change; a device that something keeps alive after the game
// let go of it (an overlay or capture tool holding a reference) leaves its driver threads and memory behind, so the threads climb by
// about 15 per device and the free address space shrinks until an allocation fails (docs/handoff/bw-crash-load-after-mp.md). A report
// whose log shows that climb names the cause without a debugger.
// Counting takes 0.13 s (the snapshot holds every thread of the whole system), so a worker thread does it.
struct ProcessState {
    const char* what;
    int created;
};
inline DWORD WINAPI CountProcessState(void* arg) {
    const ProcessState state = *static_cast<ProcessState*>(arg);
    delete static_cast<ProcessState*>(arg);
    int threads = 0;
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
    if (snap != INVALID_HANDLE_VALUE) {
        THREADENTRY32 te{sizeof(te)};
        const DWORD pid = GetCurrentProcessId();
        for (BOOL ok = Thread32First(snap, &te); ok; ok = Thread32Next(snap, &te))
            if (te.th32OwnerProcessID == pid) ++threads;
        CloseHandle(snap);
    }
    SYSTEM_INFO si;
    GetSystemInfo(&si);
    SIZE_T freeBytes = 0, largest = 0;
    MEMORY_BASIC_INFORMATION mbi;
    for (auto at = static_cast<const BYTE*>(si.lpMinimumApplicationAddress); at < static_cast<const BYTE*>(si.lpMaximumApplicationAddress);) {
        if (!VirtualQuery(at, &mbi, sizeof(mbi))) break;
        if (mbi.State == MEM_FREE) {
            freeBytes += mbi.RegionSize;
            if (mbi.RegionSize > largest) largest = mbi.RegionSize;
        }
        at = static_cast<const BYTE*>(mbi.BaseAddress) + mbi.RegionSize;
    }
    ds2::log().Write("d3dhub: %s #%d: %d threads, %u MB free address space (largest block %u MB)", state.what, state.created, threads,
                     static_cast<unsigned>(freeBytes >> 20), static_cast<unsigned>(largest >> 20));
    return 0;
}
inline void LogProcessState(const char* what) {   // `what`: a string literal
    static int created = 0;
    auto* state = new ProcessState{what, ++created};
    if (!QueueUserWorkItem(CountProcessState, state, WT_EXECUTELONGFUNCTION)) CountProcessState(state);
}

// ReuseDevice: the game replaces its Direct3D device at every menu <-> world change. A device that something outside the game keeps
// alive after the game let go of it (a Steam overlay or capture tool holding a reference is the suspect in a player's crash report,
// docs/handoff/bw-crash-load-after-mp.md) is never destroyed: its driver threads and memory stay until the 32-bit game runs out of
// address space. With ReuseDevice the hub keeps a reference of its own to the device it handed out and, when the game asks for the
// next one with the same adapter, device type, focus window and behaviour flags, resets that device to the new parameters (the
// plugins' resources are released first, exactly as for a Reset) and hands it out again instead of creating another: one device for
// the whole session, whoever else holds it. Anything that goes wrong (the Reset is refused, other parameters) falls back to the
// game's own CreateDevice, which is what happens without the setting.
inline void DropKept() {
    if (!g_kept.dev) return;
    IDirect3DDevice9* d = g_kept.dev;
    g_kept = Kept();
    d->Release();
}

inline HRESULT ReuseKept(D3DPRESENT_PARAMETERS* pp, IDirect3DDevice9** out) {
    IDirect3DDevice9* dev = g_kept.dev;
    for (int i = 0; i < g_n; ++i)
        if (g_cb[i].BeforeReset) g_cb[i].BeforeReset(dev);
    bool adjusted = false;
    HRESULT hr = WithAdjustedParams(pp, [&](D3DPRESENT_PARAMETERS* p) { return CallReset(dev, p); }, &adjusted);
    if (FAILED(hr)) {
        for (int i = 0; i < g_n; ++i)
            if (g_cb[i].ResetFailed) g_cb[i].ResetFailed(dev, hr);
        ds2::log().Write("d3dhub: ReuseDevice: Reset refused (0x%08lX), the game creates a new device", static_cast<unsigned long>(hr));
        return hr;
    }
    dev->AddRef();   // the game's reference
    *out = dev;
    g_device = dev;
    g_resetHook.Install(dev);
    for (int i = 0; i < g_n; ++i)
        if (g_cb[i].Created) g_cb[i].Created(dev, pp, adjusted);
    return hr;
}

inline HRESULT STDMETHODCALLTYPE HookCreateDevice(IDirect3D9* d3d, UINT adapter, D3DDEVTYPE type, HWND focus, DWORD flags,
                                                  D3DPRESENT_PARAMETERS* pp, IDirect3DDevice9** out) {
    ds2::log().Detail("d3dhub: CreateDevice begin: %ux%u %s (thread %lu, %ld Presents on the previous device)", pp ? pp->BackBufferWidth : 0,
                     pp ? pp->BackBufferHeight : 0, pp && pp->Windowed ? "windowed" : "fullscreen", GetCurrentThreadId(), g_presentsOnDevice);
    g_lastDeviceTick = GetTickCount();
    LogCaller("CreateDevice", _ReturnAddress(), static_cast<const DWORD*>(_AddressOfReturnAddress()));
    for (int i = 0; i < g_n; ++i)
        if (g_cb[i].BeforeCreate) g_cb[i].BeforeCreate();
    flip::Forget();
    if (g_reuse && g_kept.dev) {
        if (g_kept.d3d == d3d && g_kept.adapter == adapter && g_kept.type == type && g_kept.focus == focus && g_kept.flags == flags && out &&
            SUCCEEDED(ReuseKept(pp, out))) {
            LogProcessState("device reused");
            return D3D_OK;
        }
        DropKept();   // not reusable: let it go before the game's next device exists
    }
    bool adjusted = false;
    HRESULT hr = WithAdjustedParams(
        pp,
        [&](D3DPRESENT_PARAMETERS* p) {
            const DWORD behavior = g_singleThread && g_revalidate ? flags & ~static_cast<DWORD>(D3DCREATE_MULTITHREADED) : flags;
            HRESULT made = D3D_OK;
            if (flip::CreateDevice(d3d, adapter, type, focus, behavior, p, out, &made)) return made;   // FlipModel: an Ex device
            flip::NormalDevice();
            return g_createDeviceHook.Original<CreateDevice_t>(d3d)(d3d, adapter, type, focus, behavior, p, out);
        },
        &adjusted);
    if (SUCCEEDED(hr) && out && *out) {
        g_device = *out;
        if (g_reuse) {
            g_kept = {*out, d3d, adapter, type, focus, flags};
            (*out)->AddRef();
        }
        g_resetHook.Install(*out);
        for (int i = 0; i < g_n; ++i)
            if (g_cb[i].Created) g_cb[i].Created(*out, pp, adjusted);
        LogProcessState("device created");
        InterlockedIncrement(&g_devices);
        g_presentsOnDevice = 0;
        g_lastDeviceTick = GetTickCount();
    } else if (FAILED(hr)) {
        // D3DERR_DEVICELOST at CreateDevice = another program holds the display in exclusive fullscreen (or the desktop is locked / a mode switch is
        // running); the game retries a few dozen times and then ends with "Video initialization failure ... Could not restore renderer".
        static int failed = 0;
        ++failed;
        if (failed <= 3 || failed % 20 == 0)
            ds2::log().Write("d3dhub: CreateDevice #%d failed: 0x%08lX%s (%ux%u %s)", failed, static_cast<unsigned long>(hr),
                             hr == static_cast<HRESULT>(0x88760868) ? " D3DERR_DEVICELOST - another program holds the display exclusively (or a display mode change is running)" : "",
                             pp ? pp->BackBufferWidth : 0, pp ? pp->BackBufferHeight : 0, pp && pp->Windowed ? "windowed" : "fullscreen");
    }
    return hr;
}

inline IDirect3D9* WINAPI HookDirect3DCreate9(UINT sdk) {
    IDirect3D9* d3d = flip::Wanted() ? flip::CreateD3D() : nullptr;   // FlipModel: a Direct3D 9Ex object
    if (!d3d) d3d = g_Direct3DCreate9(sdk);
    if (d3d) g_createDeviceHook.Install(d3d), g_modeCountHook.Install(d3d);
    return d3d;
}

// The patched Present calls (stdcall, one argument = the device). Once per frame every plugin gets to put its vtable hooks
// back: the native Direct3D 9 on current AMD drivers swaps the device's method table for a heap copy a few frames after
// creation (seen with ds2dev on an RX 7900 XTX), which silently switches off every table hook installed at creation. A table
// that is hooked already is a lookup.
inline HRESULT __stdcall SkippedPresent(void*, const RECT*, const RECT*, HWND, const void*) { return D3D_OK; }

inline HRESULT __stdcall HubPresent(void* device) {
    auto dev = static_cast<IDirect3DDevice9*>(device);
    g_lastPresent = GetTickCount();
    g_mainThread = GetCurrentThreadId();
    InterlockedIncrement(&g_presentCount);
    if (InterlockedIncrement(&g_presentsOnDevice) == 1)
        ds2::log().Detail("d3dhub: first Present on device #%ld (thread %lu)", g_devices, GetCurrentThreadId());
    auto present = reinterpret_cast<PresentFn>((*static_cast<void***>(device))[17]);
    if (g_revalidate) {
        g_resetHook.Install(dev);
        flip::Frame(dev);
        for (int i = 0; i < g_n; ++i)
            if (g_cb[i].Frame) g_cb[i].Frame(dev);
    }
    bool skip = false;
    for (int i = 0; i < g_n; ++i)
        if (g_cb[i].SkipPresent && g_cb[i].SkipPresent(dev)) skip = true;
    // A skipped frame still goes through the Present callbacks (DS2Widescreen composes the interface layer before the Present and
    // puts the game's picture back after it: leaving them out lets their per-frame state run out of step and the next frame is
    // drawn wrong); only the device's own Present is replaced by a call that does nothing and succeeds, as a working one does.
    if (skip) present = SkippedPresent;
    for (int i = 0; i < g_n; ++i)
        if (g_cb[i].PresentCall) g_cb[i].PresentCall(dev, true);
    int by = 0;
    while (by < g_n && !g_cb[by].Present) ++by;
    const HRESULT hr = by < g_n ? g_cb[by].Present(dev, present) : present(device, nullptr, nullptr, nullptr, nullptr);
    for (int i = 0; i < g_n; ++i)
        if (g_cb[i].PresentCall) g_cb[i].PresentCall(dev, false);
    return hr;
}

inline void __fastcall HookRadar(void* self, void* edx) {
    IDirect3DDevice9* dev = g_device;
    static bool logged = false;
    if (!logged) {   // the order in which the plugins see the finished world (photo mode's picture must follow the anti-aliasing)
        logged = true;
        std::string order;
        for (int i = 0; i < g_n; ++i)
            if (g_cb[i].WorldFinished) order += std::string(order.empty() ? "" : " -> ") + g_cb[i].name + " (" + std::to_string(g_cb[i].priority) + ")";
        ds2::log().Detail("d3dhub: first world-finished point, order: %s", order.c_str());
    }
    for (int i = 0; i < g_n; ++i)
        if (g_cb[i].WorldFinished) g_cb[i].WorldFinished(dev);
    for (int i = 0; i < g_n; ++i)
        if (g_cb[i].RadarCall) g_cb[i].RadarCall(dev, self, true);
    int bound = -1;
    for (int i = 0; i < g_n && bound < 0; ++i)
        if (g_cb[i].BindRadar ? g_cb[i].BindRadar(dev, self) : (g_cb[i].BindInterface && g_cb[i].BindInterface(dev))) bound = i;
    g_radar(self, edx);
    if (bound >= 0 && g_cb[bound].UnbindInterface) g_cb[bound].UnbindInterface();
    for (int i = 0; i < g_n; ++i)
        if (g_cb[i].RadarCall) g_cb[i].RadarCall(dev, self, false);
}

inline bool InstallDevice() {
    if (g_triedDevice) return g_haveDevice;
    g_triedDevice = true;
    g_Direct3DCreate9 = static_cast<Direct3DCreate9_t>(ds2::HookImport(
        "d3d9.dll", "Direct3DCreate9", reinterpret_cast<void*>(HookDirect3DCreate9), "d3dhub: Direct3DCreate9 (device events)"));
    return g_haveDevice = g_Direct3DCreate9 != nullptr;
}

inline bool InstallPresent() {
    if (g_triedPresent) return g_havePresent;
    g_triedPresent = true;
    for (const char* pattern : kPresentPatterns) {
        DWORD found = ds2::FindUnique(pattern);
        if (!found) {
            ds2::log().Write("SKIP d3dhub: a Present call was not found (per-frame work may be missing)");
            continue;
        }
        DWORD site = found + kPresentPatternOffset;
        BYTE patch[12] = {0x50, 0xE8, 0, 0, 0, 0, 0x90, 0x90, 0x90, 0x90, 0x90, 0x90};
        LONG rel = static_cast<LONG>(reinterpret_cast<DWORD>(&HubPresent) - (site + 1 + 5));
        std::memcpy(patch + 2, &rel, 4);
        if (ds2::PatchBytes(site, kPresentOrig, patch, sizeof(patch), "d3dhub: Present call (per-frame stage)")) g_havePresent = true;
    }
    if (g_havePresent) StartWatchdog();
    return g_havePresent;
}

inline bool InstallWorld() {
    if (g_triedWorld) return g_haveWorld;
    g_triedWorld = true;
    DWORD pass = ds2::FindUnique(kPassPattern);
    if (!pass) {
        ds2::log().Write("SKIP d3dhub: interface pass not found (no world-finished point)");
        return false;
    }
    DWORD site = pass + 0x19, target = site + 5 + *reinterpret_cast<const LONG*>(site + 1);
    g_radar = reinterpret_cast<Radar_t>(target);
    return g_haveWorld = ds2::RedirectCall(site, target, reinterpret_cast<DWORD>(&HookRadar), "d3dhub: interface pass (world-finished point)");
}

inline DWORD Register(const Callbacks* cb) {
    if (!cb || cb->size < offsetof(Callbacks, BeforeCreate)) return 0;
    if (g_n >= kMax) {
        ds2::log().Write("FAIL d3dhub: no room for '%s' (%d callbacks registered already): raise d3dhub kMax", cb->name ? cb->name : "?", g_n);
        return 0;
    }
    Callbacks c;
    std::memcpy(&c, cb, cb->size < sizeof(Callbacks) ? cb->size : sizeof(Callbacks));
    int at = g_n++;   // insertion by priority (stable)
    while (at > 0 && g_cb[at - 1].priority > c.priority) {
        g_cb[at] = g_cb[at - 1];
        --at;
    }
    g_cb[at] = c;
    bool needWorld = c.WorldFinished || c.BindInterface || c.RadarCall;
    bool needDevice = c.BeforeCreate || c.AdjustParams || c.Created || c.BeforeReset || c.AfterReset || c.ResetFailed || needWorld;
    bool needPresent = c.Frame || c.Present || c.SkipPresent || c.PresentCall;
    DWORD have = 0;
    if (needDevice && InstallDevice()) have |= kHaveDevice;
    if (needPresent && InstallPresent()) have |= kHavePresent;
    if (needWorld && InstallWorld()) have |= kHaveWorld;
    ds2::log().Detail("d3dhub: %s registered (priority %d; device %d, present %d, world %d)", c.name, c.priority,
                     needDevice ? (have & kHaveDevice ? 1 : -1) : 0, needPresent ? (have & kHavePresent ? 1 : -1) : 0,
                     needWorld ? (have & kHaveWorld ? 1 : -1) : 0);
    return have;
}

inline void SetRevalidate(bool on) { g_revalidate = on; }
inline void SetReuseDevice(bool on) { g_reuse = on; }
inline void SetFlipModel(bool on) {
    flip::SetWanted(on);
    if (on) InstallDevice();   // (the Direct3DCreate9 import must be ours even when no plugin has a device callback)
}

inline void SetSingleThread(bool on) { g_singleThread = on; }

inline int DeviceThread(const char* key, const char* value) {
    if (_stricmp(key, "DeviceThread") == 0) {   // (before the device is made or while the game runs)
        const bool on = atoi(value) != 0;
        if (on && !flip::g_wanted) {
            ds2::log().Write("d3dthread: DeviceThread has no effect: the game has no flip-model device");
            return 2;
        }
        return flip::thr::Want(on);
    }
    if (!flip::g_dev) return -1;
    if (_stricmp(key, "DeviceThreadStats") == 0) return flip::thr::LogStats(), 1;
    if (_stricmp(key, "DeviceThreadProbe") == 0) return flip::thr::g_probe ? flip::thr::ProbeAsk(value), 1 : -1;
    return 0;
}

inline Api g_api = {kApiVersion, sizeof(Api), Register, SetRevalidate, nullptr, SetReuseDevice, SetFlipModel, SetSingleThread, DeviceThread, flip::thr::Hold, &flip::thr::g_workerTid};

}  // namespace impl

// The hub of this process: the first plugin to call this owns it (its copy of the code installs the hooks), later ones
// get that copy's API. Call from DllMain. nullptr = unusable (version mismatch).
inline const Api* Connect(const char* who) {
    char name[64];
    sprintf_s(name, "Local\\DS2RevivalD3DHub.%lu", GetCurrentProcessId());
    HANDLE map = CreateFileMappingA(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, 0, sizeof(void*), name);
    bool owner = map && GetLastError() != ERROR_ALREADY_EXISTS;   // (the handle stays open: the mapping lives as long as the process)
    auto view = map ? static_cast<const Api**>(MapViewOfFile(map, FILE_MAP_WRITE, 0, 0, sizeof(void*))) : nullptr;
    const Api* api = nullptr;
    if (view) {
        if (owner) {
            impl::g_api.owner = who;
            *view = &impl::g_api;
        }
        api = *view;
        UnmapViewOfFile(view);
    } else {
        // no shared object: stand alone
        impl::g_api.owner = who;
        api = &impl::g_api;
        owner = true;
    }
    if (!api || api->size < sizeof(DWORD) * 2 || api->version != kApiVersion) {
        ds2::log().Write("d3dhub: the hub of %s has API version %lu, this plugin needs %lu - no Direct3D features",
                         api && api->owner ? api->owner : "another plugin", api ? api->version : 0, kApiVersion);
        return nullptr;
    }
    ds2::log().Detail(owner ? "d3dhub: %s owns the Direct3D hooks" : "d3dhub: %s uses the Direct3D hooks of %s", who, api->owner);
    return api;
}

}  // namespace ds2::d3dhub
