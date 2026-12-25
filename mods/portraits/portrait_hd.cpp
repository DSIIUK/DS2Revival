// High resolution copies of generated party faces. No change to the engine's
// 64-square image, texture handle, actor, save data or multiplayer messages.
#include "../common/patch.h"
#include "../common/vtable_hook.h"
#include "portrait_art.h"
#include "portrait_fixed.h"
#include <d3d9.h>
#include <atomic>
#include <cstddef>
#include <memory>
#include <new>

namespace widescreen::hudtext {
IDirect3DTexture9* ShadowOfTwin(IDirect3DTexture9*);
}

namespace widescreen::faces {
bool drawing = false;

namespace {
constexpr UINT kFace = 256, kFactor = 4, kTarget = 384;
struct Image {
    int width, height, unknown;
    DWORD* pixels;
};
static_assert(offsetof(Image, pixels) == 12);
using Build = bool(__thiscall*)(void*, void*);
using Grab = Image*(__thiscall*)(void*, const RECT*);
using Resize = DWORD(__cdecl*)(Image*, int, int);
Build build;
Grab grab;
Resize resize;
IDirect3DDevice9* device; // borrowed from the HUD
DWORD renderThread;
bool installed;
unsigned hits;
unsigned fixedHits;
unsigned modelHits;

// The actual portrait texture owns the extra surface. GetPrivateData adds a
// reference to an IUnknown. No table keyed by party position or reused pointer.
constexpr GUID kFaceOf = {0x7518ed35, 0x18fc, 0x49a6, {0xba, 0xf0, 0xa0, 0xf8, 0x1d, 0x9a, 0xec, 0xd7}};
// FlipModel binds the shadow's twin, see common/d3dflip.h, kTwin.
constexpr GUID kTwin = {0x5f1b6c0a, 0x6d1e, 0x4c0b, {0x9a, 0x52, 0x3d, 0x8e, 0x7f, 0x2b, 0x4a, 0x11}};

template <class T> struct Ref {
    T* p = nullptr;
    Ref() = default;
    Ref(const Ref&) = delete;
    Ref& operator=(const Ref&) = delete;
    ~Ref() {
        if (p) p->Release();
    }
    T* operator->() const { return p; }
};
struct Capture {
    Ref<IDirect3DSurface9> target, depth;
    Ref<IDirect3DTexture9> face;
    UINT draws = 0;
    int left = 0, top = 0;
    bool failed = false, attached = false;
    LONGLONG ticks = 0;
};
Capture* current;

// Time the additional capture work, excluding the original scene and grab.
struct Timer {
    Capture& cap;
    LARGE_INTEGER start;
    explicit Timer(Capture& c) : cap(c) { QueryPerformanceCounter(&start); }
    ~Timer() {
        LARGE_INTEGER end;
        QueryPerformanceCounter(&end);
        cap.ticks += end.QuadPart - start.QuadPart;
    }
};

HRESULT STDMETHODCALLTYPE Create(IDirect3DDevice9*, UINT, UINT, UINT, DWORD, D3DFORMAT, D3DPOOL, IDirect3DTexture9**, HANDLE*);
ds2::VtableHook create(23, reinterpret_cast<void*>(Create));
HRESULT STDMETHODCALLTYPE Create(IDirect3DDevice9* dev, UINT w, UINT h, UINT levels, DWORD usage, D3DFORMAT fmt, D3DPOOL pool,
                                 IDirect3DTexture9** out, HANDLE* shared) {
    HRESULT hr = create.Original<decltype(&Create)>(dev)(dev, w, h, levels, usage, fmt, pool, out, shared);
    if (w != 64 || h != 64 || fmt != D3DFMT_A8R8G8B8 || usage || pool == D3DPOOL_SYSTEMMEM || FAILED(hr) || !out || !*out ||
        dev != device || GetCurrentThreadId() != renderThread || !current || current->failed || !current->face.p || current->attached)
        return hr;
    Ref<IDirect3DBaseTexture9> twin;
    DWORD size = sizeof(twin.p);
    (*out)->GetPrivateData(kTwin, &twin.p, &size);
    IDirect3DBaseTexture9* owner = twin.p ? twin.p : *out;
    current->attached =
        SUCCEEDED(owner->SetPrivateData(kFaceOf, static_cast<IUnknown*>(current->face.p), sizeof(IUnknown*), D3DSPD_IUNKNOWN));
    return hr;
}

// A full 256-square master plus one box-filtered mip for fractional HUD
// scales. The back buffer's alpha is undefined, the stock portrait is opaque.
bool MakeFace(Capture& cap, const BYTE* src, int pitch) {
    if (FAILED(device->CreateTexture(kFace, kFace, 2, 0, D3DFMT_A8R8G8B8, D3DPOOL_MANAGED, &cap.face.p, nullptr))) return false;
    unsigned lit = 0;
    for (UINT level = 0; level < 2; ++level) {
        D3DLOCKED_RECT dst{};
        if (FAILED(cap.face->LockRect(level, &dst, nullptr, 0))) return false;
        for (UINT y = 0; y < (kFace >> level); ++y) {
            auto* out = reinterpret_cast<DWORD*>(static_cast<BYTE*>(dst.pBits) + y * dst.Pitch);
            const BYTE* line = src + static_cast<int>(y << level) * pitch;
            for (UINT x = 0; x < (kFace >> level); ++x) {
                if (!level) {
                    out[x] = reinterpret_cast<const DWORD*>(line)[x] | 0xff000000;
                    if (out[x] & 0x00f0f0f0) ++lit;
                } else {
                    out[x] = 0xff000000;
                    for (UINT i = 0; i < 3; ++i) {
                        const BYTE* p = line + x * 8 + i;
                        out[x] |= ((p[0] + p[4] + p[pitch] + p[pitch + 4] + 2) / 4) << (8 * i);
                    }
                }
            }
        }
        if (FAILED(cap.face->UnlockRect(level))) return false;
    }
    return lit > 64;
}

void Begin(Capture& cap) {
    create.Install(device);
    current = &cap;
}
void Finish(const Capture& cap) {
    current = nullptr;
    LARGE_INTEGER freq;
    QueryPerformanceFrequency(&freq);
    ds2::log().Write("facehd: %s %u draws, %s, capture %.3f ms", build ? "Steam" : "BW", cap.draws,
                     cap.attached ? "attached 256" : "fallback", cap.ticks * 1000.0 / freq.QuadPart);
}

// BW 0x500c1b. The head has already been framed and drawn at 256 square.
// The original helper consumes the image, so read it before forwarding.
DWORD __cdecl HookResize(Image* img, int w, int h) {
    if (!device || current || GetCurrentThreadId() != renderThread || w != 64 || h != 64 || !img || !img->pixels || img->width != kFace ||
        img->height != kFace)
        return resize(img, w, h);
    Capture cap;
    // The BW image is a bottom-up bitmap. Steam's D3D readback is top-down.
    const BYTE* top = reinterpret_cast<const BYTE*>(img->pixels + (kFace - 1) * kFace);
    {
        Timer timer(cap);
        cap.failed = !MakeFace(cap, top, -static_cast<int>(kFace * 4));
    }
    if (!cap.failed) Begin(cap);
    DWORD result = resize(img, w, h);
    Finish(cap);
    return result;
}

// Steam 0x4f25bb draws into the back buffer. Keep its entire path including
// PortraitFix. Replay just its indexed head geometry on a separate colour and
// depth pair, with exactly the same actor, pose, materials, lights and depth.
bool __fastcall HookBuild(void* self, void*, void* actor) {
    if (!device || current || GetCurrentThreadId() != renderThread) return build(self, actor);
    Capture cap;
    Begin(cap);
    drawing = true;
    const bool result = build(self, actor);
    drawing = false;
    Finish(cap);
    return result;
}

Image* __fastcall HookGrab(void* self, void*, const RECT* rect) {
    Image* image = grab(self, rect);
    if (!drawing || GetCurrentThreadId() != renderThread) return image;
    drawing = false;
    Capture& cap = *current;
    Timer timer(cap);
    if (!rect || !image || image->width != 64 || image->height != 64 || cap.failed || !cap.draws) return image;
    int x = rect->left - cap.left, y = rect->top - cap.top;
    if (x < 0 || y < 0 || x > 32 || y > 32) return image;
    Ref<IDirect3DSurface9> read;
    if (FAILED(device->CreateOffscreenPlainSurface(kTarget, kTarget, D3DFMT_X8R8G8B8, D3DPOOL_SYSTEMMEM, &read.p, nullptr)) ||
        FAILED(device->GetRenderTargetData(cap.target.p, read.p)))
        return image;
    D3DLOCKED_RECT lr{};
    if (SUCCEEDED(read->LockRect(&lr, nullptr, D3DLOCK_READONLY))) {
        const BYTE* src = static_cast<BYTE*>(lr.pBits) + kFactor * (y * lr.Pitch + x * 4);
        cap.failed = !MakeFace(cap, src, lr.Pitch);
        read->UnlockRect();
    }
    return image;
}
} // namespace

using Dip = HRESULT(STDMETHODCALLTYPE*)(IDirect3DDevice9*, D3DPRIMITIVETYPE, INT, UINT, UINT, UINT, UINT);
void Replay(IDirect3DDevice9* dev, Dip draw, D3DPRIMITIVETYPE type, INT base, UINT first, UINT count, UINT start, UINT prims) {
    if (dev != device || GetCurrentThreadId() != renderThread || !current || current->failed) return;
    Capture& cap = *current;
    Timer timer(cap);
    cap.failed = true;
    D3DVIEWPORT9 vp{};
    RECT scissor{};
    D3DMATRIX proj{};
    Ref<IDirect3DSurface9> rt, ds;
    Ref<IDirect3DVertexShader9> vs;
    DWORD fvf = 0;
    if (FAILED(dev->GetViewport(&vp)) || vp.Width < 96 || vp.Height < 96 || FAILED(dev->GetScissorRect(&scissor)) ||
        FAILED(dev->GetTransform(D3DTS_PROJECTION, &proj)) || proj._44 != 1 || FAILED(dev->GetVertexShader(&vs.p)) || vs.p ||
        FAILED(dev->GetFVF(&fvf)) || (fvf & D3DFVF_POSITION_MASK) != D3DFVF_XYZ || FAILED(dev->GetRenderTarget(0, &rt.p)) ||
        FAILED(dev->GetDepthStencilSurface(&ds.p)))
        return;
    if (!cap.target.p) {
        if (FAILED(dev->CreateRenderTarget(kTarget, kTarget, D3DFMT_X8R8G8B8, D3DMULTISAMPLE_NONE, 0, FALSE, &cap.target.p, nullptr)) ||
            FAILED(dev->CreateDepthStencilSurface(kTarget, kTarget, D3DFMT_D24S8, D3DMULTISAMPLE_NONE, 0, FALSE, &cap.depth.p, nullptr)))
            return;
        cap.left = vp.X + vp.Width / 2 - 48;
        cap.top = vp.Y + vp.Height / 2 - 48;
    }
    // Map the central 96x96 region to 384x384. D3D9 centres pixels on
    // integers. The extra 1.5 samples keep the old and new pixel edges aligned.
    D3DMATRIX zoom = proj;
    for (int i = 0; i < 4; ++i) {
        zoom.m[i][0] = proj.m[i][0] * (vp.Width / 96.f) + proj.m[i][3] * ((3.f + 4 * (vp.Width % 2)) / kTarget);
        zoom.m[i][1] = proj.m[i][1] * (vp.Height / 96.f) - proj.m[i][3] * ((3.f + 4 * (vp.Height % 2)) / kTarget);
    }
    if (FAILED(dev->SetDepthStencilSurface(nullptr))) return;
    if (SUCCEEDED(dev->SetRenderTarget(0, cap.target.p)) && SUCCEEDED(dev->SetDepthStencilSurface(cap.depth.p)) &&
        SUCCEEDED(dev->SetTransform(D3DTS_PROJECTION, &zoom)) &&
        (cap.draws || SUCCEEDED(dev->Clear(0, nullptr, D3DCLEAR_TARGET | D3DCLEAR_ZBUFFER, 0xff000000, 1, 0))) &&
        SUCCEEDED(draw(dev, type, base, first, count, start, prims))) {
        ++cap.draws;
        cap.failed = false;
    }
    dev->SetTransform(D3DTS_PROJECTION, &proj);
    dev->SetDepthStencilSurface(nullptr);
    dev->SetRenderTarget(0, rt.p);
    dev->SetDepthStencilSurface(ds.p);
    dev->SetViewport(&vp);
    dev->SetScissorRect(&scissor);
}

namespace {
// This image is already band-limited by reconstruction. Sample level zero:
// a second box reduction followed by bilinear sampling blurs fine contours.
bool UploadFixed(IDirect3DDevice9* dev, IDirect3DTexture9** out, const uint32_t* pixels) {
    if (FAILED(dev->CreateTexture(kFace, kFace, 1, 0, D3DFMT_A8R8G8B8, D3DPOOL_MANAGED, out, nullptr))) return false;
    D3DLOCKED_RECT lr{};
    if (FAILED((*out)->LockRect(0, &lr, nullptr, 0))) return false;
    for (UINT y = 0; y < kFace; ++y)
        std::memcpy(static_cast<BYTE*>(lr.pBits) + y * lr.Pitch, pixels + y * kFace, kFace * 4);
    return SUCCEEDED((*out)->UnlockRect(0));
}

constexpr GUID kModel = {0x962f82c1, 0xebfa, 0x4f01, {0x99, 0x72, 0x13, 0xf3, 0x11, 0x40, 0xd0, 0x4b}};
constexpr GUID kModelFailed = {0x5e060191, 0x5798, 0x4d6c, {0x88, 0xc7, 0x01, 0x15, 0x71, 0x86, 0xc2, 0x5f}};

constexpr GUID kPending = {0x9222d218, 0xd080, 0x41bd, {0xb8, 0x8d, 0xcd, 0xfb, 0x78, 0x2c, 0xef, 0x32}};

// The texture and worker each own a reference. The worker never touches
// D3D. Releasing a texture mid-render simply discards the result.
struct PortraitJob final : IUnknown {
    std::atomic<ULONG> refs{1};
    std::atomic<int> status{0};
    const char* name = nullptr;  // static entry from fixed::Identify
    uint32_t pixels[kFace * kFace];

    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid, void** out) override {
        if (!out) return E_POINTER;
        *out = nullptr;
        if (iid != __uuidof(IUnknown)) return E_NOINTERFACE;
        *out = static_cast<IUnknown*>(this);
        AddRef();
        return S_OK;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return ++refs; }
    ULONG STDMETHODCALLTYPE Release() override {
        ULONG left = --refs;
        if (!left) delete this;
        return left;
    }
    static DWORD WINAPI Run(void* param) {
        auto* job = static_cast<PortraitJob*>(param);
        using Render = int(__cdecl*)(const char*, uint32_t*);
        HMODULE loader = GetModuleHandleA("DS2ModLoader.asi");
        auto render = loader ? reinterpret_cast<Render>(GetProcAddress(loader, "DS2RenderPartyPortrait")) : nullptr;
        const char* key = std::strchr(job->name, '/');
        job->status = render && key && render(key + 1, job->pixels) ? 1 : -1;
        job->Release();
        return 0;
    }
};

bool StartJob(IDirect3DTexture9* bound, const char* name) {
    Ref<PortraitJob> job;
    job.p = new (std::nothrow) PortraitJob;
    if (!job.p) return false;
    job->name = name;
    if (FAILED(bound->SetPrivateData(kPending, static_cast<IUnknown*>(job.p), sizeof(IUnknown*), D3DSPD_IUNKNOWN))) return false;
    job->AddRef();
    if (QueueUserWorkItem(PortraitJob::Run, job.p, WT_EXECUTEDEFAULT)) return true;
    job->Release();
    bound->FreePrivateData(kPending);
    return false;
}

bool BuildFixed(IDirect3DDevice9* dev, IDirect3DTexture9* bound, IDirect3DTexture9** out, bool model) {
    // The texture itself owns the positive or negative result. Never reuse
    // art across a slot change, resource release or address reuse.
    constexpr GUID fixedFailed = {0x152cdfd8, 0x4a7d, 0x4401, {0x9f, 0x96, 0xf0, 0xbb, 0xa1, 0x27, 0x14, 0x2c}};
    const GUID& checked = model ? kModelFailed : fixedFailed;
    DWORD marker = 1, size = sizeof(marker);
    if (SUCCEEDED(bound->GetPrivateData(checked, &marker, &size))) return false;
    LARGE_INTEGER start, end, freq;
    QueryPerformanceCounter(&start);
    Ref<PortraitJob> pending;
    size = sizeof(pending.p);
    if (model && SUCCEEDED(bound->GetPrivateData(kPending, &pending.p, &size))) {
        int status = pending->status.load();
        if (!status) return false;
        bound->FreePrivateData(kPending);
        bool ok = status > 0 && UploadFixed(dev, out, pending->pixels) &&
                  SUCCEEDED(bound->SetPrivateData(kModel, static_cast<IUnknown*>(*out), sizeof(IUnknown*), D3DSPD_IUNKNOWN));
        if (!ok) bound->SetPrivateData(checked, &marker, sizeof(marker), 0);
        QueryPerformanceCounter(&end);
        QueryPerformanceFrequency(&freq);
        ds2::log().Write("modelhd: %s %s, upload %.3f ms", pending->name, ok ? "attached 256" : "fallback",
                         (end.QuadPart - start.QuadPart) * 1000.0 / freq.QuadPart);
        return ok;
    }
    auto* src = hudtext::ShadowOfTwin(bound);
    if (!src) src = bound;
    D3DLOCKED_RECT lr{};
    if (FAILED(src->LockRect(0, &lr, nullptr, D3DLOCK_READONLY))) return false;
    uint8_t blocks[4096];
    const auto* data = static_cast<const uint8_t*>(lr.pBits);
    const char* name = fixed::Identify(data, lr.Pitch);
    if (name && !model)
        for (int i = 0; i < 16; ++i)
            std::memcpy(blocks + i * 256, data + i * lr.Pitch, 256);
    src->UnlockRect(0);
    if (!name) {
        bound->SetPrivateData(checked, &marker, sizeof(marker), 0);
        return false;
    }
    if (model) {
        if (!StartJob(bound, name)) bound->SetPrivateData(checked, &marker, sizeof(marker), 0);
        return false;
    }
    std::unique_ptr<uint32_t[]> pixels(new (std::nothrow) uint32_t[kFace * kFace]);
    // The HD pack's regenerated picture, or the game's own one enlarged when the pack is not installed.
    const bool art = pixels && fixed::LoadArt(name, pixels.get());
    bool ok = pixels && (art || fixed::Reconstruct(blocks, 256, pixels.get(), kFace)) && UploadFixed(dev, out, pixels.get()) &&
              SUCCEEDED(bound->SetPrivateData(kFaceOf, static_cast<IUnknown*>(*out), sizeof(IUnknown*), D3DSPD_IUNKNOWN));
    if (!ok) bound->SetPrivateData(checked, &marker, sizeof(marker), 0);
    QueryPerformanceCounter(&end);
    QueryPerformanceFrequency(&freq);
    ds2::log().Write("fixedhd: %s %s %.3f ms", name, !ok ? "fallback" : art ? "attached 256 from the HD pack" : "attached 256",
                     (end.QuadPart - start.QuadPart) * 1000.0 / freq.QuadPart);
    return ok;
}
} // namespace

bool Swap(IDirect3DDevice9* dev, IDirect3DBaseTexture9* base, bool isFixed, bool model) {
    if (!isFixed && !installed) return false;
    Ref<IDirect3DTexture9> face;
    DWORD size = sizeof(face.p);
    if (FAILED(base->GetPrivateData(model ? kModel : kFaceOf, &face.p, &size)) &&
        (!isFixed || !BuildFixed(dev, static_cast<IDirect3DTexture9*>(base), &face.p, model)))
        return false;
    if (!face.p || FAILED(dev->SetTexture(0, face.p))) return false;
    unsigned& count = model ? modelHits : isFixed ? fixedHits : hits;
    if (++count == 1 || count % 10000 == 0)
        ds2::log().Write("%s: HUD bound 256x256 portrait, draw %u", model ? "modelhd" : isFixed ? "fixedhd" : "facehd", count);
    return true;
}

void Device(IDirect3DDevice9* dev) {
    device = dev;
    renderThread = GetCurrentThreadId();
    hits = 0;
    fixedHits = 0;
    modelHits = 0;
}

void Install() {
    if (installed) return;   // (asked again when HudRender goes back to native while the game runs)
    if (ds2::ExeKind() == ds2::Exe::Steam23) {
        DWORD site = ds2::FindUnique("55 8B EC 81 EC 58 01 00 00 A1 ?? ?? ?? ?? 89 45 FC A1 ?? ?? ?? ?? 8B 80 4C 02 00 00");
        if (site != 0x4f25bb) return;
        grab = reinterpret_cast<Grab>(0x510b00);
        if (!ds2::RedirectCall(0x4f2c16, 0x510b00, reinterpret_cast<DWORD>(HookGrab), "facehd: Steam crop")) return;
        BYTE expect[9];
        std::memcpy(expect, reinterpret_cast<void*>(site), 9);
        build = static_cast<Build>(ds2::Detour(site, expect, 9, reinterpret_cast<void*>(HookBuild), "facehd: Steam generator"));
        installed = build != nullptr;
    } else if (ds2::ExeKind() == ds2::Exe::BrokenWorld) {
        resize = reinterpret_cast<Resize>(0x44712a);
        installed = ds2::RedirectCall(0x500c1b, 0x44712a, reinterpret_cast<DWORD>(HookResize), "facehd: BW pre-resize");
    }
}
} // namespace widescreen::faces
