// [Fixes] SkipDeviceLock = 0, 1 (default since 1.6.3) = the game's Direct3D device is created without its global lock, and the game's texture loader is kept off it.
//
// The game creates its Direct3D device with D3DCREATE_MULTITHREADED (behavior flags 0x46) because one worker thread fills textures while
// the main thread renders: it calls CreateTexture, ColorFill and a texture's GetLevelDesc, LockRect, UnlockRect and GetSurfaceLevel (Steam sub_534670 and
// its Broken World twin; docs/analysis/single-thread-device.md, found with the ds2dev thread watch). With the flag Direct3D 9 and DXVK take a lock around
// every device call, 10-20% of the main thread. Without it the runtime has no lock, and that one thread would race with the main thread.
//
// This module makes the flag droppable by keeping that thread away from the runtime. The d3d hub clears the flag only when this module asks for it
// (SetSingleThread), which it does only after its own hooks are in place. It works at the Direct3D level (the texture's vtable), so it needs no exe address
// and covers the Steam and the Broken World exe alike:
//   - CreateTexture is hooked on the device: the texture's description (size, levels, format, usage, pool) is remembered, and the texture's
//     GetLevelDesc / LockRect / UnlockRect / GetSurfaceLevel / Release slots are hooked.
//   - Called from the main thread (the thread that created the device) every one of them goes straight to the runtime.
//   - GetLevelDesc from another thread is answered from the remembered description (what the runtime would report for a plain texture);
//     in the test mode DS2_TEXFILL_CHECK=1 the main thread's own GetLevelDesc calls compare the answer with the runtime's.
//   - LockRect from another thread hands out a private system-memory buffer (pitch = bytes of one row of the locked rectangle, pBits at its
//     top-left like the runtime), UnlockRect from the same thread queues "copy this buffer into that texture level" and keeps the texture
//     alive (AddRef). Nothing touches the device on that thread. The last Release of a texture is handed to the main thread too.
//   - The main thread applies the queue: a texture is brought up to date before it can be seen (SetTexture, UpdateTexture, GetSurfaceLevel,
//     a LockRect of the main thread: its own pending fills first), the rest within 1 ms of every frame (the hub's Frame stage) and everything
//     before the device is reset or replaced (a queued reference would keep a default-pool texture alive and the Reset would fail).
//   - Everything else that thread asks for (CreateTexture, ColorFill, a lock this module cannot answer: read-only, unknown format) is run by the main
//     thread at its next Direct3D call while the caller waits. Only when the main thread makes no Direct3D call at all (it is loading, or it waits for that
//     thread) does the caller make the call itself, and then the main thread cannot enter any Direct3D call until it is done (MainCall / Direct for the
//     hooked calls, a small stub in front of all the others: "the door" below).
// A pending fill is never seen half done: the game marks a texture usable only after its UnlockRect returned (the fill is queued by then), and
// the first use on the main thread goes through one of the points above, which apply the fill before the texture is used.
#include "../common/plugin.h"
#include "../common/d3dhub.h"
#include "../common/shortwait.h"
#include "lockwait.h"
#include <d3d9.h>
#include <malloc.h>
#include <atomic>
#include <cstring>
#include <unordered_map>
#include <vector>

bool StateCallsSetter(const void* fn);   // statecalls.cpp

namespace {

struct Info {
    UINT width, height, levels;
    D3DFORMAT format;
    DWORD usage;
    D3DPOOL pool;
};
struct Fill {
    IDirect3DTexture9* tex;
    UINT level;
    RECT rect;
    bool hasRect;
    DWORD flags;
    BYTE* buf;
    UINT rowBytes, rows;
};
struct Pending {   // a lock of this thread that has not been unlocked yet
    IDirect3DTexture9* tex;
    Fill fill;
};

SRWLOCK g_lock = SRWLOCK_INIT;
std::unordered_map<IDirect3DTexture9*, Info> g_info;
std::vector<Fill> g_queue;                                      // oldest first
std::unordered_map<IDirect3DTexture9*, int> g_queued;           // texture -> fills of it in g_queue
std::atomic<int> g_queuedCount{0};
std::vector<IDirect3DTexture9*> g_releases;                     // references another thread gave up: released by the main thread
std::atomic<int> g_releaseCount{0};
DWORD g_mainTid = 0;
bool g_check = false, g_stats = false;
constexpr BYTE kUnwritten = 0xA7;
__declspec(thread) Pending t_pending[8];

struct Counters {
    std::atomic<unsigned long> offLock{0}, offUnlock{0}, offDesc{0}, passLock{0}, passUnlock{0}, passDesc{0}, applied{0}, appliedNow{0}, appliedBudget{0},
        dropped{0}, descChecks{0}, descWrong{0}, offRelease{0}, holes{0}, held{0};
    unsigned long maxQueue = 0;
    std::atomic<unsigned long> created{0}, createdOff{0}, createdDxt1{0}, createdDxt5{0}, withRect{0}, withFlags{0}, partialLevel{0}, verified{0}, verifyFailed{0};
} g_n;

HRESULT STDMETHODCALLTYPE HookCreateTexture(IDirect3DDevice9*, UINT, UINT, UINT, DWORD, D3DFORMAT, D3DPOOL, IDirect3DTexture9**, HANDLE*);
HRESULT STDMETHODCALLTYPE HookSetTexture(IDirect3DDevice9*, DWORD, IDirect3DBaseTexture9*);
HRESULT STDMETHODCALLTYPE HookUpdateTexture(IDirect3DDevice9*, IDirect3DBaseTexture9*, IDirect3DBaseTexture9*);
HRESULT STDMETHODCALLTYPE HookLevelDesc(IDirect3DTexture9*, UINT, D3DSURFACE_DESC*);
HRESULT STDMETHODCALLTYPE HookGetSurfaceLevel(IDirect3DTexture9*, UINT, IDirect3DSurface9**);
HRESULT STDMETHODCALLTYPE HookLockRect(IDirect3DTexture9*, UINT, D3DLOCKED_RECT*, const RECT*, DWORD);
HRESULT STDMETHODCALLTYPE HookUnlockRect(IDirect3DTexture9*, UINT);
HRESULT STDMETHODCALLTYPE HookColorFill(IDirect3DDevice9*, IDirect3DSurface9*, const RECT*, D3DCOLOR);
ULONG STDMETHODCALLTYPE HookRelease(IDirect3DTexture9*);
HRESULT STDMETHODCALLTYPE HookDrawPrimitive(IDirect3DDevice9*, D3DPRIMITIVETYPE, UINT, UINT);
HRESULT STDMETHODCALLTYPE HookDrawIndexedPrimitive(IDirect3DDevice9*, D3DPRIMITIVETYPE, INT, UINT, UINT, UINT, UINT);
HRESULT STDMETHODCALLTYPE HookDrawPrimitiveUP(IDirect3DDevice9*, D3DPRIMITIVETYPE, UINT, const void*, UINT);
HRESULT STDMETHODCALLTYPE HookDrawIndexedPrimitiveUP(IDirect3DDevice9*, D3DPRIMITIVETYPE, UINT, UINT, UINT, const void*, D3DFORMAT, const void*, UINT);
HRESULT STDMETHODCALLTYPE HookBeginScene(IDirect3DDevice9*);
HRESULT STDMETHODCALLTYPE HookReadBack(IDirect3DDevice9*, IDirect3DSurface9*, IDirect3DSurface9*);
HRESULT STDMETHODCALLTYPE HookClear(IDirect3DDevice9*, DWORD, const D3DRECT*, DWORD, D3DCOLOR, float, DWORD);
HRESULT STDMETHODCALLTYPE HookCreateVertexBuffer(IDirect3DDevice9*, UINT, DWORD, DWORD, D3DPOOL, IDirect3DVertexBuffer9**, HANDLE*);
HRESULT STDMETHODCALLTYPE HookCreateIndexBuffer(IDirect3DDevice9*, UINT, DWORD, D3DFORMAT, D3DPOOL, IDirect3DIndexBuffer9**, HANDLE*);

ds2::VtableHook g_createTex(23, reinterpret_cast<void*>(HookCreateTexture)), g_setTex(65, reinterpret_cast<void*>(HookSetTexture)),
    g_updateTex(31, reinterpret_cast<void*>(HookUpdateTexture));
ds2::VtableHook g_colorFill(35, reinterpret_cast<void*>(HookColorFill)), g_release(2, reinterpret_cast<void*>(HookRelease)),
    g_dp(81, reinterpret_cast<void*>(HookDrawPrimitive)), g_dip(82, reinterpret_cast<void*>(HookDrawIndexedPrimitive)),
    g_dpup(83, reinterpret_cast<void*>(HookDrawPrimitiveUP)), g_dipup(84, reinterpret_cast<void*>(HookDrawIndexedPrimitiveUP)),
    g_beginScene(41, reinterpret_cast<void*>(HookBeginScene)), g_clear(43, reinterpret_cast<void*>(HookClear)),
    g_readBack(32, reinterpret_cast<void*>(HookReadBack)), g_createVb(26, reinterpret_cast<void*>(HookCreateVertexBuffer)),
    g_createIb(27, reinterpret_cast<void*>(HookCreateIndexBuffer));
ds2::VtableHook g_levelDesc(17, reinterpret_cast<void*>(HookLevelDesc)), g_getSurface(18, reinterpret_cast<void*>(HookGetSurfaceLevel)),
    g_lockRect(19, reinterpret_cast<void*>(HookLockRect)), g_unlockRect(20, reinterpret_cast<void*>(HookUnlockRect));

__declspec(thread) int t_direct = 0;   // this (other) thread is making a runtime call itself: what the runtime and the plugins below call back into passes straight through

bool OnMain() { return __readfsdword(0x24) == g_mainTid; }   // (GetCurrentThreadId)
const ds2::d3dhub::Api* g_holder = nullptr;   // [Display] DeviceThread: the hub's second thread makes the main thread's calls, it is not the loader
bool OffThread() { return !OnMain() && !t_direct && !(g_holder && *g_holder->deviceThreadId == GetCurrentThreadId()); }

// The gate. While the main thread is inside a hooked Direct3D call (g_inside) no other thread enters the runtime, and while another thread is inside
// (g_direct) the main thread waits at the door of its next hooked call. The main thread passes the door thousands of times per frame, the other side a few
// dozen times per world load, so only the rare side pays for the memory barrier: it publishes g_direct, makes every processor of the process publish its
// stores (FlushProcessWriteBuffers) and then reads g_inside. The main thread's store and load only have to stay in program order for the compiler.
std::atomic<int> g_inside{0}, g_direct{0};
int g_depth = 0;   // (main thread only) hooked calls nest: a draw flushes a texture, which locks it
SRWLOCK g_directLock = SRWLOCK_INIT;
volatile DWORD g_mainTick = 0;   // the time of the main thread's last hooked call (Ticks): is it using Direct3D at all?
// The clock GetTickCount reads, in its own unit: it is noted at every hooked call, thousands per frame.
DWORD Ticks() { return *reinterpret_cast<const volatile DWORD*>(0x7FFE0320); }
DWORD MsSince(DWORD ticks) { return static_cast<DWORD>(static_cast<unsigned long long>(Ticks() - ticks) * *reinterpret_cast<const volatile DWORD*>(0x7FFE0004) >> 24); }

std::atomic<int> g_atDoor{0};   // the main thread is waiting at the door or at the gate: certainly not inside the runtime
void EnterMain() {
    if (g_depth++) return;
    g_mainTick = Ticks();
    for (;;) {
        g_inside.store(1, std::memory_order_relaxed);
        std::atomic_signal_fence(std::memory_order_seq_cst);
        if (!g_direct.load(std::memory_order_acquire)) return;
        g_inside.store(0, std::memory_order_release);
        ++g_n.held;
        g_atDoor.store(1, std::memory_order_release);
        while (g_direct.load(std::memory_order_acquire)) SwitchToThread();
        g_atDoor.store(0, std::memory_order_release);
    }
}
void LeaveMain() {
    if (--g_depth == 0) g_inside.store(0, std::memory_order_release);
}
struct MainCall {   // around every hooked call: does nothing on another thread
    const bool on;
    MainCall() : on(OnMain()) {
        if (on) EnterMain();
    }
    ~MainCall() {
        if (on) LeaveMain();
    }
    MainCall(const MainCall&) = delete;
    MainCall& operator=(const MainCall&) = delete;
};

// The door. The gate above only covers the hooked calls. The main thread also makes some 80 other kinds of calls (states, constants, buffers), millions per
// minute, too many for a hook that comes back after the call. Every method of the device and of its textures, buffers and surfaces gets a stub: one compare
// of g_direct and a jump to the method. While another thread is inside the runtime the stub makes the main thread wait first. That stops new calls; whether
// the main thread is still inside an earlier one is read from its stack (MainOutside).
struct Door {
    BYTE code[24];
    void* orig;
};
constexpr int kDoors = 2048, kDoorTables = 64;   // (one device with its objects takes about 200; some drivers give every new device its own table)
alignas(4096) Door g_doors[kDoors];   // (in this module's image: the other plugins' slot checks then know it as plugin code)
static_assert(sizeof(g_doors) % 4096 == 0);   // pages of its own: the processor empties its pipeline when something is written next to code that it runs
struct DoorTable {
    void** vtbl;
    int slots, first;   // first = its first entry in g_doorOf
} g_doorTables[kDoorTables];
short g_doorOf[kDoors];
int g_doorCount = 0, g_doorTableCount = 0;
std::atomic<unsigned long> g_doorWaits{0}, g_foundInside{0}, g_directs{0}, g_unchecked{0}, g_certain{0}, g_heldLong{0};

bool InD3d(DWORD a);

void __cdecl WaitAtDoor() {
    if (!OnMain()) return;
    // The runtime calls some methods itself. The main thread is then already inside, perhaps with the runtime's lock: waiting here could block both threads.
    if (InD3d(reinterpret_cast<DWORD*>(_AddressOfReturnAddress())[1])) return;
    ++g_doorWaits;
    g_atDoor.store(1, std::memory_order_release);
    while (g_direct.load(std::memory_order_acquire)) SwitchToThread();
    g_atDoor.store(0, std::memory_order_release);
}

// This file's own hooks go through the gate themselves (MainCall). Every other function gets a door, those of this plugin's other parts too: SkipRepeatedStates
// and the flip model have hooks in the same tables and know nothing of the gate.
bool Guarded(const void* fn) {
    static const void* const own[] = {
        reinterpret_cast<void*>(HookCreateTexture), reinterpret_cast<void*>(HookSetTexture), reinterpret_cast<void*>(HookUpdateTexture), reinterpret_cast<void*>(HookColorFill),
        reinterpret_cast<void*>(HookDrawPrimitive), reinterpret_cast<void*>(HookDrawIndexedPrimitive), reinterpret_cast<void*>(HookDrawPrimitiveUP),
        reinterpret_cast<void*>(HookDrawIndexedPrimitiveUP), reinterpret_cast<void*>(HookBeginScene), reinterpret_cast<void*>(HookClear), reinterpret_cast<void*>(HookReadBack),
        reinterpret_cast<void*>(HookCreateVertexBuffer), reinterpret_cast<void*>(HookCreateIndexBuffer), reinterpret_cast<void*>(HookLevelDesc),
        reinterpret_cast<void*>(HookGetSurfaceLevel), reinterpret_cast<void*>(HookLockRect), reinterpret_cast<void*>(HookUnlockRect), reinterpret_cast<void*>(HookRelease)};
    for (const void* f : own)
        if (fn == f) return true;
    if (StateCallsSetter(fn)) return true;   // (nine of ten of its calls end there: its door is below it, TexFillDoor)
    return fn >= static_cast<const void*>(g_doors) && fn < static_cast<const void*>(g_doors + kDoors);   // (a table copied from one with doors)
}

bool DoorsReady() {
    static const bool executable = [] {
        DWORD was;
        return VirtualProtect(g_doors, sizeof(g_doors), PAGE_EXECUTE_READWRITE, &was) != 0;
    }();
    return executable;
}

BYTE* BuildDoor(Door& door, void* method) {
    BYTE* c = door.code;
    door.orig = method;
    const DWORD flag = reinterpret_cast<DWORD>(&g_direct);
    auto rel = [&](int at, const void* target) { *reinterpret_cast<DWORD*>(c + at + 1) = reinterpret_cast<DWORD>(target) - reinterpret_cast<DWORD>(c + at + 5); };
    c[0] = 0x83, c[1] = 0x3D, c[6] = 0;   // cmp dword ptr [g_direct], 0
    std::memcpy(c + 2, &flag, 4);
    c[7] = 0x75, c[8] = 5;                // jne wait
    c[9] = 0xE9, rel(9, method);          // jmp method
    c[14] = 0xE8, rel(14, reinterpret_cast<const void*>(&WaitAtDoor));   // wait: call (a COM method takes its arguments on the stack)
    c[19] = 0xE9, rel(19, method);
    return c;
}

// Puts a door on the methods of obj's table that this file does not hook. Every frame for the device: a slot that holds the method itself again (some
// drivers rewrite a new device's table) gets its door back; anything else in the slot is another tool's hook on top of ours and stays.
void PutDoors(void* obj, int slots, bool device = false) {
    static const bool none = GetEnvironmentVariableA("DS2_TEXFILL_NODOOR", nullptr, 0) != 0;
    if (none) return;
    void** vtbl = *static_cast<void***>(obj);
    DWORD old;
    for (int t = 0; t < g_doorTableCount; ++t)
        if (g_doorTables[t].vtbl == vtbl) {
            for (int i = 0; device && i < slots; ++i) {
                const int d = g_doorOf[g_doorTables[t].first + i];
                if (d < 0 || vtbl[i] != g_doors[d].orig || !VirtualProtect(&vtbl[i], sizeof(void*), PAGE_READWRITE, &old)) continue;
                vtbl[i] = g_doors[d].code;
                VirtualProtect(&vtbl[i], sizeof(void*), old, &old);
            }
            return;
        }
    if (g_doorTableCount == kDoorTables || g_doorCount + slots > kDoors) {
        static bool said = false;
        if (!said) ds2::log().Write("texfill: no room for more doors: calls on newer Direct3D objects are not held back while the loader is inside");
        said = true;
        return;
    }
    if (!DoorsReady()) return;
    const int first = g_doorCount;
    for (int i = 0; i < slots; ++i) {
        const int d = g_doorCount++;
        g_doorOf[d] = -1;
        if ((device && (i == 16 || i == 17)) || Guarded(vtbl[i])) continue;   // (Reset and Present are guarded through the hub, and overlays hook them)
        BYTE* c = BuildDoor(g_doors[d], vtbl[i]);
        if (!VirtualProtect(&vtbl[i], sizeof(void*), PAGE_READWRITE, &old)) continue;
        vtbl[i] = c;
        VirtualProtect(&vtbl[i], sizeof(void*), old, &old);
        g_doorOf[d] = static_cast<short>(d);
    }
    FlushInstructionCache(GetCurrentProcess(), g_doors, sizeof(g_doors));
    g_doorTables[g_doorTableCount++] = {vtbl, slots, first};
}

struct Range {
    DWORD lo, hi;
} g_d3d[4], g_plugins[16], g_base[3], g_driver[16], g_exe;   // (g_base: ntdll, kernel32, kernelbase)
int g_d3dCount = 0, g_pluginCount = 0, g_baseCount = 0, g_driverCount = 0;
HANDLE g_mainHandle = nullptr;
const DWORD* g_mainStackTop = nullptr;

void KnowMainThread() {   // (on the main thread, when a device is made)
    static DWORD tid = 0;
    if (tid != GetCurrentThreadId()) {
        tid = GetCurrentThreadId();
        g_mainStackTop = static_cast<const DWORD*>(reinterpret_cast<NT_TIB*>(NtCurrentTeb())->StackBase);
        DuplicateHandle(GetCurrentProcess(), GetCurrentThread(), GetCurrentProcess(), &g_mainHandle, THREAD_SUSPEND_RESUME | THREAD_GET_CONTEXT, FALSE, 0);
        lockwait::g_watched = tid;
    }
    // What Direct3D works in: the graphics drivers' files (by the beginning of their names; DXVK's work is in d3d9.dll and the Vulkan loader).
    static const wchar_t* const kDrivers[] = {L"nvd3d", L"nvwgf", L"nvldumd", L"nvgpucomp", L"ati", L"amd", L"igd", L"igc", L"d3d", L"dxgi", L"dxcore", L"vulkan", L"winevulkan", L"wined3d"};
    HMODULE mods[256];
    DWORD bytes = 0;
    int n = 0, plugins = 0, base = 0, drivers = 0;
    if (K32EnumProcessModules(GetCurrentProcess(), mods, sizeof(mods), &bytes))
        for (DWORD i = 0; i < bytes / sizeof(HMODULE) && i < 256; ++i) {   // (a wrapper's d3d9.dll and the system's)
            wchar_t name[64];
            MODULEINFO mi;
            const DWORD len = K32GetModuleBaseNameW(GetCurrentProcess(), mods[i], name, 64);
            if (!len || !K32GetModuleInformation(GetCurrentProcess(), mods[i], &mi, sizeof(mi))) continue;
            const Range r = {reinterpret_cast<DWORD>(mi.lpBaseOfDll), reinterpret_cast<DWORD>(mi.lpBaseOfDll) + mi.SizeOfImage};
            if (!_wcsicmp(name, L"d3d9.dll") && n < 4) g_d3d[n++] = r;
            else if (mods[i] == GetModuleHandleA(nullptr)) g_exe = r;
            else if ((!_wcsicmp(name, L"ntdll.dll") || !_wcsicmp(name, L"kernel32.dll") || !_wcsicmp(name, L"kernelbase.dll")) && base < 3) g_base[base++] = r;
            else if (len > 4 && !_wcsicmp(name + len - 4, L".asi") && plugins < 16) g_plugins[plugins++] = r;
            else
                for (const wchar_t* d : kDrivers)
                    if (!_wcsnicmp(name, d, wcslen(d)) && drivers < 16) {
                        g_driver[drivers++] = r;
                        break;
                    }
        }
    g_d3dCount = n;
    g_pluginCount = plugins;
    g_baseCount = base;
    g_driverCount = drivers;
}

bool InD3d(DWORD a) {
    for (int i = 0; i < g_d3dCount; ++i)
        if (a >= g_d3d[i].lo && a < g_d3d[i].hi) return true;
    return false;
}

bool InGraphics(DWORD a) {   // Direct3D or the driver below it
    for (int i = 0; i < g_driverCount; ++i)
        if (a >= g_driver[i].lo && a < g_driver[i].hi) return true;
    return InD3d(a);
}

// Between a door and the method there can be another plugin's hook: the main thread's own position (not its stack: some hooks stay there for good).
bool InHooks(DWORD eip) {
    if (eip >= reinterpret_cast<DWORD>(g_doors) && eip < reinterpret_cast<DWORD>(g_doors + kDoors)) return true;
    for (int i = 0; i < g_pluginCount; ++i)
        if (eip >= g_plugins[i].lo && eip < g_plugins[i].hi) return true;
    return false;
}

bool InBase(DWORD a) {
    for (int i = 0; i < g_baseCount; ++i)
        if (a >= g_base[i].lo && a < g_base[i].hi) return true;
    return false;
}
bool InExe(DWORD a) { return a >= g_exe.lo && a < g_exe.hi; }

enum Where { kOutside, kNoSign, kPerhapsInside, kInside };

// Where is the main thread? It is stopped for some microseconds to look: nothing here allocates, logs or takes a lock.
// Certain: it runs the game's own code, or it is in a Windows function that the game itself called (a wait for a lock, mostly): outside. It runs Direct3D's, the
// driver's or a plugin's code, or is in a Windows function that one of the first two called (a Present, a shader compile): inside. Else its stack is searched
// for Direct3D addresses. Those can be left over from earlier calls: "perhaps". So is a main thread that cannot be looked at.
Where LookAtMain(DWORD* waitsAt = nullptr) {   // waitsAt: its stack pointer if it is in a Windows function that the game called, else 0
    if (waitsAt) *waitsAt = 0;
    if (g_atDoor.load(std::memory_order_acquire)) return kOutside;
    if (!g_mainHandle || !g_d3dCount || SuspendThread(g_mainHandle) == static_cast<DWORD>(-1)) return kPerhapsInside;
    CONTEXT c{};
    c.ContextFlags = CONTEXT_CONTROL;
    Where at = kPerhapsInside;
    if (GetThreadContext(g_mainHandle, &c)) {
        at = kNoSign;
        const DWORD* sp = reinterpret_cast<const DWORD*>(c.Esp & ~3UL);
        if (InExe(c.Eip)) at = kOutside;
        else if (lockwait::g_waitsFor) {   // the game waits for a lock of its own (Wine)
            at = kOutside;
            if (waitsAt) *waitsAt = c.Esp;
        }
        else if (InGraphics(c.Eip) || InHooks(c.Eip)) at = kInside;
        else {
            for (int i = 0; i < 3 && sp + i < g_mainStackTop; ++i)   // a system call (its stub keeps no frame): who called it?
                if (InGraphics(sp[i])) at = kInside;
            if (at == kNoSign && InBase(c.Eip)) {   // up the frames of ntdll and kernelbase (they keep frame pointers) to the first caller that is not Windows
                const DWORD* bp = reinterpret_cast<const DWORD*>(c.Ebp);
                for (int i = 0; i < 24 && !(c.Ebp & 3) && bp >= sp && bp + 1 < g_mainStackTop; ++i) {
                    const DWORD ret = bp[1], *next = reinterpret_cast<const DWORD*>(bp[0]);
                    if (!InBase(ret)) {
                        if (InGraphics(ret)) at = kInside;
                        // call dword ptr [import], and the import is a Windows function: so it is not a frame of the game further up with Direct3D between
                        if (InExe(ret - 6) && *reinterpret_cast<const WORD*>(ret - 6) == 0x15FF) {
                            const DWORD slot = *reinterpret_cast<const DWORD*>(ret - 4);
                            if (InExe(slot) && InBase(*reinterpret_cast<const DWORD*>(slot))) {
                                at = kOutside;
                                if (waitsAt) *waitsAt = c.Esp;
                            }
                        }
                        break;
                    }
                    if (next <= bp || (reinterpret_cast<DWORD>(next) & 3)) break;
                    bp = next;
                }
            }
            for (int i = 0; i < 2048 && at == kNoSign && sp + i < g_mainStackTop; ++i)
                if (InD3d(sp[i])) at = kPerhapsInside;
        }
    }
    ResumeThread(g_mainHandle);
    return at;
}

// Another thread enters the runtime. False = the main thread is inside it (it will serve the request at its next call).
// waits = how many tenths of a second the caller has waited: after half a second an old address on the main thread's stack no longer counts as "inside".
// force = go in although the gate says "inside" (a call that will not end by itself: a window message in a Reset, with the game waiting for the loader). Not
// even then while the main thread is seen in Direct3D or the driver: such a call ends, or the game is lost anyway.
std::atomic<long> g_loaderIn{0};   // the other thread has really gone in (g_direct is also set while it still looks); read by the test harness only
bool BeginDirect(bool force = false, int waits = 0) {
    static const bool noDoor = GetEnvironmentVariableA("DS2_TEXFILL_NODOOR", nullptr, 0) != 0;   // tests: how it was without the door
    AcquireSRWLockExclusive(&g_directLock);
    g_direct.store(1, std::memory_order_seq_cst);
    FlushProcessWriteBuffers();
    bool outside = !g_inside.load(std::memory_order_acquire);
    bool seenInside = false;
    if (force && waits) {
        for (int i = 0; i < 12 && !seenInside; ++i) {
            if (i) ds2::shortwait::For(nullptr, 1000);
            seenInside = LookAtMain() == kInside;
        }
        force = !seenInside;
    } else if (outside && !force && !noDoor) {
        // No sign twice in a row, half a millisecond apart or more: at the first look the main thread can be in a plugin's hook on its way to the method.
        int seen = 0;
        for (int i = 0; i < 12 && seen < 2; ++i) {
            if (i) ds2::shortwait::For(nullptr, 500);
            const Where at = LookAtMain();
            seenInside |= at == kInside;
            if (at == kOutside) seen = 2, ++g_certain;
            else if (at == kNoSign) ++seen;
            else if (seen = 0, !i) ++g_foundInside;
        }
        outside = seen == 2;
        if (!outside && waits >= 5 && !seenInside) ++g_unchecked, outside = true;
    }
    if (outside || force) {
        ++g_directs;
        if (g_holder) g_holder->HoldDeviceThread(true);
        g_loaderIn.store(1, std::memory_order_seq_cst);
        static const DWORD slow = [] {   // tests: stay inside this many ms longer, so that a missing guard shows
            char v[8];
            return GetEnvironmentVariableA("DS2_TEXFILL_SLOW", v, sizeof(v)) ? static_cast<DWORD>(atoi(v)) : 0;
        }();
        if (slow) Sleep(slow);
    }
    if (!outside && !force) {
        if (seenInside && waits >= 5) ++g_heldLong;
        g_direct.store(0, std::memory_order_release);
        ReleaseSRWLockExclusive(&g_directLock);
        return false;
    }
    ++t_direct;
    return true;
}
void EndDirect() {
    --t_direct;
    if (g_holder) g_holder->HoldDeviceThread(false);
    g_loaderIn.store(0, std::memory_order_seq_cst);
    g_direct.store(0, std::memory_order_release);
    ReleaseSRWLockExclusive(&g_directLock);
}

// ---- calls that cannot be queued: run by the main thread for the caller, which waits --------------------------------------------------------
// CreateTexture (and, rarely, a texture's GetSurfaceLevel and the device's ColorFill) are made by the same loader thread; their result is needed at once.
// The thread posts the call and waits; the main thread runs it at its next service point (a draw, SetTexture, a texture lock, the frame stage). If the main
// thread cannot be seen to be outside of Direct3D but makes no call for 100 ms the loader takes the request back and makes the call itself, with the gate closed behind it. A main thread that is
// inside a long call (a shader compile, a Present that waits for the display) is waited for.
// Often the main thread waits for the game's own texture lock (Rapi +0xAE0), which the loader holds around this very call: then nobody would serve the
// request, and both stood still for the 100 ms, texture after texture (up to 1.4 s in a teleport). So the loader looks after 0.1 ms and then again and again: a main thread that is in the
// same place of a Windows function the game called, twice in a row, is waiting for something, and the loader makes the call itself. It also does when the main
// thread has been busy with something else for 5 ms (reading a region's list of objects takes 0.1 to 0.3 s).
struct Request {
    HRESULT (*run)(Request*);
    HRESULT hr;
    HANDLE done;
    IDirect3DDevice9* dev;
    IDirect3DTexture9* tex;
    UINT a, b, c;
    DWORD usage;
    D3DFORMAT format;
    D3DPOOL pool;
    void* out;
    void* shared;
    IDirect3DSurface9* surface;
    const RECT* rect;
    D3DCOLOR color;
};
std::vector<Request*> g_requests;
std::atomic<int> g_requestCount{0};
std::atomic<unsigned long> g_marshalled{0}, g_takenBack{0}, g_mainIdle{0}, g_stuck{0}, g_waitUs{0}, g_waitMaxUs{0};

HRESULT Marshal(Request& r) {
    LARGE_INTEGER t0, freq;
    QueryPerformanceFrequency(&freq);
    QueryPerformanceCounter(&t0);
    struct Timer {   // how long the calling thread waited (the cost of the marshalling for the loader)
        LARGE_INTEGER t0, freq;
        ~Timer() {
            LARGE_INTEGER t1;
            QueryPerformanceCounter(&t1);
            unsigned long us = static_cast<unsigned long>((t1.QuadPart - t0.QuadPart) * 1000000 / freq.QuadPart);
            g_waitUs += us;
            unsigned long m = g_waitMaxUs.load();
            while (us > m && !g_waitMaxUs.compare_exchange_weak(m, us)) {}
        }
    } timer{t0, freq};
    static __declspec(thread) HANDLE ev;
    if (!ev) ev = CreateEventA(nullptr, FALSE, FALSE, nullptr);
    r.done = ev;
    static const bool always = GetEnvironmentVariableA("DS2_TEXFILL_DIRECT", nullptr, 0) != 0;   // tests: go in at once, while the main thread draws
    for (int i = 0; always && i < 200; ++i) {
        if (!BeginDirect(false, i / 20)) { Sleep(1); continue; }
        r.hr = r.run(&r);
        EndDirect();
        return r.hr;
    }
    if ((!ev || MsSince(g_mainTick) > 250) && BeginDirect(!ev)) {   // the main thread has not used Direct3D for a quarter of a second: nothing would serve the request
        ++g_mainIdle;
        r.hr = r.run(&r);
        EndDirect();
        return r.hr;
    }
    AcquireSRWLockExclusive(&g_lock);
    g_requests.push_back(&r);
    g_requestCount = static_cast<int>(g_requests.size());
    ReleaseSRWLockExclusive(&g_lock);
    const DWORD asked = GetTickCount();
    for (int first = 0;; first = 3) {   // (3: refused at the gate, so look less often)
        DWORD at = 0, before = 0;
        bool served = false, stuck = false;
        const DWORD began = GetTickCount();
        for (int i = first; !served && !stuck && (i < 5 || GetTickCount() - began < 100); ++i) {
            served = ds2::shortwait::For(ev, i < 3 ? 100 : 1000);
            if (served) break;
            if (g_inside.load(std::memory_order_relaxed)) continue;   // (in a hooked call: the gate would refuse, and each look stops the main thread for some microseconds)
            stuck = LookAtMain(&at) == kOutside && ((at && at == before) || i >= 5);
            before = at;
        }
        if (served) {
            ++g_marshalled;
            return r.hr;
        }
        if (stuck) ++g_stuck;
        const int waits = (std::max)(1, static_cast<int>((GetTickCount() - asked) / 100));
        const bool force = waits >= 100;   // (10 s inside one Direct3D call: better a call without the gate, as the game does, than a loader that never returns)
        if (!BeginDirect(force, waits)) continue;
        if (force) ds2::log().Write("texfill: the main thread has been inside one Direct3D call for 10 s; the loader goes on without it");
        bool mine = false;
        AcquireSRWLockExclusive(&g_lock);
        for (size_t i = 0; i < g_requests.size(); ++i)
            if (g_requests[i] == &r) {
                g_requests.erase(g_requests.begin() + i);
                mine = true;
                break;
            }
        g_requestCount = static_cast<int>(g_requests.size());
        ReleaseSRWLockExclusive(&g_lock);
        if (mine) {
            ++g_takenBack;
            r.hr = r.run(&r);
            EndDirect();
            return r.hr;
        }
        EndDirect();
        WaitForSingleObject(ev, INFINITE);   // (the main thread has it and is running it)
        ++g_marshalled;
        return r.hr;
    }
}

void ServeReleases();

// The main thread (inside the gate): run what other threads posted.
void Service() {
    if (g_requestCount.load(std::memory_order_relaxed)) {
        std::vector<Request*> mine;
        AcquireSRWLockExclusive(&g_lock);
        mine.swap(g_requests);
        g_requestCount = 0;
        ReleaseSRWLockExclusive(&g_lock);
        for (Request* r : mine) {
            r->hr = r->run(r);
            SetEvent(r->done);
        }
    }
    if (g_releaseCount.load(std::memory_order_relaxed) > 64) ServeReleases();   // (otherwise once per frame)
}

// A texture call of another thread that this module cannot answer: the main thread makes it. The first few are logged with the reason.
void Passed(const char* what, const char* why, IDirect3DTexture9* tex, UINT level, DWORD flags = 0) {
    static std::atomic<int> logged{0};
    if (logged.fetch_add(1) < 12)
        ds2::log().Write("texfill: %s from thread %lu is run by the main thread (%s): texture %p level %u flags %lx; %lu textures made so far (%lu off the main thread)", what,
                         GetCurrentThreadId(), why, static_cast<void*>(tex), level, flags, g_n.created.load(), g_n.createdOff.load());
}

// Bytes of a row of `w` pixels and the number of rows for `h`, for the formats textures use; false = unknown (the call goes to the runtime).
bool RowLayout(D3DFORMAT f, UINT w, UINT h, UINT* rowBytes, UINT* rows) {
    UINT bpp = 0, block = 0;
    switch (static_cast<DWORD>(f)) {
        case D3DFMT_A8R8G8B8: case D3DFMT_X8R8G8B8: case D3DFMT_A8B8G8R8: case D3DFMT_X8B8G8R8: case D3DFMT_A2R10G10B10: case D3DFMT_A2B10G10R10:
        case D3DFMT_G16R16: case D3DFMT_V16U16: case D3DFMT_Q8W8V8U8: case D3DFMT_X8L8V8U8: case D3DFMT_R32F: case D3DFMT_G16R16F: bpp = 4; break;
        case D3DFMT_R5G6B5: case D3DFMT_X1R5G5B5: case D3DFMT_A1R5G5B5: case D3DFMT_A4R4G4B4: case D3DFMT_X4R4G4B4: case D3DFMT_A8R3G3B2: case D3DFMT_A8L8:
        case D3DFMT_V8U8: case D3DFMT_L16: case D3DFMT_R16F: case D3DFMT_L6V5U5: bpp = 2; break;
        case D3DFMT_A8: case D3DFMT_L8: case D3DFMT_P8: case D3DFMT_R3G3B2: case D3DFMT_A4L4: bpp = 1; break;
        case D3DFMT_A16B16G16R16: case D3DFMT_A16B16G16R16F: case D3DFMT_G32R32F: case D3DFMT_Q16W16V16U16: bpp = 8; break;
        case D3DFMT_A32B32G32R32F: bpp = 16; break;
        case D3DFMT_DXT1: block = 8; break;
        case D3DFMT_DXT2: case D3DFMT_DXT3: case D3DFMT_DXT4: case D3DFMT_DXT5: block = 16; break;
        default: return false;
    }
    if (block) {
        *rowBytes = (w + 3) / 4 * block;
        *rows = (h + 3) / 4;
    } else {
        *rowBytes = w * bpp;
        *rows = h;
    }
    return true;
}

bool LevelSize(const Info& i, UINT level, UINT* w, UINT* h) {
    if (level >= i.levels) return false;
    *w = i.width >> level ? i.width >> level : 1;
    *h = i.height >> level ? i.height >> level : 1;
    return true;
}

bool Lookup(IDirect3DTexture9* t, Info* out) {
    AcquireSRWLockShared(&g_lock);
    auto it = g_info.find(t);
    bool ok = it != g_info.end();
    if (ok) *out = it->second;
    ReleaseSRWLockShared(&g_lock);
    return ok;
}

using LockRect_t = HRESULT(STDMETHODCALLTYPE*)(IDirect3DTexture9*, UINT, D3DLOCKED_RECT*, const RECT*, DWORD);
using UnlockRect_t = HRESULT(STDMETHODCALLTYPE*)(IDirect3DTexture9*, UINT);
using GetLevelDesc_t = HRESULT(STDMETHODCALLTYPE*)(IDirect3DTexture9*, UINT, D3DSURFACE_DESC*);
using GetSurfaceLevel_t = HRESULT(STDMETHODCALLTYPE*)(IDirect3DTexture9*, UINT, IDirect3DSurface9**);

// ---- the main thread: applying fills ---------------------------------------------------------------------------------------------
void Apply(const Fill& f) {
    D3DLOCKED_RECT lr{};
    HRESULT hr = f.tex->LockRect(f.level, &lr, f.hasRect ? &f.rect : nullptr, f.flags);
    if (FAILED(hr) && f.flags) hr = f.tex->LockRect(f.level, &lr, f.hasRect ? &f.rect : nullptr, 0);
    if (SUCCEEDED(hr) && lr.pBits) {
        for (UINT r = 0; r < f.rows; ++r)
            std::memcpy(static_cast<BYTE*>(lr.pBits) + static_cast<size_t>(r) * lr.Pitch, f.buf + static_cast<size_t>(r) * f.rowBytes, f.rowBytes);
        f.tex->UnlockRect(f.level);
        ++g_n.applied;
        if (g_check) {   // test mode: read the level back and compare it with what the loader wrote
            D3DLOCKED_RECT back{};
            if (SUCCEEDED(f.tex->LockRect(f.level, &back, f.hasRect ? &f.rect : nullptr, D3DLOCK_READONLY)) && back.pBits) {
                bool same = true;
                for (UINT r = 0; r < f.rows && same; ++r)
                    same = std::memcmp(static_cast<BYTE*>(back.pBits) + static_cast<size_t>(r) * back.Pitch, f.buf + static_cast<size_t>(r) * f.rowBytes, f.rowBytes) == 0;
                f.tex->UnlockRect(f.level);
                ++(same ? g_n.verified : g_n.verifyFailed);
            }
        }
    } else {
        ++g_n.dropped;   // (device lost, the texture is gone for the runtime)
    }
    _aligned_free(f.buf);
    f.tex->Release();
}

// Apply (and remove) every queued fill of `tex`; the main thread, before the texture is used.
void ApplyFor(IDirect3DTexture9* tex) {
    std::vector<Fill> mine;
    AcquireSRWLockExclusive(&g_lock);
    if (g_queued.erase(tex)) {
        for (size_t i = 0; i < g_queue.size();) {
            if (g_queue[i].tex == tex) {
                mine.push_back(g_queue[i]);
                g_queue.erase(g_queue.begin() + i);
            } else {
                ++i;
            }
        }
        g_queuedCount = static_cast<int>(g_queue.size());
    }
    ReleaseSRWLockExclusive(&g_lock);
    for (const Fill& f : mine) {
        Apply(f);
        ++g_n.appliedNow;
    }
}

// Apply the oldest fills until `budgetUs` microseconds are used (all of them when 0).
void Drain(LONGLONG budgetUs) {
    LARGE_INTEGER freq, t0, now;
    QueryPerformanceFrequency(&freq);
    QueryPerformanceCounter(&t0);
    for (;;) {
        Fill f;
        AcquireSRWLockExclusive(&g_lock);
        if (g_queue.empty()) {
            ReleaseSRWLockExclusive(&g_lock);
            return;
        }
        f = g_queue.front();
        g_queue.erase(g_queue.begin());
        auto it = g_queued.find(f.tex);
        if (it != g_queued.end() && --it->second == 0) g_queued.erase(it);
        g_queuedCount = static_cast<int>(g_queue.size());
        ReleaseSRWLockExclusive(&g_lock);
        Apply(f);
        ++g_n.appliedBudget;
        if (budgetUs) {
            QueryPerformanceCounter(&now);
            if ((now.QuadPart - t0.QuadPart) * 1000000 / freq.QuadPart >= budgetUs) return;
        }
    }
}

bool HasPending(IDirect3DTexture9* tex) {
    if (!g_queuedCount.load()) return false;
    AcquireSRWLockShared(&g_lock);
    bool p = g_queued.count(tex) != 0;
    ReleaseSRWLockShared(&g_lock);
    return p;
}

// ---- the texture's hooked methods ---------------------------------------------------------------------------------------------------
// The last Release of a texture ends its entry: the address can be used by another texture (or object) next, which then gets its own entry from CreateTexture
// or none, and an off-thread call must never be sized by the description of a dead texture. A Release of another thread may be the last one, which frees the
// texture inside the runtime, so the reference is handed to the main thread; the caller gets the count it would have seen.
using Release_t = ULONG(STDMETHODCALLTYPE*)(IDirect3DTexture9*);

DWORD g_deaths = 0;   // textures given up for good (main thread only: another thread's last reference is released here, too)

ULONG STDMETHODCALLTYPE HookRelease(IDirect3DTexture9* tex) {
    auto orig = g_release.Original<Release_t>(tex);
    if (OffThread()) {
        const ULONG refs = tex->AddRef();   // (interlocked, not the last reference: legal from any thread, like the Release that undoes it)
        orig(tex);
        AcquireSRWLockExclusive(&g_lock);
        g_releases.push_back(tex);
        g_releaseCount = static_cast<int>(g_releases.size());
        ReleaseSRWLockExclusive(&g_lock);
        ++g_n.offRelease;
        return refs >= 2 ? refs - 2 : 0;
    }
    MainCall in;
    ULONG refs = orig(tex);
    if (refs == 0) {
        ++g_deaths;
        AcquireSRWLockExclusive(&g_lock);
        g_info.erase(tex);
        ReleaseSRWLockExclusive(&g_lock);
    }
    return refs;
}

void ServeReleases() {
    if (!g_releaseCount.load(std::memory_order_relaxed)) return;
    std::vector<IDirect3DTexture9*> mine;
    AcquireSRWLockExclusive(&g_lock);
    mine.swap(g_releases);
    g_releaseCount = 0;
    ReleaseSRWLockExclusive(&g_lock);
    for (IDirect3DTexture9* tex : mine) tex->Release();
}

HRESULT RunLevelDesc(Request* r) { return g_levelDesc.Original<GetLevelDesc_t>(r->tex)(r->tex, r->a, static_cast<D3DSURFACE_DESC*>(r->out)); }
HRESULT RunLockRect(Request* r) { return g_lockRect.Original<LockRect_t>(r->tex)(r->tex, r->a, static_cast<D3DLOCKED_RECT*>(r->out), r->rect, r->usage); }
HRESULT RunUnlockRect(Request* r) { return g_unlockRect.Original<UnlockRect_t>(r->tex)(r->tex, r->a); }
void ApplyFor(IDirect3DTexture9* tex);
HRESULT RunLockAfterFills(Request* r) {   // (a read must see what the same thread wrote a moment ago)
    ApplyFor(r->tex);
    return RunLockRect(r);
}
HRESULT MarshalLock(IDirect3DTexture9* tex, UINT level, D3DLOCKED_RECT* lr, const RECT* rect, DWORD flags) {
    Request r{};
    r.run = RunLockAfterFills;
    r.tex = tex, r.a = level, r.out = lr, r.rect = rect, r.usage = flags;
    return Marshal(r);
}

HRESULT STDMETHODCALLTYPE HookLevelDesc(IDirect3DTexture9* tex, UINT level, D3DSURFACE_DESC* desc) {
    auto orig = g_levelDesc.Original<GetLevelDesc_t>(tex);
    Info i;
    if (OffThread()) {
        UINT w, h;
        if (desc && Lookup(tex, &i) && LevelSize(i, level, &w, &h)) {
            std::memset(desc, 0, sizeof(*desc));
            desc->Format = i.format;
            desc->Type = D3DRTYPE_SURFACE;
            desc->Usage = i.usage;
            desc->Pool = i.pool;
            desc->Width = w;
            desc->Height = h;
            ++g_n.offDesc;
            return D3D_OK;
        }
        ++g_n.passDesc;
        Passed("GetLevelDesc", !desc ? "no description" : !Lookup(tex, &i) ? "texture unknown" : "level out of range", tex, level);
        Request r{};
        r.run = RunLevelDesc;
        r.tex = tex, r.a = level, r.out = desc;
        return Marshal(r);
    }
    MainCall in;
    HRESULT hr = orig(tex, level, desc);
    UINT w, h;
    if (g_check && SUCCEEDED(hr) && desc && Lookup(tex, &i) && LevelSize(i, level, &w, &h)) {   // the cache against the runtime
        ++g_n.descChecks;
        if (desc->Format != i.format || desc->Width != w || desc->Height != h || desc->Pool != i.pool || desc->Usage != i.usage ||
            desc->Type != D3DRTYPE_SURFACE || desc->MultiSampleType != D3DMULTISAMPLE_NONE || desc->MultiSampleQuality != 0) {
            if (++g_n.descWrong <= 5)
                ds2::log().Write("texfill: GetLevelDesc cache differs from the runtime: level %u fmt %u/%u %ux%u/%ux%u pool %u/%u usage %lx/%lx ms %u", level,
                                 static_cast<unsigned>(i.format), static_cast<unsigned>(desc->Format), w, h, desc->Width, desc->Height,
                                 static_cast<unsigned>(i.pool), static_cast<unsigned>(desc->Pool), i.usage, desc->Usage, static_cast<unsigned>(desc->MultiSampleType));
        }
    }
    return hr;
}

HRESULT STDMETHODCALLTYPE HookLockRect(IDirect3DTexture9* tex, UINT level, D3DLOCKED_RECT* lr, const RECT* rect, DWORD flags) {
    auto orig = g_lockRect.Original<LockRect_t>(tex);
    if (!OffThread()) {
        MainCall in;
        if (in.on) Service();
        if (in.on && HasPending(tex)) ApplyFor(tex);   // (its own earlier fills first: the lock may read or add to them)
        return orig(tex, level, lr, rect, flags);
    }
    Info i;
    UINT w, h, rowBytes, rows;
    RECT r{};
    UINT lw, lh;
    if (!lr || (flags & D3DLOCK_READONLY) || !Lookup(tex, &i) || !LevelSize(i, level, &lw, &lh)) {
        ++g_n.passLock;
        Passed("LockRect", !lr ? "no output" : (flags & D3DLOCK_READONLY) ? "read-only lock" : !Lookup(tex, &i) ? "texture unknown" : "level out of range", tex, level, flags);
        return MarshalLock(tex, level, lr, rect, flags);
    }
    r = rect ? *rect : RECT{0, 0, static_cast<LONG>(lw), static_cast<LONG>(lh)};
    if (r.left < 0 || r.top < 0 || r.right <= r.left || r.bottom <= r.top || static_cast<UINT>(r.right) > lw || static_cast<UINT>(r.bottom) > lh)
        return D3DERR_INVALIDCALL;
    w = r.right - r.left;
    h = r.bottom - r.top;
    if (!RowLayout(i.format, w, h, &rowBytes, &rows)) {
        ++g_n.passLock;
        Passed("LockRect", "format not handled", tex, level, static_cast<DWORD>(i.format));
        return MarshalLock(tex, level, lr, rect, flags);
    }
    int slot = -1;
    for (int s = 0; s < 8; ++s)
        if (!t_pending[s].tex) {
            slot = s;
            break;
        }
    BYTE* buf = slot < 0 ? nullptr : static_cast<BYTE*>(_aligned_malloc(static_cast<size_t>(rowBytes) * rows, 16));
    if (!buf) {
        ++g_n.passLock;
        Passed("LockRect", slot < 0 ? "too many locks at once" : "out of memory", tex, level, flags);
        return MarshalLock(tex, level, lr, rect, flags);
    }
    std::memset(buf, g_check ? kUnwritten : 0, static_cast<size_t>(rowBytes) * rows);   // (test mode: a row the loader does not write is recognisable)
    t_pending[slot] = {tex, {tex, level, r, rect != nullptr, flags, buf, rowBytes, rows}};
    lr->Pitch = static_cast<INT>(rowBytes);
    lr->pBits = buf;
    ++g_n.offLock;
    if (rect) ++g_n.withRect;
    if (flags) ++g_n.withFlags;
    if (w != lw || h != lh) ++g_n.partialLevel;
    return D3D_OK;
}

HRESULT STDMETHODCALLTYPE HookUnlockRect(IDirect3DTexture9* tex, UINT level) {
    auto orig = g_unlockRect.Original<UnlockRect_t>(tex);
    if (!OffThread()) {
        MainCall in;
        return orig(tex, level);
    }
    for (int s = 0; s < 8; ++s) {
        if (t_pending[s].tex != tex || t_pending[s].fill.level != level) continue;
        Fill f = t_pending[s].fill;
        t_pending[s].tex = nullptr;
        if (g_check) {   // test mode: a whole row still holding the pattern = the loader left it to the texture's old content, which the copy would overwrite
            for (UINT y = 0; y < f.rows; ++y) {
                const BYTE* row = f.buf + static_cast<size_t>(y) * f.rowBytes;
                UINT n = 0;
                while (n < f.rowBytes && row[n] == kUnwritten) ++n;
                if (n != f.rowBytes) continue;
                if (++g_n.holes <= 5) ds2::log().Write("texfill: the loader did not write row %u of %u of texture %p level %u (%u bytes a row)", y, f.rows, static_cast<void*>(tex), level, f.rowBytes);
                break;
            }
        }
        tex->AddRef();   // (interlocked: legal from any thread) the texture lives until the main thread has copied into it
        AcquireSRWLockExclusive(&g_lock);
        g_queue.push_back(f);
        ++g_queued[tex];
        g_queuedCount = static_cast<int>(g_queue.size());
        if (g_queue.size() > g_n.maxQueue) g_n.maxQueue = g_queue.size();
        ReleaseSRWLockExclusive(&g_lock);
        ++g_n.offUnlock;
        return D3D_OK;
    }
    ++g_n.passUnlock;
    Request r{};   // (a lock the main thread took for this thread)
    r.run = RunUnlockRect;
    r.tex = tex, r.a = level;
    return Marshal(r);
}

HRESULT DoGetSurfaceLevel(IDirect3DTexture9* tex, UINT level, IDirect3DSurface9** out) {
    if (HasPending(tex)) ApplyFor(tex);   // (inside the gate: the main thread, or the caller itself with the gate closed)
    const HRESULT hr = g_getSurface.Original<GetSurfaceLevel_t>(tex)(tex, level, out);
    if (SUCCEEDED(hr) && out && *out) PutDoors(*out, 17);
    return hr;
}

HRESULT RunGetSurfaceLevel(Request* r) { return DoGetSurfaceLevel(r->tex, r->a, static_cast<IDirect3DSurface9**>(r->out)); }

HRESULT STDMETHODCALLTYPE HookGetSurfaceLevel(IDirect3DTexture9* tex, UINT level, IDirect3DSurface9** out) {
    if (!OffThread()) {
        MainCall in;
        return DoGetSurfaceLevel(tex, level, out);
    }
    Request r{};
    r.run = RunGetSurfaceLevel;
    r.tex = tex, r.a = level, r.out = out;
    return Marshal(r);
}

// ---- the device's hooked methods ---------------------------------------------------------------------------------------------------
using SetTexture_t = HRESULT(STDMETHODCALLTYPE*)(IDirect3DDevice9*, DWORD, IDirect3DBaseTexture9*);
using UpdateTexture_t = HRESULT(STDMETHODCALLTYPE*)(IDirect3DDevice9*, IDirect3DBaseTexture9*, IDirect3DBaseTexture9*);
using CreateTexture_t = HRESULT(STDMETHODCALLTYPE*)(IDirect3DDevice9*, UINT, UINT, UINT, DWORD, D3DFORMAT, D3DPOOL, IDirect3DTexture9**, HANDLE*);

using ColorFill_t = HRESULT(STDMETHODCALLTYPE*)(IDirect3DDevice9*, IDirect3DSurface9*, const RECT*, D3DCOLOR);

HRESULT RunColorFill(Request* r) { return g_colorFill.Original<ColorFill_t>(r->dev)(r->dev, r->surface, r->rect, r->color); }

HRESULT STDMETHODCALLTYPE HookColorFill(IDirect3DDevice9* dev, IDirect3DSurface9* surface, const RECT* rect, D3DCOLOR color) {
    if (!OffThread()) {
        MainCall in;
        return g_colorFill.Original<ColorFill_t>(dev)(dev, surface, rect, color);
    }
    Request r{};
    r.run = RunColorFill;
    r.dev = dev, r.surface = surface, r.rect = rect, r.color = color;
    return Marshal(r);
}

// (the points where the main thread serves other threads' calls: every draw, BeginScene and Clear besides SetTexture and the frame stage, so a thread that waits
// is served within microseconds whenever the main thread renders)
HRESULT STDMETHODCALLTYPE HookDrawPrimitive(IDirect3DDevice9* dev, D3DPRIMITIVETYPE t, UINT a, UINT b) {
    MainCall in;
    if (in.on) Service();
    return g_dp.Original<HRESULT(STDMETHODCALLTYPE*)(IDirect3DDevice9*, D3DPRIMITIVETYPE, UINT, UINT)>(dev)(dev, t, a, b);
}
HRESULT STDMETHODCALLTYPE HookDrawIndexedPrimitive(IDirect3DDevice9* dev, D3DPRIMITIVETYPE t, INT bv, UINT mi, UINT nv, UINT si, UINT pc) {
    MainCall in;
    if (in.on) Service();
    return g_dip.Original<HRESULT(STDMETHODCALLTYPE*)(IDirect3DDevice9*, D3DPRIMITIVETYPE, INT, UINT, UINT, UINT, UINT)>(dev)(dev, t, bv, mi, nv, si, pc);
}
HRESULT STDMETHODCALLTYPE HookDrawPrimitiveUP(IDirect3DDevice9* dev, D3DPRIMITIVETYPE t, UINT pc, const void* d, UINT st) {
    MainCall in;
    if (in.on) Service();
    return g_dpup.Original<HRESULT(STDMETHODCALLTYPE*)(IDirect3DDevice9*, D3DPRIMITIVETYPE, UINT, const void*, UINT)>(dev)(dev, t, pc, d, st);
}
HRESULT STDMETHODCALLTYPE HookDrawIndexedPrimitiveUP(IDirect3DDevice9* dev, D3DPRIMITIVETYPE t, UINT mi, UINT nv, UINT pc, const void* id, D3DFORMAT f, const void* vd, UINT st) {
    MainCall in;
    if (in.on) Service();
    return g_dipup.Original<HRESULT(STDMETHODCALLTYPE*)(IDirect3DDevice9*, D3DPRIMITIVETYPE, UINT, UINT, UINT, const void*, D3DFORMAT, const void*, UINT)>(dev)(dev, t, mi, nv, pc, id, f, vd, st);
}
HRESULT STDMETHODCALLTYPE HookBeginScene(IDirect3DDevice9* dev) {
    MainCall in;
    if (in.on) Service();
    return g_beginScene.Original<HRESULT(STDMETHODCALLTYPE*)(IDirect3DDevice9*)>(dev)(dev);
}
HRESULT STDMETHODCALLTYPE HookClear(IDirect3DDevice9* dev, DWORD n, const D3DRECT* r, DWORD f, D3DCOLOR c, float z, DWORD st) {
    MainCall in;
    if (in.on) Service();
    return g_clear.Original<HRESULT(STDMETHODCALLTYPE*)(IDirect3DDevice9*, DWORD, const D3DRECT*, DWORD, D3DCOLOR, float, DWORD)>(dev)(dev, n, r, f, c, z, st);
}

HRESULT STDMETHODCALLTYPE HookSetTexture(IDirect3DDevice9* dev, DWORD stage, IDirect3DBaseTexture9* tex) {
    MainCall in;
    if (in.on) Service();
    if (in.on && g_queuedCount.load(std::memory_order_relaxed)) {
        if (tex && HasPending(static_cast<IDirect3DTexture9*>(tex))) ApplyFor(static_cast<IDirect3DTexture9*>(tex));
        static unsigned calls;
        if ((++calls & 63) == 0) Drain(300);   // (with the per-frame stage off, RevalidateHooks=0, this is what empties the queue)
    }
    return g_setTex.Original<SetTexture_t>(dev)(dev, stage, tex);
}

HRESULT STDMETHODCALLTYPE HookUpdateTexture(IDirect3DDevice9* dev, IDirect3DBaseTexture9* src, IDirect3DBaseTexture9* dst) {
    MainCall in;
    if (in.on && g_queuedCount.load(std::memory_order_relaxed)) {
        if (src && HasPending(static_cast<IDirect3DTexture9*>(src))) ApplyFor(static_cast<IDirect3DTexture9*>(src));
        if (dst && HasPending(static_cast<IDirect3DTexture9*>(dst))) ApplyFor(static_cast<IDirect3DTexture9*>(dst));
    }
    return g_updateTex.Original<UpdateTexture_t>(dev)(dev, src, dst);
}

// (calls that can keep the main thread inside the runtime for a long time: the display, a read-back that waits for the graphics card)
void PresentCall(IDirect3DDevice9*, bool begin) {   // (from the hub; no hook on the device's Present slot, which overlays use)
    if (begin) EnterMain();
    else LeaveMain();
}
HRESULT STDMETHODCALLTYPE HookReadBack(IDirect3DDevice9* dev, IDirect3DSurface9* rt, IDirect3DSurface9* sys) {
    MainCall in;
    return g_readBack.Original<HRESULT(STDMETHODCALLTYPE*)(IDirect3DDevice9*, IDirect3DSurface9*, IDirect3DSurface9*)>(dev)(dev, rt, sys);
}

HRESULT DoCreateTexture(IDirect3DDevice9* dev, UINT w, UINT h, UINT levels, DWORD usage, D3DFORMAT fmt, D3DPOOL pool, IDirect3DTexture9** out, HANDLE* shared) {
    HRESULT hr = g_createTex.Original<CreateTexture_t>(dev)(dev, w, h, levels, usage, fmt, pool, out, shared);
    if (FAILED(hr) || !out || !*out) return hr;
    ++g_n.created;
    if (!OnMain()) ++g_n.createdOff;
    if (fmt == D3DFMT_DXT1) ++g_n.createdDxt1;
    else if (fmt == D3DFMT_DXT5) ++g_n.createdDxt5;
    if (!levels) {   // 0 = the whole chain
        UINT m = w > h ? w : h;
        for (levels = 1; m > 1; m >>= 1) ++levels;
    }
    if (usage & D3DUSAGE_AUTOGENMIPMAP) levels = 1;   // (the runtime reports one level)
    AcquireSRWLockExclusive(&g_lock);
    g_info[*out] = {w, h, levels, fmt, usage, pool};
    size_t known = g_info.size();
    ReleaseSRWLockExclusive(&g_lock);
    static std::atomic<int> logged{0};
    if (g_stats && logged.fetch_add(1) < 6)
        ds2::log().Write("texfill: CreateTexture %p %ux%u levels %u fmt %u pool %u usage %lx on thread %lu (%zu known)", static_cast<void*>(*out), w, h, levels,
                         static_cast<unsigned>(fmt), static_cast<unsigned>(pool), usage, GetCurrentThreadId(), known);
    g_release.Install(*out);
    g_levelDesc.Install(*out);
    g_getSurface.Install(*out);
    g_lockRect.Install(*out);
    g_unlockRect.Install(*out);
    PutDoors(*out, 22);
    return hr;
}


HRESULT RunCreateTexture(Request* r) {
    return DoCreateTexture(r->dev, r->a, r->b, r->c, r->usage, r->format, r->pool, static_cast<IDirect3DTexture9**>(r->out), static_cast<HANDLE*>(r->shared));
}

HRESULT STDMETHODCALLTYPE HookCreateTexture(IDirect3DDevice9* dev, UINT w, UINT h, UINT levels, DWORD usage, D3DFORMAT fmt, D3DPOOL pool,
                                            IDirect3DTexture9** out, HANDLE* shared) {
    if (!OffThread()) {
        MainCall in;
        if (in.on) Service();
        return DoCreateTexture(dev, w, h, levels, usage, fmt, pool, out, shared);
    }
    Request r{};
    r.run = RunCreateTexture;
    r.dev = dev, r.a = w, r.b = h, r.c = levels, r.usage = usage, r.format = fmt, r.pool = pool, r.out = out, r.shared = shared;
    return Marshal(r);
}

// ---- hub callbacks -----------------------------------------------------------------------------------------------------------------------
// Before the device is replaced or reset: nothing queued may keep a texture of the old device alive. The remembered descriptions stay: a texture
// that survives (managed textures survive a Reset, and the game keeps some across a device replacement) is still locked by the loader thread
// afterwards, and an entry of a dead texture is overwritten when another texture is made at its address (every texture is made by CreateTexture).
void FlushAll() {
    MainCall in;
    Service();
    ServeReleases();
    Drain(0);
}

// The device is being reset: no other thread may enter the runtime until it is done (the hub always reports the end: AfterReset, ResetFailed or Created).
bool g_resetting = false;
void HoldReset(bool on) {
    if (on == g_resetting) return;
    g_resetting = on;
    on ? EnterMain() : LeaveMain();
}

void BeforeCreate() { FlushAll(); }
void BeforeReset(IDirect3DDevice9*) {
    FlushAll();
    HoldReset(true);
}
void AfterReset(IDirect3DDevice9*, const D3DPRESENT_PARAMETERS*, bool) { HoldReset(false); }
void ResetFailed(IDirect3DDevice9*, HRESULT) { HoldReset(false); }

HRESULT STDMETHODCALLTYPE HookCreateVertexBuffer(IDirect3DDevice9* dev, UINT len, DWORD usage, DWORD fvf, D3DPOOL pool, IDirect3DVertexBuffer9** out, HANDLE* shared) {
    MainCall in;
    HRESULT hr = g_createVb.Original<HRESULT(STDMETHODCALLTYPE*)(IDirect3DDevice9*, UINT, DWORD, DWORD, D3DPOOL, IDirect3DVertexBuffer9**, HANDLE*)>(dev)(dev, len, usage, fvf, pool, out, shared);
    if (in.on && SUCCEEDED(hr) && out && *out) PutDoors(*out, 14);
    return hr;
}
HRESULT STDMETHODCALLTYPE HookCreateIndexBuffer(IDirect3DDevice9* dev, UINT len, DWORD usage, D3DFORMAT fmt, D3DPOOL pool, IDirect3DIndexBuffer9** out, HANDLE* shared) {
    MainCall in;
    HRESULT hr = g_createIb.Original<HRESULT(STDMETHODCALLTYPE*)(IDirect3DDevice9*, UINT, DWORD, D3DFORMAT, D3DPOOL, IDirect3DIndexBuffer9**, HANDLE*)>(dev)(dev, len, usage, fmt, pool, out, shared);
    if (in.on && SUCCEEDED(hr) && out && *out) PutDoors(*out, 14);
    return hr;
}

void InstallDeviceHooks(IDirect3DDevice9* dev) {
    g_createVb.Install(dev);
    g_createIb.Install(dev);
    g_createTex.Install(dev);
    g_setTex.Install(dev);
    g_updateTex.Install(dev);
    g_colorFill.Install(dev);
    g_dp.Install(dev);
    g_dip.Install(dev);
    g_dpup.Install(dev);
    g_dipup.Install(dev);
    g_beginScene.Install(dev);
    g_clear.Install(dev);
    g_readBack.Install(dev);
    PutDoors(dev, 119, true);
}

// The other kinds of objects: one of each, for its table (all objects of a kind share it). The game's effects save and restore states with state blocks, and
// releasing a shader or a declaration goes into the runtime too.
void DoorsOfOtherObjects(IDirect3DDevice9* dev) {
    static const DWORD vs[] = {0xFFFE0101, 0x0000001F, 0x80000000, 0x900F0000, 0x00000001, 0xC00F0000, 0x90E40000, 0x0000FFFF};   // vs_1_1; dcl_position v0; mov oPos, v0
    static const DWORD ps[] = {0xFFFF0101, 0x00000001, 0x800F0000, 0x90E40000, 0x0000FFFF};                                       // ps_1_1; mov r0, v0
    static const D3DVERTEXELEMENT9 decl[] = {{0, 0, D3DDECLTYPE_FLOAT3, D3DDECLMETHOD_DEFAULT, D3DDECLUSAGE_POSITION, 0}, D3DDECL_END()};
    auto put = [](auto* obj, int slots) {
        if (obj) PutDoors(obj, slots), obj->Release();
    };
    IDirect3DStateBlock9* sb = nullptr;
    IDirect3DQuery9* q = nullptr;
    IDirect3DVertexShader9* v = nullptr;
    IDirect3DPixelShader9* p = nullptr;
    IDirect3DVertexDeclaration9* d = nullptr;
    if (SUCCEEDED(dev->CreateStateBlock(D3DSBT_PIXELSTATE, &sb))) put(sb, 6);
    if (SUCCEEDED(dev->CreateQuery(D3DQUERYTYPE_EVENT, &q))) put(q, 8);
    if (SUCCEEDED(dev->CreateVertexShader(vs, &v))) put(v, 5);
    if (SUCCEEDED(dev->CreatePixelShader(ps, &p))) put(p, 5);
    if (SUCCEEDED(dev->CreateVertexDeclaration(decl, &d))) put(d, 5);
}

void Created(IDirect3DDevice9* dev, const D3DPRESENT_PARAMETERS*, bool) {
    HoldReset(false);
    g_mainTid = GetCurrentThreadId();   // the thread that creates (and presents on) the device
    KnowMainThread();
    InstallDeviceHooks(dev);
    DoorsOfOtherObjects(dev);
    if (g_stats) {
        void** vtbl = *reinterpret_cast<void***>(dev);
        HMODULE m = nullptr;
        char name[MAX_PATH] = "?";
        if (GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, reinterpret_cast<LPCSTR>(vtbl[23]), &m)) GetModuleFileNameA(m, name, MAX_PATH);
        ds2::log().Write("texfill: device %p created/reset on thread %lu: vtable %p, CreateTexture slot %p (%s), SetTexture slot %p", static_cast<void*>(dev), g_mainTid,
                         static_cast<void*>(vtbl), vtbl[23], name, vtbl[65]);
    }
}

void Frame(IDirect3DDevice9* dev) {
    InstallDeviceHooks(dev);
    MainCall in;
    Service();
    ServeReleases();
    Drain(1000);
    static unsigned frames;
    static DWORD said = 0;   // (at most every 3 s: loading screens and videos run at thousands of frames per second and would fill the log)
    const bool tell = g_stats && ++frames >= 600 && GetTickCount() - said > 3000;
    if (tell) frames = 0, said = GetTickCount();
    if (tell)
        ds2::log().Write("texfill: door: %d methods of %d tables; the loader went in itself %lu times (%lu certain, %lu after half a second in doubt), the main thread waited %lu times and was "
                         "perhaps inside %lu times; flag at %p", g_doorCount, g_doorTableCount, g_directs.load(), g_certain.load(), g_unchecked.load(), g_doorWaits.load(), g_foundInside.load(), static_cast<void*>(&g_loaderIn));
    if (tell)
        ds2::log().Write("texfill: marshalled %lu locks / %lu unlocks / %lu level descs from other threads; run by the main thread instead %lu / %lu / %lu; applied %lu "
                         "(%lu before use, %lu in the frame budget), dropped %lu, queue now %d (longest %lu); read back after the copy: %lu identical, %lu different; of the locks %lu name a rectangle, %lu have flags, %lu cover less than the whole level, %lu had a row the loader did not write; releases handed over %lu; the main thread waited at the gate %lu times; description checks %lu, wrong %lu; calls run by the main thread for another thread %lu (%lu made at once because the main thread was not rendering, %lu taken back, %lu times because the main thread was waiting for something; the callers waited %lu ms in all, %lu us at most); textures made %lu (%lu off the main thread, %lu DXT1, %lu DXT5)",
                         g_n.offLock.load(), g_n.offUnlock.load(), g_n.offDesc.load(), g_n.passLock.load(), g_n.passUnlock.load(), g_n.passDesc.load(),
                         g_n.applied.load(), g_n.appliedNow.load(), g_n.appliedBudget.load(), g_n.dropped.load(), g_queuedCount.load(), g_n.maxQueue,
                         g_n.verified.load(), g_n.verifyFailed.load(), g_n.withRect.load(), g_n.withFlags.load(), g_n.partialLevel.load(), g_n.holes.load(), g_n.offRelease.load(), g_n.held.load(), g_n.descChecks.load(), g_n.descWrong.load(), g_marshalled.load(), g_mainIdle.load(), g_takenBack.load(), g_stuck.load(), g_waitUs.load() / 1000, g_waitMaxUs.load(), g_n.created.load(), g_n.createdOff.load(), g_n.createdDxt1.load(), g_n.createdDxt5.load());
}

bool g_active = false;   // the device has no lock of its own: the gate is needed

}  // namespace

// For another part of this plugin that hooks a method itself and goes on to it seldom: the method with a door in front (the method itself without the gate).
void* TexFillDoor(void* method) {
    static struct { void* method; void* door; } made[32];
    static int n = 0;
    if (!g_active || !method || !DoorsReady()) return method;
    for (int i = 0; i < n; ++i)
        if (made[i].method == method || made[i].door == method) return made[i].door;
    if (n == 32 || g_doorCount == kDoors) return method;
    g_doorOf[g_doorCount] = -1;
    BYTE* c = BuildDoor(g_doors[g_doorCount++], method);
    FlushInstructionCache(GetCurrentProcess(), c, sizeof(Door::code));
    made[n++] = {method, c};
    return c;
}

// Is a texture seen when its last reference goes, and how many have gone? While the number stands still, every such texture is alive.
bool TextureWatched(IUnknown* tex) { return tex && (*reinterpret_cast<void***>(tex))[2] == reinterpret_cast<void*>(HookRelease); }
DWORD TextureDeaths() { return g_deaths; }

void InstallTextureFill() {
    g_mainTid = GetCurrentThreadId();   // (plugins are loaded on the game's main thread; the device creation callback confirms it)
    g_check = GetEnvironmentVariableA("DS2_TEXFILL_CHECK", nullptr, 0) != 0;
    g_stats = g_check || GetEnvironmentVariableA("DS2_HOOKSTATS", nullptr, 0) != 0;
    const ds2::d3dhub::Api* hub = ds2::d3dhub::Connect("DS2Fixes");
    if (!hub || !ds2::d3dhub::HasSingleThread(hub)) {
        ds2::log().Write("SKIP SkipDeviceLock: %s", hub ? "the Direct3D hub is of an older plugin" : "no usable d3d hub");
        return;
    }
    ds2::d3dhub::Callbacks cb;
    cb.name = "DS2Fixes texture fill";
    cb.priority = 40;
    cb.BeforeCreate = BeforeCreate;
    cb.Created = Created;
    cb.BeforeReset = BeforeReset;
    cb.AfterReset = AfterReset;
    cb.ResetFailed = ResetFailed;
    cb.Frame = Frame;
    cb.PresentCall = PresentCall;
    const DWORD need = ds2::d3dhub::kHaveDevice | ds2::d3dhub::kHavePresent;
    const DWORD have = hub->Register(&cb);
    if ((have & need) != need) {   // without them the loader would race with the main thread: the game keeps its lock
        ds2::log().Write("SKIP SkipDeviceLock: the Direct3D hooks it needs are not all available (0x%lX of 0x%lX)", static_cast<unsigned long>(have), static_cast<unsigned long>(need));
        return;
    }
    if (ds2::d3dhub::HasHold(hub)) g_holder = hub;
    hub->SetSingleThread(true);
    g_active = true;
    // Wine: the main thread's waits for a lock have to be noted, LookAtMain cannot recognise them (lockwait.h).
    if (lockwait::Find() && !lockwait::CountsLikeWindows()) ds2::HookImport("KERNEL32.dll", "EnterCriticalSection", lockwait::Noted, "SkipDeviceLock: the main thread's waits for a lock");
    ds2::log().Write("SkipDeviceLock: on (the device has no global lock; the texture loader's calls go through the main thread)%s", g_check ? " [check mode]" : "");
}
