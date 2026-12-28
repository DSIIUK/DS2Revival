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
#include <d3d9.h>
#include <cstdlib>

namespace ds2::d3dhub::flip {

class ProxyDevice final : public IDirect3DDevice9Ex {
public:
    explicit ProxyDevice(IDirect3DDevice9Ex* real) : m_dev(real) {}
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
            DropClean();
            m_dev->Release();
            delete this;
        }
        return static_cast<ULONG>(n);
    }

#define DS2_FWD(RET, NAME, PARAMS, ARGS) RET STDMETHODCALLTYPE NAME PARAMS override { return m_dev->NAME ARGS; }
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
    DS2_FWD(HRESULT, GetBackBuffer, (UINT a, UINT b, D3DBACKBUFFER_TYPE c, IDirect3DSurface9** d), (a, b, c, d))
    DS2_FWD(HRESULT, GetRasterStatus, (UINT a, D3DRASTER_STATUS* b), (a, b))
    DS2_FWD(HRESULT, SetDialogBoxMode, (BOOL a), (a))
    DS2_FWD(void, SetGammaRamp, (UINT a, DWORD b, CONST D3DGAMMARAMP* c), (a, b, c))
    DS2_FWD(void, GetGammaRamp, (UINT a, D3DGAMMARAMP* b), (a, b))
    DS2_FWD(HRESULT, CreateTexture, DS2_P((UINT a, UINT b, UINT c, DWORD d, D3DFORMAT e, D3DPOOL f, IDirect3DTexture9** g, HANDLE* h)), (a, b, c, d, e, f, g, h))
    DS2_FWD(HRESULT, CreateVolumeTexture, DS2_P((UINT a, UINT b, UINT c, UINT d, DWORD e, D3DFORMAT f, D3DPOOL g, IDirect3DVolumeTexture9** h, HANDLE* i)),
            (a, b, c, d, e, f, g, h, i))
    DS2_FWD(HRESULT, CreateCubeTexture, DS2_P((UINT a, UINT b, DWORD c, D3DFORMAT d, D3DPOOL e, IDirect3DCubeTexture9** f, HANDLE* g)), (a, b, c, d, e, f, g))
    DS2_FWD(HRESULT, CreateVertexBuffer, DS2_P((UINT a, DWORD b, DWORD c, D3DPOOL d, IDirect3DVertexBuffer9** e, HANDLE* f)), (a, b, c, d, e, f))
    DS2_FWD(HRESULT, CreateIndexBuffer, DS2_P((UINT a, DWORD b, D3DFORMAT c, D3DPOOL d, IDirect3DIndexBuffer9** e, HANDLE* f)), (a, b, c, d, e, f))
    DS2_FWD(HRESULT, CreateRenderTarget, DS2_P((UINT a, UINT b, D3DFORMAT c, D3DMULTISAMPLE_TYPE d, DWORD e, BOOL f, IDirect3DSurface9** g, HANDLE* h)),
            (a, b, c, d, e, f, g, h))
    DS2_FWD(HRESULT, CreateDepthStencilSurface, DS2_P((UINT a, UINT b, D3DFORMAT c, D3DMULTISAMPLE_TYPE d, DWORD e, BOOL f, IDirect3DSurface9** g, HANDLE* h)),
            (a, b, c, d, e, f, g, h))
    HRESULT STDMETHODCALLTYPE UpdateSurface(IDirect3DSurface9* a, CONST RECT* b, IDirect3DSurface9* c, CONST POINT* d) override {
        m_rendered = 1;
        return m_dev->UpdateSurface(a, b, c, d);
    }
    DS2_FWD(HRESULT, UpdateTexture, (IDirect3DBaseTexture9* a, IDirect3DBaseTexture9* b), (a, b))
    DS2_FWD(HRESULT, GetRenderTargetData, (IDirect3DSurface9* a, IDirect3DSurface9* b), (a, b))
    DS2_FWD(HRESULT, GetFrontBufferData, (UINT a, IDirect3DSurface9* b), (a, b))
    HRESULT STDMETHODCALLTYPE StretchRect(IDirect3DSurface9* a, CONST RECT* b, IDirect3DSurface9* c, CONST RECT* d, D3DTEXTUREFILTERTYPE e) override {
        m_rendered = 1;
        return m_dev->StretchRect(a, b, c, d, e);
    }
    HRESULT STDMETHODCALLTYPE ColorFill(IDirect3DSurface9* a, CONST RECT* b, D3DCOLOR c) override {
        m_rendered = 1;
        return m_dev->ColorFill(a, b, c);
    }
    DS2_FWD(HRESULT, CreateOffscreenPlainSurface, (UINT a, UINT b, D3DFORMAT c, D3DPOOL d, IDirect3DSurface9** e, HANDLE* f), (a, b, c, d, e, f))
    DS2_FWD(HRESULT, SetRenderTarget, (DWORD a, IDirect3DSurface9* b), (a, b))
    DS2_FWD(HRESULT, GetRenderTarget, (DWORD a, IDirect3DSurface9** b), (a, b))
    DS2_FWD(HRESULT, SetDepthStencilSurface, (IDirect3DSurface9* a), (a))
    DS2_FWD(HRESULT, GetDepthStencilSurface, (IDirect3DSurface9** a), (a))
    DS2_FWD(HRESULT, BeginScene, (), ())
    DS2_FWD(HRESULT, EndScene, (), ())
    HRESULT STDMETHODCALLTYPE Clear(DWORD a, CONST D3DRECT* b, DWORD c, D3DCOLOR d, float e, DWORD f) override {
        m_rendered = 1;
        return m_dev->Clear(a, b, c, d, e, f);
    }
    DS2_FWD(HRESULT, SetTransform, (D3DTRANSFORMSTATETYPE a, CONST D3DMATRIX* b), (a, b))
    DS2_FWD(HRESULT, GetTransform, (D3DTRANSFORMSTATETYPE a, D3DMATRIX* b), (a, b))
    DS2_FWD(HRESULT, MultiplyTransform, (D3DTRANSFORMSTATETYPE a, CONST D3DMATRIX* b), (a, b))
    DS2_FWD(HRESULT, SetViewport, (CONST D3DVIEWPORT9* a), (a))
    DS2_FWD(HRESULT, GetViewport, (D3DVIEWPORT9* a), (a))
    DS2_FWD(HRESULT, SetMaterial, (CONST D3DMATERIAL9* a), (a))
    DS2_FWD(HRESULT, GetMaterial, (D3DMATERIAL9* a), (a))
    DS2_FWD(HRESULT, SetLight, (DWORD a, CONST D3DLIGHT9* b), (a, b))
    DS2_FWD(HRESULT, GetLight, (DWORD a, D3DLIGHT9* b), (a, b))
    DS2_FWD(HRESULT, LightEnable, (DWORD a, BOOL b), (a, b))
    DS2_FWD(HRESULT, GetLightEnable, (DWORD a, BOOL* b), (a, b))
    DS2_FWD(HRESULT, SetClipPlane, (DWORD a, CONST float* b), (a, b))
    DS2_FWD(HRESULT, GetClipPlane, (DWORD a, float* b), (a, b))
    DS2_FWD(HRESULT, SetRenderState, (D3DRENDERSTATETYPE a, DWORD b), (a, b))
    DS2_FWD(HRESULT, GetRenderState, (D3DRENDERSTATETYPE a, DWORD* b), (a, b))
    DS2_FWD(HRESULT, CreateStateBlock, (D3DSTATEBLOCKTYPE a, IDirect3DStateBlock9** b), (a, b))
    DS2_FWD(HRESULT, BeginStateBlock, (), ())
    DS2_FWD(HRESULT, EndStateBlock, (IDirect3DStateBlock9** a), (a))
    DS2_FWD(HRESULT, SetClipStatus, (CONST D3DCLIPSTATUS9* a), (a))
    DS2_FWD(HRESULT, GetClipStatus, (D3DCLIPSTATUS9* a), (a))
    DS2_FWD(HRESULT, GetTexture, (DWORD a, IDirect3DBaseTexture9** b), (a, b))
    DS2_FWD(HRESULT, SetTexture, (DWORD a, IDirect3DBaseTexture9* b), (a, b))
    DS2_FWD(HRESULT, GetTextureStageState, (DWORD a, D3DTEXTURESTAGESTATETYPE b, DWORD* c), (a, b, c))
    DS2_FWD(HRESULT, SetTextureStageState, (DWORD a, D3DTEXTURESTAGESTATETYPE b, DWORD c), (a, b, c))
    DS2_FWD(HRESULT, GetSamplerState, (DWORD a, D3DSAMPLERSTATETYPE b, DWORD* c), (a, b, c))
    DS2_FWD(HRESULT, SetSamplerState, (DWORD a, D3DSAMPLERSTATETYPE b, DWORD c), (a, b, c))
    DS2_FWD(HRESULT, ValidateDevice, (DWORD* a), (a))
    DS2_FWD(HRESULT, SetPaletteEntries, (UINT a, CONST PALETTEENTRY* b), (a, b))
    DS2_FWD(HRESULT, GetPaletteEntries, (UINT a, PALETTEENTRY* b), (a, b))
    DS2_FWD(HRESULT, SetCurrentTexturePalette, (UINT a), (a))
    DS2_FWD(HRESULT, GetCurrentTexturePalette, (UINT* a), (a))
    DS2_FWD(HRESULT, SetScissorRect, (CONST RECT* a), (a))
    DS2_FWD(HRESULT, GetScissorRect, (RECT* a), (a))
    DS2_FWD(HRESULT, SetSoftwareVertexProcessing, (BOOL a), (a))
    DS2_FWD(BOOL, GetSoftwareVertexProcessing, (), ())
    DS2_FWD(HRESULT, SetNPatchMode, (float a), (a))
    DS2_FWD(float, GetNPatchMode, (), ())
    HRESULT STDMETHODCALLTYPE DrawPrimitive(D3DPRIMITIVETYPE a, UINT b, UINT c) override {
        m_rendered = 1;
        return m_dev->DrawPrimitive(a, b, c);
    }
    HRESULT STDMETHODCALLTYPE DrawIndexedPrimitive(D3DPRIMITIVETYPE a, INT b, UINT c, UINT d, UINT e, UINT f) override {
        m_rendered = 1;
        return m_dev->DrawIndexedPrimitive(a, b, c, d, e, f);
    }
    HRESULT STDMETHODCALLTYPE DrawPrimitiveUP(D3DPRIMITIVETYPE a, UINT b, CONST void* c, UINT d) override {
        m_rendered = 1;
        return m_dev->DrawPrimitiveUP(a, b, c, d);
    }
    HRESULT STDMETHODCALLTYPE DrawIndexedPrimitiveUP(D3DPRIMITIVETYPE a, UINT b, UINT c, UINT d, CONST void* e, D3DFORMAT f, CONST void* g, UINT h) override {
        m_rendered = 1;
        return m_dev->DrawIndexedPrimitiveUP(a, b, c, d, e, f, g, h);
    }
    DS2_FWD(HRESULT, ProcessVertices, (UINT a, UINT b, UINT c, IDirect3DVertexBuffer9* d, IDirect3DVertexDeclaration9* e, DWORD f), (a, b, c, d, e, f))
    DS2_FWD(HRESULT, CreateVertexDeclaration, (CONST D3DVERTEXELEMENT9* a, IDirect3DVertexDeclaration9** b), (a, b))
    DS2_FWD(HRESULT, SetVertexDeclaration, (IDirect3DVertexDeclaration9* a), (a))
    DS2_FWD(HRESULT, GetVertexDeclaration, (IDirect3DVertexDeclaration9** a), (a))
    DS2_FWD(HRESULT, SetFVF, (DWORD a), (a))
    DS2_FWD(HRESULT, GetFVF, (DWORD* a), (a))
    DS2_FWD(HRESULT, CreateVertexShader, (CONST DWORD* a, IDirect3DVertexShader9** b), (a, b))
    DS2_FWD(HRESULT, SetVertexShader, (IDirect3DVertexShader9* a), (a))
    DS2_FWD(HRESULT, GetVertexShader, (IDirect3DVertexShader9** a), (a))
    DS2_FWD(HRESULT, SetVertexShaderConstantF, (UINT a, CONST float* b, UINT c), (a, b, c))
    DS2_FWD(HRESULT, GetVertexShaderConstantF, (UINT a, float* b, UINT c), (a, b, c))
    DS2_FWD(HRESULT, SetVertexShaderConstantI, (UINT a, CONST int* b, UINT c), (a, b, c))
    DS2_FWD(HRESULT, GetVertexShaderConstantI, (UINT a, int* b, UINT c), (a, b, c))
    DS2_FWD(HRESULT, SetVertexShaderConstantB, (UINT a, CONST BOOL* b, UINT c), (a, b, c))
    DS2_FWD(HRESULT, GetVertexShaderConstantB, (UINT a, BOOL* b, UINT c), (a, b, c))
    DS2_FWD(HRESULT, SetStreamSource, (UINT a, IDirect3DVertexBuffer9* b, UINT c, UINT d), (a, b, c, d))
    DS2_FWD(HRESULT, GetStreamSource, (UINT a, IDirect3DVertexBuffer9** b, UINT* c, UINT* d), (a, b, c, d))
    DS2_FWD(HRESULT, SetStreamSourceFreq, (UINT a, UINT b), (a, b))
    DS2_FWD(HRESULT, GetStreamSourceFreq, (UINT a, UINT* b), (a, b))
    DS2_FWD(HRESULT, SetIndices, (IDirect3DIndexBuffer9* a), (a))
    DS2_FWD(HRESULT, GetIndices, (IDirect3DIndexBuffer9** a), (a))
    DS2_FWD(HRESULT, CreatePixelShader, (CONST DWORD* a, IDirect3DPixelShader9** b), (a, b))
    DS2_FWD(HRESULT, SetPixelShader, (IDirect3DPixelShader9* a), (a))
    DS2_FWD(HRESULT, GetPixelShader, (IDirect3DPixelShader9** a), (a))
    DS2_FWD(HRESULT, SetPixelShaderConstantF, (UINT a, CONST float* b, UINT c), (a, b, c))
    DS2_FWD(HRESULT, GetPixelShaderConstantF, (UINT a, float* b, UINT c), (a, b, c))
    DS2_FWD(HRESULT, SetPixelShaderConstantI, (UINT a, CONST int* b, UINT c), (a, b, c))
    DS2_FWD(HRESULT, GetPixelShaderConstantI, (UINT a, int* b, UINT c), (a, b, c))
    DS2_FWD(HRESULT, SetPixelShaderConstantB, (UINT a, CONST BOOL* b, UINT c), (a, b, c))
    DS2_FWD(HRESULT, GetPixelShaderConstantB, (UINT a, BOOL* b, UINT c), (a, b, c))
    HRESULT STDMETHODCALLTYPE DrawRectPatch(UINT a, CONST float* b, CONST D3DRECTPATCH_INFO* c) override {
        m_rendered = 1;
        return m_dev->DrawRectPatch(a, b, c);
    }
    HRESULT STDMETHODCALLTYPE DrawTriPatch(UINT a, CONST float* b, CONST D3DTRIPATCH_INFO* c) override {
        m_rendered = 1;
        return m_dev->DrawTriPatch(a, b, c);
    }
    DS2_FWD(HRESULT, DeletePatch, (UINT a), (a))
    DS2_FWD(HRESULT, CreateQuery, (D3DQUERYTYPE a, IDirect3DQuery9** b), (a, b))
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
    DS2_FWD(HRESULT, CreateOffscreenPlainSurfaceEx, (UINT a, UINT b, D3DFORMAT c, D3DPOOL d, IDirect3DSurface9** e, HANDLE* f, DWORD g), (a, b, c, d, e, f, g))
    DS2_FWD(HRESULT, CreateDepthStencilSurfaceEx,
            DS2_P((UINT a, UINT b, D3DFORMAT c, D3DMULTISAMPLE_TYPE d, DWORD e, BOOL f, IDirect3DSurface9** g, HANDLE* h, DWORD i)), (a, b, c, d, e, f, g, h, i))
    HRESULT STDMETHODCALLTYPE ResetEx(D3DPRESENT_PARAMETERS* a, D3DDISPLAYMODEEX* b) override {
        DropClean();
        m_rendered = 1;   // (a new chain: its first Present always goes out)
        return m_dev->ResetEx(a, b);
    }
    DS2_FWD(HRESULT, GetDisplayModeEx, (UINT a, D3DDISPLAYMODEEX* b, D3DDISPLAYROTATION* c), (a, b, c))
#undef DS2_FWD

private:
    IDirect3DDevice9Ex* m_dev;
    LONG m_ref = 1;
    volatile LONG m_rendered = 1;   // anything drawn since the last Present (set by the rendering calls; the first Present always goes out)
};

}  // namespace ds2::d3dhub::flip
