// DS2Fixes: skip the Direct3D calls that set the vertex format, stream 0 and the index buffer to what they already are.
//
// Evidence (docs/analysis/dynamic-upload.md, counted with the ds2dev harness): the game's dynamic draw path (Rapi DrawIndexedPrimitive with
// dynamic indices, Steam 0x504ca0, and its siblings) calls SetFVF, SetStreamSource(0, ...) and SetIndices before every draw with the same values:
// in Greilyn and in the Act 1 town 99% of the SetFVF and SetStreamSource calls and 100% of the SetIndices calls repeat the value last set (about
// 2,700 of 9,300 state calls per frame). Every one of them still takes the device lock and goes through the driver.
//
// The filter shadows what the device holds for those three states at the device's vtable (so it sees the calls of every plugin as well as the
// game's) and drops a call whose value equals the shadow. The shadow is thrown away whenever something that can change the states behind it
// happens: Reset / device (re)creation / the hub's before- and after-reset events, DrawPrimitiveUP and DrawIndexedPrimitiveUP (they leave stream 0
// and the indices unbound), ProcessVertices, SetVertexDeclaration and SetVertexShader (they change what the vertex format is), a state block
// Apply (D3DX effects and the post-processing passes restore device state that way), and the whole time between BeginStateBlock and
// EndStateBlock (calls are recorded then, not applied). Only the thread that presents frames is filtered; a call from any other thread passes
// through and throws the shadow away. A buffer cannot be freed and have its address reused while it is bound (the device holds a reference),
// and the shadow is dropped the moment the device unbinds it, so comparing pointers is safe.
//
// [Fixes] SkipRepeatedBinds = 0 (default for now), 1 = on. Test switches (environment, no setting): DS2_STATEFILTER_CHECK=1 reads GetFVF / GetStreamSource /
// GetIndices back after every skipped call and logs any difference from what the shadow said (expected: none); DS2_STATEFILTER_STATS=1 logs the counts.
#include "../common/plugin.h"
#include "../common/d3dhub.h"
#include "../common/vtable_hook.h"

namespace {

using Dev = IDirect3DDevice9;
using SetFVF_t = HRESULT(STDMETHODCALLTYPE*)(Dev*, DWORD);
using SetSrc_t = HRESULT(STDMETHODCALLTYPE*)(Dev*, UINT, IDirect3DVertexBuffer9*, UINT, UINT);
using SetIdx_t = HRESULT(STDMETHODCALLTYPE*)(Dev*, IDirect3DIndexBuffer9*);
using SetDecl_t = HRESULT(STDMETHODCALLTYPE*)(Dev*, IDirect3DVertexDeclaration9*);
using SetVS_t = HRESULT(STDMETHODCALLTYPE*)(Dev*, IDirect3DVertexShader9*);
using DPUP_t = HRESULT(STDMETHODCALLTYPE*)(Dev*, D3DPRIMITIVETYPE, UINT, const void*, UINT);
using DIPUP_t = HRESULT(STDMETHODCALLTYPE*)(Dev*, D3DPRIMITIVETYPE, UINT, UINT, UINT, const void*, D3DFORMAT, const void*, UINT);
using ProcV_t = HRESULT(STDMETHODCALLTYPE*)(Dev*, UINT, UINT, UINT, IDirect3DVertexBuffer9*, IDirect3DVertexDeclaration9*, DWORD);
using Reset_t = HRESULT(STDMETHODCALLTYPE*)(Dev*, D3DPRESENT_PARAMETERS*);
using Begin_t = HRESULT(STDMETHODCALLTYPE*)(Dev*);
using End_t = HRESULT(STDMETHODCALLTYPE*)(Dev*, IDirect3DStateBlock9**);
using Apply_t = HRESULT(STDMETHODCALLTYPE*)(IDirect3DStateBlock9*);

HRESULT STDMETHODCALLTYPE HookSetFVF(Dev*, DWORD);
HRESULT STDMETHODCALLTYPE HookSetSrc(Dev*, UINT, IDirect3DVertexBuffer9*, UINT, UINT);
HRESULT STDMETHODCALLTYPE HookSetIdx(Dev*, IDirect3DIndexBuffer9*);
HRESULT STDMETHODCALLTYPE HookSetDecl(Dev*, IDirect3DVertexDeclaration9*);
HRESULT STDMETHODCALLTYPE HookSetVS(Dev*, IDirect3DVertexShader9*);
HRESULT STDMETHODCALLTYPE HookDPUP(Dev*, D3DPRIMITIVETYPE, UINT, const void*, UINT);
HRESULT STDMETHODCALLTYPE HookDIPUP(Dev*, D3DPRIMITIVETYPE, UINT, UINT, UINT, const void*, D3DFORMAT, const void*, UINT);
HRESULT STDMETHODCALLTYPE HookProcV(Dev*, UINT, UINT, UINT, IDirect3DVertexBuffer9*, IDirect3DVertexDeclaration9*, DWORD);
HRESULT STDMETHODCALLTYPE HookReset(Dev*, D3DPRESENT_PARAMETERS*);
HRESULT STDMETHODCALLTYPE HookBegin(Dev*);
HRESULT STDMETHODCALLTYPE HookEnd(Dev*, IDirect3DStateBlock9**);
HRESULT STDMETHODCALLTYPE HookApply(IDirect3DStateBlock9*);

ds2::VtableHook g_hFvf(89, reinterpret_cast<void*>(HookSetFVF));
ds2::VtableHook g_hSrc(100, reinterpret_cast<void*>(HookSetSrc));
ds2::VtableHook g_hIdx(104, reinterpret_cast<void*>(HookSetIdx));
ds2::VtableHook g_hDecl(87, reinterpret_cast<void*>(HookSetDecl));
ds2::VtableHook g_hVS(92, reinterpret_cast<void*>(HookSetVS));
ds2::VtableHook g_hDpup(83, reinterpret_cast<void*>(HookDPUP));
ds2::VtableHook g_hDipup(84, reinterpret_cast<void*>(HookDIPUP));
ds2::VtableHook g_hProcV(85, reinterpret_cast<void*>(HookProcV));
ds2::VtableHook g_hReset(16, reinterpret_cast<void*>(HookReset));
ds2::VtableHook g_hBegin(60, reinterpret_cast<void*>(HookBegin));
ds2::VtableHook g_hEnd(61, reinterpret_cast<void*>(HookEnd));
ds2::VtableHook g_hApply(5, reinterpret_cast<void*>(HookApply));   // IDirect3DStateBlock9::Apply

// The shadow. Touched only by the presenting thread (others reset it through g_dirty).
struct Shadow {
    Dev* dev = nullptr;
    bool fvfOk = false, srcOk = false, idxOk = false;
    DWORD fvf = 0;
    IDirect3DVertexBuffer9* vb = nullptr;
    UINT off = 0, stride = 0;
    IDirect3DIndexBuffer9* ib = nullptr;
} g_s;
volatile LONG g_dirty = 0;      // set by any thread: the shadow must be dropped before it is used
volatile DWORD g_mainTid = 0;   // the thread that presents (set at the first frame)
bool g_recording = false;       // between BeginStateBlock and EndStateBlock
bool g_check = false, g_stats = false;
bool g_on = false;              // [Fixes] SkipRepeatedBinds: off = every call is passed through
bool g_registered = false;      // the hub callbacks are in (they cannot be taken out)
unsigned long g_seen[3], g_skipped[3], g_mismatch, g_invalidations, g_resets, g_creates;
unsigned g_frames;

void Drop() {
    g_s.fvfOk = g_s.srcOk = g_s.idxOk = false;
    ++g_invalidations;
}

// Forget what the device holds (the presenting thread only; any other thread asks for it through g_dirty).
void Kill(bool fvf, bool src, bool idx) {
    if (g_mainTid && GetCurrentThreadId() == g_mainTid) {
        if (fvf) g_s.fvfOk = false;
        if (src) g_s.srcOk = false;
        if (idx) g_s.idxOk = false;
    } else {
        InterlockedExchange(&g_dirty, 1);
    }
}

// May this call be filtered? (right thread, not recording, same device, shadow not flagged)
bool Usable(Dev* dev) {
    if (!g_on) return false;
    if (!g_mainTid || GetCurrentThreadId() != g_mainTid) {
        InterlockedExchange(&g_dirty, 1);
        return false;
    }
    if (g_dirty && InterlockedExchange(&g_dirty, 0)) Drop();   // (the plain read first: this runs several thousand times a frame)
    if (g_s.dev != dev) {
        Drop();
        g_s.dev = dev;
    }
    return !g_recording;
}

void Mismatch(const char* what, unsigned long a, unsigned long b) {
    if (++g_mismatch <= 40) ds2::log().Write("StateFilter CHECK MISMATCH: %s: shadow %08lX device %08lX", what, a, b);
}

HRESULT STDMETHODCALLTYPE HookSetFVF(Dev* dev, DWORD fvf) {
    const SetFVF_t orig = g_hFvf.Original<SetFVF_t>(dev);
    if (!Usable(dev) || !fvf) {
        Kill(true, false, false);
        return orig(dev, fvf);
    }
    ++g_seen[0];
    if (g_s.fvfOk && g_s.fvf == fvf) {
        ++g_skipped[0];
        if (g_check) {
            DWORD now = 0;
            if (SUCCEEDED(dev->GetFVF(&now)) && now != fvf) Mismatch("FVF", fvf, now);
        }
        return D3D_OK;
    }
    const HRESULT hr = orig(dev, fvf);
    g_s.fvfOk = SUCCEEDED(hr);
    g_s.fvf = fvf;
    return hr;
}

HRESULT STDMETHODCALLTYPE HookSetSrc(Dev* dev, UINT n, IDirect3DVertexBuffer9* vb, UINT off, UINT stride) {
    const SetSrc_t orig = g_hSrc.Original<SetSrc_t>(dev);
    if (n != 0) return orig(dev, n, vb, off, stride);
    if (!Usable(dev) || !vb) {
        Kill(false, true, false);
        return orig(dev, n, vb, off, stride);
    }
    ++g_seen[1];
    if (g_s.srcOk && g_s.vb == vb && g_s.off == off && g_s.stride == stride) {
        ++g_skipped[1];
        if (g_check) {
            IDirect3DVertexBuffer9* now = nullptr;
            UINT o = 0, s = 0;
            if (SUCCEEDED(dev->GetStreamSource(0, &now, &o, &s))) {
                if (now != vb) Mismatch("stream0 buffer", reinterpret_cast<unsigned long>(vb), reinterpret_cast<unsigned long>(now));
                else if (o != off || s != stride) Mismatch("stream0 offset/stride", off * 65536ul + stride, o * 65536ul + s);
                if (now) now->Release();
            }
        }
        return D3D_OK;
    }
    const HRESULT hr = orig(dev, n, vb, off, stride);
    g_s.srcOk = SUCCEEDED(hr);
    g_s.vb = vb;
    g_s.off = off;
    g_s.stride = stride;
    return hr;
}

HRESULT STDMETHODCALLTYPE HookSetIdx(Dev* dev, IDirect3DIndexBuffer9* ib) {
    const SetIdx_t orig = g_hIdx.Original<SetIdx_t>(dev);
    if (!Usable(dev) || !ib) {
        Kill(false, false, true);
        return orig(dev, ib);
    }
    ++g_seen[2];
    if (g_s.idxOk && g_s.ib == ib) {
        ++g_skipped[2];
        if (g_check) {
            IDirect3DIndexBuffer9* now = nullptr;
            if (SUCCEEDED(dev->GetIndices(&now))) {
                if (now != ib) Mismatch("indices", reinterpret_cast<unsigned long>(ib), reinterpret_cast<unsigned long>(now));
                if (now) now->Release();
            }
        }
        return D3D_OK;
    }
    const HRESULT hr = orig(dev, ib);
    g_s.idxOk = SUCCEEDED(hr);
    g_s.ib = ib;
    return hr;
}

// Everything below forwards and then drops the shadow (the call can change what the three states mean or hold).
HRESULT STDMETHODCALLTYPE HookSetDecl(Dev* dev, IDirect3DVertexDeclaration9* d) {
    const HRESULT hr = g_hDecl.Original<SetDecl_t>(dev)(dev, d);
    Kill(true, false, false);
    return hr;
}
HRESULT STDMETHODCALLTYPE HookSetVS(Dev* dev, IDirect3DVertexShader9* s) {
    const HRESULT hr = g_hVS.Original<SetVS_t>(dev)(dev, s);
    Kill(true, false, false);
    return hr;
}
HRESULT STDMETHODCALLTYPE HookDPUP(Dev* dev, D3DPRIMITIVETYPE t, UINT n, const void* d, UINT stride) {
    const HRESULT hr = g_hDpup.Original<DPUP_t>(dev)(dev, t, n, d, stride);
    Kill(false, true, true);
    return hr;
}
HRESULT STDMETHODCALLTYPE HookDIPUP(Dev* dev, D3DPRIMITIVETYPE t, UINT minV, UINT numV, UINT n, const void* idx, D3DFORMAT f, const void* v, UINT stride) {
    const HRESULT hr = g_hDipup.Original<DIPUP_t>(dev)(dev, t, minV, numV, n, idx, f, v, stride);
    Kill(false, true, true);
    return hr;
}
HRESULT STDMETHODCALLTYPE HookProcV(Dev* dev, UINT a, UINT b, UINT c, IDirect3DVertexBuffer9* vb, IDirect3DVertexDeclaration9* d, DWORD f) {
    const HRESULT hr = g_hProcV.Original<ProcV_t>(dev)(dev, a, b, c, vb, d, f);
    Kill(true, true, true);
    InterlockedExchange(&g_dirty, 1);
    return hr;
}
HRESULT STDMETHODCALLTYPE HookReset(Dev* dev, D3DPRESENT_PARAMETERS* pp) {
    ++g_resets;
    InterlockedExchange(&g_dirty, 1);
    const HRESULT hr = g_hReset.Original<Reset_t>(dev)(dev, pp);
    Kill(true, true, true);
    InterlockedExchange(&g_dirty, 1);
    return hr;
}
HRESULT STDMETHODCALLTYPE HookBegin(Dev* dev) {
    const HRESULT hr = g_hBegin.Original<Begin_t>(dev)(dev);
    if (SUCCEEDED(hr)) g_recording = true;
    Kill(true, true, true);
    return hr;
}
HRESULT STDMETHODCALLTYPE HookEnd(Dev* dev, IDirect3DStateBlock9** sb) {
    const HRESULT hr = g_hEnd.Original<End_t>(dev)(dev, sb);
    g_recording = false;
    Kill(true, true, true);
    return hr;
}
HRESULT STDMETHODCALLTYPE HookApply(IDirect3DStateBlock9* sb) {
    const HRESULT hr = g_hApply.Original<Apply_t>(sb)(sb);
    Drop();
    InterlockedExchange(&g_dirty, 1);   // (an Apply from another thread: the presenting thread drops its shadow before its next use)
    return hr;
}

void Install(Dev* dev) {
    g_hFvf.Install(dev);
    g_hSrc.Install(dev);
    g_hIdx.Install(dev);
    g_hDecl.Install(dev);
    g_hVS.Install(dev);
    g_hDpup.Install(dev);
    g_hDipup.Install(dev);
    g_hProcV.Install(dev);
    g_hReset.Install(dev);
    g_hBegin.Install(dev);
    g_hEnd.Install(dev);
}

// The state block class's Apply slot: reached through a throwaway block (all blocks of the runtime share the class table).
Dev* g_applyDev = nullptr;
void InstallApply(Dev* dev) {
    if (g_applyDev == dev) {
        return;   // (done for this device; the class table is not rewritten per device)
    }
    IDirect3DStateBlock9* sb = nullptr;
    if (SUCCEEDED(dev->CreateStateBlock(D3DSBT_PIXELSTATE, &sb)) && sb) {
        g_hApply.Install(sb);
        sb->Release();
        g_applyDev = dev;
    }
}

void OnCreated(Dev* dev, const D3DPRESENT_PARAMETERS*, bool) {
    ++g_creates;
    ds2::log().Write("StateFilter: device %p created (flip-model Ex device: %s)", static_cast<void*>(dev), ds2::d3dhub::flip::IsFlipDevice(dev) ? "yes" : "no");
    Drop();
    InterlockedExchange(&g_dirty, 1);
    g_recording = false;
    g_s.dev = nullptr;
    Install(dev);
    InstallApply(dev);
}
void OnBeforeCreate() { Drop(); InterlockedExchange(&g_dirty, 1); g_recording = false; g_s.dev = nullptr; g_applyDev = nullptr; }
void OnBeforeReset(Dev*) { ++g_resets; Drop(); InterlockedExchange(&g_dirty, 1); g_recording = false; }
void OnAfterReset(Dev* dev, const D3DPRESENT_PARAMETERS*, bool) { Drop(); InterlockedExchange(&g_dirty, 1); Install(dev); InstallApply(dev); }
void OnFrame(Dev* dev) {
    if (!g_mainTid) g_mainTid = GetCurrentThreadId();
    Install(dev);   // (the native Direct3D 9 on current AMD drivers rewrites a new device's table)
    InstallApply(dev);
    if (g_stats || g_check) {
        if (++g_frames % 600 == 0)
            ds2::log().Write("StateFilter: frames %u: SetFVF %lu skipped of %lu, SetStreamSource %lu of %lu, SetIndices %lu of %lu, shadow dropped %lu times, device creates %lu, resets %lu (hub + vtable), check mismatches %lu",
                             g_frames, g_skipped[0], g_seen[0], g_skipped[1], g_seen[1], g_skipped[2], g_seen[2], g_invalidations, g_creates, g_resets, g_mismatch);
    }
}

}  // namespace

void InstallStateFilter() {
    const ds2::d3dhub::Api* hub = ds2::d3dhub::Connect("DS2Fixes");
    if (!hub) {
        ds2::log().Write("SKIP SkipRepeatedBinds: no usable d3d hub");
        return;
    }
    g_check = GetEnvironmentVariableA("DS2_STATEFILTER_CHECK", nullptr, 0) != 0;
    g_stats = GetEnvironmentVariableA("DS2_STATEFILTER_STATS", nullptr, 0) != 0;
    ds2::d3dhub::Callbacks cb;
    cb.name = "DS2Fixes state filter";
    cb.priority = 5;   // (early: its Created / Frame hooks go in before the other plugins')
    cb.BeforeCreate = OnBeforeCreate;
    cb.Created = OnCreated;
    cb.BeforeReset = OnBeforeReset;
    cb.AfterReset = OnAfterReset;
    cb.Frame = OnFrame;
    const DWORD need = ds2::d3dhub::kHaveDevice | ds2::d3dhub::kHavePresent;
    g_on = true;
    const DWORD have = hub->Register(&cb);
    g_registered = (have & need) == need;
    if ((have & need) != need)
        ds2::log().Write("SKIP SkipRepeatedBinds: the Direct3D hooks it needs are not all available (0x%lX of 0x%lX)", static_cast<unsigned long>(have), static_cast<unsigned long>(need));
    else
        ds2::log().Write("SkipRepeatedBinds: on (repeated SetFVF / SetStreamSource(0) / SetIndices calls are dropped)%s", g_check ? " [check mode]" : "");
}

int ApplySkipRepeatedBinds(bool on) {
    static bool tried = false;                       // (callbacks cannot be taken out: never register twice)
    if (on && !g_registered && !tried) tried = true, InstallStateFilter();   // (the next frame hooks the device there is)
    InterlockedExchange(&g_dirty, 1);                // what the device holds now was not followed while off
    g_on = on && g_registered;
    return !on || g_registered ? 1 : -1;
}
