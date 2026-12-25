// Included in post.cpp with the world-target hooks. Keep game coordinates logical on
// the enlarged world target. Shadow maps, depth replay and the UI use native coordinates.
namespace ssaa {
bool requested = false;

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
