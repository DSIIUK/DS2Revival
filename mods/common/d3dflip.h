// Flip-model presentation for the shared Direct3D hub (d3dhub.h): [Display] FlipModel=1 (experimental).
//
// Why: the game's Direct3D 9 device presents with the legacy blt model (COPY swap effect, lockable back buffer), so a windowed or
// borderless game is composed by the DWM ("Composed: Copy with GPU GDI": one copy per frame, at most one frame shown per refresh).
// The flip model - D3DSWAPEFFECT_FLIPEX on an IDirect3DDevice9Ex - lets a monitor-sized window get "Independent Flip" like an
// exclusive-fullscreen game. The hub therefore asks for Direct3DCreate9Ex and answers the game's CreateDevice with a CreateDeviceEx.
// The game gets a forwarding wrapper around that device (d3dproxy.h), not the runtime's object: the runtime rewrites entries of its own
// method table in the first moments of a device's life, which took the hooks below away while the world loaded (every managed-pool
// creation in that window reached the Ex runtime unconverted and failed; the game's texture loader gave up on font atlases, icons and
// scenery without a word). The wrapper's table is an ordinary C++ vtable.
//
// What an Ex device does not have, and what replaces it here:
//   - D3DPOOL_MANAGED. A managed texture becomes a pair: the object the game gets is a D3DPOOL_SYSTEMMEM texture (its Lock/Unlock work as
//     before), the one that is drawn is a D3DPOOL_DEFAULT twin kept alive as private data of the first. SetTexture swaps the twin in; what is
//     written to the first (unlock, AddDirtyRect, ...) puts it on a list and the listed ones are copied (UpdateTexture) before the next draw.
//     Managed vertex and index buffers and cube/volume textures simply live in the default pool (the game makes none).
//   - A multisampled or lockable back buffer. Both are dropped from the device's parameters (DS2Graphics' anti-aliasing renders into its own
//     multisampled target, not the back buffer). The game reads pixels of the back buffer for the HUD portraits (a read-only lock): such a
//     lock is answered from a copy (EmulateLock).
//   - D3DERR_DEVICELOST / Reset: a Reset becomes ResetEx.
// A windowed device only; fullscreen devices, DXVK (it has its own flip) and a refused Ex device go the game's normal way.
#pragma once
#include "patch.h"
#include "vtable_hook.h"
#include "d3dproxy.h"
#include <d3d9.h>
#include <atomic>
#include <cstdlib>
#include <cstring>
#include <unordered_map>
#include <vector>

namespace ds2::d3dhub::flip {

inline bool g_wanted = false;                 // [Display] FlipModel (SetFlipModel)
inline IDirect3DDevice9* g_dev = nullptr;     // the wrapper the game holds now (nullptr: a normal device, or none)

inline bool Wanted() { return g_wanted; }
inline bool IsFlipDevice(const IDirect3DDevice9* dev) { return dev && dev == g_dev; }

namespace impl {

inline int EnvInt(const char* name, int fallback) {
    char v[16];
    return GetEnvironmentVariableA(name, v, sizeof(v)) > 0 ? std::atoi(v) : fallback;
}

// {5F1B6C0A-6D1E-4C0B-9A52-3D8E7F2B4A11}: the private data of a shadow texture holds its default-pool twin.
inline const GUID kTwin = {0x5f1b6c0a, 0x6d1e, 0x4c0b, {0x9a, 0x52, 0x3d, 0x8e, 0x7f, 0x2b, 0x4a, 0x11}};
// {5F1B6C0C-6D1E-4C0B-9A52-3D8E7F2B4A11}: the shadow's private data that tells us when the shadow is destroyed (Marker below).
inline const GUID kMarker = {0x5f1b6c0c, 0x6d1e, 0x4c0b, {0x9a, 0x52, 0x3d, 0x8e, 0x7f, 0x2b, 0x4a, 0x11}};
// {5F1B6C0B-6D1E-4C0B-9A52-3D8E7F2B4A11}: the private data of a twin holds the raw pointer of its shadow (no reference: the shadow owns the twin). What
// a plugin finds with IDirect3DDevice9::GetTexture is the twin (default pool, not lockable); to read the pixels it needs the shadow, the object the game
// made. Marker takes the pointer away when the shadow goes, so while it is there it is valid: ShadowOf (hudtext.cpp copies this GUID).
inline const GUID kShadowOf = {0x5f1b6c0b, 0x6d1e, 0x4c0b, {0x9a, 0x52, 0x3d, 0x8e, 0x7f, 0x2b, 0x4a, 0x11}};

constexpr int kDev_CreateTexture = 23, kDev_CreateVolumeTexture = 24, kDev_CreateCubeTexture = 25, kDev_CreateVertexBuffer = 26,
              kDev_CreateIndexBuffer = 27, kDev_SetTexture = 65, kDev_DrawPrimitive = 81, kDev_DrawIndexedPrimitive = 82,
              kDev_DrawPrimitiveUP = 83, kDev_DrawIndexedPrimitiveUP = 84;
constexpr int kTex_SetLOD = 11, kTex_SetAutoGenFilter = 14, kTex_GenerateMips = 16, kTex_GetLevelDesc = 17, kTex_LockRect = 19, kTex_UnlockRect = 20,
              kTex_AddDirtyRect = 21;
constexpr int kSurf_LockRect = 13, kSurf_UnlockRect = 14, kSurf_GetDC = 15;

// The texture whose pixels can be read for one that the device answers with: its shadow, or itself on an ordinary device. Borrowed.
inline IDirect3DTexture9* ShadowOf(IDirect3DTexture9* bound) {
    IDirect3DTexture9* shadow = nullptr;
    DWORD size = sizeof(shadow);
    return SUCCEEDED(bound->GetPrivateData(kShadowOf, &shadow, &size)) && size == sizeof(shadow) && shadow ? shadow : bound;
}

using CreateTexture_t = HRESULT(STDMETHODCALLTYPE*)(IDirect3DDevice9*, UINT, UINT, UINT, DWORD, D3DFORMAT, D3DPOOL, IDirect3DTexture9**, HANDLE*);
using CreateVolumeTexture_t = HRESULT(STDMETHODCALLTYPE*)(IDirect3DDevice9*, UINT, UINT, UINT, UINT, DWORD, D3DFORMAT, D3DPOOL,
                                                          IDirect3DVolumeTexture9**, HANDLE*);
using CreateCubeTexture_t = HRESULT(STDMETHODCALLTYPE*)(IDirect3DDevice9*, UINT, UINT, DWORD, D3DFORMAT, D3DPOOL, IDirect3DCubeTexture9**, HANDLE*);
using CreateVertexBuffer_t = HRESULT(STDMETHODCALLTYPE*)(IDirect3DDevice9*, UINT, DWORD, DWORD, D3DPOOL, IDirect3DVertexBuffer9**, HANDLE*);
using CreateIndexBuffer_t = HRESULT(STDMETHODCALLTYPE*)(IDirect3DDevice9*, UINT, DWORD, D3DFORMAT, D3DPOOL, IDirect3DIndexBuffer9**, HANDLE*);
using SetTexture_t = HRESULT(STDMETHODCALLTYPE*)(IDirect3DDevice9*, DWORD, IDirect3DBaseTexture9*);
using DrawPrimitive_t = HRESULT(STDMETHODCALLTYPE*)(IDirect3DDevice9*, D3DPRIMITIVETYPE, UINT, UINT);
using DrawIndexedPrimitive_t = HRESULT(STDMETHODCALLTYPE*)(IDirect3DDevice9*, D3DPRIMITIVETYPE, INT, UINT, UINT, UINT, UINT);
using DrawPrimitiveUP_t = HRESULT(STDMETHODCALLTYPE*)(IDirect3DDevice9*, D3DPRIMITIVETYPE, UINT, const void*, UINT);
using DrawIndexedPrimitiveUP_t = HRESULT(STDMETHODCALLTYPE*)(IDirect3DDevice9*, D3DPRIMITIVETYPE, UINT, UINT, UINT, const void*, D3DFORMAT,
                                                             const void*, UINT);
using TexLockRect_t = HRESULT(STDMETHODCALLTYPE*)(IDirect3DTexture9*, UINT, D3DLOCKED_RECT*, const RECT*, DWORD);
using TexUnlockRect_t = HRESULT(STDMETHODCALLTYPE*)(IDirect3DTexture9*, UINT);
using TexAddDirtyRect_t = HRESULT(STDMETHODCALLTYPE*)(IDirect3DTexture9*, const RECT*);
using TexGenerateMips_t = void(STDMETHODCALLTYPE*)(IDirect3DTexture9*);
using TexSetAutoGenFilter_t = HRESULT(STDMETHODCALLTYPE*)(IDirect3DTexture9*, D3DTEXTUREFILTERTYPE);
using TexSetLOD_t = DWORD(STDMETHODCALLTYPE*)(IDirect3DTexture9*, DWORD);
using TexGetLevelDesc_t = HRESULT(STDMETHODCALLTYPE*)(IDirect3DTexture9*, UINT, D3DSURFACE_DESC*);
using SurfLockRect_t = HRESULT(STDMETHODCALLTYPE*)(IDirect3DSurface9*, D3DLOCKED_RECT*, const RECT*, DWORD);
using SurfUnlockRect_t = HRESULT(STDMETHODCALLTYPE*)(IDirect3DSurface9*);
using SurfGetDC_t = HRESULT(STDMETHODCALLTYPE*)(IDirect3DSurface9*, HDC*);

inline HRESULT STDMETHODCALLTYPE HookCreateTexture(IDirect3DDevice9*, UINT, UINT, UINT, DWORD, D3DFORMAT, D3DPOOL, IDirect3DTexture9**, HANDLE*);
inline HRESULT STDMETHODCALLTYPE HookCreateVolumeTexture(IDirect3DDevice9*, UINT, UINT, UINT, UINT, DWORD, D3DFORMAT, D3DPOOL,
                                                         IDirect3DVolumeTexture9**, HANDLE*);
inline HRESULT STDMETHODCALLTYPE HookCreateCubeTexture(IDirect3DDevice9*, UINT, UINT, DWORD, D3DFORMAT, D3DPOOL, IDirect3DCubeTexture9**, HANDLE*);
inline HRESULT STDMETHODCALLTYPE HookCreateVertexBuffer(IDirect3DDevice9*, UINT, DWORD, DWORD, D3DPOOL, IDirect3DVertexBuffer9**, HANDLE*);
inline HRESULT STDMETHODCALLTYPE HookCreateIndexBuffer(IDirect3DDevice9*, UINT, DWORD, D3DFORMAT, D3DPOOL, IDirect3DIndexBuffer9**, HANDLE*);
inline HRESULT STDMETHODCALLTYPE HookSetTexture(IDirect3DDevice9*, DWORD, IDirect3DBaseTexture9*);
inline HRESULT STDMETHODCALLTYPE HookDrawPrimitive(IDirect3DDevice9*, D3DPRIMITIVETYPE, UINT, UINT);
inline HRESULT STDMETHODCALLTYPE HookDrawIndexedPrimitive(IDirect3DDevice9*, D3DPRIMITIVETYPE, INT, UINT, UINT, UINT, UINT);
inline HRESULT STDMETHODCALLTYPE HookDrawPrimitiveUP(IDirect3DDevice9*, D3DPRIMITIVETYPE, UINT, const void*, UINT);
inline HRESULT STDMETHODCALLTYPE HookDrawIndexedPrimitiveUP(IDirect3DDevice9*, D3DPRIMITIVETYPE, UINT, UINT, UINT, const void*, D3DFORMAT,
                                                            const void*, UINT);
inline HRESULT STDMETHODCALLTYPE HookTexLockRect(IDirect3DTexture9*, UINT, D3DLOCKED_RECT*, const RECT*, DWORD);
inline HRESULT STDMETHODCALLTYPE HookTexUnlockRect(IDirect3DTexture9*, UINT);
inline HRESULT STDMETHODCALLTYPE HookTexAddDirtyRect(IDirect3DTexture9*, const RECT*);
inline void STDMETHODCALLTYPE HookTexGenerateMips(IDirect3DTexture9*);
inline HRESULT STDMETHODCALLTYPE HookTexSetAutoGenFilter(IDirect3DTexture9*, D3DTEXTUREFILTERTYPE);
inline DWORD STDMETHODCALLTYPE HookTexSetLOD(IDirect3DTexture9*, DWORD);
inline HRESULT STDMETHODCALLTYPE HookTexGetLevelDesc(IDirect3DTexture9*, UINT, D3DSURFACE_DESC*);
inline HRESULT STDMETHODCALLTYPE HookSurfLockRect(IDirect3DSurface9*, D3DLOCKED_RECT*, const RECT*, DWORD);
inline HRESULT STDMETHODCALLTYPE HookSurfUnlockRect(IDirect3DSurface9*);
inline HRESULT STDMETHODCALLTYPE HookSurfGetDC(IDirect3DSurface9*, HDC*);

inline ds2::VtableHook g_hCreateTexture(kDev_CreateTexture, reinterpret_cast<void*>(HookCreateTexture));
inline ds2::VtableHook g_hCreateVolume(kDev_CreateVolumeTexture, reinterpret_cast<void*>(HookCreateVolumeTexture));
inline ds2::VtableHook g_hCreateCube(kDev_CreateCubeTexture, reinterpret_cast<void*>(HookCreateCubeTexture));
inline ds2::VtableHook g_hCreateVb(kDev_CreateVertexBuffer, reinterpret_cast<void*>(HookCreateVertexBuffer));
inline ds2::VtableHook g_hCreateIb(kDev_CreateIndexBuffer, reinterpret_cast<void*>(HookCreateIndexBuffer));
inline ds2::VtableHook g_hSetTexture(kDev_SetTexture, reinterpret_cast<void*>(HookSetTexture));
inline ds2::VtableHook g_hDraw(kDev_DrawPrimitive, reinterpret_cast<void*>(HookDrawPrimitive));
inline ds2::VtableHook g_hDrawIndexed(kDev_DrawIndexedPrimitive, reinterpret_cast<void*>(HookDrawIndexedPrimitive));
inline ds2::VtableHook g_hDrawUp(kDev_DrawPrimitiveUP, reinterpret_cast<void*>(HookDrawPrimitiveUP));
inline ds2::VtableHook g_hDrawIndexedUp(kDev_DrawIndexedPrimitiveUP, reinterpret_cast<void*>(HookDrawIndexedPrimitiveUP));
inline ds2::VtableHook g_hTexLock(kTex_LockRect, reinterpret_cast<void*>(HookTexLockRect));
inline ds2::VtableHook g_hTexUnlock(kTex_UnlockRect, reinterpret_cast<void*>(HookTexUnlockRect));
inline ds2::VtableHook g_hAddDirty(kTex_AddDirtyRect, reinterpret_cast<void*>(HookTexAddDirtyRect));
inline ds2::VtableHook g_hGenMips(kTex_GenerateMips, reinterpret_cast<void*>(HookTexGenerateMips));
inline ds2::VtableHook g_hAutoGen(kTex_SetAutoGenFilter, reinterpret_cast<void*>(HookTexSetAutoGenFilter));
inline ds2::VtableHook g_hSetLod(kTex_SetLOD, reinterpret_cast<void*>(HookTexSetLOD));
inline ds2::VtableHook g_hLevelDesc(kTex_GetLevelDesc, reinterpret_cast<void*>(HookTexGetLevelDesc));
inline ds2::VtableHook g_hSurfLock(kSurf_LockRect, reinterpret_cast<void*>(HookSurfLockRect));
inline ds2::VtableHook g_hSurfUnlock(kSurf_UnlockRect, reinterpret_cast<void*>(HookSurfUnlockRect));
inline ds2::VtableHook g_hSurfDc(kSurf_GetDC, reinterpret_cast<void*>(HookSurfGetDC));

// The shadow textures alive with their twins (the twin pointer has no reference: the shadow's private data holds the twin, and Marker takes the entry out
// when the shadow goes) and the ones with unsent changes. A dirty entry holds a reference to both textures until it is sent.
struct Pending {
    IDirect3DBaseTexture9* shadow;
    IDirect3DBaseTexture9* twin;
    int failures;
};
inline std::unordered_map<const void*, IDirect3DBaseTexture9*> g_shadows;
inline std::atomic<unsigned> g_shadowEpoch{1};   // every change of g_shadows (under g_lock): what Shown() remembers is valid for one value of it
inline std::vector<Pending> g_dirty;
inline std::atomic<LONG> g_dirtyCount{0};   // g_dirty.size(), for the check before every draw (the render thread does not take g_lock when nothing is dirty)
// Who holds a lock on a shadow right now (any level, any surface of it): the game's loader thread fills textures while the main thread draws. The
// flush must not hand a locked shadow to UpdateTexture (the runtime waits for the lock; a lock that is taken but not yet recorded here is the race,
// so a lock is recorded BEFORE the runtime is asked for it), and what a lock wrote is sent only when it is unlocked.
struct LockState {
    DWORD owner = 0;     // the thread that took the first of the locks now held
    int depth = 0;       // locks held (taken or being taken)
    bool wrote = false;  // a lock that may write was held: the unlock marks the texture dirty
};
inline std::unordered_map<const void*, LockState> g_lockState;
// The runtime's texture Lock/Unlock call its level surface's Lock/Unlock through the method table, so one lock of a texture reaches our texture hook
// and our surface hook: the surface hooks do nothing while this thread is inside a texture call.
inline thread_local int g_inTextureCall = 0;
inline CRITICAL_SECTION g_lock;
inline bool g_lockReady = false;
struct Guard {
    Guard() { EnterCriticalSection(&g_lock); }
    ~Guard() { LeaveCriticalSection(&g_lock); }
};

// A 1x1 shadow texture kept for the length of the device: the runtime's texture and surface classes have method tables of their own, and
// Frame() puts the hooks on them back (a table the runtime rewrites).
inline IDirect3DTexture9* g_sample = nullptr;

// What the game asked for, and totals (the log of a session shows which resources the managed-pool emulation handles).
struct Stats {
    int textures = 0, volumes = 0, cubes = 0, vbs = 0, ibs = 0, sent = 0, failed = 0, drawsFlushed = 0;
    int autogen = 0, dynamic = 0, mipped = 0;   // managed textures made with D3DUSAGE_AUTOGENMIPMAP / D3DUSAGE_DYNAMIC / more than one level
    int addDirty = 0, genMips = 0, autoGenFilter = 0, setLod = 0, surfDc = 0;   // calls on a shadow texture that are translated or only noted
    int maxDirty = 0;          // the longest dirty list seen at a flush point
    int refused = 0, refusedLocks = 0, refusedBinds = 0, emulatedReads = 0;
    int metLocked = 0, overlapLocks = 0, writeUnlocks = 0, begins = 0, ends = 0, endsNoState = 0;   // flush points that found a shadow locked; locks taken while another thread held one; unlocks that sent
    LONGLONG flushTicks = 0;   // QueryPerformanceCounter ticks spent in Flush
    int lastSent = 0, lastFlushes = 0, frames = 0;   // for the periodic line
    LONGLONG lastTicks = 0;
};
inline Stats g_stats;

inline void Note(const char* kind, int* counter, UINT a, UINT b, UINT levels, DWORD usage, int fmt) {
    if (++*counter <= 4)
        ds2::log().Write("flip: managed %s #%d: %ux%u levels=%u usage=0x%lX fmt=%d", kind, *counter, a, b, levels, static_cast<unsigned long>(usage), fmt);
}

// A resource the game asked for and the device refused (first few): on an Ex device a call that worked before may not.
inline void NoteRefused(const char* kind, HRESULT hr, UINT a, UINT b, DWORD usage, int fmt, int pool) {
    if (++g_stats.refused <= 8)
        ds2::log().Write("flip: %s refused (0x%08lX): %u x %u usage=0x%lX fmt=%d pool=%d", kind, static_cast<unsigned long>(hr), a, b, static_cast<unsigned long>(usage), fmt, pool);
}

// A call on a shadow texture that is not a plain lock: counted, and the first of each kind is logged (the emulation translates what the
// game does with a managed texture; a call it does not know is reported once so a session's log shows it).
inline void NoteCall(const char* what, int* counter) {
    if (++*counter == 1) ds2::log().Write("flip: first %s on a managed texture (shadow)", what);
}

// What a surface is, for the log lines below.
inline void DescribeSurface(IDirect3DSurface9* surf, char* out, size_t cap) {
    D3DSURFACE_DESC d{};
    if (FAILED(surf->GetDesc(&d))) {
        strcpy_s(out, cap, "?");
        return;
    }
    sprintf_s(out, cap, "%ux%u fmt=%d pool=%d usage=0x%lX type=%d", d.Width, d.Height, static_cast<int>(d.Format), static_cast<int>(d.Pool),
              static_cast<unsigned long>(d.Usage), static_cast<int>(d.Type));
}

// The twin of a shadow texture (AddRef'd), or nullptr when `tex` is not a shadow.
inline IDirect3DBaseTexture9* TwinOf(IDirect3DBaseTexture9* tex) {
    IUnknown* u = nullptr;
    DWORD size = sizeof(u);
    if (FAILED(tex->GetPrivateData(kTwin, &u, &size)) || !u) return nullptr;
    return static_cast<IDirect3DBaseTexture9*>(u);
}

inline bool IsShadow(IDirect3DBaseTexture9* tex) {
    if (!g_lockReady) return false;
    Guard g;
    return g_shadows.count(tex) != 0;
}

inline void ForgetShadow(const void* tex) {
    Guard g;
    if (g_shadows.erase(tex)) g_shadowEpoch.fetch_add(1, std::memory_order_release);
}

// Kept in a shadow's private data: Direct3D releases it while it destroys the shadow, before the address can belong to another object.
class Marker final : public IUnknown {
public:
    Marker(const void* shadow, IDirect3DBaseTexture9* twin) : m_shadow(shadow), m_twin(twin) { twin->AddRef(); }
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** out) override {
        if (!out) return E_POINTER;
        *out = nullptr;
        if (riid != __uuidof(IUnknown)) return E_NOINTERFACE;
        *out = this;
        AddRef();
        return S_OK;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return static_cast<ULONG>(InterlockedIncrement(&m_ref)); }
    ULONG STDMETHODCALLTYPE Release() override {
        const LONG n = InterlockedDecrement(&m_ref);
        if (n == 0) {
            ForgetShadow(m_shadow);
            m_twin->FreePrivateData(kShadowOf);   // (the device may hold the twin for longer than the game holds the shadow)
            m_twin->Release();
            delete this;
        }
        return static_cast<ULONG>(n);
    }

private:
    const void* m_shadow;
    IDirect3DBaseTexture9* m_twin;
    LONG m_ref = 1;
};

// What is bound for `tex`: its twin, or itself when it is no shadow. Asked for every SetTexture (500 to 1,300 per frame), so the drawing thread keeps the last
// answers in a small table that is emptied whenever g_shadows changes; asking the runtime for the private data each time cost 1 to 4% of a frame.
inline DWORD g_drawThread = 0;   // the thread that presents (Frame)
struct ShownEntry {
    IDirect3DBaseTexture9 *tex, *shown;
};
inline ShownEntry g_shown[512];
inline unsigned g_shownEpoch = 0;
inline IDirect3DBaseTexture9* Shown(IDirect3DBaseTexture9* tex) {
    if (!tex || !g_lockReady) return tex;
    const bool mine = GetCurrentThreadId() == g_drawThread;
    const uintptr_t a = reinterpret_cast<uintptr_t>(tex);
    ShownEntry& e = g_shown[((a >> 4) ^ (a >> 13)) & 511];
    unsigned epoch = 0;
    if (mine) {
        epoch = g_shadowEpoch.load(std::memory_order_acquire);
        if (epoch != g_shownEpoch) {
            std::memset(g_shown, 0, sizeof(g_shown));
            g_shownEpoch = epoch;
        } else if (e.tex == tex) {
            return e.shown;
        }
    }
    IDirect3DBaseTexture9* shown = tex;
    {
        Guard g;
        auto it = g_shadows.find(tex);
        if (it != g_shadows.end()) shown = it->second;
    }
    if (mine) e = {tex, shown};
    return shown;
}

// A lock on a shadow is about to be asked for (BeginLock), failed (AbortLock) or was released (EndLock: true = it was the last one and something may
// have been written). The runtime is asked only after BeginLock returned, so a flush never sees "unlocked" for a lock that is in progress.
inline void BeginLock(IDirect3DBaseTexture9* tex, bool writes) {
    Guard g;
    ++g_stats.begins;
    LockState& ls = g_lockState[tex];
    if (ls.depth > 0 && ls.owner != GetCurrentThreadId() && ++g_stats.overlapLocks <= 4)
        ds2::log().Write("flip: a lock on shadow %p taken by thread %lu while thread %lu holds one (depth %d)", static_cast<void*>(tex), GetCurrentThreadId(), ls.owner, ls.depth);
    if (ls.depth++ == 0) ls.owner = GetCurrentThreadId();
    if (writes) ls.wrote = true;
}

inline bool EndLock(IDirect3DBaseTexture9* tex) {
    Guard g;
    ++g_stats.ends;
    auto it = g_lockState.find(tex);
    if (it == g_lockState.end()) {
        ++g_stats.endsNoState;
        return false;
    }
    LockState& ls = it->second;
    if (ls.depth > 0) --ls.depth;
    if (ls.depth > 0) return false;
    const bool wrote = ls.wrote;
    g_lockState.erase(it);
    return wrote;
}

inline void MarkDirty(IDirect3DBaseTexture9* shadow) {
    if (!g_lockReady) return;
    {
        Guard g;
        if (!g_shadows.count(shadow)) return;
        for (const Pending& p : g_dirty)
            if (p.shadow == shadow) return;
    }
    IDirect3DBaseTexture9* twin = TwinOf(shadow);   // (a runtime call: not under our lock)
    if (!twin) {   // a stale entry (the address was reused by another object)
        ForgetShadow(shadow);
        return;
    }
    shadow->AddRef();
    bool added = true;
    {
        Guard g;
        for (const Pending& p : g_dirty)
            if (p.shadow == shadow) added = false;
        if (added) {
            g_dirty.push_back({shadow, twin, 0});
            g_dirtyCount.store(static_cast<LONG>(g_dirty.size()), std::memory_order_relaxed);
        }
    }
    if (!added) {
        twin->Release();
        shadow->Release();
    }
}

inline LONGLONG Now() {
    LARGE_INTEGER t;
    QueryPerformanceCounter(&t);
    return t.QuadPart;
}

// Sends the changed shadows to their twins. A texture that is locked at the moment stays on the list.
// g_lock is a leaf: no Direct3D call is made while it is held. The game's device is D3DCREATE_MULTITHREADED, so every runtime call takes the device's
// own lock; our hooks run inside runtime calls (with that lock held) and take g_lock, so a runtime call under g_lock is the other order of the two locks.
inline void Flush() {
    const LONGLONG t0 = Now();
    static thread_local std::vector<Pending> batch;   // (only the render thread flushes; the buffer is reused so a flush allocates nothing)
    batch.clear();
    {
        Guard g;
        if (static_cast<int>(g_dirty.size()) > g_stats.maxDirty) g_stats.maxDirty = static_cast<int>(g_dirty.size());
        for (size_t i = 0; i < g_dirty.size();) {
            Pending& p = g_dirty[i];
            auto ls = g_lockState.find(p.shadow);
            if (ls != g_lockState.end() && ls->second.depth > 0) {   // locked (by the loader thread, or by the main thread between its lock and unlock): later
                if (++g_stats.metLocked <= 6)
                    ds2::log().Write("flip: flush found shadow %p locked by thread %lu (depth %d, this thread %lu): left for later", static_cast<void*>(p.shadow), ls->second.owner,
                                     ls->second.depth, GetCurrentThreadId());
                ++i;
                continue;
            }
            batch.push_back(p);
            g_dirty[i] = g_dirty.back();
            g_dirty.pop_back();
        }
        g_dirtyCount.store(static_cast<LONG>(g_dirty.size()), std::memory_order_relaxed);
    }
    IDirect3DDevice9* dev = g_dev;
    for (Pending& p : batch) {
        // A lock that starts after the check above is fine: the runtime's own lock orders it against this copy, and its unlock marks the texture dirty again.
        HRESULT hr = dev ? dev->UpdateTexture(p.shadow, p.twin) : D3DERR_INVALIDCALL;
        if (FAILED(hr) && ++p.failures < 100) {
            Guard g;
            g_dirty.push_back(p);
            g_dirtyCount.store(static_cast<LONG>(g_dirty.size()), std::memory_order_relaxed);
            continue;
        }
        if (FAILED(hr)) {
            if (++g_stats.failed <= 8) ds2::log().Write("flip: UpdateTexture failed 100 times (0x%08lX), the texture is dropped", static_cast<unsigned long>(hr));
        } else {
            ++g_stats.sent;
        }
        p.shadow->Release();
        p.twin->Release();
    }
    batch.clear();
    g_stats.flushTicks += Now() - t0;
}

inline void BeforeDraw() {
    if (g_dirtyCount.load(std::memory_order_relaxed) != 0) {
        ++g_stats.drawsFlushed;
        Flush();
    }
}

inline void InstallSurfaceHooks(IDirect3DSurface9* s) {
    g_hSurfLock.Install(s);
    g_hSurfUnlock.Install(s);
    g_hSurfDc.Install(s);
}

inline void InstallTextureHooks(IDirect3DTexture9* tex) {
    g_hTexLock.Install(tex);
    g_hTexUnlock.Install(tex);
    g_hAddDirty.Install(tex);
    g_hGenMips.Install(tex);
    g_hAutoGen.Install(tex);
    g_hSetLod.Install(tex);
    g_hLevelDesc.Install(tex);
    IDirect3DSurface9* s = nullptr;
    if (SUCCEEDED(tex->GetSurfaceLevel(0, &s)) && s) {
        InstallSurfaceHooks(s);
        s->Release();
    }
}

inline void InstallDeviceHooks(void* dev) {
    g_hCreateTexture.Install(dev);
    g_hCreateVolume.Install(dev);
    g_hCreateCube.Install(dev);
    g_hCreateVb.Install(dev);
    g_hCreateIb.Install(dev);
    g_hSetTexture.Install(dev);
    g_hDraw.Install(dev);
    g_hDrawIndexed.Install(dev);
    g_hDrawUp.Install(dev);
    g_hDrawIndexedUp.Install(dev);
}

inline HRESULT STDMETHODCALLTYPE HookCreateTexture(IDirect3DDevice9* dev, UINT w, UINT h, UINT levels, DWORD usage, D3DFORMAT fmt, D3DPOOL pool,
                                                   IDirect3DTexture9** out, HANDLE* shared) {
    auto orig = g_hCreateTexture.Original<CreateTexture_t>(dev);
    if (pool != D3DPOOL_MANAGED || !IsFlipDevice(dev) || !out) {
        HRESULT hr = orig(dev, w, h, levels, usage, fmt, pool, out, shared);
        if (FAILED(hr) && IsFlipDevice(dev)) NoteRefused("CreateTexture", hr, w, h, usage, fmt, pool);
        return hr;
    }
    Note("texture", &g_stats.textures, w, h, levels, usage, fmt);
    if (usage & D3DUSAGE_AUTOGENMIPMAP) ++g_stats.autogen;
    if (usage & D3DUSAGE_DYNAMIC) ++g_stats.dynamic;
    if (levels != 1) ++g_stats.mipped;
    IDirect3DTexture9 *shadow = nullptr, *twin = nullptr;
    // (a system-memory texture cannot generate its own mip levels; the twin can, from the top level that is sent)
    HRESULT hr = orig(dev, w, h, levels, usage & ~(D3DUSAGE_AUTOGENMIPMAP | D3DUSAGE_DYNAMIC), fmt, D3DPOOL_SYSTEMMEM, &shadow, nullptr);
    if (FAILED(hr)) {
        NoteRefused("CreateTexture (shadow)", hr, w, h, usage, fmt, D3DPOOL_SYSTEMMEM);
        return hr;
    }
    hr = orig(dev, w, h, levels, usage & ~D3DUSAGE_DYNAMIC, fmt, D3DPOOL_DEFAULT, &twin, nullptr);
    if (FAILED(hr)) {
        NoteRefused("CreateTexture (twin)", hr, w, h, usage, fmt, D3DPOOL_DEFAULT);
        shadow->Release();
        return hr;
    }
    hr = shadow->SetPrivateData(kTwin, static_cast<IUnknown*>(twin), sizeof(IUnknown*), D3DSPD_IUNKNOWN);
    if (SUCCEEDED(hr)) twin->SetPrivateData(kShadowOf, &shadow, sizeof(shadow), 0);   // (a copy of the pointer, no reference; failure only means a reader finds no shadow)
    if (FAILED(hr)) {
        twin->Release();
        shadow->Release();
        return hr;
    }
    InstallTextureHooks(shadow);
    {
        Guard g;
        g_shadows[shadow] = twin;
        g_shadowEpoch.fetch_add(1, std::memory_order_release);
    }
    Marker* marker = new Marker(shadow, twin);
    twin->Release();   // (the shadow's private data and the marker hold it now)
    if (FAILED(shadow->SetPrivateData(kMarker, static_cast<IUnknown*>(marker), sizeof(IUnknown*), D3DSPD_IUNKNOWN))) {   // (never seen) no way to know when it goes
        marker->Release();
        shadow->Release();
        return D3DERR_OUTOFVIDEOMEMORY;
    }
    marker->Release();   // (the private data holds it now)
    *out = shadow;
    return D3D_OK;
}

// Volume and cube textures: the default pool, lockable (dynamic) - not the shadow scheme (the game makes none; the log counts them).
inline HRESULT STDMETHODCALLTYPE HookCreateVolumeTexture(IDirect3DDevice9* dev, UINT w, UINT h, UINT d, UINT levels, DWORD usage, D3DFORMAT fmt,
                                                         D3DPOOL pool, IDirect3DVolumeTexture9** out, HANDLE* shared) {
    if (pool == D3DPOOL_MANAGED && IsFlipDevice(dev)) {
        Note("volume texture", &g_stats.volumes, w, h, levels, usage, fmt);
        pool = D3DPOOL_DEFAULT;
        usage |= D3DUSAGE_DYNAMIC;
    }
    return g_hCreateVolume.Original<CreateVolumeTexture_t>(dev)(dev, w, h, d, levels, usage, fmt, pool, out, shared);
}

inline HRESULT STDMETHODCALLTYPE HookCreateCubeTexture(IDirect3DDevice9* dev, UINT edge, UINT levels, DWORD usage, D3DFORMAT fmt, D3DPOOL pool,
                                                       IDirect3DCubeTexture9** out, HANDLE* shared) {
    if (pool == D3DPOOL_MANAGED && IsFlipDevice(dev)) {
        Note("cube texture", &g_stats.cubes, edge, edge, levels, usage, fmt);
        pool = D3DPOOL_DEFAULT;
        usage |= D3DUSAGE_DYNAMIC;
    }
    return g_hCreateCube.Original<CreateCubeTexture_t>(dev)(dev, edge, levels, usage, fmt, pool, out, shared);
}

inline HRESULT STDMETHODCALLTYPE HookCreateVertexBuffer(IDirect3DDevice9* dev, UINT length, DWORD usage, DWORD fvf, D3DPOOL pool,
                                                        IDirect3DVertexBuffer9** out, HANDLE* shared) {
    if (pool == D3DPOOL_MANAGED && IsFlipDevice(dev)) {
        Note("vertex buffer", &g_stats.vbs, length, 0, 0, usage, static_cast<int>(fvf));
        pool = D3DPOOL_DEFAULT;
    }
    return g_hCreateVb.Original<CreateVertexBuffer_t>(dev)(dev, length, usage, fvf, pool, out, shared);
}

inline HRESULT STDMETHODCALLTYPE HookCreateIndexBuffer(IDirect3DDevice9* dev, UINT length, DWORD usage, D3DFORMAT fmt, D3DPOOL pool,
                                                       IDirect3DIndexBuffer9** out, HANDLE* shared) {
    if (pool == D3DPOOL_MANAGED && IsFlipDevice(dev)) {
        Note("index buffer", &g_stats.ibs, length, 0, 0, usage, fmt);
        pool = D3DPOOL_DEFAULT;
    }
    return g_hCreateIb.Original<CreateIndexBuffer_t>(dev)(dev, length, usage, fmt, pool, out, shared);
}

// SetTexture: a shadow is swapped for its twin. A texture that is refused is logged (first few): one made for the game's PREVIOUS device
// cannot be bound to the new one.
inline HRESULT SetTextureLogged(IDirect3DDevice9* dev, DWORD stage, IDirect3DBaseTexture9* tex, IDirect3DBaseTexture9* shown, SetTexture_t orig) {
    HRESULT hr = orig(dev, stage, shown);
    if (FAILED(hr) && (++g_stats.refusedBinds <= 6 || g_stats.refusedBinds % 2000 == 0)) {
        IDirect3DDevice9* owner = nullptr;
        if (shown) shown->GetDevice(&owner);
        ds2::log().Write("flip: SetTexture stage %lu refused (0x%08lX) #%d: texture %p, made by device %p (this one %p)", static_cast<unsigned long>(stage),
                         static_cast<unsigned long>(hr), g_stats.refusedBinds, static_cast<void*>(tex), static_cast<void*>(owner), static_cast<void*>(dev));
        if (owner) owner->Release();
    }
    return hr;
}

inline HRESULT STDMETHODCALLTYPE HookSetTexture(IDirect3DDevice9* dev, DWORD stage, IDirect3DBaseTexture9* tex) {
    return SetTextureLogged(dev, stage, tex, Shown(tex), g_hSetTexture.Original<SetTexture_t>(dev));
}

inline HRESULT STDMETHODCALLTYPE HookDrawPrimitive(IDirect3DDevice9* dev, D3DPRIMITIVETYPE type, UINT start, UINT count) {
    BeforeDraw();
    return g_hDraw.Original<DrawPrimitive_t>(dev)(dev, type, start, count);
}

inline HRESULT STDMETHODCALLTYPE HookDrawIndexedPrimitive(IDirect3DDevice9* dev, D3DPRIMITIVETYPE type, INT base, UINT minIndex, UINT numVertices,
                                                          UINT start, UINT count) {
    BeforeDraw();
    return g_hDrawIndexed.Original<DrawIndexedPrimitive_t>(dev)(dev, type, base, minIndex, numVertices, start, count);
}

inline HRESULT STDMETHODCALLTYPE HookDrawPrimitiveUP(IDirect3DDevice9* dev, D3DPRIMITIVETYPE type, UINT count, const void* data, UINT stride) {
    BeforeDraw();
    return g_hDrawUp.Original<DrawPrimitiveUP_t>(dev)(dev, type, count, data, stride);
}

inline HRESULT STDMETHODCALLTYPE HookDrawIndexedPrimitiveUP(IDirect3DDevice9* dev, D3DPRIMITIVETYPE type, UINT minIndex, UINT numVertices, UINT count,
                                                            const void* indices, D3DFORMAT indexFmt, const void* data, UINT stride) {
    BeforeDraw();
    return g_hDrawIndexedUp.Original<DrawIndexedPrimitiveUP_t>(dev)(dev, type, minIndex, numVertices, count, indices, indexFmt, data, stride);
}

// The data of a lock is final when it is unlocked: the whole texture goes on the runtime's dirty list (UpdateTexture sends only what the runtime
// knows to be dirty) and on ours. (A flush between a lock and its unlock would otherwise use up the lock's dirty region with stale data.)
inline void WrittenTo(IDirect3DTexture9* tex) {
    if (!IsShadow(tex)) return;
    tex->AddDirtyRect(nullptr);
    MarkDirty(tex);
}

inline HRESULT STDMETHODCALLTYPE HookTexLockRect(IDirect3DTexture9* tex, UINT level, D3DLOCKED_RECT* lr, const RECT* rect, DWORD flags) {
    const bool shadow = IsShadow(tex);
    if (shadow) BeginLock(tex, !(flags & D3DLOCK_READONLY));
    ++g_inTextureCall;
    HRESULT hr = g_hTexLock.Original<TexLockRect_t>(tex)(tex, level, lr, rect, flags);
    --g_inTextureCall;
    if (shadow && FAILED(hr)) EndLock(tex);
    if (FAILED(hr) && IsShadow(tex) && ++g_stats.refusedLocks <= 8) {
        D3DSURFACE_DESC d{};
        tex->GetLevelDesc(level, &d);
        ds2::log().Write("flip: LockRect on a managed texture refused (0x%08lX): level %u flags 0x%lX%s - %ux%u fmt %d", static_cast<unsigned long>(hr), level,
                         static_cast<unsigned long>(flags), rect ? " (with a rectangle)" : "", d.Width, d.Height, static_cast<int>(d.Format));
    }
    return hr;   // (what the lock wrote is sent when it is unlocked)
}

inline HRESULT STDMETHODCALLTYPE HookTexUnlockRect(IDirect3DTexture9* tex, UINT level) {
    ++g_inTextureCall;
    HRESULT hr = g_hTexUnlock.Original<TexUnlockRect_t>(tex)(tex, level);
    --g_inTextureCall;
    if (IsShadow(tex) && EndLock(tex) && SUCCEEDED(hr)) {
        ++g_stats.writeUnlocks;
        WrittenTo(tex);
    }
    return hr;
}

inline HRESULT STDMETHODCALLTYPE HookTexAddDirtyRect(IDirect3DTexture9* tex, const RECT* rect) {
    HRESULT hr = g_hAddDirty.Original<TexAddDirtyRect_t>(tex)(tex, rect);
    if (SUCCEEDED(hr) && IsShadow(tex)) {   // the runtime tracks the region itself; the shadow must be on the list to be sent
        NoteCall("AddDirtyRect", &g_stats.addDirty);
        MarkDirty(tex);
    }
    return hr;
}

// A system-memory texture cannot generate mip levels (the twin does, from the top level that is sent: AUTOGENMIPMAP is only on the twin).
inline void STDMETHODCALLTYPE HookTexGenerateMips(IDirect3DTexture9* tex) {
    g_hGenMips.Original<TexGenerateMips_t>(tex)(tex);
    if (IsShadow(tex)) {
        NoteCall("GenerateMipSubLevels", &g_stats.genMips);
        MarkDirty(tex);
    }
}

inline HRESULT STDMETHODCALLTYPE HookTexSetAutoGenFilter(IDirect3DTexture9* tex, D3DTEXTUREFILTERTYPE type) {
    if (IsShadow(tex)) {   // (forwarded to the twin, where the autogeneration happens)
        NoteCall("SetAutoGenFilterType", &g_stats.autoGenFilter);
        if (IDirect3DBaseTexture9* twin = TwinOf(tex)) {
            HRESULT hr = twin->SetAutoGenFilterType(type);
            twin->Release();
            return hr;
        }
    }
    return g_hAutoGen.Original<TexSetAutoGenFilter_t>(tex)(tex, type);
}

inline DWORD STDMETHODCALLTYPE HookTexSetLOD(IDirect3DTexture9* tex, DWORD lod) {
    if (IsShadow(tex)) {   // (SetLOD is a managed-texture call: it does nothing on the system-memory shadow)
        NoteCall("SetLOD", &g_stats.setLod);
        return 0;
    }
    return g_hSetLod.Original<TexSetLOD_t>(tex)(tex, lod);
}

// The shadow reports the pool the game asked for.
inline HRESULT STDMETHODCALLTYPE HookTexGetLevelDesc(IDirect3DTexture9* tex, UINT level, D3DSURFACE_DESC* desc) {
    HRESULT hr = g_hLevelDesc.Original<TexGetLevelDesc_t>(tex)(tex, level, desc);
    if (SUCCEEDED(hr) && desc && desc->Pool == D3DPOOL_SYSTEMMEM && IsShadow(tex)) desc->Pool = D3DPOOL_MANAGED;
    return hr;
}

// The game locks the back buffer to read pixels (the HUD's portrait grab: a 64x64 rectangle, D3DLOCK_READONLY). A flip-model back buffer cannot
// be locked, so such a lock is answered from a copy: the rectangle is stretched into a small render target, read back into a system-memory
// surface, and that surface is locked instead; UnlockRect releases it. Writes to it are lost (the game only reads).
struct EmulatedLock {
    IDirect3DSurface9* target;   // the surface the game thinks it locked
    IDirect3DSurface9* sys;
    IDirect3DSurface9* rt;
};
inline std::vector<EmulatedLock> g_emulated;

inline bool EmulateLock(IDirect3DSurface9* surf, D3DLOCKED_RECT* lr, const RECT* rect, DWORD flags) {
    D3DSURFACE_DESC d{};
    if (FAILED(surf->GetDesc(&d)) || d.Pool != D3DPOOL_DEFAULT || !(d.Usage & D3DUSAGE_RENDERTARGET) || d.MultiSampleType != D3DMULTISAMPLE_NONE) return false;
    RECT r = rect ? *rect : RECT{0, 0, static_cast<LONG>(d.Width), static_cast<LONG>(d.Height)};
    if (r.left < 0 || r.top < 0 || r.right > static_cast<LONG>(d.Width) || r.bottom > static_cast<LONG>(d.Height) || r.right <= r.left || r.bottom <= r.top) return false;
    IDirect3DDevice9* dev = nullptr;
    if (FAILED(surf->GetDevice(&dev)) || !dev) return false;
    const UINT w = r.right - r.left, h = r.bottom - r.top;
    IDirect3DSurface9 *rt = nullptr, *sys = nullptr;
    bool ok = SUCCEEDED(dev->CreateRenderTarget(w, h, d.Format, D3DMULTISAMPLE_NONE, 0, FALSE, &rt, nullptr)) &&
              SUCCEEDED(dev->StretchRect(surf, &r, rt, nullptr, D3DTEXF_NONE)) &&
              SUCCEEDED(dev->CreateOffscreenPlainSurface(w, h, d.Format, D3DPOOL_SYSTEMMEM, &sys, nullptr)) && SUCCEEDED(dev->GetRenderTargetData(rt, sys)) &&
              SUCCEEDED(sys->LockRect(lr, nullptr, flags & D3DLOCK_READONLY));
    dev->Release();
    if (!ok) {
        if (sys) sys->Release();
        if (rt) rt->Release();
        return false;
    }
    Guard g;
    g_emulated.push_back({surf, sys, rt});
    if (++g_stats.emulatedReads <= 3)
        ds2::log().Write("flip: lock of a render target (%ux%u, rect %ld,%ld-%ld,%ld, flags 0x%lX) answered from a copy", d.Width, d.Height, r.left, r.top, r.right,
                         r.bottom, static_cast<unsigned long>(flags));
    return true;
}

// The shadow texture a surface belongs to (AddRef'd), or nullptr.
inline IDirect3DTexture9* ShadowOfSurface(IDirect3DSurface9* surf) {
    if (!g_lockReady) return nullptr;
    {
        Guard g;
        if (g_shadows.empty()) return nullptr;
    }
    IDirect3DTexture9* tex = nullptr;
    if (FAILED(surf->GetContainer(__uuidof(IDirect3DTexture9), reinterpret_cast<void**>(&tex))) || !tex) return nullptr;
    if (!IsShadow(tex)) {
        tex->Release();
        return nullptr;
    }
    return tex;
}

inline HRESULT STDMETHODCALLTYPE HookSurfLockRect(IDirect3DSurface9* surf, D3DLOCKED_RECT* lr, const RECT* rect, DWORD flags) {
    IDirect3DTexture9* owner = g_inTextureCall ? nullptr : ShadowOfSurface(surf);
    if (owner) BeginLock(owner, !(flags & D3DLOCK_READONLY));
    HRESULT hr = g_hSurfLock.Original<SurfLockRect_t>(surf)(surf, lr, rect, flags);
    if (owner && FAILED(hr)) EndLock(owner);
    if (hr == D3DERR_INVALIDCALL && g_lockReady && g_dev && (flags & D3DLOCK_READONLY) && EmulateLock(surf, lr, rect, flags)) return D3D_OK;
    if (FAILED(hr) && g_dev && ++g_stats.refusedLocks <= 8) {
        char what[96];
        DescribeSurface(surf, what, sizeof(what));
        ds2::log().Write("flip: surface LockRect refused (0x%08lX): flags 0x%lX rect %ld,%ld-%ld,%ld (%s)", static_cast<unsigned long>(hr), static_cast<unsigned long>(flags),
                         rect ? rect->left : -1, rect ? rect->top : -1, rect ? rect->right : -1, rect ? rect->bottom : -1, what);
    }
    if (owner) owner->Release();   // (a surface of a shadow texture is what D3DX locks to fill a texture)
    return hr;
}

inline HRESULT STDMETHODCALLTYPE HookSurfUnlockRect(IDirect3DSurface9* surf) {
    if (g_lockReady && !g_emulated.empty()) {
        EmulatedLock found{};
        {
            Guard g;
            for (size_t i = 0; i < g_emulated.size(); ++i) {
                if (g_emulated[i].target != surf) continue;
                found = g_emulated[i];
                g_emulated[i] = g_emulated.back();
                g_emulated.pop_back();
                break;
            }
        }
        if (found.sys) {
            found.sys->UnlockRect();
            found.sys->Release();
            found.rt->Release();
            return D3D_OK;
        }
    }
    IDirect3DTexture9* owner = g_inTextureCall ? nullptr : ShadowOfSurface(surf);
    HRESULT hr = g_hSurfUnlock.Original<SurfUnlockRect_t>(surf)(surf);
    if (owner) {
        if (EndLock(owner) && SUCCEEDED(hr)) {
            ++g_stats.writeUnlocks;
            WrittenTo(owner);
        }
        owner->Release();
    }
    return hr;
}

// GetDC on a surface of a shadow texture: the DC draws into the shadow, so the texture is dirty (the game has no D3DX font imports, so this
// is not expected).
inline HRESULT STDMETHODCALLTYPE HookSurfGetDC(IDirect3DSurface9* surf, HDC* dc) {
    HRESULT hr = g_hSurfDc.Original<SurfGetDC_t>(surf)(surf, dc);
    if (SUCCEEDED(hr) && g_lockReady && !g_shadows.empty()) {
        IDirect3DTexture9* tex = nullptr;
        if (SUCCEEDED(surf->GetContainer(__uuidof(IDirect3DTexture9), reinterpret_cast<void**>(&tex))) && tex) {
            if (IsShadow(tex)) {
                NoteCall("GetDC", &g_stats.surfDc);
                MarkDirty(tex);
            }
            tex->Release();
        }
    }
    return hr;
}

// Calls ds2dev's hook of the Direct3D object (the test harness hooks CreateDevice on the object Direct3DCreate9 returns; the Ex
// object does not pass through its Direct3DCreate9 hook). Absent in a shipped game.
inline void NotifyHarness(IDirect3D9* d3d) {
    HMODULE m = GetModuleHandleA("ds2dev.asi");
    auto fn = m ? reinterpret_cast<void(__cdecl*)(IDirect3D9*)>(GetProcAddress(m, "DS2DevHookD3D")) : nullptr;
    if (fn) fn(d3d);
}
// ... the real device behind the wrapper (the harness samples the back buffer through it: its own reads are not drawing the game did).
inline void NotifyHarnessReal(IDirect3DDevice9* real) {
    HMODULE m = GetModuleHandleA("ds2dev.asi");
    auto fn = m ? reinterpret_cast<void(__cdecl*)(IDirect3DDevice9*)>(GetProcAddress(m, "DS2DevSetRealDevice")) : nullptr;
    if (fn) fn(real);
}
// ... and of the device wrapper (the harness hooks the table the game calls through).
inline void NotifyHarnessDevice(IDirect3DDevice9* dev) {
    HMODULE m = GetModuleHandleA("ds2dev.asi");
    auto fn = m ? reinterpret_cast<void(__cdecl*)(IDirect3DDevice9*)>(GetProcAddress(m, "DS2DevHookDevice")) : nullptr;
    if (fn) fn(dev);
}

}  // namespace impl

inline void SetWanted(bool on) {
    g_wanted = on;
    if (on && !impl::g_lockReady) {
        InitializeCriticalSection(&impl::g_lock);
        impl::g_lockReady = true;
    }
}

// Direct3DCreate9Ex in place of the game's Direct3DCreate9; nullptr = not available (the caller creates the normal object).
inline IDirect3D9* CreateD3D() {
    using Create_t = HRESULT(WINAPI*)(UINT, IDirect3D9Ex**);
    HMODULE m = GetModuleHandleA("d3d9.dll");
    auto create = m ? reinterpret_cast<Create_t>(GetProcAddress(m, "Direct3DCreate9Ex")) : nullptr;
    IDirect3D9Ex* ex = nullptr;
    HRESULT hr = create ? create(D3D_SDK_VERSION, &ex) : E_NOTIMPL;
    if (FAILED(hr) || !ex) {
        static bool logged = false;
        if (!logged) ds2::log().Write("flip: Direct3DCreate9Ex unavailable (0x%08lX) - the normal Direct3D 9 is used", static_cast<unsigned long>(hr));
        logged = true;
        return nullptr;
    }
    impl::NotifyHarness(ex);
    return ex;
}

// The parameters of a flip-model device: no multisampling, no lockable back buffer, two back buffers (DS2_FLIP_BUFFERS: tests). False = not
// possible (a fullscreen device).
inline bool ToFlip(D3DPRESENT_PARAMETERS* p) {
    if (!p->Windowed) return false;
    p->SwapEffect = D3DSWAPEFFECT_FLIPEX;
    const int buffers = impl::EnvInt("DS2_FLIP_BUFFERS", 2);
    p->BackBufferCount = buffers < 1 ? 1 : buffers > 8 ? 8 : buffers;
    p->MultiSampleType = D3DMULTISAMPLE_NONE;
    p->MultiSampleQuality = 0;
    p->Flags &= ~static_cast<DWORD>(D3DPRESENTFLAG_LOCKABLE_BACKBUFFER);
    p->FullScreen_RefreshRateInHz = 0;
    if (impl::EnvInt("DS2_FLIP_INTERVAL", -1) == 0) p->PresentationInterval = D3DPRESENT_INTERVAL_IMMEDIATE;   // (tests)
    return true;
}

// The game's CreateDevice on an Ex object: CreateDeviceEx with flip-model parameters. false = not handled (the caller makes the normal
// device); `hr` is then untouched.
inline bool CreateDevice(IDirect3D9* d3d, UINT adapter, D3DDEVTYPE type, HWND focus, DWORD flags, D3DPRESENT_PARAMETERS* pp, IDirect3DDevice9** out,
                         HRESULT* hr) {
    if (!g_wanted || !out || !pp) return false;
    IDirect3D9Ex* ex = nullptr;
    if (FAILED(d3d->QueryInterface(__uuidof(IDirect3D9Ex), reinterpret_cast<void**>(&ex))) || !ex) return false;
    D3DPRESENT_PARAMETERS fp = *pp;
    bool ok = ToFlip(&fp);
    IDirect3DDevice9Ex* dev = nullptr;
    HRESULT r = ok ? ex->CreateDeviceEx(adapter, type, focus, flags, &fp, nullptr, &dev) : D3DERR_INVALIDCALL;
    if (ok && (FAILED(r) || !dev)) {   // (the window can hold one flip chain and an old device may be on its way out: once more after a moment)
        const HRESULT first = r;
        Sleep(250);
        fp = *pp;
        ToFlip(&fp);
        dev = nullptr;
        r = ex->CreateDeviceEx(adapter, type, focus, flags, &fp, nullptr, &dev);
        ds2::log().Write("flip: CreateDeviceEx refused (0x%08lX), second try after 250 ms: 0x%08lX", static_cast<unsigned long>(first), static_cast<unsigned long>(r));
    }
    ex->Release();
    if (FAILED(r) || !dev) {
        // Never a flip device again in this session: a copy-model fallback next to a flip chain of the same window showed a black world, so the
        // fallback is the plain Direct3D 9 for the rest of the session (the hub's next CreateDevice then makes a normal device from the start).
        static int failed = 0;
        if (++failed <= 3)
            ds2::log().Write("flip: CreateDeviceEx refused (0x%08lX, %ux%u %s, flip model %s) - FlipModel is off for the rest of this session, the normal device is used",
                             static_cast<unsigned long>(r), pp->BackBufferWidth, pp->BackBufferHeight, pp->Windowed ? "windowed" : "fullscreen", ok ? "asked" : "not possible");
        g_wanted = false;
        return false;
    }
    pp->BackBufferWidth = fp.BackBufferWidth;
    pp->BackBufferHeight = fp.BackBufferHeight;
    thr::Init(dev);
    auto* proxy = new ProxyDevice(dev);   // (the wrapper holds the reference CreateDeviceEx returned)
    g_dev = proxy;
    *out = proxy;
    impl::NotifyHarnessReal(dev);
    impl::NotifyHarnessDevice(proxy);
    impl::InstallDeviceHooks(proxy);
    IDirect3DSurface9* bb = nullptr;   // (the back buffer's surface class: reads are emulated, GDI use is logged)
    if (SUCCEEDED(dev->GetBackBuffer(0, 0, D3DBACKBUFFER_TYPE_MONO, &bb)) && bb) {
        impl::InstallSurfaceHooks(bb);
        bb->Release();
    }
    if (!impl::g_sample && SUCCEEDED(dev->CreateTexture(1, 1, 1, 0, D3DFMT_A8R8G8B8, D3DPOOL_SYSTEMMEM, &impl::g_sample, nullptr))) impl::InstallTextureHooks(impl::g_sample);
    if (const int latency = impl::EnvInt("DS2_FLIP_LATENCY", 0)) dev->SetMaximumFrameLatency(latency);   // (tests: frames the driver may queue; 0 = default)
    ds2::log().Write("flip: bookkeeping lock at %p, behavior flags 0x%lX", static_cast<void*>(&impl::g_lock), static_cast<unsigned long>(flags));
    ds2::log().Write("flip: Direct3D 9Ex device created, FLIPEX %ux%u, %u back buffers (game asked: swap %d, %d samples, flags 0x%lX)", fp.BackBufferWidth,
                     fp.BackBufferHeight, fp.BackBufferCount, static_cast<int>(pp->SwapEffect), static_cast<int>(pp->MultiSampleType),
                     static_cast<unsigned long>(pp->Flags));
    *hr = D3D_OK;
    return true;
}

// Reset of a flip device: ResetEx with flip-model parameters.
inline HRESULT Reset(IDirect3DDevice9* dev, D3DPRESENT_PARAMETERS* pp) {
    D3DPRESENT_PARAMETERS fp = *pp;
    ToFlip(&fp);
    IDirect3DDevice9Ex* ex = nullptr;
    if (FAILED(dev->QueryInterface(__uuidof(IDirect3DDevice9Ex), reinterpret_cast<void**>(&ex))) || !ex) return D3DERR_INVALIDCALL;
    HRESULT hr = ex->ResetEx(&fp, nullptr);
    ex->Release();
    if (SUCCEEDED(hr)) {
        pp->BackBufferWidth = fp.BackBufferWidth;
        pp->BackBufferHeight = fp.BackBufferHeight;
    }
    return hr;
}

// Once per frame: the hooks back in place on the runtime's texture and surface classes, a periodic line with the texture sends.
inline void Frame(IDirect3DDevice9* dev) {
    if (!IsFlipDevice(dev)) return;
    impl::g_drawThread = GetCurrentThreadId();
    impl::InstallDeviceHooks(dev);
    if (!impl::g_sample) dev->CreateTexture(1, 1, 1, 0, D3DFMT_A8R8G8B8, D3DPOOL_SYSTEMMEM, &impl::g_sample, nullptr);   // (after a reused device)
    if (impl::g_sample) impl::InstallTextureHooks(impl::g_sample);
    // One line per 3600 frames: the texture sends and what Flush cost (DS2_FLIP_STATS=1 every 600 frames). Counters only: threads and address space take
    // 20 to 100 ms to read, a hitch every 3600 frames until 1.6.3; the session log reads them on a thread of its own (mods/diagnostics/sessionlog.cpp).
    impl::Stats& s = impl::g_stats;
    static const int every = impl::EnvInt("DS2_FLIP_STATS", 0) ? 600 : 3600;
    if (++s.frames % every) return;
    LARGE_INTEGER f;
    QueryPerformanceFrequency(&f);
    const double ms = (s.flushTicks - s.lastTicks) * 1000.0 / f.QuadPart;
    ds2::log().Detail("flip: last %d frames: %d texture sends in %d flush points, flush %.3f ms per frame (%.1f us per send), %d textures made, longest dirty list %d; "
                      "Present: %ld VBlank waits, %ld blocking fallbacks, %ld skipped, %ld without drawing (not sent); locks: %d overlapped, %d flushes met a locked shadow, %d unlocks sent",
                      every, s.sent - s.lastSent, s.drawsFlushed - s.lastFlushes, ms / every, s.sent > s.lastSent ? ms * 1000.0 / (s.sent - s.lastSent) : 0.0,
                      s.textures, s.maxDirty, ProxyDevice::g_presentWaits, ProxyDevice::g_presentFallbacks, ProxyDevice::g_presentSkips, ProxyDevice::g_presentIdle, s.overlapLocks, s.metLocked, s.writeUnlocks);
    s.lastSent = s.sent, s.lastFlushes = s.drawsFlushed, s.lastTicks = s.flushTicks;
}

// The game is about to replace its device: its textures go with it, our lists must not keep any. (The device pointer stays: a reused
// device is reset, not recreated.)
inline void Forget() {
    if (!impl::g_lockReady || !g_dev) return;
    std::vector<impl::Pending> dirty;
    {
        impl::Guard g;
        dirty.swap(impl::g_dirty);
        impl::g_dirtyCount.store(0, std::memory_order_relaxed);
        impl::g_shadows.clear();
        impl::g_shadowEpoch.fetch_add(1, std::memory_order_release);
        impl::g_lockState.clear();
    }
    for (const impl::Pending& p : dirty) {
        p.shadow->Release();
        p.twin->Release();
    }
    if (impl::g_sample) {
        impl::g_sample->Release();
        impl::g_sample = nullptr;
    }
    const impl::Stats& s = impl::g_stats;
    ds2::log().Write("flip: device released - managed resources made so far: %d textures (%d mipmapped, %d autogen, %d dynamic), %d volume, %d cube, "
                     "%d vertex buffers, %d index buffers; %d texture sends in %d flush points (longest dirty list %d, %d dropped); %d refused creations, "
                     "%d refused locks, %d refused binds, %d back-buffer reads answered from a copy; %d flush points found a shadow locked, %d locks overlapped another thread's, %d unlocks sent (lock bookkeeping: %d begun, %d ended, %d ended without a record)",
                     s.textures, s.mipped, s.autogen, s.dynamic, s.volumes, s.cubes, s.vbs, s.ibs, s.sent, s.drawsFlushed, s.maxDirty, s.failed, s.refused,
                     s.refusedLocks, s.refusedBinds, s.emulatedReads, s.metLocked, s.overlapLocks, s.writeUnlocks, s.begins, s.ends, s.endsNoState);
}

// A device that is not a flip device was created (the Ex device was refused, or a fullscreen one).
inline void NormalDevice() { g_dev = nullptr; }

}  // namespace ds2::d3dhub::flip
