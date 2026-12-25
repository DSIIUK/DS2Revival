// [Fixes] SkipDeviceLock = 0 (default), 1 = the game's Direct3D device is created without its global lock, and the game's texture loader is kept off it.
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
//     thread) does the caller make the call itself, and then the main thread cannot enter a drawing, texture or Present call until it is done (MainCall / Direct).
// A pending fill is never seen half done: the game marks a texture usable only after its UnlockRect returned (the fill is queued by then), and
// the first use on the main thread goes through one of the points above, which apply the fill before the texture is used.
#include "../common/plugin.h"
#include "../common/d3dhub.h"
#include <d3d9.h>
#include <malloc.h>
#include <atomic>
#include <cstring>
#include <unordered_map>
#include <vector>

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

ds2::VtableHook g_createTex(23, reinterpret_cast<void*>(HookCreateTexture)), g_setTex(65, reinterpret_cast<void*>(HookSetTexture)),
    g_updateTex(31, reinterpret_cast<void*>(HookUpdateTexture));
ds2::VtableHook g_colorFill(35, reinterpret_cast<void*>(HookColorFill)), g_release(2, reinterpret_cast<void*>(HookRelease)),
    g_dp(81, reinterpret_cast<void*>(HookDrawPrimitive)), g_dip(82, reinterpret_cast<void*>(HookDrawIndexedPrimitive)),
    g_dpup(83, reinterpret_cast<void*>(HookDrawPrimitiveUP)), g_dipup(84, reinterpret_cast<void*>(HookDrawIndexedPrimitiveUP)),
    g_beginScene(41, reinterpret_cast<void*>(HookBeginScene)), g_clear(43, reinterpret_cast<void*>(HookClear)),
    g_readBack(32, reinterpret_cast<void*>(HookReadBack));
ds2::VtableHook g_levelDesc(17, reinterpret_cast<void*>(HookLevelDesc)), g_getSurface(18, reinterpret_cast<void*>(HookGetSurfaceLevel)),
    g_lockRect(19, reinterpret_cast<void*>(HookLockRect)), g_unlockRect(20, reinterpret_cast<void*>(HookUnlockRect));

__declspec(thread) int t_direct = 0;   // this (other) thread is making a runtime call itself: what the runtime and the plugins below call back into passes straight through

bool OnMain() { return GetCurrentThreadId() == g_mainTid; }
bool OffThread() { return !OnMain() && !t_direct; }

// The gate. While the main thread is inside a hooked Direct3D call (g_inside) no other thread enters the runtime, and while another thread is inside
// (g_direct) the main thread waits at the door of its next hooked call. The main thread passes the door thousands of times per frame, the other side a few
// dozen times per world load, so only the rare side pays for the memory barrier: it publishes g_direct, makes every processor of the process publish its
// stores (FlushProcessWriteBuffers) and then reads g_inside. The main thread's store and load only have to stay in program order for the compiler.
std::atomic<int> g_inside{0}, g_direct{0};
int g_depth = 0;   // (main thread only) hooked calls nest: a draw flushes a texture, which locks it
SRWLOCK g_directLock = SRWLOCK_INIT;
volatile DWORD g_mainTick = 0;   // the main thread's last hooked call (GetTickCount): is it using Direct3D at all?

void EnterMain() {
    if (g_depth++) return;
    g_mainTick = GetTickCount();
    for (;;) {
        g_inside.store(1, std::memory_order_relaxed);
        std::atomic_signal_fence(std::memory_order_seq_cst);
        if (!g_direct.load(std::memory_order_acquire)) return;
        g_inside.store(0, std::memory_order_release);
        ++g_n.held;
        while (g_direct.load(std::memory_order_acquire)) SwitchToThread();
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

// Another thread enters the runtime. False = the main thread is inside it (it will serve the request at its next call).
bool BeginDirect(bool force = false) {
    AcquireSRWLockExclusive(&g_directLock);
    g_direct.store(1, std::memory_order_seq_cst);
    FlushProcessWriteBuffers();
    if (g_inside.load(std::memory_order_acquire) && !force) {
        g_direct.store(0, std::memory_order_release);
        ReleaseSRWLockExclusive(&g_directLock);
        return false;
    }
    ++t_direct;
    return true;
}
void EndDirect() {
    --t_direct;
    g_direct.store(0, std::memory_order_release);
    ReleaseSRWLockExclusive(&g_directLock);
}

// ---- calls that cannot be queued: run by the main thread for the caller, which waits --------------------------------------------------------
// CreateTexture (and, rarely, a texture's GetSurfaceLevel and the device's ColorFill) are made by the same loader thread; their result is needed at once.
// The thread posts the call and waits; the main thread runs it at its next service point (a draw, SetTexture, a texture lock, the frame stage). If the main
// thread makes no Direct3D call for 100 ms (it is blocked, e.g. on a lock the loader holds) the loader takes the request back and makes the call itself, with the
// gate closed behind it. A main thread that is inside a long call (a shader compile, a Present that waits for the display) is waited for.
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
std::atomic<unsigned long> g_marshalled{0}, g_takenBack{0}, g_mainIdle{0}, g_waitUs{0}, g_waitMaxUs{0};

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
    if ((!ev || GetTickCount() - g_mainTick > 250) && BeginDirect(!ev)) {   // the main thread has not used Direct3D for a quarter of a second: nothing would serve the request
        ++g_mainIdle;
        r.hr = r.run(&r);
        EndDirect();
        return r.hr;
    }
    AcquireSRWLockExclusive(&g_lock);
    g_requests.push_back(&r);
    g_requestCount = static_cast<int>(g_requests.size());
    ReleaseSRWLockExclusive(&g_lock);
    for (int waits = 1;; ++waits) {
        if (WaitForSingleObject(ev, 100) == WAIT_OBJECT_0) {
            ++g_marshalled;
            return r.hr;
        }
        const bool force = waits >= 100;   // (10 s inside one Direct3D call: better a call without the gate, as the game does, than a loader that never returns)
        if (!BeginDirect(force)) continue;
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
    return g_getSurface.Original<GetSurfaceLevel_t>(tex)(tex, level, out);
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

void InstallDeviceHooks(IDirect3DDevice9* dev) {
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
}

void Created(IDirect3DDevice9* dev, const D3DPRESENT_PARAMETERS*, bool) {
    HoldReset(false);
    g_mainTid = GetCurrentThreadId();   // the thread that creates (and presents on) the device
    InstallDeviceHooks(dev);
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
    if (g_stats && ++frames % 600 == 0)
        ds2::log().Write("texfill: marshalled %lu locks / %lu unlocks / %lu level descs from other threads; run by the main thread instead %lu / %lu / %lu; applied %lu "
                         "(%lu before use, %lu in the frame budget), dropped %lu, queue now %d (longest %lu); read back after the copy: %lu identical, %lu different; of the locks %lu name a rectangle, %lu have flags, %lu cover less than the whole level, %lu had a row the loader did not write; releases handed over %lu; the main thread waited at the gate %lu times; description checks %lu, wrong %lu; calls run by the main thread for another thread %lu (%lu made at once because the main thread was not rendering, %lu taken back after the timeout; the callers waited %lu ms in all, %lu us at most); textures made %lu (%lu off the main thread, %lu DXT1, %lu DXT5)",
                         g_n.offLock.load(), g_n.offUnlock.load(), g_n.offDesc.load(), g_n.passLock.load(), g_n.passUnlock.load(), g_n.passDesc.load(),
                         g_n.applied.load(), g_n.appliedNow.load(), g_n.appliedBudget.load(), g_n.dropped.load(), g_queuedCount.load(), g_n.maxQueue,
                         g_n.verified.load(), g_n.verifyFailed.load(), g_n.withRect.load(), g_n.withFlags.load(), g_n.partialLevel.load(), g_n.holes.load(), g_n.offRelease.load(), g_n.held.load(), g_n.descChecks.load(), g_n.descWrong.load(), g_marshalled.load(), g_mainIdle.load(), g_takenBack.load(), g_waitUs.load() / 1000, g_waitMaxUs.load(), g_n.created.load(), g_n.createdOff.load(), g_n.createdDxt1.load(), g_n.createdDxt5.load());
}

}  // namespace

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
    hub->SetSingleThread(true);
    ds2::log().Write("SkipDeviceLock: on (the device has no global lock; the texture loader's calls go through the main thread)%s", g_check ? " [check mode]" : "");
}
