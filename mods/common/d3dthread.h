// Direct3D calls from a second thread ([Display] DeviceThread, off by default), behind the device wrapper (d3dproxy.h).
// docs/analysis/device-thread.md has the measurements and the verdict.
//
// The second thread: the wrapper writes a call that returns nothing the caller reads into a ring of commands, and one worker thread makes the calls in the same
// order. What the main thread needs to know it knows itself:
//   - Get* is answered from a copy of the state (Shadow) that follows every Set*, the state blocks and the side effects (a render target sets the viewport).
//   - Lock of a vertex or index buffer with DISCARD or NOOVERWRITE hands out memory of ours; Unlock puts the upload on the list. The game's ring buffers are
//     locked that way 1,500 times a frame: waiting there would cost more than the thread wins.
//   - The last Release of an object, every lock of a texture or surface, creation, UpdateTexture, queries' GetData, Reset and Present wait until the list is empty,
//     and then run on the main thread as always. So the worker never holds a pointer to an object that is gone.
// The device has no lock of its own ([Fixes] SkipDeviceLock): the texture loader's direct calls hold the worker (Hold), see mods/performance/texfill.cpp.
// DS2_D3DTHREAD_CHECK=1 asks the device, too, at every Get* and logs a difference.
//
// The probe (environment DS2_D3DTHREAD_PROBE=1; a live setting "Display DeviceThreadProbe FILE" starts one capture): every call of the presenting thread that
// reaches Direct3D is noted with its start and length in processor cycles, for kProbeFrames frames, and written to FILE in the game's folder. The methods of the
// device are timed in the wrapper; Lock and Unlock of the buffers, Capture and Apply of the state blocks and the queries by hooks on their tables; every other
// method of a Direct3D object is only noted (a stub in front of it). tools/d3dthread.py reads the file.
#pragma once
#include "patch.h"
#include <windows.h>
#include <d3d9.h>
#include <intrin.h>
#include <emmintrin.h>
#include <cstdio>
#include <cstring>
#include <new>
#include <unordered_map>
#include <vector>

namespace ds2::d3dhub::flip::thr {

// The methods of IDirect3DDevice9Ex by their slot in its table.
enum Op : DWORD {
    kTestCooperativeLevel = 3, kGetAvailableTextureMem, kEvictManagedResources, kGetDirect3D, kGetDeviceCaps, kGetDisplayMode, kGetCreationParameters, kSetCursorProperties,
    kSetCursorPosition, kShowCursor, kCreateAdditionalSwapChain, kGetSwapChain, kGetNumberOfSwapChains, kReset, kPresent, kGetBackBuffer, kGetRasterStatus, kSetDialogBoxMode,
    kSetGammaRamp, kGetGammaRamp, kCreateTexture, kCreateVolumeTexture, kCreateCubeTexture, kCreateVertexBuffer, kCreateIndexBuffer, kCreateRenderTarget, kCreateDepthStencilSurface,
    kUpdateSurface, kUpdateTexture, kGetRenderTargetData, kGetFrontBufferData, kStretchRect, kColorFill, kCreateOffscreenPlainSurface, kSetRenderTarget, kGetRenderTarget,
    kSetDepthStencilSurface, kGetDepthStencilSurface, kBeginScene, kEndScene, kClear, kSetTransform, kGetTransform, kMultiplyTransform, kSetViewport, kGetViewport, kSetMaterial,
    kGetMaterial, kSetLight, kGetLight, kLightEnable, kGetLightEnable, kSetClipPlane, kGetClipPlane, kSetRenderState, kGetRenderState, kCreateStateBlock, kBeginStateBlock,
    kEndStateBlock, kSetClipStatus, kGetClipStatus, kGetTexture, kSetTexture, kGetTextureStageState, kSetTextureStageState, kGetSamplerState, kSetSamplerState, kValidateDevice,
    kSetPaletteEntries, kGetPaletteEntries, kSetCurrentTexturePalette, kGetCurrentTexturePalette, kSetScissorRect, kGetScissorRect, kSetSoftwareVertexProcessing,
    kGetSoftwareVertexProcessing, kSetNPatchMode, kGetNPatchMode, kDrawPrimitive, kDrawIndexedPrimitive, kDrawPrimitiveUP, kDrawIndexedPrimitiveUP, kProcessVertices,
    kCreateVertexDeclaration, kSetVertexDeclaration, kGetVertexDeclaration, kSetFVF, kGetFVF, kCreateVertexShader, kSetVertexShader, kGetVertexShader, kSetVertexShaderConstantF,
    kGetVertexShaderConstantF, kSetVertexShaderConstantI, kGetVertexShaderConstantI, kSetVertexShaderConstantB, kGetVertexShaderConstantB, kSetStreamSource, kGetStreamSource,
    kSetStreamSourceFreq, kGetStreamSourceFreq, kSetIndices, kGetIndices, kCreatePixelShader, kSetPixelShader, kGetPixelShader, kSetPixelShaderConstantF, kGetPixelShaderConstantF,
    kSetPixelShaderConstantI, kGetPixelShaderConstantI, kSetPixelShaderConstantB, kGetPixelShaderConstantB, kDrawRectPatch, kDrawTriPatch, kDeletePatch, kCreateQuery,
    kSetConvolutionMonoKernel, kComposeRects, kPresentEx, kGetGPUThreadPriority, kSetGPUThreadPriority, kWaitForVBlank, kCheckResourceResidency, kSetMaximumFrameLatency,
    kGetMaximumFrameLatency, kCheckDeviceState, kCreateRenderTargetEx, kCreateOffscreenPlainSurfaceEx, kCreateDepthStencilSurfaceEx, kResetEx, kGetDisplayModeEx,
};
static_assert(kPresent == 17 && kSetTransform == 44 && kSetRenderState == 57 && kDrawPrimitive == 81 && kSetPixelShader == 107 && kCreateQuery == 118 && kGetDisplayModeEx == 133);

// The other objects: 256 + 32 * kind + slot.
enum Kind : DWORD { kVB, kIB, kTex, kSurf, kBlock, kQuery, kVS, kPS, kDecl, kCube, kKinds };
constexpr DWORD ObjOp(Kind k, int slot) { return 256 + 32 * k + slot; }

inline DWORD ThisThread() { return __readfsdword(0x24); }

// ---- the second thread ------------------------------------------------------------------------------------------------------------------------
enum Mode : DWORD { kModeOn = 1, kModeBlock = 2 };   // calls go on the list; between BeginStateBlock and EndStateBlock (calls go to the device, which records them)
inline DWORD g_mode = 0;
inline DWORD g_main = 0;          // the thread that presents
inline int g_want = 0;            // the setting: taken over after a Present
inline bool g_ready = false;      // the tables of the buffers, textures and state blocks have our jumps in them (Watch): the list can be switched on in the running game
inline bool g_armed = false;      // the jumps lead through our hooks (Arm); else straight to the methods, which costs nothing
inline bool g_check = false;
inline IDirect3DDevice9Ex* g_real = nullptr;

struct Shadow {   // what the device will hold when the list has been worked off
    DWORD rs[256];
    DWORD tss[8][33];
    DWORD ss[21][14];             // samplers 0-15, the displacement map's, the four of the vertex shader
    IDirect3DBaseTexture9* tex[21];
    D3DMATRIX mat[14];            // view, projection, texture 0-7, world 0-3
    float vsF[256][4], psF[224][4];
    int vsI[16][4], psI[16][4];
    BOOL vsB[16], psB[16];
    IDirect3DVertexShader9* vs;
    IDirect3DPixelShader9* ps;
    struct Format {
        IDirect3DVertexDeclaration9* decl;
        DWORD fvf, known;         // 1 = decl is known, 2 = fvf is known
    } format;
    struct Stream {
        IDirect3DVertexBuffer9* vb;
        UINT off, stride;
    } stream[16];
    UINT freq[16];
    IDirect3DIndexBuffer9* ib;
    D3DVIEWPORT9 vp;
    RECT scissor;
    D3DMATERIAL9 material;
    IDirect3DSurface9* rt[4];     // from here on: not part of a state block
    IDirect3DSurface9* ds;
};
inline Shadow g_sh{}, g_blkSh{};                      // g_blkSh: what is being recorded into a state block
inline BYTE g_blkMark[sizeof(Shadow) / 4];            // which DWORDs of it
inline bool g_blkOdd = false;                         // something in it that the shadow cannot follow
struct Run { WORD at, n; };                           // in DWORDs
struct Block {
    std::vector<Run> runs;
    std::vector<DWORD> val;
    bool known = false, odd = false;                  // val holds what the block holds; the shadow cannot follow this block
};
inline std::unordered_map<void*, Block> g_blocks;
inline std::unordered_map<void*, DWORD> g_declFvf;    // what GetFVF says for a declaration

struct Cmd {
    void (*run)(Cmd*, IDirect3DDevice9Ex*);
    DWORD size;
};
constexpr DWORD kMinProcessors = 4;   // the second thread, the driver's own threads and the main thread share them: with 2 a frame took 40% longer
constexpr DWORD kRing = 1 << 20, kMaxCmd = 1 << 16;   // a command may run past the end of the ring into kMaxCmd bytes of its own
constexpr DWORD kArena = 4 << 20;                     // what the game writes into locked buffers
constexpr DWORD kPast = 64;                           // tests (DS2_D3DTHREAD_CHECK): so many bytes behind each lock are watched
struct alignas(64) Line {   // (a cache line of its own: both threads write)
    volatile DWORD v;
    BYTE pad[60];
};
inline Line g_wr, g_rd, g_arRd, g_asleep, g_hold, g_busy, g_mainAsleep;   // written up to (main), worked off up to (worker), uploads done up to (worker)
inline BYTE *g_ring = nullptr, *g_arena = nullptr;
inline DWORD g_w = 0, g_rdSeen = 0, g_ar = 0;         // (main thread only)
inline HANDLE g_thread = nullptr, g_wake = nullptr, g_done = nullptr;
inline volatile DWORD g_workerTid = 0;
inline WORD g_fpu = 0x7F;
inline DWORD g_mxcsr = 0x1F80;
struct Stats {
    unsigned long long commands, waits, waited, roomWaits, uploads, uploadBytes, directLocks, refills, wakes, sleeps, frames;
    unsigned waitOf[640];
} inline g_st;
inline volatile DWORD g_staleTests = 0, g_stale = 0, g_near[16];   // DS2_D3DTHREAD_STALE (tests, see Upload)
inline bool g_staleOn = false;
inline volatile unsigned long long g_workCycles = 0;

inline bool OnMain() { return ThisThread() == g_main; }
inline bool List() { return (g_mode & 3) == kModeOn && ThisThread() == g_main; }

// The game copies vertices with streaming writes (movntdq, Steam 0x501b4f), and they are not ordered like others: another processor can see the new g_wr before
// it sees them. Each thread therefore finishes its own with a fence before it says that something is there. Without it the second thread now and then drew a wall
// or a floor with a part of the vertices that were in this memory before (R79). The memory of the graphics card is written the same way, so the second thread
// does it, too, before it reports the end of the list: the main thread may go straight on to Present.
#ifdef __clang__
__attribute__((target("sse")))
#endif
inline void Fence() { _mm_sfence(); }

inline void Publish() {
    Fence();
    _ReadWriteBarrier();
    g_wr.v = g_w;
    _ReadWriteBarrier();
    if (g_asleep.v) {   // (the worker makes every processor publish its stores before it looks at g_wr for the last time: no fence is needed here)
        g_asleep.v = 0;
        ++g_st.wakes;
        SetEvent(g_wake);
    }
}
inline bool WorkerGone() {   // the process is ending: its other threads are gone already
    if (g_thread && WaitForSingleObject(g_thread, 0) != WAIT_OBJECT_0) return false;
    g_mode &= ~kModeOn;
    g_want = 0;
    g_rd.v = g_w, g_arRd.v = g_ar;
    return true;
}
// The main thread waits for the second one. It looks again and again for a while: waking a sleeping thread takes longer than most waits do. After that the
// second thread is far behind: it waits for the graphics card, inside the driver. Then the main thread sleeps until the whole list is worked off.
inline unsigned long long g_spin = 1000000;   // cycles, about 0.2 ms (DS2_D3DTHREAD_SPIN in tests)
template <class F> __forceinline void Await(const F& there) {
    const unsigned long long t0 = __rdtsc();
    while (!there()) {
        _mm_pause();
        if (__rdtsc() - t0 < g_spin) continue;
        g_mainAsleep.v = 1;
        FlushProcessWriteBuffers();   // (either the second thread sees this when it is done, or we see here that it is: no fence is needed over there)
        ++g_st.sleeps;
        if (g_rd.v != g_w && WaitForSingleObject(g_done, 1000) == WAIT_TIMEOUT && WorkerGone()) break;
        g_mainAsleep.v = 0;
    }
    g_st.waited += __rdtsc() - t0;
}
inline void Drain(DWORD op) {
    if (g_rd.v == g_w) return;
    Publish();
    ++g_st.waits;
    if (op < 640) ++g_st.waitOf[op];
    Await([] { return g_rd.v == g_w; });
}
// A call that is not put on the list: the device must be up to date first.
inline void Direct(DWORD op) {
    if ((g_mode & kModeOn) && OnMain()) Drain(op);
}

inline Cmd* Room(DWORD bytes) {
    if (g_w + bytes - g_rdSeen > kRing) {
        g_rdSeen = g_rd.v;
        if (g_w + bytes - g_rdSeen > kRing) {
            ++g_st.roomWaits;
            Publish();
            Await([bytes] { return g_w + bytes - (g_rdSeen = g_rd.v) <= kRing; });
        }
    }
    return reinterpret_cast<Cmd*>(g_ring + (g_w & (kRing - 1)));
}
// Puts f(device, data) on the list; `bytes` bytes from `data` are copied.
template <class F> __forceinline void Rec(const F& f, const void* data, DWORD bytes) {
    struct C : Cmd {
        F f;
        explicit C(const F& x) : f(x) {}
    };
    constexpr DWORD head = (sizeof(C) + 15) & ~15u;
    const DWORD size = head + ((bytes + 15) & ~15u);
    Cmd* c = Room(size);
    new (c) C(f);
    c->run = [](Cmd* p, IDirect3DDevice9Ex* d) { static_cast<C*>(p)->f(d, reinterpret_cast<BYTE*>(p) + head); };
    c->size = size;
    if (bytes) std::memcpy(reinterpret_cast<BYTE*>(c) + head, data, bytes);
    g_w += size;
    ++g_st.commands;
    if (g_w - g_wr.v >= 1024) Publish();
}
template <class F> __forceinline void Rec(const F& f) {
    Rec([f](IDirect3DDevice9Ex* d, const void*) { f(d); }, nullptr, 0);
}
constexpr DWORD kMaxData = kMaxCmd - 256;

#ifdef __clang__
#pragma clang attribute push(__attribute__((target("sse2"))), apply_to = function)
#endif
inline DWORD GetCsr() { return _mm_getcsr(); }
inline void SetCsr(DWORD v) { _mm_setcsr(v); }
inline D3DMATRIX Product(const D3DMATRIX& a, const D3DMATRIX& b) {
    D3DMATRIX r;
    const __m128 b0 = _mm_loadu_ps(b.m[0]), b1 = _mm_loadu_ps(b.m[1]), b2 = _mm_loadu_ps(b.m[2]), b3 = _mm_loadu_ps(b.m[3]);
    for (int i = 0; i < 4; ++i) {
        const __m128 x = _mm_mul_ps(_mm_set1_ps(a.m[i][0]), b0), y = _mm_mul_ps(_mm_set1_ps(a.m[i][1]), b1), z = _mm_mul_ps(_mm_set1_ps(a.m[i][2]), b2),
                     w = _mm_mul_ps(_mm_set1_ps(a.m[i][3]), b3);
        _mm_storeu_ps(r.m[i], _mm_add_ps(_mm_add_ps(_mm_add_ps(x, y), z), w));
    }
    return r;
}
#ifdef __clang__
#pragma clang attribute pop
#endif

inline DWORD WINAPI Worker(void*) {
    __asm fldcw g_fpu
    SetCsr(g_mxcsr);
    g_workerTid = GetCurrentThreadId();
    if (auto name = reinterpret_cast<HRESULT(WINAPI*)(HANDLE, PCWSTR)>(GetProcAddress(GetModuleHandleA("kernel32.dll"), "SetThreadDescription"))) name(GetCurrentThread(), L"DS2 Direct3D calls");
    DWORD r = g_rd.v;
    for (;;) {
        g_busy.v = 1;
        _ReadWriteBarrier();
        if (g_hold.v) {   // the texture loader is inside the runtime
            g_busy.v = 0;
            while (g_hold.v) SwitchToThread();
            continue;
        }
        const DWORD end = g_wr.v;
        if (r != end) {
            const unsigned long long t0 = __rdtsc();
            while (r != end && !g_hold.v) {
                Cmd* c = reinterpret_cast<Cmd*>(g_ring + (r & (kRing - 1)));
                const DWORD size = c->size;
                c->run(c, g_real);
                r += size;
                if (r == end || g_hold.v) Fence();
                _ReadWriteBarrier();
                g_rd.v = r;
            }
            g_workCycles += __rdtsc() - t0;
            if (g_mainAsleep.v && r == g_wr.v) {   // (the main thread published everything before it went to sleep)
                g_mainAsleep.v = 0;
                SetEvent(g_done);
            }
            continue;
        }
        _ReadWriteBarrier();
        g_busy.v = 0;
        const unsigned long long t0 = __rdtsc();
        while (g_wr.v == r && __rdtsc() - t0 < 1000000) _mm_pause();   // about 0.2 ms: waking a sleeping thread costs the main thread some thousand cycles
        if (g_wr.v != r) continue;
        g_asleep.v = 1;
        FlushProcessWriteBuffers();
        if (g_wr.v == r) WaitForSingleObject(g_wake, INFINITE);
        g_asleep.v = 0;
    }
}

// The texture loader goes into the runtime itself (texfill.cpp, BeginDirect): the worker stops between two calls. Any thread but the worker.
inline void Hold(bool on) {
    if (!g_thread) return;
    if (!on) {
        Fence();
        g_hold.v = 0;
        return;
    }
    g_hold.v = 1;
    FlushProcessWriteBuffers();
    while (g_busy.v && WaitForSingleObject(g_thread, 0) != WAIT_OBJECT_0) SwitchToThread();
}

// ---- the copy of the state --------------------------------------------------------------------------------------------------------------------
template <class T> __forceinline void Note(T& field, const T& v) {
    if (!(g_mode & kModeBlock)) {
        field = v;
        return;
    }
    const size_t at = (reinterpret_cast<BYTE*>(&field) - reinterpret_cast<BYTE*>(&g_sh)) / 4;
    std::memcpy(reinterpret_cast<DWORD*>(&g_blkSh) + at, &v, sizeof(T));
    std::memset(g_blkMark + at, 1, sizeof(T) / 4);
}
inline void NoteN(void* field, const void* v, DWORD bytes) {
    if (!(g_mode & kModeBlock)) {
        std::memcpy(field, v, bytes);
        return;
    }
    const size_t at = (static_cast<BYTE*>(field) - reinterpret_cast<BYTE*>(&g_sh)) / 4;
    std::memcpy(reinterpret_cast<DWORD*>(&g_blkSh) + at, v, bytes);
    std::memset(g_blkMark + at, 1, bytes / 4);
}
inline int Sampler(DWORD s) { return s < 16 ? static_cast<int>(s) : s >= 256 && s <= 260 ? static_cast<int>(s - 240) : -1; }
inline int Matrix(DWORD t) { return t == 2 ? 0 : t == 3 ? 1 : t >= 16 && t < 24 ? static_cast<int>(t - 14) : t >= 256 && t < 260 ? static_cast<int>(t - 246) : -1; }
inline void NoteTarget(DWORD i, IDirect3DSurface9* t) {   // a new target 0: the viewport and the scissor rectangle become its whole size
    g_sh.rt[i] = t;
    D3DSURFACE_DESC d;
    if (i || !t || FAILED(t->GetDesc(&d))) return;
    g_sh.vp = {0, 0, d.Width, d.Height, 0.0f, 1.0f};
    g_sh.scissor = {0, 0, static_cast<LONG>(d.Width), static_cast<LONG>(d.Height)};
}
inline UINT Vertices(D3DPRIMITIVETYPE t, UINT n) {
    return t == D3DPT_POINTLIST ? n : t == D3DPT_LINELIST ? 2 * n : t == D3DPT_LINESTRIP ? n + 1 : t == D3DPT_TRIANGLELIST ? 3 * n : n + 2;
}
// Everything from the device (which must be up to date).
inline void Refill() {
    ++g_st.refills;
    IDirect3DDevice9Ex* d = g_real;
    Shadow& s = g_sh;
    std::memset(&s, 0, sizeof(s));
    auto drop = [](IUnknown* u) {
        if (u) u->Release();
    };
    for (DWORD i = 7; i < 210; ++i) d->GetRenderState(static_cast<D3DRENDERSTATETYPE>(i), &s.rs[i]);
    for (DWORD t = 0; t < 8; ++t)
        for (DWORD i = 1; i < 33; ++i) d->GetTextureStageState(t, static_cast<D3DTEXTURESTAGESTATETYPE>(i), &s.tss[t][i]);
    for (DWORD k = 0; k < 21; ++k) {
        const DWORD t = k < 16 ? k : k + 240;
        for (DWORD i = 1; i < 14; ++i) d->GetSamplerState(t, static_cast<D3DSAMPLERSTATETYPE>(i), &s.ss[k][i]);
        if (SUCCEEDED(d->GetTexture(t, &s.tex[k]))) drop(s.tex[k]);
    }
    for (DWORD k = 0; k < 14; ++k) d->GetTransform(static_cast<D3DTRANSFORMSTATETYPE>(k < 2 ? k + 2 : k < 10 ? k + 14 : k + 246), &s.mat[k]);
    d->GetVertexShaderConstantF(0, s.vsF[0], 256);
    d->GetPixelShaderConstantF(0, s.psF[0], 224);
    d->GetVertexShaderConstantI(0, s.vsI[0], 16);
    d->GetPixelShaderConstantI(0, s.psI[0], 16);
    d->GetVertexShaderConstantB(0, s.vsB, 16);
    d->GetPixelShaderConstantB(0, s.psB, 16);
    if (SUCCEEDED(d->GetVertexShader(&s.vs))) drop(s.vs);
    if (SUCCEEDED(d->GetPixelShader(&s.ps))) drop(s.ps);
    if (SUCCEEDED(d->GetFVF(&s.format.fvf))) s.format.known = 2;
    if (!s.format.fvf && SUCCEEDED(d->GetVertexDeclaration(&s.format.decl))) drop(s.format.decl), s.format.known = 3;
    for (UINT i = 0; i < 16; ++i) {
        if (SUCCEEDED(d->GetStreamSource(i, &s.stream[i].vb, &s.stream[i].off, &s.stream[i].stride))) drop(s.stream[i].vb);
        d->GetStreamSourceFreq(i, &s.freq[i]);
    }
    if (SUCCEEDED(d->GetIndices(&s.ib))) drop(s.ib);
    d->GetViewport(&s.vp);
    d->GetScissorRect(&s.scissor);
    d->GetMaterial(&s.material);
    for (DWORD i = 0; i < 4; ++i)
        if (SUCCEEDED(d->GetRenderTarget(i, &s.rt[i]))) drop(s.rt[i]);
    if (SUCCEEDED(d->GetDepthStencilSurface(&s.ds))) drop(s.ds);
}

inline void Mismatch(const char* what, DWORD key, const void* mine, const void* real, size_t bytes) {
    static int said = 0;
    if (++said > 60) return;
    const DWORD *m = static_cast<const DWORD*>(mine), *r = static_cast<const DWORD*>(real);
    for (size_t i = 0; i < bytes / 4; ++i)
        if (m[i] != r[i]) {
            ds2::log().Write("d3dthread check: %s(%lu) DWORD %u: ours %08lX, the device's %08lX", what, key, static_cast<unsigned>(i), m[i], r[i]);
            return;
        }
}
template <class T, class F> __forceinline HRESULT Answer(const char* what, DWORD key, const T& mine, T* out, F ask) {
    if (!out) return D3DERR_INVALIDCALL;
    if (g_check) {
        Drain(639);
        T r{};
        if (SUCCEEDED(ask(&r)) && std::memcmp(&r, &mine, sizeof(T))) Mismatch(what, key, &mine, &r, sizeof(T));
    }
    *out = mine;
    return D3D_OK;
}
template <class T, class F> __forceinline HRESULT AnswerRef(const char* what, DWORD key, T* mine, T** out, F ask) {
    if (!out) return D3DERR_INVALIDCALL;
    if (g_check) {
        Drain(639);
        T* r = nullptr;
        if (SUCCEEDED(ask(&r)) && r) r->Release();
        if (r != mine) Mismatch(what, key, &mine, &r, sizeof(r));
    }
    *out = mine;
    if (mine) mine->AddRef();
    return D3D_OK;
}

inline bool PutSlot(void** slot, void* fn) {
    DWORD old;
    if (!VirtualProtect(slot, sizeof(void*), PAGE_READWRITE, &old)) return false;
    *slot = fn;
    return VirtualProtect(slot, sizeof(void*), old, &old) != 0;
}

// ---- the wrapper's own methods (d3dproxy.h) ---------------------------------------------------------------------------------------------------
// While the list is off, a call of the game must not even pay for asking whether it is on: 25,000 calls a frame, and the question cost 2 to 3% of it. So a slot
// of the wrapper's table holds `jmp [to]`. Off, that leads to a few instructions which put the real device in the place of the wrapper and jump into its method.
// On, and while a state block is recorded, it leads to the wrapper's method. Only for methods that do nothing else while the list is off.
struct Gate {
    void *to, *on, *off;
};
inline Gate g_gates[134];
struct alignas(32) GateCode {
    BYTE code[32];
};
alignas(4096) inline GateCode g_gateCode[134];
inline void Gates(bool on) {
    for (Gate& g : g_gates)
        if (g.on) g.to = on ? g.on : g.off;
}
constexpr bool Gated(int s) {
    return s == kTestCooperativeLevel || (s >= kSetRenderTarget && s <= kEndScene) ||
           (s >= kSetTransform && s <= kDrawIndexedPrimitiveUP && s != kCreateStateBlock && s != kBeginStateBlock && s != kEndStateBlock) ||
           (s >= kSetVertexDeclaration && s <= kGetPixelShaderConstantB && s != kCreateVertexShader && s != kCreatePixelShader);
}
// The first wrapper, before anything hooks its table. `dev` and `drawn`: where in it the real device and the "something was drawn" mark are.
inline void SetGates(void* wrapper, BYTE dev, BYTE drawn) {
    static bool done = false;
    DWORD old;
    if (done || !VirtualProtect(g_gateCode, sizeof(g_gateCode), PAGE_EXECUTE_READWRITE, &old)) return;
    done = true;
    void** t = *static_cast<void***>(wrapper);
    for (int s = 0; s < 134; ++s) {
        if (!Gated(s)) continue;
        Gate& g = g_gates[s];
        BYTE* c = g_gateCode[s].code;
        const DWORD to = reinterpret_cast<DWORD>(&g.to), slot = 4 * s;
        c[0] = 0xFF, c[1] = 0x25, std::memcpy(c + 2, &to, 4);                                        // jmp [to]
        BYTE* d = c + 6;
        auto put = [&d](std::initializer_list<BYTE> b) { for (BYTE x : b) *d++ = x; };
        put({0x8B, 0x44, 0x24, 0x04});                                                               // mov eax, [esp+4]      the wrapper
        if (s >= kDrawPrimitive && s <= kDrawIndexedPrimitiveUP) put({0xC7, 0x40, drawn, 1, 0, 0, 0});   // mov dword ptr [eax+drawn], 1
        put({0x8B, 0x40, dev, 0x89, 0x44, 0x24, 0x04, 0x8B, 0x00, 0xFF, 0xA0});                      // mov eax, [eax+dev]; mov [esp+4], eax; mov eax, [eax]; jmp [eax+slot]
        std::memcpy(d, &slot, 4);
        g.on = t[s], g.off = c + 6;
        g.to = g_armed ? g.on : g.off;
    }
    FlushInstructionCache(GetCurrentProcess(), g_gateCode, sizeof(g_gateCode));
    for (int s = 0; s < 134; ++s)
        if (g_gates[s].on) PutSlot(&t[s], g_gateCode[s].code);
}

// ---- state blocks (on the main thread; which states a block holds is noted even while the list is off: it can be applied later) ----------------
inline void BlockBegin() {
    std::memset(g_blkMark, 0, sizeof(g_blkMark));
    g_blkOdd = false;
    g_mode |= kModeBlock;
    Gates(true);
}
inline void BlockEnd(void* sb) {
    g_mode &= ~kModeBlock;
    Gates(g_armed);
    if (!sb) return;
    Block b;
    constexpr size_t n = sizeof(Shadow) / 4;
    const DWORD* v = reinterpret_cast<const DWORD*>(&g_blkSh);
    for (size_t i = 0; i < n;) {
        if (!g_blkMark[i]) {
            ++i;
            continue;
        }
        size_t e = i;
        while (e < n && g_blkMark[e]) ++e;
        b.runs.push_back({static_cast<WORD>(i), static_cast<WORD>(e - i)});
        if (g_mode & kModeOn) b.val.insert(b.val.end(), v + i, v + e);
        i = e;
    }
    b.known = (g_mode & kModeOn) != 0;
    b.odd = g_blkOdd;
    g_blocks[sb] = std::move(b);
}
inline void CaptureShadow(Block& b) {
    const DWORD* s = reinterpret_cast<const DWORD*>(&g_sh);
    if (b.val.empty()) {
        size_t n = 0;
        for (const Run& r : b.runs) n += r.n;
        b.val.resize(n);
    }
    DWORD* v = b.val.data();
    for (const Run& r : b.runs) {
        for (DWORD i = 0; i < r.n && r.n < 8; ++i) v[i] = s[r.at + i];
        if (r.n >= 8) std::memcpy(v, s + r.at, r.n * 4u);
        v += r.n;
    }
    b.known = true;
}
inline void BlockMade(void* sb, D3DSTATEBLOCKTYPE type) {
    Block b;
    constexpr WORD n = offsetof(Shadow, rt) / 4;
    b.runs.push_back({0, n});
    b.odd = type != D3DSBT_ALL;   // (the plugins make the other kinds only to look at their method table)
    if (g_mode & kModeOn) CaptureShadow(b);
    g_blocks[sb] = std::move(b);
}
inline void ApplyShadow(const Block& b) {
    DWORD* s = reinterpret_cast<DWORD*>(&g_sh);
    const DWORD* v = b.val.data();
    for (const Run& r : b.runs) {
        for (DWORD i = 0; i < r.n && r.n < 8; ++i) s[r.at + i] = v[i];
        if (r.n >= 8) std::memcpy(s + r.at, v, r.n * 4u);
        v += r.n;
    }
}

// ---- the probe ------------------------------------------------------------------------------------------------------------------------------
struct Event {
    unsigned long long t;   // start
    DWORD dt, op, a, b;     // length (0 = only noted), a and b: sizes, flags
};
static_assert(sizeof(Event) == 24);
constexpr int kProbeFrames = 120;
constexpr DWORD kProbeEvents = 3000000;   // 69 MB while a capture runs
inline bool g_probe = false;              // DS2_D3DTHREAD_PROBE
inline Event* g_ev = nullptr;             // the running capture
inline DWORD g_evCount = 0, g_probeTid = 0;
inline int g_probeDepth = 0, g_probeLeft = 0;
inline char g_probeFile[96] = "";
inline volatile LONG g_probeAsked = 0;

inline bool Noting() { return g_ev &&  ThisThread() == g_probeTid && !g_probeDepth && g_evCount < kProbeEvents; }
struct Probe {
    Event* e = nullptr;
    explicit Probe(DWORD op, DWORD a = 0, DWORD b = 0) {
        if (!Noting()) return;
        e = &g_ev[g_evCount++];
        g_probeDepth = 1;
        e->op = op, e->a = a, e->b = b;
        e->t = __rdtsc();
    }
    ~Probe() {
        if (!e) return;
        e->dt = static_cast<DWORD>(__rdtsc() - e->t);
        g_probeDepth = 0;
    }
    Probe(const Probe&) = delete;
    Probe& operator=(const Probe&) = delete;
};
inline void __cdecl NoteCall(DWORD op) {
    if (!Noting()) return;
    Event& e = g_ev[g_evCount++];
    e.op = op, e.a = e.b = 0, e.dt = 0;
    e.t = __rdtsc();
}


using Lock_t = HRESULT(STDMETHODCALLTYPE*)(void*, UINT, UINT, void**, DWORD);
using One_t = HRESULT(STDMETHODCALLTYPE*)(void*);
using Issue_t = HRESULT(STDMETHODCALLTYPE*)(void*, DWORD);
using GetData_t = HRESULT(STDMETHODCALLTYPE*)(void*, void*, DWORD, DWORD);
inline void* g_orig[kKinds][32];   // the method below a timed hook
struct Held {   // a buffer lock that got memory of ours
    void* buf;
    UINT off, size;
    DWORD flags, start;
    BYTE* mem;
    unsigned long long done;
};
// Second thread: what the game wrote into our memory goes into the buffer. Tests (DS2_D3DTHREAD_STALE=1): was all of it there when it was copied? The copy is
// compared with our memory once more after the upload; g_near counts how soon after the game's Unlock the copying began (2^n cycles).
inline BYTE g_copied[1 << 16];
inline void Upload(void* dst, const Held& h) {
    BYTE(&copy)[1 << 16] = g_copied;
    if (!g_staleOn || h.size > sizeof(copy)) {
        std::memcpy(dst, h.mem, h.size);
        return;
    }
    const unsigned long long late = __rdtsc() - h.done;
    std::memcpy(copy, h.mem, h.size);
    std::memcpy(dst, copy, h.size);
    DWORD bit = 0;
    _BitScanReverse(&bit, static_cast<DWORD>(late < 0x7FFFFFFF ? late | 1 : 0x7FFFFFFF));
    ++g_near[bit < 6 ? 0 : bit > 21 ? 15 : bit - 6];
}
inline void Stale(const Held& h) {
    if (h.size > sizeof(g_copied)) return;
    ++g_staleTests;
    if (!std::memcmp(g_copied, h.mem, h.size)) return;
    DWORD first = h.size, last = 0;
    for (DWORD i = 0; i < h.size; ++i)
        if (g_copied[i] != h.mem[i]) first = i < first ? i : first, last = i;
    if (++g_stale <= 40) ds2::log().Write("d3dthread stale: upload %lu, %u bytes: bytes %lu to %lu were not there yet", g_staleTests, h.size, first, last);
}
inline Held g_held[8];
inline int g_heldCount = 0;
// Memory for a lock, at the same offset within 64 bytes as the buffer's own (the game copies with movntdq, which wants 16). nullptr = no room.
inline BYTE* TakeArena(UINT off, UINT size, DWORD* start) {
    if (size > kArena / 4) return nullptr;
    DWORD at = g_ar, p = at & (kArena - 1), pad = (off - p) & 63;
    const DWORD room = size + (g_check ? kPast : 0);
    if (p + pad + room > kArena) at += kArena - p, p = 0, pad = off & 63;
    const DWORD end = at + pad + room;
    if (end - g_arRd.v > kArena) {
        Publish();
        ++g_st.roomWaits;
        Await([end] { return end - g_arRd.v <= kArena || g_rd.v == g_w; });
        if (end - g_arRd.v > kArena) return nullptr;
    }
    *start = at;
    g_ar = end;
    return g_arena + p + pad;
}
inline unsigned g_past = 0;
inline void CheckPast(const BYTE* p, UINT size, DWORD flags) {   // did the game write behind what it locked?
    DWORD last = 0;
    for (DWORD i = 0; i < kPast; ++i)
        if (p[i] != 0xC9) last = i + 1;
    if (last && ++g_past <= 20) ds2::log().Write("d3dthread past: %lu bytes behind a lock of %u bytes (flags %lX) are written", last, size, flags);
}
template <Kind K> HRESULT STDMETHODCALLTYPE TimedLock(void* o, UINT off, UINT size, void** data, DWORD flags) {
    if ((g_mode & kModeOn) && OnMain()) {
        if ((flags & (D3DLOCK_DISCARD | D3DLOCK_NOOVERWRITE)) && size && data && g_heldCount < 8) {
            Held& h = g_held[g_heldCount];
            if (BYTE* mem = TakeArena(off, size, &h.start)) {
                h.buf = o, h.off = off, h.size = size, h.flags = flags, h.mem = mem;
                ++g_heldCount;
                if (g_check) std::memset(mem + size, 0xC9, kPast);
                *data = mem;
                return D3D_OK;
            }
        }
        ++g_st.directLocks;
        Drain(ObjOp(K, 11));
    }
    Probe p(ObjOp(K, 11), size, flags);
    return reinterpret_cast<Lock_t>(g_orig[K][11])(o, off, size, data, flags);
}
template <Kind K> HRESULT STDMETHODCALLTYPE TimedUnlock(void* o) {
    if ((g_mode & kModeOn) && OnMain()) {
        for (int i = g_heldCount - 1; i >= 0; --i) {
            if (g_held[i].buf != o) continue;
            Held h = g_held[i];
            if (g_staleOn) h.done = __rdtsc();
            for (int k = i + 1; k < g_heldCount; ++k) g_held[k - 1] = g_held[k];
            --g_heldCount;
            if (g_check) CheckPast(h.mem + h.size, h.size, h.flags);
            const DWORD freeTo = g_heldCount ? g_held[0].start : g_ar;   // (the oldest lock still open keeps everything from its start on)
            ++g_st.uploads;
            g_st.uploadBytes += h.size;
            Rec([h, freeTo](IDirect3DDevice9Ex*) {
                void* dst = nullptr;
                if (SUCCEEDED(reinterpret_cast<Lock_t>(g_orig[K][11])(h.buf, h.off, h.size, &dst, h.flags)) && dst) {
                    Upload(dst, h);
                    reinterpret_cast<One_t>(g_orig[K][12])(h.buf);
                }
                if (g_staleOn) Stale(h);
                _ReadWriteBarrier();
                g_arRd.v = freeTo;
            });
            return D3D_OK;
        }
        Drain(ObjOp(K, 12));
    }
    Probe p(ObjOp(K, 12));
    return reinterpret_cast<One_t>(g_orig[K][12])(o);
}
inline HRESULT STDMETHODCALLTYPE HookCapture(void* o) {
    if (OnMain()) {
        auto it = g_blocks.find(o);
        if (g_mode & kModeOn) {
            if (it != g_blocks.end()) CaptureShadow(it->second);
            Rec([o](IDirect3DDevice9Ex*) { reinterpret_cast<One_t>(g_orig[kBlock][4])(o); });
            return D3D_OK;
        }
        if (it != g_blocks.end()) it->second.known = false;
    }
    Probe p(ObjOp(kBlock, 4));
    return reinterpret_cast<One_t>(g_orig[kBlock][4])(o);
}
inline HRESULT STDMETHODCALLTYPE HookApply(void* o) {
    if ((g_mode & kModeOn) && OnMain()) {
        auto it = g_blocks.find(o);
        if (it != g_blocks.end() && it->second.known && !it->second.odd) {
            ApplyShadow(it->second);
            Rec([o](IDirect3DDevice9Ex*) { reinterpret_cast<One_t>(g_orig[kBlock][5])(o); });
            return D3D_OK;
        }
        Drain(ObjOp(kBlock, 5));
        const HRESULT hr = reinterpret_cast<One_t>(g_orig[kBlock][5])(o);
        Refill();
        if (it != g_blocks.end() && !it->second.odd) CaptureShadow(it->second);   // (made or filled while the list was off: from now on we know what it holds)
        return hr;
    }
    Probe p(ObjOp(kBlock, 5));
    return reinterpret_cast<One_t>(g_orig[kBlock][5])(o);
}
inline HRESULT STDMETHODCALLTYPE TimedIssue(void* o, DWORD f) {
    if (List()) {
        Rec([o, f](IDirect3DDevice9Ex*) { reinterpret_cast<Issue_t>(g_orig[kQuery][6])(o, f); });
        Publish();
        return D3D_OK;
    }
    Probe p(ObjOp(kQuery, 6), f);
    return reinterpret_cast<Issue_t>(g_orig[kQuery][6])(o, f);
}
inline HRESULT STDMETHODCALLTYPE TimedGetData(void* o, void* d, DWORD n, DWORD f) {
    Direct(ObjOp(kQuery, 7));
    Probe p(ObjOp(kQuery, 7), n, f);
    return reinterpret_cast<GetData_t>(g_orig[kQuery][7])(o, d, n, f);
}
inline void* TimedHook(Kind k, int slot) {
    if (k == kVB && slot == 11) return reinterpret_cast<void*>(&TimedLock<kVB>);
    if (k == kIB && slot == 11) return reinterpret_cast<void*>(&TimedLock<kIB>);
    if (k == kVB && slot == 12) return reinterpret_cast<void*>(&TimedUnlock<kVB>);
    if (k == kIB && slot == 12) return reinterpret_cast<void*>(&TimedUnlock<kIB>);
    if (k == kBlock && slot == 4) return reinterpret_cast<void*>(&HookCapture);
    if (k == kBlock && slot == 5) return reinterpret_cast<void*>(&HookApply);
    if (k == kQuery && slot == 6) return reinterpret_cast<void*>(&TimedIssue);
    if (k == kQuery && slot == 7) return reinterpret_cast<void*>(&TimedGetData);
    return nullptr;
}

// In front of every other method of an object: what can be called while the worker is at work (counting references, reading a description)?
inline bool Harmless(Kind k, int slot) {
    if (slot == 1) return true;   // AddRef
    if (k == kVB || k == kIB) return slot == 5 || slot == 8 || slot == 10 || slot == 13;
    if (k == kTex || k == kCube) return slot == 5 || slot == 8 || slot == 10 || slot == 12 || slot == 13 || slot == 15 || slot == 17 || slot == 18;
    if (k == kSurf) return slot == 5 || slot == 8 || slot == 10 || slot == 11 || slot == 12;
    if (k == kQuery) return slot == 4 || slot == 5;
    return (k == kVS || k == kPS || k == kDecl) && slot == 4;
}
inline void __cdecl Before(DWORD op, IUnknown* o) {
    NoteCall(op);
    static bool looking = false;
    if (looking || !OnMain()) return;
    const DWORD slot = (op - 256) & 31, kind = (op - 256) >> 5;
    if (slot == 2) {   // Release: only the last one counts. (The device keeps what is bound alive, but a bind that is still on the list does not.)
        const bool busy = (g_mode & kModeOn) && g_rd.v != g_w;
        if (!busy && kind != kBlock && kind != kDecl) return;
        looking = true;
        const bool last = o->AddRef() == 2;
        o->Release();
        looking = false;
        if (!last) return;
        if (kind == kBlock) g_blocks.erase(o);
        if (kind == kDecl) g_declFvf.erase(o);
        if (busy) Drain(op);
        return;
    }
    if (!Harmless(static_cast<Kind>(kind), static_cast<int>(slot))) Direct(op);
}

// What stands in the tables: a jump through a pointer of ours. It leads straight to the method while the list is off, and through a hook of ours, or
// through Before, while it is on. The jumps are put in when the first object of a kind is made, below the hooks of our other plugins, so that a hook of
// theirs always sees the game's call on the game's thread; that order could not be made any more when the player switches the setting on in the running game.
constexpr int kStubs = 512;
struct Stub {
    BYTE code[32];
};
alignas(4096) inline Stub g_stubs[kStubs];
struct Way {
    void *to, *off, *on;
};
inline Way g_ways[kStubs];
inline int g_stubCount = 0;

inline void Arm(bool on) {
    if (on == g_armed) return;
    if (on) {   // what happened to them since: nobody looked
        for (auto& b : g_blocks) b.second.known = false;
        g_declFvf.clear();
    }
    g_armed = on;
    Gates(on);
    for (int i = 0; i < g_stubCount; ++i) g_ways[i].to = on ? g_ways[i].on : g_ways[i].off;
}

// The first object of a kind (all objects of a kind share one table).
inline void Watch(Kind k, void* obj, int slots) {
    static void** done[kKinds * 4];
    static int n = 0;
    if (!g_ready || !obj) return;
    void** t = *static_cast<void***>(obj);
    for (int i = 0; i < n; ++i)
        if (done[i] == t) return;
    if (n == kKinds * 4 || g_stubCount + slots > kStubs) return;
    done[n++] = t;
    static const bool ready = [] {
        DWORD old;
        return VirtualProtect(g_stubs, sizeof(g_stubs), PAGE_EXECUTE_READWRITE, &old) != 0;
    }();
    if (!ready) return;
    const int first = g_stubCount;
    static_assert(kKinds < 32);
    BYTE at[32];
    for (int s = 1; s < slots; ++s) {
        at[s] = 0;
        void* hook = TimedHook(k, s);
        if (hook && g_orig[k][s] && g_orig[k][s] != t[s]) {
            ds2::log().Write("d3dthread: a second table of kind %lu with another method in slot %d: its calls wait", static_cast<unsigned long>(k), s);
            hook = nullptr;
        } else if (hook) {
            g_orig[k][s] = t[s];
        } else if (!g_probe && Harmless(k, s)) {
            continue;
        }
        Way& w = g_ways[g_stubCount];
        BYTE* c = g_stubs[g_stubCount++].code;   // jmp [w.to]; then: push this; push op; call Before; add esp, 8; jmp method (a COM method takes its arguments on the stack)
        BYTE* d = c + 8;
        const DWORD op = ObjOp(k, s), to = reinterpret_cast<DWORD>(&w.to);
        auto rel = [&](int i, const void* target) { *reinterpret_cast<DWORD*>(d + i + 1) = reinterpret_cast<DWORD>(target) - reinterpret_cast<DWORD>(d + i + 5); };
        c[0] = 0xFF, c[1] = 0x25, std::memcpy(c + 2, &to, 4);
        d[0] = 0xFF, d[1] = 0x74, d[2] = 0x24, d[3] = 0x04;
        d[4] = 0x68, std::memcpy(d + 5, &op, 4);
        d[9] = 0xE8, rel(9, reinterpret_cast<const void*>(&Before));
        d[14] = 0x83, d[15] = 0xC4, d[16] = 0x08;
        d[17] = 0xE9, rel(17, t[s]);
        w.off = t[s], w.on = hook ? hook : d;
        w.to = g_armed ? w.on : w.off;
        at[s] = 1;
    }
    FlushInstructionCache(GetCurrentProcess(), g_stubs, sizeof(g_stubs));
    for (int s = 1, i = first; s < slots; ++s)
        if (at[s]) PutSlot(&t[s], g_stubs[i++].code);
}

inline void WatchLevel(IDirect3DTexture9* t) {   // the class of a texture's surfaces
    static bool done = false;
    IDirect3DSurface9* s = nullptr;
    if (done || !g_ready || FAILED(t->GetSurfaceLevel(0, &s)) || !s) return;
    done = true;
    Watch(kSurf, s, 17);
    s->Release();
}

inline DWORD Processors() {   // those this process may use
    DWORD_PTR mine = 0, all = 0;
    DWORD n = 0;
    if (!GetProcessAffinityMask(GetCurrentProcess(), &mine, &all)) return kMinProcessors;
    for (; mine; mine &= mine - 1) ++n;
    return n;
}
// The setting ([Display] DeviceThread): 1 = taken (the switch itself waits for the end of a Present), 2 = it cannot work on this PC.
inline int Want(bool on) {
    if (on && Processors() < kMinProcessors) {
        ds2::log().Write("d3dthread: DeviceThread has no effect: %lu logical processors, it needs %lu", Processors(), kMinProcessors);
        g_want = 0;
        return 2;
    }
    g_want = on;
    return 1;
}
// A new flip-model device.
inline void Init(IDirect3DDevice9Ex* real) {
    char v[16];
    g_ready = Processors() >= kMinProcessors;
    g_check = GetEnvironmentVariableA("DS2_D3DTHREAD_CHECK", v, sizeof(v)) > 0 && atoi(v) != 0;
    g_staleOn = GetEnvironmentVariableA("DS2_D3DTHREAD_STALE", v, sizeof(v)) > 0 && atoi(v) != 0;
    if (GetEnvironmentVariableA("DS2_D3DTHREAD_SPIN", v, sizeof(v)) > 0) g_spin = _strtoui64(v, nullptr, 10);
    g_real = real;
    g_main = ThisThread();
    g_probe = GetEnvironmentVariableA("DS2_D3DTHREAD_PROBE", nullptr, 0) != 0;
    if (g_probe) ds2::log().Write("d3dthread probe: ready"), g_ready = true;
    if (g_probe || (g_want && g_ready)) Arm(true);
}
// Since the last call. (Asked from another thread than the one that counts, so nothing is set back to 0 here: a lost reset once doubled the numbers.)
inline void LogStats() {
    static Stats before;
    static unsigned long long workBefore;
    const Stats now = g_st;
    const unsigned long long work = g_workCycles, workCycles = work - workBefore;
    Stats d = now;
    d.commands -= before.commands, d.waits -= before.waits, d.waited -= before.waited, d.roomWaits -= before.roomWaits, d.uploads -= before.uploads;
    d.uploadBytes -= before.uploadBytes, d.directLocks -= before.directLocks, d.refills -= before.refills, d.wakes -= before.wakes, d.sleeps -= before.sleeps, d.frames -= before.frames;
    for (int i = 0; i < 640; ++i) d.waitOf[i] -= before.waitOf[i];
    before = now, workBefore = work;
    const double n = d.frames ? static_cast<double>(d.frames) : 1.0;
    ds2::log().Write("d3dthread: %.0f frames: a frame has %.0f calls on the list, %.1f waits (%.0f cycles), %.2f waits for room, %.0f uploads (%.0f KB), %.2f direct locks, "
                     "%.3f refills, %.2f wake-ups, %.2f sleeps; the second thread works %.0f cycles",
                     n, d.commands / n, d.waits / n, d.waited / n, d.roomWaits / n, d.uploads / n, d.uploadBytes / n / 1024, d.directLocks / n, d.refills / n,
                     d.wakes / n, d.sleeps / n, workCycles / n);
    if (g_staleOn) {
        char b[256];
        int at = 0;
        for (int i = 0; i < 16; ++i) at += sprintf_s(b + at, sizeof(b) - at, " %lu", g_near[i]);
        ds2::log().Write("d3dthread stale: %lu of %lu uploads were copied before all of their data was there; copied 2^6, 2^7 ... cycles after the game's Unlock:%s", g_stale, g_staleTests, b);
    }
    for (int k = 0; k < 14; ++k) {
        int best = 0;
        for (int i = 1; i < 640; ++i)
            if (d.waitOf[i] > d.waitOf[best]) best = i;
        if (!d.waitOf[best]) break;
        ds2::log().Write("d3dthread:   waited for call %d (object %d, method %d): %.2f a frame", best, best >= 256 ? (best - 256) / 32 : -1, best >= 256 ? (best - 256) % 32 : best, d.waitOf[best] / n);
        d.waitOf[best] = 0;
    }
}
// After every Present, on the thread that presents.
inline void Switch() {
    ++g_st.frames;
    const bool on = (g_mode & kModeOn) != 0;
    if (on == (g_want != 0) || g_mode & kModeBlock || g_heldCount || !g_ready || !g_real) return;
    if (on) {
        Drain(638);
        g_mode &= ~kModeOn;
        if (!g_probe) Arm(false);
        ds2::log().Write("d3dthread: off, the main thread makes the Direct3D calls");
        return;
    }
    g_main = ThisThread();
    if (!g_thread) {
        g_ring = static_cast<BYTE*>(VirtualAlloc(nullptr, kRing + kMaxCmd, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE));
        g_arena = static_cast<BYTE*>(VirtualAlloc(nullptr, kArena + kMaxCmd, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE));
        g_wake = CreateEventA(nullptr, FALSE, FALSE, nullptr);
        g_done = CreateEventA(nullptr, FALSE, FALSE, nullptr);
        WORD cw;
        __asm fnstcw cw
        g_fpu = cw;   // the runtime computes with the caller's precision (the game asks for D3DCREATE_FPU_PRESERVE)
        g_mxcsr = GetCsr() & ~0x3Fu;
        if (g_ring && g_arena && g_wake && g_done) g_thread = CreateThread(nullptr, 0, Worker, nullptr, 0, nullptr);
        if (!g_thread) {
            ds2::log().Write("SKIP d3dthread: no memory or no thread");
            g_want = 0;
            return;
        }
        SetThreadPriority(g_thread, GetThreadPriority(GetCurrentThread()));
    }
    static int said = 0;
    if (++said <= 40) ds2::log().Write("d3dthread: on, a second thread makes the Direct3D calls");
    Arm(true);
    Refill();
    g_mode |= kModeOn;
}
// Present: another program's overlay hooks PresentEx and draws in it with buffers and state blocks of its own, straight on the device. Those calls must not get
// onto our list. (It puts every state back before it returns, or the game itself would draw wrong without the list, too: the copy of the state stays valid.)
inline bool g_paused = false;
inline void PresentBegin() {
    if (!(g_mode & kModeOn) || !OnMain()) return;
    Drain(kPresent);
    if (!(g_mode & kModeOn)) return;
    g_mode &= ~kModeOn;
    g_paused = true;
}
inline void PresentEnd() {
    if (!g_paused || !OnMain()) return;   // (Stop: a reset in between, from a window message)
    g_paused = false;
    g_mode |= kModeOn;
}
inline void Stop() {   // the device goes away or is reset
    g_paused = false;
    if (g_thread)
        ds2::log().Write("d3dthread: %s when the device goes away or is reset; so far %.0f frames, %.0f calls on the list, %d locks open", g_want ? "on" : "off",
                         static_cast<double>(g_st.frames), static_cast<double>(g_st.commands), g_heldCount);
    if (!(g_mode & kModeOn)) return;
    Drain(638);
    g_mode &= ~kModeOn;
}
inline void ProbeAsk(const char* file) {
    strncpy_s(g_probeFile, file, _TRUNCATE);
    InterlockedExchange(&g_probeAsked, 1);
}

struct ProbeHeader {
    char magic[8];
    unsigned long long tsc0, tsc1, qpc0, qpc1, qpf;
    double probeCost, noteCost;   // cycles a timed call adds in all, cycles that lie inside its dt
    DWORD events, frames;
};
// After every Present.
inline void ProbeFrame() {
    static ProbeHeader h;
    if (g_ev) {
        if (--g_probeLeft > 0 && g_evCount < kProbeEvents) return;
        LARGE_INTEGER q;
        QueryPerformanceCounter(&q);
        h.tsc1 = __rdtsc(), h.qpc1 = q.QuadPart;
        h.events = g_evCount, h.frames = kProbeFrames - g_probeLeft;
        const DWORD n = g_evCount;
        if (n + 20000 < kProbeEvents) {   // what the probe itself costs
            const unsigned long long t0 = __rdtsc();
            for (int i = 0; i < 20000; ++i) Probe p(0);
            h.probeCost = static_cast<double>(__rdtsc() - t0) / 20000;
            double in = 0;
            for (int i = 0; i < 20000; ++i) in += g_ev[n + i].dt;
            h.noteCost = in / 20000;
        }
        Event* ev = g_ev;
        g_ev = nullptr;
        FILE* f = nullptr;
        if (!fopen_s(&f, g_probeFile, "wb") && f) {
            fwrite(&h, sizeof(h), 1, f);
            fwrite(ev, sizeof(Event), h.events, f);
            fclose(f);
        }
        VirtualFree(ev, 0, MEM_RELEASE);
        ds2::log().Write("d3dthread probe: %lu calls of %lu frames written to %s", static_cast<unsigned long>(h.events), static_cast<unsigned long>(h.frames), g_probeFile);
        return;
    }
    if (!g_probeAsked || !g_probe) return;
    InterlockedExchange(&g_probeAsked, 0);
    auto* ev = static_cast<Event*>(VirtualAlloc(nullptr, sizeof(Event) * static_cast<SIZE_T>(kProbeEvents), MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE));
    if (!ev) {
        ds2::log().Write("d3dthread probe: no memory for a capture");
        return;
    }
    std::memset(ev, 0, sizeof(Event) * static_cast<SIZE_T>(kProbeEvents));   // (no page faults while it runs)
    std::memcpy(h.magic, "D3DTHR1", 8);
    LARGE_INTEGER q, qf;
    QueryPerformanceCounter(&q);
    QueryPerformanceFrequency(&qf);
    h.tsc0 = __rdtsc(), h.qpc0 = q.QuadPart, h.qpf = qf.QuadPart;
    g_probeTid = ThisThread();
    g_evCount = 0, g_probeDepth = 0, g_probeLeft = kProbeFrames;
    g_ev = ev;
}

}  // namespace ds2::d3dhub::flip::thr
