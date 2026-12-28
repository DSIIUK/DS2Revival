// Included in post.cpp with the world-target hooks. Keep game coordinates logical on
// the enlarged world target. Shadow maps, depth replay and the UI use native coordinates.
namespace ssaa {
bool requested = false;

// Check the actual size and colour/depth pair. Some drivers accept a bind but return empty depth.
bool TestDepth(IDirect3DDevice9* d) {
    D3DSURFACE_DESC desc{};
    HRESULT hr = g_ms.rt->GetDesc(&desc);
    const LONG w = LONG(desc.Width), h = LONG(desc.Height);
    const D3DRECT halves[] = {{0, 0, w / 2, h}, {w / 2, 0, w, h}};
    if (SUCCEEDED(hr)) hr = d->SetDepthStencilSurface(nullptr);
    if (SUCCEEDED(hr)) hr = d->SetRenderTarget(0, g_ms.rt);
    if (SUCCEEDED(hr)) hr = d->SetDepthStencilSurface(g_ms.ds);
    if (SUCCEEDED(hr)) hr = d->Clear(1, &halves[0], D3DCLEAR_ZBUFFER | D3DCLEAR_STENCIL, 0, .25f, 0);
    if (SUCCEEDED(hr)) hr = d->Clear(1, &halves[1], D3DCLEAR_ZBUFFER | D3DCLEAR_STENCIL, 0, .75f, 0);
    char why[96];
    bool ok = depthcopy::ReadHalves(d, g_ms.enlarged, hr, why);
    // The game's first clear may cover only part of the screen.
    if (ok) ok = SUCCEEDED(d->SetRenderTarget(0, g_ms.rt)) && SUCCEEDED(d->SetDepthStencilSurface(g_ms.ds)) &&
                 SUCCEEDED(d->Clear(0, nullptr, D3DCLEAR_ZBUFFER | D3DCLEAR_STENCIL, 0, 1.f, 0));
    ds2::log().Write("post: SSAA enlarged INTZ test: %s (%s)", ok ? "passed" : "failed", why);
    return ok;
}

void Failed(const char* step) {
    if (!g_ms.enlarged || g_ms.readFailed) return;
    g_ms.readFailed = true;
    ds2::log().Write("post: SSAA enlarged INTZ %s failed, depth replay from the next world clear", step);
}

bool Enlarged(IDirect3DDevice9* d) {
    return requested && g_rtMs && d == g_worldDev && !g_internal;
}
D3DVIEWPORT9 Double(D3DVIEWPORT9 v) {
    v.X *= 2;
    v.Y *= 2;
    v.Width *= 2;
    v.Height *= 2;
    return v;
}
RECT Double(RECT r) { return {2 * r.left, 2 * r.top, 2 * r.right, 2 * r.bottom}; }

// The hover rectangle tests the stencil silhouette drawn at double size. Read
// XYZRHW as four floats so the vertex shader can scale it before the resolve.
struct Screen {
    IDirect3DDevice9* dev = nullptr;
    float saved[4]{};
    static constexpr DWORD format = D3DFVF_XYZRHW | D3DFVF_DIFFUSE | D3DFVF_TEX1;

    bool Bind(IDirect3DDevice9* d, DWORD fvf) {
        D3DVIEWPORT9 v{};
        if (fvf != format || FAILED(d->GetViewport(&v)) || !v.Width || !v.Height ||
            FAILED(d->GetVertexShaderConstantF(0, saved, 1))) return false;
        IDirect3DVertexShader9* vs = nullptr;
        if (FAILED(d->GetVertexShader(&vs))) return false;
        if (vs) {
            vs->Release();
            return false;
        }
        const float x = 2.f / v.Width, y = -2.f / v.Height;
        const float clip[4] = {x, y, (.25f - v.X) * x - 1, (.25f - v.Y) * y + 1};
        dev = d;
        if (SUCCEEDED(d->SetFVF(D3DFVF_XYZW | D3DFVF_DIFFUSE | D3DFVF_TEX1)) &&
            SUCCEEDED(d->SetVertexShader(g_ms.screenVS)) && SUCCEEDED(d->SetVertexShaderConstantF(0, clip, 1))) return true;
        Restore();
        return false;
    }
    void Restore() {
        if (!dev) return;
        dev->SetVertexShaderConstantF(0, saved, 1);
        dev->SetVertexShader(nullptr);
        dev->SetFVF(format);
        dev = nullptr;
    }
    ~Screen() { Restore(); }
};

HRESULT STDMETHODCALLTYPE SetVp(IDirect3DDevice9*, const D3DVIEWPORT9*);
HRESULT STDMETHODCALLTYPE GetVp(IDirect3DDevice9*, D3DVIEWPORT9*);
HRESULT STDMETHODCALLTYPE SetRect(IDirect3DDevice9*, const RECT*);
HRESULT STDMETHODCALLTYPE GetRect(IDirect3DDevice9*, RECT*);
ds2::VtableHook setVp(47, reinterpret_cast<void*>(SetVp)), getVp(48, reinterpret_cast<void*>(GetVp));
ds2::VtableHook setRect(75, reinterpret_cast<void*>(SetRect)), getRect(76, reinterpret_cast<void*>(GetRect));

HRESULT STDMETHODCALLTYPE SetVp(IDirect3DDevice9* d, const D3DVIEWPORT9* v) {
    auto real = setVp.Original<decltype(&SetVp)>(d);
    if (!v || !Enlarged(d)) return real(d, v);
    auto scaled = Double(*v);
    return real(d, &scaled);
}
HRESULT STDMETHODCALLTYPE GetVp(IDirect3DDevice9* d, D3DVIEWPORT9* v) {
    HRESULT hr = getVp.Original<decltype(&GetVp)>(d)(d, v);
    if (SUCCEEDED(hr) && v && Enlarged(d)) {
        v->X /= 2;
        v->Y /= 2;
        v->Width /= 2;
        v->Height /= 2;
    }
    return hr;
}
HRESULT STDMETHODCALLTYPE SetRect(IDirect3DDevice9* d, const RECT* r) {
    auto real = setRect.Original<decltype(&SetRect)>(d);
    if (!r || !Enlarged(d)) return real(d, r);
    auto scaled = Double(*r);
    return real(d, &scaled);
}
HRESULT STDMETHODCALLTYPE GetRect(IDirect3DDevice9* d, RECT* r) {
    HRESULT hr = getRect.Original<decltype(&GetRect)>(d)(d, r);
    if (SUCCEEDED(hr) && r && Enlarged(d))
        *r = {r->left / 2, r->top / 2, r->right / 2, r->bottom / 2};
    return hr;
}
void Install(IDirect3DDevice9* d) {
    setVp.Install(d);
    getVp.Install(d);
    setRect.Install(d);
    getRect.Install(d);
}
}  // namespace ssaa
