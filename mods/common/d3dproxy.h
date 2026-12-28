// A forwarding wrapper around a Direct3D 9Ex device, for the hub's flip model (d3dflip.h).
//
// Why a wrapper: the runtime rewrites entries of its own device method table in the first moments of a device's life (the hooks installed
// right after CreateDeviceEx were gone at the first Present; the world load of the game runs in that window, and every
// CreateTexture(D3DPOOL_MANAGED) that reached the Ex runtime unhooked failed). The game and the plugins get this object instead: its table is
// an ordinary C++ vtable that nothing rewrites, so vtable hooks on it (ours, the other plugins', the harness') stay. Every method forwards
// to the real device; resources it creates are the real ones.
#pragma once
#include "patch.h"
#include "framelimit.h"
#include "d3dthread.h"
#include <d3d9.h>
#include <cstdlib>

namespace ds2::d3dhub::flip {

class ProxyDevice final : public IDirect3DDevice9Ex {
public:
    explicit ProxyDevice(IDirect3DDevice9Ex* real) : m_dev(real) {
        IDirect3DDevice9Ex* self = this;
        const auto at = [self](const volatile void* field) { return static_cast<BYTE>(reinterpret_cast<ULONG_PTR>(field) - reinterpret_cast<ULONG_PTR>(self)); };
        static_assert(sizeof(ProxyDevice) < 128);
        thr::SetGates(self, at(&m_dev), at(&m_rendered));
    }
    IDirect3DDevice9Ex* Real() const { return m_dev; }

    // IUnknown
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** out) override {
        if (!out) return E_POINTER;
        if (riid == __uuidof(IUnknown) || riid == __uuidof(IDirect3DDevice9) || riid == __uuidof(IDirect3DDevice9Ex)) {
            *out = static_cast<IDirect3DDevice9Ex*>(this);
            AddRef();
            return S_OK;
        }
        return m_dev->QueryInterface(riid, out);
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return static_cast<ULONG>(InterlockedIncrement(&m_ref)); }
    ULONG STDMETHODCALLTYPE Release() override {
        const LONG n = InterlockedDecrement(&m_ref);
        if (n == 0) {
            thr::Stop();
            if (thr::g_real == m_dev) thr::g_real = nullptr;
            DropClean();
            m_dev->Release();
            delete this;
        }
        return static_cast<ULONG>(n);
    }

// A call that needs the device as it is now: with [Display] DeviceThread=1 (d3dthread.h) the list of calls is worked off first.
#define DS2_FWD(RET, NAME, PARAMS, ARGS)                  \
    RET STDMETHODCALLTYPE NAME PARAMS override {          \
        if (thr::g_mode) thr::Direct(thr::k##NAME);       \
        thr::Probe probe(thr::k##NAME);                   \
        return m_dev->NAME ARGS;                          \
    }
// A call for the list. NOTE keeps the copy of the state, OK says whether the copy can hold it (else the call waits); REC names what the second thread does.
#define DS2_REC(NAME, PARAMS, OK, NOTE, REC, PROBE, ARGS) \
    HRESULT STDMETHODCALLTYPE NAME PARAMS override {      \
        if (thr::g_mode && thr::OnMain()) {               \
            if (OK) {                                     \
                NOTE;                                     \
                if (thr::g_mode == thr::kModeOn) {        \
                    REC;                                  \
                    return D3D_OK;                        \
                }                                         \
            } else {                                      \
                thr::Direct(thr::k##NAME);                \
                thr::g_blkOdd = true;                     \
            }                                             \
        }                                                 \
        thr::Probe PROBE;                                 \
        return m_dev->NAME ARGS;                          \
    }
// The same for calls that draw: Present must know that there is something new.
#define DS2_DRAW(NAME, PARAMS, OK, NOTE, REC, PROBE, ARGS) \
    HRESULT STDMETHODCALLTYPE NAME PARAMS override {      \
        m_rendered = 1;                                   \
        if (thr::g_mode && thr::OnMain()) {               \
            if (OK) {                                     \
                NOTE;                                     \
                if (thr::g_mode == thr::kModeOn) {        \
                    REC;                                  \
                    return D3D_OK;                        \
                }                                         \
            } else {                                      \
                thr::Direct(thr::k##NAME);                \
                thr::g_blkOdd = true;                     \
            }                                             \
        }                                                 \
        thr::Probe PROBE;                                 \
        return m_dev->NAME ARGS;                          \
    }
#define DS2_ON_LIST (thr::g_mode == thr::kModeOn && thr::OnMain())
#ifndef DS2_P
#define DS2_P(...) __VA_ARGS__
#endif
    // IDirect3DDevice9
    DS2_FWD(HRESULT, TestCooperativeLevel, (), ())
    DS2_FWD(UINT, GetAvailableTextureMem, (), ())
    DS2_FWD(HRESULT, EvictManagedResources, (), ())
    DS2_FWD(HRESULT, GetDirect3D, (IDirect3D9** a), (a))
    DS2_FWD(HRESULT, GetDeviceCaps, (D3DCAPS9* a), (a))
    DS2_FWD(HRESULT, GetDisplayMode, (UINT a, D3DDISPLAYMODE* b), (a, b))
    DS2_FWD(HRESULT, GetCreationParameters, (D3DDEVICE_CREATION_PARAMETERS* a), (a))
    DS2_FWD(HRESULT, SetCursorProperties, (UINT a, UINT b, IDirect3DSurface9* c), (a, b, c))
    DS2_FWD(void, SetCursorPosition, (int a, int b, DWORD c), (a, b, c))
    DS2_FWD(BOOL, ShowCursor, (BOOL a), (a))
    DS2_FWD(HRESULT, CreateAdditionalSwapChain, (D3DPRESENT_PARAMETERS* a, IDirect3DSwapChain9** b), (a, b))
    DS2_FWD(HRESULT, GetSwapChain, (UINT a, IDirect3DSwapChain9** b), (a, b))
    DS2_FWD(UINT, GetNumberOfSwapChains, (), ())
    HRESULT STDMETHODCALLTYPE Reset(D3DPRESENT_PARAMETERS* a) override {
        thr::Stop();   // (the next Present starts it again)
        DropClean();
        return m_dev->Reset(a);
    }
    // The test harness (ds2dev) learns which Presents never reach the screen (idle ones, and the skipped ones below): its picture log counts only what is shown.
    static void NotShown() {
        static const auto fn = [] {
            HMODULE m = GetModuleHandleA("ds2dev.asi");
            return m ? reinterpret_cast<void(__cdecl*)()>(GetProcAddress(m, "DS2DevPresentNotShown")) : nullptr;
        }();
        if (fn) fn();
    }
    // Present of a flip-model device. The flip queue takes about two frames per refresh at most, so PresentEx with D3DPRESENT_DONOTWAIT, and when the queue is full:
    // - the game is much faster than the screen (a frame took under 70% of a refresh): the frame is not shown and the game goes straight on, as in exclusive
    //   fullscreen when the screen cannot show every frame. Waiting here instead ties the game to the queue (60 Hz: 91-107 frames per second, 1% low 31,
    //   against 416 and 271 with the skip; exclusive 412). The back buffer of a skipped frame is simply drawn over.
    // - much faster than the screen, too: one frame per refresh is sent, the last one that is still in time by a schedule at the screen's rate (DS2_FLIP_PACE: the
    //   schedule's step in percent of a refresh, 0 = every frame is sent). A frame sent takes a back buffer until the screen has moved on, and when the
    //   graphics card is the limit nothing says "queue full": the driver waits for a free buffer and the game with it, seven frames of 5 ms and one of 16,
    //   20 times a second (RTX 4070, 4K, 60 Hz: 160 frames per second, 1% low 60; with the schedule 198 and 125-160; docs/analysis/fps-profiling.md).
    // - no frame limit, or one well above the screen's rate (LimitAboveScreen): the two rules above hold for every frame that is faster than the screen, and the
    //   game never waits for it. With the 70% rule alone (found on NVIDIA, whose queue takes two frames per refresh) a Radeon at 165 Hz, whose queue takes
    //   one, held every game that could do 165 to 236 frames per second at 165.
    // - otherwise (MaxFps=refresh, a slow scene) a skip would cost a whole refresh: a wait for the vertical blank up to kWaitMs, then one blocking Present
    //   (60 Hz, MaxFps=refresh: 7.8 ms to the screen with the wait, 14 ms with skips; Broken World's displayed 1% low 44 with skips).
    // Overlays (Steam, Discord, RivaTuner, ReShade) hook the system's PresentEx and draw on the back buffer inside every call, also inside one that answers
    // "queue full". The same frame sent again then had them twice, and what they lay over the game (Steam's dark layer while it is open) made it flicker (R72).
    // With such a hook there the picture is kept before the first call and put back after each refused one (Overlaid, Send; DS2_FLIP_OVERLAY=0/1 for tests).
    // DS2_FLIP_PRESENT (tests): 0 = the device's blocking Present, 1 = always wait, 2 = FORCEIMMEDIATE blocking, 3 = FORCEIMMEDIATE + DONOTWAIT, 4 = always skip, 5 = the above.
    // DS2_FLIP_QUEUE=1 (tests): the queue takes one frame per refresh, on any card. DS2_FLIP_FREE=0 (tests): without the rule for no frame limit.
    HRESULT STDMETHODCALLTYPE Present(CONST RECT* a, CONST RECT* b, HWND c, CONST RGNDATA* d) override {
        HRESULT hr;
        thr::PresentBegin();   // (the list is worked off, and until PresentEnd the hooks let everything through: an overlay draws inside PresentEx, on this thread)
        {
            thr::Probe probe(thr::kPresent);
            hr = PresentNow(a, b, c, d);
        }
        thr::PresentEnd();
        if (thr::g_probe) thr::ProbeFrame();
        if (thr::g_ready) thr::Switch();
        return hr;
    }
    HRESULT PresentNow(CONST RECT* a, CONST RECT* b, HWND c, CONST RGNDATA* d) {
        static const int mode = [] {
            char v[8];
            return GetEnvironmentVariableA("DS2_FLIP_PRESENT", v, sizeof(v)) > 0 ? atoi(v) : 5;
        }();
        // A Present after no drawing at all (no draw call, Clear, StretchRect, ColorFill or UpdateSurface since the last one) is not sent. The game relies
        // on the swap effect it asked for (COPY: the back buffer keeps its picture, so a frame with nothing new, such as a movie waiting for its next
        // video frame, is presented again as it was). In the flip chain the next buffer holds the picture from two Presents ago, so such a Present
        // showed an OLDER frame: a movie alternated new and old pictures. The screen already shows the last frame; there is nothing to send.
        // DS2_FLIP_IDLE=0 (tests): send them as before.
        static const bool skipIdle = [] {
            char v[8];
            return !(GetEnvironmentVariableA("DS2_FLIP_IDLE", v, sizeof(v)) > 0 && atoi(v) == 0);
        }();
        const bool idle = m_rendered == 0 && !m_held;   // (a frame held back below is still in the back buffer: the next Present may send it)
        m_rendered = 0;
        if (idle && skipIdle) {
            ++g_presentIdle;
            NotShown();
            return D3D_OK;
        }
        if (mode >= 2 && mode <= 4) {
            HRESULT hr = m_dev->PresentEx(a, b, c, d, (mode <= 3 ? kForceImmediate : 0) | (mode >= 3 ? D3DPRESENT_DONOTWAIT : 0));
            if (hr == D3DERR_WASSTILLDRAWING) {
                ++g_presentSkips;
                NotShown();
                return D3D_OK;
            }
            return hr;
        }
        if (mode == 0) return m_dev->Present(a, b, c, d);
        const DWORD t0 = GetTickCount();
        const bool fast = FasterThanScreen(), free = LimitAboveScreen();
        m_overlaid = Overlaid();
        m_kept = false;
        static const int pace = [] {
            char v[8];
            return GetEnvironmentVariableA("DS2_FLIP_PACE", v, sizeof(v)) > 0 ? atoi(v) : 100;
        }();
        const LONGLONG step = m_freq * pace / (100 * static_cast<LONGLONG>(m_refresh));
        const bool paced = pace > 0 && m_frameTime * m_refresh < (free ? 1.0 : 0.6);   // (just above the refresh rate every frame counts: held-back ones cost 4% of the refreshes)
        if (mode == 5 && (fast || free) && paced && m_now + static_cast<LONGLONG>(m_frameTime * static_cast<double>(m_freq)) < m_due) {   // the next frame will still be in time
            ++g_presentSkips;
            NotShown();
            m_held = true;
            return D3D_OK;
        }
        HRESULT hr = Send(a, b, c, d);
        if (mode == 5 && hr == D3DERR_WASSTILLDRAWING && (fast || free)) {
            ++g_presentSkips;
            NotShown();
            m_held = true;
            return D3D_OK;
        }
        m_held = false;
        // Never more than one refresh ahead: frames that are not held back can be shown a little faster than `step` says (59.94 Hz is reported as 59), and
        // what adds up over an hour of that would keep the picture still for a second as soon as frames are held back again.
        m_due = (paced && m_due + step > m_now && m_due < m_now + step ? m_due : m_now) + step;
        int waits = 0;
        while (hr == D3DERR_WASSTILLDRAWING && GetTickCount() - t0 < kWaitMs) {
            m_dev->WaitForVBlank(0);
            ++waits;
            hr = Send(a, b, c, d);
        }
        g_presentWaits += waits;
        if (hr == D3DERR_WASSTILLDRAWING) {   // the display took nothing for kWaitMs: one blocking Present, as without this code
            ++g_presentFallbacks;
            const DWORD t1 = GetTickCount();
            hr = m_dev->PresentEx(a, b, c, d, 0);
            if (GetTickCount() - t1 > 500) {
                static int slow = 0;
                if (++slow <= 10) ds2::log().Write("flip: the blocking Present after %lu ms of waiting took %lu ms (#%d)", t1 - t0, GetTickCount() - t1, slow);
            }
        }
        return hr;
    }
    HRESULT Send(CONST RECT* a, CONST RECT* b, HWND c, CONST RGNDATA* d) {
        static const bool oneFrameQueue = [] {
            char v[8];
            return GetEnvironmentVariableA("DS2_FLIP_QUEUE", v, sizeof(v)) > 0 && atoi(v) == 1;
        }();
        if (oneFrameQueue) {
            LARGE_INTEGER now;
            QueryPerformanceCounter(&now);
            const LONGLONG beat = now.QuadPart / (m_freq / static_cast<LONGLONG>(m_refresh));   // a made-up vertical blank with a fixed beat
            if (beat == m_sent) return D3DERR_WASSTILLDRAWING;
            m_sent = beat;
        }
        if (m_overlaid && !m_kept) KeepClean();
        const HRESULT hr = m_dev->PresentEx(a, b, c, d, D3DPRESENT_DONOTWAIT);
        if (hr == D3DERR_WASSTILLDRAWING && m_kept) CopyClean(false);
        return hr;
    }
    // Something else runs inside PresentEx: its code starts with a jump (an overlay's hook), or it is not the system's own Direct3D (a wrapper such as
    // ReShade). Looked at in every frame, because overlays come and go while the game runs; whose code it is, is only asked when it changed.
    bool Overlaid() {
        static const int test = [] {
            char v[8];
            return GetEnvironmentVariableA("DS2_FLIP_OVERLAY", v, sizeof(v)) > 0 ? atoi(v) : -1;
        }();
        if (test >= 0) return test != 0;
        const BYTE* code = (*reinterpret_cast<const BYTE* const* const*>(m_dev))[121];   // IDirect3DDevice9Ex::PresentEx
        DWORD start = 0;
        memcpy(&start, code, sizeof(start));
        if (code == m_presentCode && start == m_presentStart) return m_overlaid;
        m_presentCode = code, m_presentStart = start;
        HMODULE owner = nullptr;
        wchar_t file[MAX_PATH] = {}, system[MAX_PATH] = {};
        const bool jump = code[0] == 0xE9 || code[0] == 0xEB || (code[0] == 0xFF && code[1] == 0x25);
        const bool known = GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, reinterpret_cast<const wchar_t*>(code), &owner) &&
                           GetModuleFileNameW(owner, file, MAX_PATH) && GetSystemWindowsDirectoryW(system, MAX_PATH);
        const bool found = jump || !known || _wcsnicmp(file, system, wcslen(system)) != 0;
        if (found && !m_overlaid) {
            static int shown = 0;
            if (++shown <= 5) ds2::log().Write("flip: another program draws inside Present (%s): a frame that has to be sent again gets its clean picture back first", jump ? "a hook" : "a wrapper");
        }
        return found;
    }
    void KeepClean() {
        IDirect3DSurface9* bb = nullptr;
        if (FAILED(m_dev->GetBackBuffer(0, 0, D3DBACKBUFFER_TYPE_MONO, &bb))) return;
        D3DSURFACE_DESC now{}, had{};
        bb->GetDesc(&now);
        bb->Release();
        if (m_clean) m_clean->GetDesc(&had);
        if (!m_clean || had.Width != now.Width || had.Height != now.Height || had.Format != now.Format) {
            DropClean();
            if (FAILED(m_dev->CreateRenderTarget(now.Width, now.Height, now.Format, D3DMULTISAMPLE_NONE, 0, FALSE, &m_clean, nullptr))) m_clean = nullptr;
        }
        m_kept = m_clean && CopyClean(true);
    }
    bool CopyClean(bool keep) {
        IDirect3DSurface9* bb = nullptr;
        if (FAILED(m_dev->GetBackBuffer(0, 0, D3DBACKBUFFER_TYPE_MONO, &bb))) return false;
        const HRESULT hr = keep ? m_dev->StretchRect(bb, nullptr, m_clean, nullptr, D3DTEXF_NONE) : m_dev->StretchRect(m_clean, nullptr, bb, nullptr, D3DTEXF_NONE);
        bb->Release();
        return SUCCEEDED(hr);
    }
    void DropClean() {
        if (m_clean) m_clean->Release();
        m_clean = nullptr;
        m_kept = false;
    }
    IDirect3DSurface9* m_clean = nullptr;   // the picture of the frame being sent, without what an overlay draws
    bool m_overlaid = false, m_kept = false;
    const BYTE* m_presentCode = nullptr;   // PresentEx as Overlaid() saw it last
    DWORD m_presentStart = 0;
    LONGLONG m_sent = 0;   // (DS2_FLIP_QUEUE)
    // True when the time since the last call of Present is under 70% of a refresh. (The refresh rate is read once per 4096 frames.)
    bool FasterThanScreen() {
        LARGE_INTEGER now, freq;
        QueryPerformanceCounter(&now);
        QueryPerformanceFrequency(&freq);
        if ((m_frames++ & 4095) == 0) {
            D3DDISPLAYMODE dm{};
            m_refresh = SUCCEEDED(m_dev->GetDisplayMode(0, &dm)) && dm.RefreshRate ? dm.RefreshRate : 60;
        }
        const double seconds = static_cast<double>(now.QuadPart - m_lastPresent) / freq.QuadPart;
        m_lastPresent = now.QuadPart;
        m_now = now.QuadPart, m_freq = freq.QuadPart;
        m_frameTime += ((seconds < 0.1 ? seconds : 0.1) - m_frameTime) / 8;
        return seconds < 0.7 / m_refresh;
    }
    // The game's own frame limit (framelimit.h) is off or more than a tenth above the screen's rate (59.94 Hz is reported as 59, and MaxFps=refresh is no wish
    // for more). FastTeleport lifts it for a moment, which is harmless here. (Looked up once per 64 frames.)
    bool LimitAboveScreen() {
        static const bool off = [] {
            char v[8];
            return GetEnvironmentVariableA("DS2_FLIP_FREE", v, sizeof(v)) > 0 && atoi(v) == 0;
        }();
        if (off) return false;
        if ((m_frames & 63) == 1) {
            const float limit = ds2::framelimit::Get(ds2::framelimit::App());
            m_free = limit == 0 || limit > static_cast<float>(m_refresh) * 1.1f;
        }
        return m_free;
    }
    bool m_free = false;
    bool m_held = false;   // the last frame drawn was not sent
    // This call of Present and when the next frame is due on the screen, in ticks of the performance counter. Not in seconds: the game's main thread
    // computes with 24 bits, and the time since the PC was switched on in that precision goes in steps of 31 ms after four days (R56).
    LONGLONG m_now = 0, m_due = 0, m_freq = 1;
    double m_frameTime = 0;   // seconds: smoothed time between two calls
    unsigned m_frames = 0, m_refresh = 60;
    LONGLONG m_lastPresent = 0;
    static inline long g_presentWaits = 0, g_presentFallbacks = 0, g_presentSkips = 0, g_presentIdle = 0;
    static constexpr DWORD kForceImmediate = 0x00000100;   // D3DPRESENT_FORCEIMMEDIATE (flip swap effect only)
    static constexpr DWORD kWaitMs = 250;
    HRESULT STDMETHODCALLTYPE GetBackBuffer(UINT a, UINT b, D3DBACKBUFFER_TYPE c, IDirect3DSurface9** d) override {
        if (thr::g_mode) thr::Direct(thr::kGetBackBuffer);
        thr::Probe probe(thr::kGetBackBuffer);
        const HRESULT hr = m_dev->GetBackBuffer(a, b, c, d);
        if (SUCCEEDED(hr) && d) thr::Watch(thr::kSurf, *d, 17);
        return hr;
    }
    DS2_FWD(HRESULT, GetRasterStatus, (UINT a, D3DRASTER_STATUS* b), (a, b))
    DS2_FWD(HRESULT, SetDialogBoxMode, (BOOL a), (a))
    DS2_FWD(void, SetGammaRamp, (UINT a, DWORD b, CONST D3DGAMMARAMP* c), (a, b, c))
    DS2_FWD(void, GetGammaRamp, (UINT a, D3DGAMMARAMP* b), (a, b))
    HRESULT STDMETHODCALLTYPE CreateTexture(UINT a, UINT b, UINT c, DWORD d, D3DFORMAT e, D3DPOOL f, IDirect3DTexture9** g, HANDLE* h) override {
        if (thr::g_mode) thr::Direct(thr::kCreateTexture);
        thr::Probe probe(thr::kCreateTexture);
        const HRESULT hr = m_dev->CreateTexture(a, b, c, d, e, f, g, h);
        if (SUCCEEDED(hr) && g) {
            thr::Watch(thr::kTex, *g, 22);
            thr::WatchLevel(*g);
        }
        return hr;
    }
    HRESULT STDMETHODCALLTYPE CreateVolumeTexture(UINT a, UINT b, UINT c, UINT d, DWORD e, D3DFORMAT f, D3DPOOL g, IDirect3DVolumeTexture9** h, HANDLE* i) override {
        if (thr::g_mode) thr::Direct(thr::kCreateVolumeTexture);
        thr::Probe probe(thr::kCreateVolumeTexture);
        const HRESULT hr = m_dev->CreateVolumeTexture(a, b, c, d, e, f, g, h, i);
        if (SUCCEEDED(hr) && h) thr::Watch(thr::kCube, *h, 22);   // the same methods in the same places as a cube texture: its locks wait for the list
        return hr;
    }
    HRESULT STDMETHODCALLTYPE CreateCubeTexture(UINT a, UINT b, DWORD c, D3DFORMAT d, D3DPOOL e, IDirect3DCubeTexture9** f, HANDLE* g) override {
        if (thr::g_mode) thr::Direct(thr::kCreateCubeTexture);
        thr::Probe probe(thr::kCreateCubeTexture);
        const HRESULT hr = m_dev->CreateCubeTexture(a, b, c, d, e, f, g);
        if (SUCCEEDED(hr) && f) thr::Watch(thr::kCube, *f, 22);
        return hr;
    }
    HRESULT STDMETHODCALLTYPE CreateVertexBuffer(UINT a, DWORD b, DWORD c, D3DPOOL d, IDirect3DVertexBuffer9** e, HANDLE* f) override {
        if (thr::g_mode) thr::Direct(thr::kCreateVertexBuffer);
        thr::Probe probe(thr::kCreateVertexBuffer);
        const HRESULT hr = m_dev->CreateVertexBuffer(a, b, c, d, e, f);
        if (SUCCEEDED(hr) && e) thr::Watch(thr::kVB, *e, 14);
        return hr;
    }
    HRESULT STDMETHODCALLTYPE CreateIndexBuffer(UINT a, DWORD b, D3DFORMAT c, D3DPOOL d, IDirect3DIndexBuffer9** e, HANDLE* f) override {
        if (thr::g_mode) thr::Direct(thr::kCreateIndexBuffer);
        thr::Probe probe(thr::kCreateIndexBuffer);
        const HRESULT hr = m_dev->CreateIndexBuffer(a, b, c, d, e, f);
        if (SUCCEEDED(hr) && e) thr::Watch(thr::kIB, *e, 14);
        return hr;
    }
    HRESULT STDMETHODCALLTYPE CreateRenderTarget(UINT a, UINT b, D3DFORMAT c, D3DMULTISAMPLE_TYPE d, DWORD e, BOOL f, IDirect3DSurface9** g, HANDLE* h) override {
        if (thr::g_mode) thr::Direct(thr::kCreateRenderTarget);
        thr::Probe probe(thr::kCreateRenderTarget);
        const HRESULT hr = m_dev->CreateRenderTarget(a, b, c, d, e, f, g, h);
        if (SUCCEEDED(hr) && g) thr::Watch(thr::kSurf, *g, 17);
        return hr;
    }
    HRESULT STDMETHODCALLTYPE CreateDepthStencilSurface(UINT a, UINT b, D3DFORMAT c, D3DMULTISAMPLE_TYPE d, DWORD e, BOOL f, IDirect3DSurface9** g, HANDLE* h) override {
        if (thr::g_mode) thr::Direct(thr::kCreateDepthStencilSurface);
        thr::Probe probe(thr::kCreateDepthStencilSurface);
        const HRESULT hr = m_dev->CreateDepthStencilSurface(a, b, c, d, e, f, g, h);
        if (SUCCEEDED(hr) && g) thr::Watch(thr::kSurf, *g, 17);
        return hr;
    }
    HRESULT STDMETHODCALLTYPE UpdateSurface(IDirect3DSurface9* a, CONST RECT* b, IDirect3DSurface9* c, CONST POINT* d) override {
        if (thr::g_mode) thr::Direct(thr::kUpdateSurface);
        thr::Probe probe(thr::kUpdateSurface);
        m_rendered = 1;
        return m_dev->UpdateSurface(a, b, c, d);
    }
    DS2_FWD(HRESULT, UpdateTexture, (IDirect3DBaseTexture9* a, IDirect3DBaseTexture9* b), (a, b))
    DS2_FWD(HRESULT, GetRenderTargetData, (IDirect3DSurface9* a, IDirect3DSurface9* b), (a, b))
    DS2_FWD(HRESULT, GetFrontBufferData, (UINT a, IDirect3DSurface9* b), (a, b))
    DS2_DRAW(StretchRect, DS2_P((IDirect3DSurface9* a, CONST RECT* b, IDirect3DSurface9* c, CONST RECT* e, D3DTEXTUREFILTERTYPE f)), DS2_P(true), DS2_P(), DS2_P(const RECT from = b ? *b : RECT{}, to = e ? *e : RECT{}; const bool hasFrom = b != nullptr, hasTo = e != nullptr; thr::Rec([=](IDirect3DDevice9Ex* d) { d->StretchRect(a, hasFrom ? &from : nullptr, c, hasTo ? &to : nullptr, f); }); thr::Publish()), probe(thr::kStretchRect), (a, b, c, e, f))
    DS2_DRAW(ColorFill, DS2_P((IDirect3DSurface9* a, CONST RECT* b, D3DCOLOR c)), DS2_P(true), DS2_P(), DS2_P(const RECT r = b ? *b : RECT{}; const bool has = b != nullptr; thr::Rec([=](IDirect3DDevice9Ex* d) { d->ColorFill(a, has ? &r : nullptr, c); }); thr::Publish()), probe(thr::kColorFill), (a, b, c))
    HRESULT STDMETHODCALLTYPE CreateOffscreenPlainSurface(UINT a, UINT b, D3DFORMAT c, D3DPOOL d, IDirect3DSurface9** e, HANDLE* f) override {
        if (thr::g_mode) thr::Direct(thr::kCreateOffscreenPlainSurface);
        thr::Probe probe(thr::kCreateOffscreenPlainSurface);
        const HRESULT hr = m_dev->CreateOffscreenPlainSurface(a, b, c, d, e, f);
        if (SUCCEEDED(hr) && e) thr::Watch(thr::kSurf, *e, 17);
        return hr;
    }
    DS2_REC(SetRenderTarget, DS2_P((DWORD a, IDirect3DSurface9* b)), DS2_P(a < 4 && (a || b)), DS2_P(thr::NoteTarget(a, b)), DS2_P(thr::Rec([=](IDirect3DDevice9Ex* d) { d->SetRenderTarget(a, b); })), probe(thr::kSetRenderTarget), (a, b))
    HRESULT STDMETHODCALLTYPE GetRenderTarget(DWORD a, IDirect3DSurface9** b) override {
        if (DS2_ON_LIST && a < 4 && thr::g_sh.rt[a]) return thr::AnswerRef("GetRenderTarget", a, thr::g_sh.rt[a], b, [=](IDirect3DSurface9** r) { return m_dev->GetRenderTarget(a, r); });
        if (thr::g_mode) thr::Direct(thr::kGetRenderTarget);
        thr::Probe probe(thr::kGetRenderTarget);
        return m_dev->GetRenderTarget(a, b);
    }
    DS2_REC(SetDepthStencilSurface, DS2_P((IDirect3DSurface9* a)), DS2_P(true), DS2_P(thr::g_sh.ds = a), DS2_P(thr::Rec([=](IDirect3DDevice9Ex* d) { d->SetDepthStencilSurface(a); })), probe(thr::kSetDepthStencilSurface), (a))
    HRESULT STDMETHODCALLTYPE GetDepthStencilSurface(IDirect3DSurface9** a) override {   // (none set: an error, which the device gives)
        if (DS2_ON_LIST && thr::g_sh.ds) return thr::AnswerRef("GetDepthStencilSurface", 0, thr::g_sh.ds, a, [=](IDirect3DSurface9** r) { return m_dev->GetDepthStencilSurface(r); });
        if (thr::g_mode) thr::Direct(thr::kGetDepthStencilSurface);
        thr::Probe probe(thr::kGetDepthStencilSurface);
        return m_dev->GetDepthStencilSurface(a);
    }
    DS2_REC(BeginScene, DS2_P(()), DS2_P(true), DS2_P(), DS2_P(thr::Rec([=](IDirect3DDevice9Ex* d) { d->BeginScene(); })), probe(thr::kBeginScene), ())
    DS2_REC(EndScene, DS2_P(()), DS2_P(true), DS2_P(), DS2_P(thr::Rec([=](IDirect3DDevice9Ex* d) { d->EndScene(); }); thr::Publish()), probe(thr::kEndScene), ())
    DS2_DRAW(Clear, DS2_P((DWORD a, CONST D3DRECT* b, DWORD c, D3DCOLOR e, float f, DWORD g)), DS2_P(a < 256), DS2_P(), DS2_P(thr::Rec([=](IDirect3DDevice9Ex* d, const void* r) { d->Clear(a, a ? static_cast<const D3DRECT*>(r) : nullptr, c, e, f, g); }, b, b ? a * sizeof(D3DRECT) : 0); thr::Publish()), probe(thr::kClear), (a, b, c, e, f, g))
    DS2_REC(SetTransform, DS2_P((D3DTRANSFORMSTATETYPE a, CONST D3DMATRIX* b)), DS2_P(thr::Matrix(a) >= 0 && b), DS2_P(thr::Note(thr::g_sh.mat[thr::Matrix(a)], *b)), DS2_P(const D3DMATRIX& now = thr::g_sh.mat[thr::Matrix(a)]; thr::Rec([a](IDirect3DDevice9Ex* d, const void* m) { d->SetTransform(a, static_cast<const D3DMATRIX*>(m)); }, &now, sizeof(now))), probe(thr::kSetTransform), (a, b))
    HRESULT STDMETHODCALLTYPE GetTransform(D3DTRANSFORMSTATETYPE a, D3DMATRIX* b) override {
        if (DS2_ON_LIST && thr::Matrix(a) >= 0) return thr::Answer("GetTransform", a, thr::g_sh.mat[thr::Matrix(a)], b, [=](D3DMATRIX* r) { return m_dev->GetTransform(a, r); });
        if (thr::g_mode) thr::Direct(thr::kGetTransform);
        thr::Probe probe(thr::kGetTransform);
        return m_dev->GetTransform(a, b);
    }
    // The product is made here (GetTransform wants it), so the second thread sets it.
    HRESULT STDMETHODCALLTYPE MultiplyTransform(D3DTRANSFORMSTATETYPE a, CONST D3DMATRIX* b) override {
        if (thr::g_mode && thr::OnMain()) {
            const int i = thr::Matrix(a);
            if (thr::g_mode == thr::kModeOn && i >= 0 && b) {
                D3DMATRIX& now = thr::g_sh.mat[i];
                now = thr::Product(*b, now);
                if (thr::g_check) {
                    thr::Drain(639);
                    m_dev->MultiplyTransform(a, b);
                    D3DMATRIX r;
                    m_dev->GetTransform(a, &r);
                    if (std::memcmp(&r, &now, sizeof(r))) thr::Mismatch("MultiplyTransform", a, &now, &r, sizeof(r));
                }
                thr::Rec([a](IDirect3DDevice9Ex* d, const void* m) { d->SetTransform(a, static_cast<const D3DMATRIX*>(m)); }, &now, sizeof(now));
                return D3D_OK;
            }
            thr::Direct(thr::kMultiplyTransform);
            thr::g_blkOdd = true;
        }
        thr::Probe probe(thr::kMultiplyTransform);
        return m_dev->MultiplyTransform(a, b);
    }
    DS2_REC(SetViewport, DS2_P((CONST D3DVIEWPORT9* a)), DS2_P(a != nullptr), DS2_P(thr::Note(thr::g_sh.vp, *a)), DS2_P(const D3DVIEWPORT9 v = *a; thr::Rec([v](IDirect3DDevice9Ex* d) { d->SetViewport(&v); })), probe(thr::kSetViewport), (a))
    HRESULT STDMETHODCALLTYPE GetViewport(D3DVIEWPORT9* a) override {
        if (DS2_ON_LIST) return thr::Answer("GetViewport", 0, thr::g_sh.vp, a, [=](D3DVIEWPORT9* r) { return m_dev->GetViewport(r); });
        if (thr::g_mode) thr::Direct(thr::kGetViewport);
        thr::Probe probe(thr::kGetViewport);
        return m_dev->GetViewport(a);
    }
    DS2_REC(SetMaterial, DS2_P((CONST D3DMATERIAL9* a)), DS2_P(a != nullptr), DS2_P(thr::Note(thr::g_sh.material, *a)), DS2_P(thr::Rec([](IDirect3DDevice9Ex* d, const void* m) { d->SetMaterial(static_cast<const D3DMATERIAL9*>(m)); }, a, sizeof(*a))), probe(thr::kSetMaterial), (a))
    HRESULT STDMETHODCALLTYPE GetMaterial(D3DMATERIAL9* a) override {
        if (DS2_ON_LIST) return thr::Answer("GetMaterial", 0, thr::g_sh.material, a, [=](D3DMATERIAL9* r) { return m_dev->GetMaterial(r); });
        if (thr::g_mode) thr::Direct(thr::kGetMaterial);
        thr::Probe probe(thr::kGetMaterial);
        return m_dev->GetMaterial(a);
    }
    DS2_REC(SetLight, DS2_P((DWORD a, CONST D3DLIGHT9* b)), DS2_P(b != nullptr), DS2_P(), DS2_P(thr::Rec([a](IDirect3DDevice9Ex* d, const void* l) { d->SetLight(a, static_cast<const D3DLIGHT9*>(l)); }, b, sizeof(*b))), probe(thr::kSetLight), (a, b))
    DS2_FWD(HRESULT, GetLight, (DWORD a, D3DLIGHT9* b), (a, b))
    DS2_REC(LightEnable, DS2_P((DWORD a, BOOL b)), DS2_P(true), DS2_P(), DS2_P(thr::Rec([=](IDirect3DDevice9Ex* d) { d->LightEnable(a, b); })), probe(thr::kLightEnable), (a, b))
    DS2_FWD(HRESULT, GetLightEnable, (DWORD a, BOOL* b), (a, b))
    DS2_REC(SetClipPlane, DS2_P((DWORD a, CONST float* b)), DS2_P(b != nullptr), DS2_P(), DS2_P(thr::Rec([a](IDirect3DDevice9Ex* d, const void* p) { d->SetClipPlane(a, static_cast<const float*>(p)); }, b, 16)), probe(thr::kSetClipPlane), (a, b))
    DS2_FWD(HRESULT, GetClipPlane, (DWORD a, float* b), (a, b))
    DS2_REC(SetRenderState, DS2_P((D3DRENDERSTATETYPE a, DWORD b)), DS2_P(a < 256), DS2_P(thr::Note(thr::g_sh.rs[a], b)), DS2_P(thr::Rec([=](IDirect3DDevice9Ex* d) { d->SetRenderState(a, b); })), probe(thr::kSetRenderState, a, b), (a, b))
    HRESULT STDMETHODCALLTYPE GetRenderState(D3DRENDERSTATETYPE a, DWORD* b) override {
        if (DS2_ON_LIST && a >= 7 && a < 210) return thr::Answer("GetRenderState", a, thr::g_sh.rs[a], b, [=](DWORD* r) { return m_dev->GetRenderState(a, r); });
        if (thr::g_mode) thr::Direct(thr::kGetRenderState);
        thr::Probe probe(thr::kGetRenderState);
        return m_dev->GetRenderState(a, b);
    }
    HRESULT STDMETHODCALLTYPE CreateStateBlock(D3DSTATEBLOCKTYPE a, IDirect3DStateBlock9** b) override {
        if (thr::g_mode) thr::Direct(thr::kCreateStateBlock);
        thr::Probe probe(thr::kCreateStateBlock);
        const HRESULT hr = m_dev->CreateStateBlock(a, b);
        if (SUCCEEDED(hr) && b) {
            thr::Watch(thr::kBlock, *b, 6);
            if (thr::g_ready && thr::OnMain()) thr::BlockMade(*b, a);
        }
        return hr;
    }
    HRESULT STDMETHODCALLTYPE BeginStateBlock() override {
        if (thr::g_mode) thr::Direct(thr::kBeginStateBlock);
        thr::Probe probe(thr::kBeginStateBlock);
        const HRESULT hr = m_dev->BeginStateBlock();
        if (SUCCEEDED(hr) && thr::g_ready && thr::OnMain()) thr::BlockBegin();
        return hr;
    }
    HRESULT STDMETHODCALLTYPE EndStateBlock(IDirect3DStateBlock9** a) override {
        thr::Probe probe(thr::kEndStateBlock);
        const HRESULT hr = m_dev->EndStateBlock(a);
        if (SUCCEEDED(hr) && a) thr::Watch(thr::kBlock, *a, 6);
        if (thr::g_mode & thr::kModeBlock) thr::BlockEnd(SUCCEEDED(hr) && a ? *a : nullptr);
        return hr;
    }
    DS2_FWD(HRESULT, SetClipStatus, (CONST D3DCLIPSTATUS9* a), (a))
    DS2_FWD(HRESULT, GetClipStatus, (D3DCLIPSTATUS9* a), (a))
    HRESULT STDMETHODCALLTYPE GetTexture(DWORD a, IDirect3DBaseTexture9** b) override {
        if (DS2_ON_LIST && thr::Sampler(a) >= 0) return thr::AnswerRef("GetTexture", a, thr::g_sh.tex[thr::Sampler(a)], b, [=](IDirect3DBaseTexture9** r) { return m_dev->GetTexture(a, r); });
        if (thr::g_mode) thr::Direct(thr::kGetTexture);
        thr::Probe probe(thr::kGetTexture);
        return m_dev->GetTexture(a, b);
    }
    DS2_REC(SetTexture, DS2_P((DWORD a, IDirect3DBaseTexture9* b)), DS2_P(thr::Sampler(a) >= 0), DS2_P(thr::Note(thr::g_sh.tex[thr::Sampler(a)], b)), DS2_P(thr::Rec([=](IDirect3DDevice9Ex* d) { d->SetTexture(a, b); })), probe(thr::kSetTexture), (a, b))
    HRESULT STDMETHODCALLTYPE GetTextureStageState(DWORD a, D3DTEXTURESTAGESTATETYPE b, DWORD* c) override {
        if (DS2_ON_LIST && a < 8 && b < 33) return thr::Answer("GetTextureStageState", a * 100 + b, thr::g_sh.tss[a][b], c, [=](DWORD* r) { return m_dev->GetTextureStageState(a, b, r); });
        if (thr::g_mode) thr::Direct(thr::kGetTextureStageState);
        thr::Probe probe(thr::kGetTextureStageState);
        return m_dev->GetTextureStageState(a, b, c);
    }
    DS2_REC(SetTextureStageState, DS2_P((DWORD a, D3DTEXTURESTAGESTATETYPE b, DWORD c)), DS2_P(a < 8 && b < 33), DS2_P(thr::Note(thr::g_sh.tss[a][b], c)), DS2_P(thr::Rec([=](IDirect3DDevice9Ex* d) { d->SetTextureStageState(a, b, c); })), probe(thr::kSetTextureStageState), (a, b, c))
    HRESULT STDMETHODCALLTYPE GetSamplerState(DWORD a, D3DSAMPLERSTATETYPE b, DWORD* c) override {
        if (DS2_ON_LIST && thr::Sampler(a) >= 0 && b < 14) return thr::Answer("GetSamplerState", a * 100 + b, thr::g_sh.ss[thr::Sampler(a)][b], c, [=](DWORD* r) { return m_dev->GetSamplerState(a, b, r); });
        if (thr::g_mode) thr::Direct(thr::kGetSamplerState);
        thr::Probe probe(thr::kGetSamplerState);
        return m_dev->GetSamplerState(a, b, c);
    }
    DS2_REC(SetSamplerState, DS2_P((DWORD a, D3DSAMPLERSTATETYPE b, DWORD c)), DS2_P(thr::Sampler(a) >= 0 && b < 14), DS2_P(thr::Note(thr::g_sh.ss[thr::Sampler(a)][b], c)), DS2_P(thr::Rec([=](IDirect3DDevice9Ex* d) { d->SetSamplerState(a, b, c); })), probe(thr::kSetSamplerState), (a, b, c))
    DS2_FWD(HRESULT, ValidateDevice, (DWORD* a), (a))
    DS2_FWD(HRESULT, SetPaletteEntries, (UINT a, CONST PALETTEENTRY* b), (a, b))
    DS2_FWD(HRESULT, GetPaletteEntries, (UINT a, PALETTEENTRY* b), (a, b))
    DS2_FWD(HRESULT, SetCurrentTexturePalette, (UINT a), (a))
    DS2_FWD(HRESULT, GetCurrentTexturePalette, (UINT* a), (a))
    DS2_REC(SetScissorRect, DS2_P((CONST RECT* a)), DS2_P(a != nullptr), DS2_P(thr::Note(thr::g_sh.scissor, *a)), DS2_P(const RECT r = *a; thr::Rec([r](IDirect3DDevice9Ex* d) { d->SetScissorRect(&r); })), probe(thr::kSetScissorRect), (a))
    HRESULT STDMETHODCALLTYPE GetScissorRect(RECT* a) override {
        if (DS2_ON_LIST) return thr::Answer("GetScissorRect", 0, thr::g_sh.scissor, a, [=](RECT* r) { return m_dev->GetScissorRect(r); });
        if (thr::g_mode) thr::Direct(thr::kGetScissorRect);
        thr::Probe probe(thr::kGetScissorRect);
        return m_dev->GetScissorRect(a);
    }
    DS2_FWD(HRESULT, SetSoftwareVertexProcessing, (BOOL a), (a))
    DS2_FWD(BOOL, GetSoftwareVertexProcessing, (), ())
    DS2_FWD(HRESULT, SetNPatchMode, (float a), (a))
    DS2_FWD(float, GetNPatchMode, (), ())
    DS2_DRAW(DrawPrimitive, DS2_P((D3DPRIMITIVETYPE a, UINT b, UINT c)), DS2_P(true), DS2_P(), DS2_P(thr::Rec([=](IDirect3DDevice9Ex* d) { d->DrawPrimitive(a, b, c); }); thr::Publish()), probe(thr::kDrawPrimitive, c), (a, b, c))
    DS2_DRAW(DrawIndexedPrimitive, DS2_P((D3DPRIMITIVETYPE a, INT b, UINT c, UINT e, UINT f, UINT g)), DS2_P(true), DS2_P(), DS2_P(thr::Rec([=](IDirect3DDevice9Ex* d) { d->DrawIndexedPrimitive(a, b, c, e, f, g); }); thr::Publish()), probe(thr::kDrawIndexedPrimitive, g, e), (a, b, c, e, f, g))
    HRESULT STDMETHODCALLTYPE DrawPrimitiveUP(D3DPRIMITIVETYPE a, UINT b, CONST void* c, UINT e) override {
        m_rendered = 1;
        if (thr::g_mode && thr::OnMain()) {
            thr::g_sh.stream[0] = {};   // (the runtime leaves stream 0 without a buffer)
            const UINT bytes = thr::Vertices(a, b) * e;
            if (thr::g_mode == thr::kModeOn && c && bytes <= thr::kMaxData) {
                thr::Rec([=](IDirect3DDevice9Ex* d, const void* v) { d->DrawPrimitiveUP(a, b, v, e); }, c, bytes);
                thr::Publish();
                return D3D_OK;
            }
            thr::Direct(thr::kDrawPrimitiveUP);
        }
        thr::Probe probe(thr::kDrawPrimitiveUP, b, e);
        return m_dev->DrawPrimitiveUP(a, b, c, e);
    }
    HRESULT STDMETHODCALLTYPE DrawIndexedPrimitiveUP(D3DPRIMITIVETYPE a, UINT b, UINT c, UINT d, CONST void* e, D3DFORMAT f, CONST void* g, UINT h) override {
        m_rendered = 1;
        if (thr::g_mode) {   // (two arrays; the game hardly uses it)
            thr::Direct(thr::kDrawIndexedPrimitiveUP);
            thr::g_sh.stream[0] = {}, thr::g_sh.ib = nullptr;
        }
        thr::Probe probe(thr::kDrawIndexedPrimitiveUP, d, h);
        return m_dev->DrawIndexedPrimitiveUP(a, b, c, d, e, f, g, h);
    }
    DS2_FWD(HRESULT, ProcessVertices, (UINT a, UINT b, UINT c, IDirect3DVertexBuffer9* d, IDirect3DVertexDeclaration9* e, DWORD f), (a, b, c, d, e, f))
    HRESULT STDMETHODCALLTYPE CreateVertexDeclaration(CONST D3DVERTEXELEMENT9* a, IDirect3DVertexDeclaration9** b) override {
        if (thr::g_mode) thr::Direct(thr::kCreateVertexDeclaration);
        thr::Probe probe(thr::kCreateVertexDeclaration);
        const HRESULT hr = m_dev->CreateVertexDeclaration(a, b);
        if (SUCCEEDED(hr) && b) thr::Watch(thr::kDecl, *b, 5), thr::g_declFvf.erase(*b);
        return hr;
    }
    DS2_REC(SetVertexDeclaration, DS2_P((IDirect3DVertexDeclaration9* a)), DS2_P(true), DS2_P(thr::Note(thr::g_sh.format, thr::Shadow::Format{a, 0, 1})), DS2_P(thr::Rec([=](IDirect3DDevice9Ex* d) { d->SetVertexDeclaration(a); })), probe(thr::kSetVertexDeclaration), (a))
    HRESULT STDMETHODCALLTYPE GetVertexDeclaration(IDirect3DVertexDeclaration9** a) override {
        if (DS2_ON_LIST && thr::g_sh.format.known & 1)
            return thr::AnswerRef("GetVertexDeclaration", 0, thr::g_sh.format.decl, a, [=](IDirect3DVertexDeclaration9** r) { return m_dev->GetVertexDeclaration(r); });
        if (thr::g_mode) thr::Direct(thr::kGetVertexDeclaration);
        thr::Probe probe(thr::kGetVertexDeclaration);
        return m_dev->GetVertexDeclaration(a);
    }
    DS2_REC(SetFVF, DS2_P((DWORD a)), DS2_P(true), DS2_P(thr::Note(thr::g_sh.format, thr::Shadow::Format{nullptr, a, 2})), DS2_P(thr::Rec([=](IDirect3DDevice9Ex* d) { d->SetFVF(a); })), probe(thr::kSetFVF), (a))
    HRESULT STDMETHODCALLTYPE GetFVF(DWORD* a) override {
        if (DS2_ON_LIST) {
            thr::Shadow::Format& f = thr::g_sh.format;
            if (!(f.known & 2)) {   // a declaration: the device knows whether a vertex format says the same
                auto it = thr::g_declFvf.find(f.decl);
                if (it == thr::g_declFvf.end()) {
                    DWORD v = 0;
                    thr::Drain(thr::kGetFVF);
                    m_dev->GetFVF(&v);
                    it = thr::g_declFvf.emplace(f.decl, v).first;
                }
                f.fvf = it->second, f.known |= 2;
            }
            return thr::Answer("GetFVF", 0, f.fvf, a, [=](DWORD* r) { return m_dev->GetFVF(r); });
        }
        if (thr::g_mode) thr::Direct(thr::kGetFVF);
        thr::Probe probe(thr::kGetFVF);
        return m_dev->GetFVF(a);
    }
    HRESULT STDMETHODCALLTYPE CreateVertexShader(CONST DWORD* a, IDirect3DVertexShader9** b) override {
        if (thr::g_mode) thr::Direct(thr::kCreateVertexShader);
        thr::Probe probe(thr::kCreateVertexShader);
        const HRESULT hr = m_dev->CreateVertexShader(a, b);
        if (SUCCEEDED(hr) && b) thr::Watch(thr::kVS, *b, 5);
        return hr;
    }
    DS2_REC(SetVertexShader, DS2_P((IDirect3DVertexShader9* a)), DS2_P(true), DS2_P(thr::Note(thr::g_sh.vs, a)), DS2_P(thr::Rec([=](IDirect3DDevice9Ex* d) { d->SetVertexShader(a); })), probe(thr::kSetVertexShader), (a))
    HRESULT STDMETHODCALLTYPE GetVertexShader(IDirect3DVertexShader9** a) override {
        if (DS2_ON_LIST) return thr::AnswerRef("GetVertexShader", 0, thr::g_sh.vs, a, [=](IDirect3DVertexShader9** r) { return m_dev->GetVertexShader(r); });
        if (thr::g_mode) thr::Direct(thr::kGetVertexShader);
        thr::Probe probe(thr::kGetVertexShader);
        return m_dev->GetVertexShader(a);
    }
    DS2_REC(SetVertexShaderConstantF, DS2_P((UINT a, CONST float* b, UINT c)), DS2_P(b && a < 256 && c <= 256 - a), DS2_P(thr::NoteN(thr::g_sh.vsF[a], b, 16 * c)), DS2_P(thr::Rec([a, c](IDirect3DDevice9Ex* d, const void* f) { d->SetVertexShaderConstantF(a, static_cast<const float*>(f), c); }, b, 16 * c)), probe(thr::kSetVertexShaderConstantF, a, c), (a, b, c))
    HRESULT STDMETHODCALLTYPE GetVertexShaderConstantF(UINT a, float* b, UINT c) override {
        if (DS2_ON_LIST && b && a < 256 && c <= 256 - a && !thr::g_check) return std::memcpy(b, &thr::g_sh.vsF[a], 16 * c), D3D_OK;
        if (thr::g_mode) thr::Direct(thr::kGetVertexShaderConstantF);
        thr::Probe probe(thr::kGetVertexShaderConstantF);
        return m_dev->GetVertexShaderConstantF(a, b, c);
    }
    DS2_REC(SetVertexShaderConstantI, DS2_P((UINT a, CONST int* b, UINT c)), DS2_P(b && a < 16 && c <= 16 - a), DS2_P(thr::NoteN(thr::g_sh.vsI[a], b, 16 * c)), DS2_P(thr::Rec([a, c](IDirect3DDevice9Ex* d, const void* f) { d->SetVertexShaderConstantI(a, static_cast<const int*>(f), c); }, b, 16 * c)), probe(thr::kSetVertexShaderConstantI), (a, b, c))
    HRESULT STDMETHODCALLTYPE GetVertexShaderConstantI(UINT a, int* b, UINT c) override {
        if (DS2_ON_LIST && b && a < 16 && c <= 16 - a && !thr::g_check) return std::memcpy(b, &thr::g_sh.vsI[a], 16 * c), D3D_OK;
        if (thr::g_mode) thr::Direct(thr::kGetVertexShaderConstantI);
        thr::Probe probe(thr::kGetVertexShaderConstantI);
        return m_dev->GetVertexShaderConstantI(a, b, c);
    }
    DS2_REC(SetVertexShaderConstantB, DS2_P((UINT a, CONST BOOL* b, UINT c)), DS2_P(b && a < 16 && c <= 16 - a), DS2_P(thr::NoteN(&thr::g_sh.vsB[a], b, 4 * c)), DS2_P(thr::Rec([a, c](IDirect3DDevice9Ex* d, const void* f) { d->SetVertexShaderConstantB(a, static_cast<const BOOL*>(f), c); }, b, 4 * c)), probe(thr::kSetVertexShaderConstantB), (a, b, c))
    HRESULT STDMETHODCALLTYPE GetVertexShaderConstantB(UINT a, BOOL* b, UINT c) override {
        if (DS2_ON_LIST && b && a < 16 && c <= 16 - a && !thr::g_check) return std::memcpy(b, &thr::g_sh.vsB[a], 4 * c), D3D_OK;
        if (thr::g_mode) thr::Direct(thr::kGetVertexShaderConstantB);
        thr::Probe probe(thr::kGetVertexShaderConstantB);
        return m_dev->GetVertexShaderConstantB(a, b, c);
    }
    DS2_REC(SetStreamSource, DS2_P((UINT a, IDirect3DVertexBuffer9* b, UINT c, UINT e)), DS2_P(a < 16), DS2_P(thr::Note(thr::g_sh.stream[a], thr::Shadow::Stream{b, c, e})), DS2_P(thr::Rec([=](IDirect3DDevice9Ex* d) { d->SetStreamSource(a, b, c, e); })), probe(thr::kSetStreamSource), (a, b, c, e))
    HRESULT STDMETHODCALLTYPE GetStreamSource(UINT a, IDirect3DVertexBuffer9** b, UINT* c, UINT* d) override {
        if (DS2_ON_LIST && a < 16 && b && c && d) {
            const thr::Shadow::Stream& now = thr::g_sh.stream[a];
            *c = now.off, *d = now.stride;
            return thr::AnswerRef("GetStreamSource", a, now.vb, b, [=](IDirect3DVertexBuffer9** r) {
                UINT off = 0, stride = 0;
                const HRESULT hr = m_dev->GetStreamSource(a, r, &off, &stride);
                if (*r && (off != *c || stride != *d)) thr::Mismatch("GetStreamSource (offset)", a, c, &off, 4), thr::Mismatch("GetStreamSource (stride)", a, d, &stride, 4);
                return hr;
            });
        }
        if (thr::g_mode) thr::Direct(thr::kGetStreamSource);
        thr::Probe probe(thr::kGetStreamSource);
        return m_dev->GetStreamSource(a, b, c, d);
    }
    DS2_REC(SetStreamSourceFreq, DS2_P((UINT a, UINT b)), DS2_P(a < 16), DS2_P(thr::Note(thr::g_sh.freq[a], b)), DS2_P(thr::Rec([=](IDirect3DDevice9Ex* d) { d->SetStreamSourceFreq(a, b); })), probe(thr::kSetStreamSourceFreq), (a, b))
    HRESULT STDMETHODCALLTYPE GetStreamSourceFreq(UINT a, UINT* b) override {
        if (DS2_ON_LIST && a < 16) return thr::Answer("GetStreamSourceFreq", a, thr::g_sh.freq[a], b, [=](UINT* r) { return m_dev->GetStreamSourceFreq(a, r); });
        if (thr::g_mode) thr::Direct(thr::kGetStreamSourceFreq);
        thr::Probe probe(thr::kGetStreamSourceFreq);
        return m_dev->GetStreamSourceFreq(a, b);
    }
    DS2_REC(SetIndices, DS2_P((IDirect3DIndexBuffer9* a)), DS2_P(true), DS2_P(thr::Note(thr::g_sh.ib, a)), DS2_P(thr::Rec([=](IDirect3DDevice9Ex* d) { d->SetIndices(a); })), probe(thr::kSetIndices), (a))
    HRESULT STDMETHODCALLTYPE GetIndices(IDirect3DIndexBuffer9** a) override {
        if (DS2_ON_LIST) return thr::AnswerRef("GetIndices", 0, thr::g_sh.ib, a, [=](IDirect3DIndexBuffer9** r) { return m_dev->GetIndices(r); });
        if (thr::g_mode) thr::Direct(thr::kGetIndices);
        thr::Probe probe(thr::kGetIndices);
        return m_dev->GetIndices(a);
    }
    HRESULT STDMETHODCALLTYPE CreatePixelShader(CONST DWORD* a, IDirect3DPixelShader9** b) override {
        if (thr::g_mode) thr::Direct(thr::kCreatePixelShader);
        thr::Probe probe(thr::kCreatePixelShader);
        const HRESULT hr = m_dev->CreatePixelShader(a, b);
        if (SUCCEEDED(hr) && b) thr::Watch(thr::kPS, *b, 5);
        return hr;
    }
    DS2_REC(SetPixelShader, DS2_P((IDirect3DPixelShader9* a)), DS2_P(true), DS2_P(thr::Note(thr::g_sh.ps, a)), DS2_P(thr::Rec([=](IDirect3DDevice9Ex* d) { d->SetPixelShader(a); })), probe(thr::kSetPixelShader), (a))
    HRESULT STDMETHODCALLTYPE GetPixelShader(IDirect3DPixelShader9** a) override {
        if (DS2_ON_LIST) return thr::AnswerRef("GetPixelShader", 0, thr::g_sh.ps, a, [=](IDirect3DPixelShader9** r) { return m_dev->GetPixelShader(r); });
        if (thr::g_mode) thr::Direct(thr::kGetPixelShader);
        thr::Probe probe(thr::kGetPixelShader);
        return m_dev->GetPixelShader(a);
    }
    DS2_REC(SetPixelShaderConstantF, DS2_P((UINT a, CONST float* b, UINT c)), DS2_P(b && a < 224 && c <= 224 - a), DS2_P(thr::NoteN(thr::g_sh.psF[a], b, 16 * c)), DS2_P(thr::Rec([a, c](IDirect3DDevice9Ex* d, const void* f) { d->SetPixelShaderConstantF(a, static_cast<const float*>(f), c); }, b, 16 * c)), probe(thr::kSetPixelShaderConstantF, a, c), (a, b, c))
    HRESULT STDMETHODCALLTYPE GetPixelShaderConstantF(UINT a, float* b, UINT c) override {
        if (DS2_ON_LIST && b && a < 224 && c <= 224 - a && !thr::g_check) return std::memcpy(b, &thr::g_sh.psF[a], 16 * c), D3D_OK;
        if (thr::g_mode) thr::Direct(thr::kGetPixelShaderConstantF);
        thr::Probe probe(thr::kGetPixelShaderConstantF);
        return m_dev->GetPixelShaderConstantF(a, b, c);
    }
    DS2_REC(SetPixelShaderConstantI, DS2_P((UINT a, CONST int* b, UINT c)), DS2_P(b && a < 16 && c <= 16 - a), DS2_P(thr::NoteN(thr::g_sh.psI[a], b, 16 * c)), DS2_P(thr::Rec([a, c](IDirect3DDevice9Ex* d, const void* f) { d->SetPixelShaderConstantI(a, static_cast<const int*>(f), c); }, b, 16 * c)), probe(thr::kSetPixelShaderConstantI), (a, b, c))
    HRESULT STDMETHODCALLTYPE GetPixelShaderConstantI(UINT a, int* b, UINT c) override {
        if (DS2_ON_LIST && b && a < 16 && c <= 16 - a && !thr::g_check) return std::memcpy(b, &thr::g_sh.psI[a], 16 * c), D3D_OK;
        if (thr::g_mode) thr::Direct(thr::kGetPixelShaderConstantI);
        thr::Probe probe(thr::kGetPixelShaderConstantI);
        return m_dev->GetPixelShaderConstantI(a, b, c);
    }
    DS2_REC(SetPixelShaderConstantB, DS2_P((UINT a, CONST BOOL* b, UINT c)), DS2_P(b && a < 16 && c <= 16 - a), DS2_P(thr::NoteN(&thr::g_sh.psB[a], b, 4 * c)), DS2_P(thr::Rec([a, c](IDirect3DDevice9Ex* d, const void* f) { d->SetPixelShaderConstantB(a, static_cast<const BOOL*>(f), c); }, b, 4 * c)), probe(thr::kSetPixelShaderConstantB), (a, b, c))
    HRESULT STDMETHODCALLTYPE GetPixelShaderConstantB(UINT a, BOOL* b, UINT c) override {
        if (DS2_ON_LIST && b && a < 16 && c <= 16 - a && !thr::g_check) return std::memcpy(b, &thr::g_sh.psB[a], 4 * c), D3D_OK;
        if (thr::g_mode) thr::Direct(thr::kGetPixelShaderConstantB);
        thr::Probe probe(thr::kGetPixelShaderConstantB);
        return m_dev->GetPixelShaderConstantB(a, b, c);
    }
    HRESULT STDMETHODCALLTYPE DrawRectPatch(UINT a, CONST float* b, CONST D3DRECTPATCH_INFO* c) override {
        if (thr::g_mode) thr::Direct(thr::kDrawRectPatch);
        thr::Probe probe(thr::kDrawRectPatch);
        m_rendered = 1;
        return m_dev->DrawRectPatch(a, b, c);
    }
    HRESULT STDMETHODCALLTYPE DrawTriPatch(UINT a, CONST float* b, CONST D3DTRIPATCH_INFO* c) override {
        if (thr::g_mode) thr::Direct(thr::kDrawTriPatch);
        thr::Probe probe(thr::kDrawTriPatch);
        m_rendered = 1;
        return m_dev->DrawTriPatch(a, b, c);
    }
    DS2_FWD(HRESULT, DeletePatch, (UINT a), (a))
    HRESULT STDMETHODCALLTYPE CreateQuery(D3DQUERYTYPE a, IDirect3DQuery9** b) override {
        if (thr::g_mode) thr::Direct(thr::kCreateQuery);
        thr::Probe probe(thr::kCreateQuery);
        const HRESULT hr = m_dev->CreateQuery(a, b);
        if (SUCCEEDED(hr) && b) thr::Watch(thr::kQuery, *b, 8);
        return hr;
    }
    // IDirect3DDevice9Ex
    DS2_FWD(HRESULT, SetConvolutionMonoKernel, (UINT a, UINT b, float* c, float* d), (a, b, c, d))
    DS2_FWD(HRESULT, ComposeRects, DS2_P((IDirect3DSurface9* a, IDirect3DSurface9* b, IDirect3DVertexBuffer9* c, UINT d, IDirect3DVertexBuffer9* e, D3DCOMPOSERECTSOP f, int g, int h)),
            (a, b, c, d, e, f, g, h))
    DS2_FWD(HRESULT, PresentEx, (CONST RECT* a, CONST RECT* b, HWND c, CONST RGNDATA* d, DWORD e), (a, b, c, d, e))
    DS2_FWD(HRESULT, GetGPUThreadPriority, (INT* a), (a))
    DS2_FWD(HRESULT, SetGPUThreadPriority, (INT a), (a))
    DS2_FWD(HRESULT, WaitForVBlank, (UINT a), (a))
    DS2_FWD(HRESULT, CheckResourceResidency, (IDirect3DResource9** a, UINT32 b), (a, b))
    DS2_FWD(HRESULT, SetMaximumFrameLatency, (UINT a), (a))
    DS2_FWD(HRESULT, GetMaximumFrameLatency, (UINT* a), (a))
    DS2_FWD(HRESULT, CheckDeviceState, (HWND a), (a))
    DS2_FWD(HRESULT, CreateRenderTargetEx, DS2_P((UINT a, UINT b, D3DFORMAT c, D3DMULTISAMPLE_TYPE d, DWORD e, BOOL f, IDirect3DSurface9** g, HANDLE* h, DWORD i)),
            (a, b, c, d, e, f, g, h, i))
    HRESULT STDMETHODCALLTYPE CreateOffscreenPlainSurfaceEx(UINT a, UINT b, D3DFORMAT c, D3DPOOL d, IDirect3DSurface9** e, HANDLE* f, DWORD g) override {
        if (thr::g_mode) thr::Direct(thr::kCreateOffscreenPlainSurfaceEx);
        thr::Probe probe(thr::kCreateOffscreenPlainSurfaceEx);
        const HRESULT hr = m_dev->CreateOffscreenPlainSurfaceEx(a, b, c, d, e, f, g);
        if (SUCCEEDED(hr) && e) thr::Watch(thr::kSurf, *e, 17);
        return hr;
    }
    DS2_FWD(HRESULT, CreateDepthStencilSurfaceEx,
            DS2_P((UINT a, UINT b, D3DFORMAT c, D3DMULTISAMPLE_TYPE d, DWORD e, BOOL f, IDirect3DSurface9** g, HANDLE* h, DWORD i)), (a, b, c, d, e, f, g, h, i))
    HRESULT STDMETHODCALLTYPE ResetEx(D3DPRESENT_PARAMETERS* a, D3DDISPLAYMODEEX* b) override {
        thr::Stop();   // (the next Present starts it again)
        thr::Probe probe(thr::kResetEx);
        DropClean();
        m_rendered = 1;   // (a new chain: its first Present always goes out)
        return m_dev->ResetEx(a, b);
    }
    DS2_FWD(HRESULT, GetDisplayModeEx, (UINT a, D3DDISPLAYMODEEX* b, D3DDISPLAYROTATION* c), (a, b, c))
#undef DS2_FWD
#undef DS2_REC
#undef DS2_DRAW
#undef DS2_ON_LIST

private:
    IDirect3DDevice9Ex* m_dev;
    LONG m_ref = 1;
    volatile LONG m_rendered = 1;   // anything drawn since the last Present (set by the rendering calls; the first Present always goes out)
};

}  // namespace ds2::d3dhub::flip
