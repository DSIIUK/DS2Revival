// Smooth edges for leaves, grass, fur and fences. Multisampling smooths the edges of triangles only; these edges are cut out of a texture by the
// alpha test, which keeps or drops whole pixels. While the world is drawn multisampled, such a draw gets a small pixel shader that turns the
// texture's alpha into the covered part of the pixel, and the driver is told to turn that into covered samples (alpha to coverage).
// Only draws whose fixed-function state is the game's ordinary cut-out material are changed: texture x light, nothing blended.
#pragma once
#include "cutout_shaders.h"

namespace cutout {
inline bool g_wanted = true;       // [Graphics] SmoothLeaves
inline float g_soon = 0.5f;        // how soon a smaller texture level's alpha is taken as an average (0.5 = fully from the second one on; closest to supersampling)
inline IDirect3DPixelShader9* g_ps = nullptr;
inline IDirect3DDevice9* g_madeFor = nullptr;
inline bool g_amd = false, g_ready = false;
inline unsigned g_draws = 0;

inline void ReleaseAll() {
    if (g_ps) g_ps->Release();
    g_ps = nullptr, g_madeFor = nullptr, g_ready = false;
}

// AMD's switch is a value of the point size, everyone else's (NVIDIA, Intel, DXVK) one of an unused tessellation state.
inline bool Ready(IDirect3DDevice9* dev) {
    if (g_madeFor == dev) return g_ready;
    ReleaseAll();
    g_madeFor = dev;
    D3DCAPS9 caps{};
    IDirect3D9* d3d = nullptr;
    D3DDEVICE_CREATION_PARAMETERS cp{};
    D3DADAPTER_IDENTIFIER9 id{};
    if (SUCCEEDED(dev->GetDeviceCaps(&caps)) && SUCCEEDED(dev->GetCreationParameters(&cp)) && SUCCEEDED(dev->GetDirect3D(&d3d))) {
        d3d->GetAdapterIdentifier(cp.AdapterOrdinal, 0, &id);
        g_amd = id.VendorId == 0x1002;
        D3DDISPLAYMODE mode{};
        d3d->GetAdapterDisplayMode(cp.AdapterOrdinal, &mode);
        const bool offered = g_amd || SUCCEEDED(d3d->CheckDeviceFormat(cp.AdapterOrdinal, cp.DeviceType, mode.Format, 0, D3DRTYPE_SURFACE,
                                                                       static_cast<D3DFORMAT>(MAKEFOURCC('A', 'T', 'O', 'C'))));
        g_ready = offered && (caps.PS20Caps.Caps & D3DPS20CAPS_GRADIENTINSTRUCTIONS) && SUCCEEDED(dev->CreatePixelShader(g_cutoutPS, &g_ps));
        d3d->Release();
    }
    ds2::log().Write("post: smooth leaf edges: %s", g_ready ? g_amd ? "on (A2M)" : "on (ATOC)" : "not offered by this driver");
    return g_ready;
}

class Draw {
    IDirect3DDevice9* m_dev = nullptr;
    DWORD m_ref = 0;

    void Coverage(bool on) {
        if (g_amd) m_dev->SetRenderState(D3DRS_POINTSIZE, on ? MAKEFOURCC('A', '2', 'M', '1') : MAKEFOURCC('A', '2', 'M', '0'));
        else m_dev->SetRenderState(D3DRS_ADAPTIVETESS_Y, on ? MAKEFOURCC('A', 'T', 'O', 'C') : 0);
    }

public:
    // `fvf`: the vertex format, when the caller has asked for it already.
    explicit Draw(IDirect3DDevice9* dev, DWORD fvf = 0xFFFFFFFF) {
        constexpr DWORD kFormat = D3DFVF_XYZ | D3DFVF_DIFFUSE | D3DFVF_TEX1;
        DWORD v = 0, ref = 0;
        if (!dev || (fvf != 0xFFFFFFFF && fvf != kFormat) || FAILED(dev->GetRenderState(D3DRS_ALPHATESTENABLE, &v)) || !v) return;
        auto rs = [&](D3DRENDERSTATETYPE t, DWORD want) { return SUCCEEDED(dev->GetRenderState(t, &v)) && v == want; };
        auto stage = [&](DWORD s, D3DTEXTURESTAGESTATETYPE t, DWORD want) { return SUCCEEDED(dev->GetTextureStageState(s, t, &v)) && v == want; };
        if (!rs(D3DRS_ALPHABLENDENABLE, FALSE) || !rs(D3DRS_ZWRITEENABLE, TRUE) || !rs(D3DRS_ALPHAFUNC, D3DCMP_GREATER) ||
            FAILED(dev->GetRenderState(D3DRS_ALPHAREF, &ref)) || !ref || ref > 254 ||
            !stage(0, D3DTSS_COLOROP, D3DTOP_MODULATE) || !stage(0, D3DTSS_COLORARG1, D3DTA_TEXTURE) || !stage(0, D3DTSS_COLORARG2, D3DTA_DIFFUSE) ||
            !stage(0, D3DTSS_ALPHAOP, D3DTOP_SELECTARG1) || !stage(0, D3DTSS_ALPHAARG1, D3DTA_TEXTURE) || !stage(1, D3DTSS_COLOROP, D3DTOP_DISABLE) ||
            !stage(0, D3DTSS_TEXCOORDINDEX, 0) || !stage(0, D3DTSS_TEXTURETRANSFORMFLAGS, D3DTTFF_DISABLE) || !rs(D3DRS_SPECULARENABLE, FALSE) ||
            (fvf != kFormat && (FAILED(dev->GetFVF(&fvf)) || fvf != kFormat))) return;
        IDirect3DPixelShader9* ps = nullptr;
        IDirect3DVertexShader9* vs = nullptr;
        dev->GetPixelShader(&ps), dev->GetVertexShader(&vs);
        const bool fixed = !ps && !vs;
        if (ps) ps->Release();
        if (vs) vs->Release();
        if (!fixed || !Ready(dev)) return;
        IDirect3DBaseTexture9* tex = nullptr;
        D3DSURFACE_DESC d{};
        if (FAILED(dev->GetTexture(0, &tex)) || !tex) return;
        const bool plain = tex->GetType() == D3DRTYPE_TEXTURE && SUCCEEDED(static_cast<IDirect3DTexture9*>(tex)->GetLevelDesc(0, &d));
        tex->Release();
        const float c[4] = {ref / 255.0f, g_soon, static_cast<float>(d.Width), static_cast<float>(d.Height)};
        if (!plain || FAILED(dev->SetPixelShaderConstantF(0, c, 1)) || FAILED(dev->SetPixelShader(g_ps))) return;
        m_dev = dev, m_ref = ref;
        dev->SetRenderState(D3DRS_ALPHAREF, 0);
        Coverage(true);
        ++g_draws;
    }
    ~Draw() {
        if (!m_dev) return;
        Coverage(false);
        m_dev->SetRenderState(D3DRS_ALPHAREF, m_ref);
        m_dev->SetPixelShader(nullptr);
    }
    Draw(const Draw&) = delete;
    Draw& operator=(const Draw&) = delete;
};
}  // namespace cutout
