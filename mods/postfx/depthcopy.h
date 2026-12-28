// A multisampled depth buffer copied into a readable texture with the ordinary copy command, for a Direct3D that offers neither RESZ nor NVIDIA's
// call: DXVK on an NVIDIA card (Linux, or DXVK's d3d9.dll on Windows). Windows' own Direct3D refuses such a copy, DXVK carries it out, but only
// outside a scene and only between equal formats when samples have to be combined. So: samples combined in the game's own format, then copied into
// the INTZ texture. Whether that really delivers the depth is measured once per device on a 64x64 picture, not guessed from names or versions.
#pragma once
#include <windows.h>
#include <d3d9.h>
#include <cstdio>
#include <cstdlib>


namespace depthcopy {
inline IDirect3DSurface9 *g_from = nullptr, *g_mid = nullptr, *g_to = nullptr;   // multisampled (not ours), single-sampled in the same format, the INTZ texture's

template <class T>
void Drop(T*& p) {
    if (p) p->Release();
    p = nullptr;
}

inline HRESULT Run(IDirect3DDevice9* dev, IDirect3DSurface9* from, IDirect3DSurface9* mid, IDirect3DSurface9* to) {
    const bool scene = SUCCEEDED(dev->EndScene());
    HRESULT hr = dev->StretchRect(from, nullptr, mid, nullptr, D3DTEXF_NONE);
    if (SUCCEEDED(hr)) hr = dev->StretchRect(mid, nullptr, to, nullptr, D3DTEXF_NONE);
    if (scene) dev->BeginScene();
    return hr;
}

// Read the two depths back with a plain textured draw. Also used on the enlarged SSAA buffer.
inline bool ReadHalves(IDirect3DDevice9* dev, IDirect3DTexture9* tex, HRESULT hr, char (&why)[96]);

inline bool Test(IDirect3DDevice9* dev, D3DFORMAT format, D3DMULTISAMPLE_TYPE samples, char (&why)[96]) {
    constexpr UINT kSize = 64;
    IDirect3DSurface9 *color = nullptr, *from = nullptr, *mid = nullptr, *to = nullptr;
    IDirect3DTexture9* tex = nullptr;
    HRESULT hr = dev->CreateRenderTarget(kSize, kSize, D3DFMT_A8R8G8B8, samples, 0, FALSE, &color, nullptr);
    if (SUCCEEDED(hr)) hr = dev->CreateDepthStencilSurface(kSize, kSize, format, samples, 0, FALSE, &from, nullptr);
    if (SUCCEEDED(hr)) hr = dev->CreateDepthStencilSurface(kSize, kSize, format, D3DMULTISAMPLE_NONE, 0, FALSE, &mid, nullptr);
    if (SUCCEEDED(hr)) hr = dev->CreateTexture(kSize, kSize, 1, D3DUSAGE_DEPTHSTENCIL, static_cast<D3DFORMAT>(MAKEFOURCC('I', 'N', 'T', 'Z')), D3DPOOL_DEFAULT, &tex, nullptr);
    if (SUCCEEDED(hr)) hr = tex->GetSurfaceLevel(0, &to);
    if (SUCCEEDED(hr)) hr = dev->SetRenderTarget(0, color);
    if (SUCCEEDED(hr)) hr = dev->SetDepthStencilSurface(from);
    if (SUCCEEDED(hr)) {
        const D3DRECT halves[2] = {{0, 0, kSize / 2, kSize}, {kSize / 2, 0, kSize, kSize}};
        hr = dev->Clear(1, &halves[0], D3DCLEAR_ZBUFFER, 0, 0.25f, 0);
        if (SUCCEEDED(hr)) hr = dev->Clear(1, &halves[1], D3DCLEAR_ZBUFFER, 0, 0.75f, 0);
        if (SUCCEEDED(hr)) hr = Run(dev, from, mid, to);
    }
    const bool ok = ReadHalves(dev, tex, hr, why);
    Drop(color), Drop(from), Drop(mid), Drop(to), Drop(tex);
    return ok;
}

inline bool ReadHalves(IDirect3DDevice9* dev, IDirect3DTexture9* tex, HRESULT hr, char (&why)[96]) {
    constexpr UINT kSize = 64;
    IDirect3DSurface9 *shown = nullptr, *read = nullptr;
    int left = -1, right = -1;
    if (SUCCEEDED(hr)) hr = dev->CreateRenderTarget(kSize, kSize, D3DFMT_A8R8G8B8, D3DMULTISAMPLE_NONE, 0, FALSE, &shown, nullptr);
    if (SUCCEEDED(hr)) hr = dev->CreateOffscreenPlainSurface(kSize, kSize, D3DFMT_A8R8G8B8, D3DPOOL_SYSTEMMEM, &read, nullptr);
    if (SUCCEEDED(hr)) hr = dev->SetDepthStencilSurface(nullptr);
    if (SUCCEEDED(hr)) hr = dev->SetRenderTarget(0, shown);
    if (SUCCEEDED(hr)) hr = dev->SetTexture(0, tex);
    if (SUCCEEDED(hr)) {
        struct Corner { float x, y, z, w, u, v; };
        constexpr float a = -0.5f, b = kSize - 0.5f;
        const Corner quad[4] = {{a, a, 0, 1, 0, 0}, {b, a, 0, 1, 1, 0}, {a, b, 0, 1, 0, 1}, {b, b, 0, 1, 1, 1}};
        dev->SetVertexShader(nullptr);
        dev->SetPixelShader(nullptr);
        dev->SetFVF(D3DFVF_XYZRHW | D3DFVF_TEX1);
        const DWORD states[][2] = {{D3DRS_ZENABLE, D3DZB_FALSE}, {D3DRS_ALPHABLENDENABLE, FALSE}, {D3DRS_ALPHATESTENABLE, FALSE}, {D3DRS_STENCILENABLE, FALSE}, {D3DRS_FOGENABLE, FALSE},
            {D3DRS_SCISSORTESTENABLE, FALSE}, {D3DRS_CULLMODE, D3DCULL_NONE}, {D3DRS_COLORWRITEENABLE, 0xF}, {D3DRS_SRGBWRITEENABLE, FALSE}, {D3DRS_CLIPPLANEENABLE, 0}, {D3DRS_SPECULARENABLE, FALSE}};
        for (const auto& s : states) dev->SetRenderState(static_cast<D3DRENDERSTATETYPE>(s[0]), s[1]);
        dev->SetTextureStageState(0, D3DTSS_COLOROP, D3DTOP_SELECTARG1);
        dev->SetTextureStageState(0, D3DTSS_COLORARG1, D3DTA_TEXTURE);
        dev->SetTextureStageState(0, D3DTSS_ALPHAOP, D3DTOP_DISABLE);
        dev->SetTextureStageState(0, D3DTSS_TEXCOORDINDEX, 0);
        dev->SetTextureStageState(0, D3DTSS_TEXTURETRANSFORMFLAGS, D3DTTFF_DISABLE);
        dev->SetTextureStageState(1, D3DTSS_COLOROP, D3DTOP_DISABLE);
        dev->SetSamplerState(0, D3DSAMP_MINFILTER, D3DTEXF_POINT);
        dev->SetSamplerState(0, D3DSAMP_MAGFILTER, D3DTEXF_POINT);
        dev->SetSamplerState(0, D3DSAMP_MIPFILTER, D3DTEXF_NONE);
        dev->SetSamplerState(0, D3DSAMP_SRGBTEXTURE, FALSE);
        dev->Clear(0, nullptr, D3DCLEAR_TARGET, 0, 1.0f, 0);
        hr = dev->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2, quad, sizeof(Corner));
        dev->SetTexture(0, nullptr);
        if (SUCCEEDED(hr)) hr = dev->GetRenderTargetData(shown, read);
        D3DLOCKED_RECT r{};
        if (SUCCEEDED(hr) && SUCCEEDED(hr = read->LockRect(&r, nullptr, D3DLOCK_READONLY))) {
            const DWORD* row = reinterpret_cast<const DWORD*>(static_cast<const char*>(r.pBits) + r.Pitch * (kSize / 2));
            left = row[kSize / 4] >> 16 & 0xFF;
            right = row[kSize * 3 / 4] >> 16 & 0xFF;
            read->UnlockRect();
        }
    }
    sprintf_s(why, "0x%08lX, depths %d and %d of 64 and 191", static_cast<unsigned long>(hr), left, right);
    Drop(shown), Drop(read);
    return SUCCEEDED(hr) && std::abs(left - 64) <= 2 && std::abs(right - 191) <= 2;
}

inline void Release() {
    Drop(g_mid), Drop(g_to);
    g_from = nullptr;
}

// `from` stays the caller's and must live until Release. The device's targets and states are put back by the caller.
inline bool Use(IDirect3DDevice9* dev, IDirect3DSurface9* from, IDirect3DTexture9* to) {
    Release();
    D3DSURFACE_DESC d{};
    char why[96] = "";
    if (!from || !to || FAILED(from->GetDesc(&d))) return false;
    bool ok = Test(dev, d.Format, d.MultiSampleType, why);
    if (ok) ok = SUCCEEDED(to->GetSurfaceLevel(0, &g_to)) && SUCCEEDED(dev->CreateDepthStencilSurface(d.Width, d.Height, d.Format, D3DMULTISAMPLE_NONE, 0, FALSE, &g_mid, nullptr));
    ds2::log().Write("post: SSAO: depth with the copy command: %s (test: %s)", ok ? "works" : "not here", why);
    if (!ok) Release();
    else g_from = from;
    return ok;
}

inline HRESULT Copy(IDirect3DDevice9* dev) { return g_from ? Run(dev, g_from, g_mid, g_to) : D3DERR_INVALIDCALL; }
}  // namespace depthcopy
