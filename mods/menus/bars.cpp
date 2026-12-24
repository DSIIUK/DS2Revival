#include "bars.h"
#include "../common/patch.h"
#include <cmath>

namespace widescreen::menus {
namespace {

// MenuBars resources (default pool: released before every Reset and new device with the rest).
constexpr int kMaxBlurLevels = 4;
struct BlurLevel {
    IDirect3DTexture9* tex = nullptr;
    IDirect3DSurface9* surf = nullptr;
    UINT w = 0, h = 0;
};
BlurLevel g_level[kMaxBlurLevels];   // the picture halved again and again (linear StretchRect = a 2x2 box each step)
int g_levelCount = 0;
UINT g_levelCropW = 0, g_levelCropH = 0;
IDirect3DStateBlock9* g_barState = nullptr;
IDirect3DQuery9 *g_qDisjoint = nullptr, *g_qStart = nullptr, *g_qEnd = nullptr, *g_qFreq = nullptr;   // DS2_MENUBARS_STATS only

}  // namespace

void ReleaseBars() {
    for (BlurLevel& l : g_level) {
        if (l.surf) l.surf->Release();
        if (l.tex) l.tex->Release();
        l = BlurLevel();
    }
    g_levelCount = 0;
    g_levelCropW = g_levelCropH = 0;
    if (g_barState) g_barState->Release();
    g_barState = nullptr;
}

void ResetBars() {
    ReleaseBars();
    for (IDirect3DQuery9** q : {&g_qDisjoint, &g_qStart, &g_qEnd, &g_qFreq}) {   // (not in ReleaseBars: DrawBars calls that mid-measurement)
        if (*q) (*q)->Release();
        *q = nullptr;
    }
}

// A render target that is also a texture (default pool): the texture keeps one reference, the level-0 surface another.
bool CreateRenderTexture(IDirect3DDevice9* dev, UINT w, UINT h, D3DFORMAT fmt, IDirect3DTexture9** tex, IDirect3DSurface9** surf) {
    if (FAILED(dev->CreateTexture(w, h, 1, D3DUSAGE_RENDERTARGET, fmt, D3DPOOL_DEFAULT, tex, nullptr))) return false;
    if (FAILED((*tex)->GetSurfaceLevel(0, surf))) {
        (*tex)->Release();
        *tex = nullptr;
        return false;
    }
    return true;
}

namespace {
// ---- MenuBars: the side bars filled with the menu picture ---------------------------------------------------------------
struct BarVertex {
    float x, y, z, rhw;
    DWORD color;
    float u, v;
};

struct BarLook {
    float brightness;   // modulates the picture
    int levels;         // 0 = no blur (mirror); else the number of halvings (blur radius ~ 2^levels source pixels)
};
BarLook LookOf(MenuBars b) {
    switch (b) {
        case MenuBars::Blur: return {0.40f, 4};
        case MenuBars::BlurLight: return {0.62f, 2};
        default: return {0.45f, 0};
    }
}

// The four rectangles around the fitted menu rectangle, covered by one textured draw. Blur: the cropped picture (aspect-fill:
// the monitor's aspect, centred, top/bottom cropped on a wide screen) in its smallest level over the whole back buffer.
// Mirror: the upscaled menu picture, mirrored (address mode) beyond its own edges.
bool DrawBars(IDirect3DDevice9* dev, IDirect3DSurface9* bb, const D3DSURFACE_DESC& desc, const RECT& d, const BarFrame& frame) {
    const BarLook look = LookOf(frame.style);
    const float mw = static_cast<float>(desc.Width), mh = static_cast<float>(desc.Height);
    const float dw = static_cast<float>(d.right - d.left), dh = static_cast<float>(d.bottom - d.top);
    IDirect3DTexture9* tex = nullptr;
    if (look.levels > 0) {
        if (!frame.corner) return false;
        // aspect-fill crop in the game's picture
        LONG cw = static_cast<LONG>(frame.width), ch = static_cast<LONG>(frame.height);
        if (static_cast<LONGLONG>(desc.Width) * frame.height > static_cast<LONGLONG>(desc.Height) * frame.width) {
            ch = static_cast<LONG>(static_cast<LONGLONG>(frame.width) * desc.Height / desc.Width);
        } else {
            cw = static_cast<LONG>(static_cast<LONGLONG>(frame.height) * desc.Width / desc.Height);
        }
        if (ch < 2) ch = 2;
        if (cw < 2) cw = 2;
        RECT crop{(static_cast<LONG>(frame.width) - cw) / 2, (static_cast<LONG>(frame.height) - ch) / 2, 0, 0};
        crop.right = crop.left + cw;
        crop.bottom = crop.top + ch;
        if (g_levelCount != look.levels || g_levelCropW != static_cast<UINT>(cw) || g_levelCropH != static_cast<UINT>(ch)) {
            ReleaseBars();
            for (int i = 0; i < look.levels; ++i) {
                BlurLevel& l = g_level[i];
                l.w = static_cast<UINT>(cw) >> (i + 1);
                l.h = static_cast<UINT>(ch) >> (i + 1);
                if (l.w < 2) l.w = 2;
                if (l.h < 2) l.h = 2;
                if (!CreateRenderTexture(dev, l.w, l.h, desc.Format, &l.tex, &l.surf)) return false;
                g_levelCount = i + 1;
            }
            g_levelCropW = cw;
            g_levelCropH = ch;
        }
        if (FAILED(dev->StretchRect(frame.corner, &crop, g_level[0].surf, nullptr, D3DTEXF_LINEAR))) return false;
        for (int i = 1; i < look.levels; ++i)
            if (FAILED(dev->StretchRect(g_level[i - 1].surf, nullptr, g_level[i].surf, nullptr, D3DTEXF_LINEAR))) return false;
        tex = g_level[look.levels - 1].tex;
    } else {
        tex = frame.upscaled;
        if (!tex) return false;
    }
    if (!g_barState && FAILED(dev->CreateStateBlock(D3DSBT_ALL, &g_barState))) return false;

    // (x, y) in back-buffer pixels -> texture coordinates
    auto vertex = [&](float x, float y) {
        BarVertex v{x - 0.5f, y - 0.5f, 0.0f, 1.0f, 0, 0, 0};
        const DWORD g = static_cast<DWORD>(look.brightness * 255.0f + 0.5f);
        v.color = D3DCOLOR_XRGB(g, g, g);
        if (look.levels > 0) {
            v.u = x / mw;
            v.v = y / mh;
        } else {
            v.u = (x - d.left) / dw;
            v.v = (y - d.top) / dh;
        }
        return v;
    };
    const RECT parts[4] = {{0, 0, static_cast<LONG>(desc.Width), d.top},
                           {0, d.bottom, static_cast<LONG>(desc.Width), static_cast<LONG>(desc.Height)},
                           {0, d.top, d.left, d.bottom},
                           {d.right, d.top, static_cast<LONG>(desc.Width), d.bottom}};
    BarVertex verts[24];
    int n = 0;
    for (const RECT& r : parts) {
        if (r.right <= r.left || r.bottom <= r.top) continue;
        const float x0 = static_cast<float>(r.left), y0 = static_cast<float>(r.top), x1 = static_cast<float>(r.right),
                    y1 = static_cast<float>(r.bottom);
        verts[n++] = vertex(x0, y0);
        verts[n++] = vertex(x1, y0);
        verts[n++] = vertex(x0, y1);
        verts[n++] = vertex(x1, y0);
        verts[n++] = vertex(x1, y1);
        verts[n++] = vertex(x0, y1);
    }
    if (n == 0) return true;

    IDirect3DSurface9* target = nullptr;
    dev->GetRenderTarget(0, &target);
    D3DVIEWPORT9 oldVp{};
    dev->GetViewport(&oldVp);
    g_barState->Capture();
    if (target != bb) dev->SetRenderTarget(0, bb);
    const D3DTEXTUREADDRESS address = look.levels > 0 ? D3DTADDRESS_CLAMP : D3DTADDRESS_MIRROR;
    dev->SetRenderState(D3DRS_SEPARATEALPHABLENDENABLE, FALSE);
    dev->SetRenderState(D3DRS_ALPHABLENDENABLE, FALSE);
    dev->SetRenderState(D3DRS_ALPHATESTENABLE, FALSE);
    dev->SetRenderState(D3DRS_ZENABLE, D3DZB_FALSE);
    dev->SetRenderState(D3DRS_ZWRITEENABLE, FALSE);
    dev->SetRenderState(D3DRS_STENCILENABLE, FALSE);
    dev->SetRenderState(D3DRS_SCISSORTESTENABLE, FALSE);
    dev->SetRenderState(D3DRS_CULLMODE, D3DCULL_NONE);
    dev->SetRenderState(D3DRS_FILLMODE, D3DFILL_SOLID);
    dev->SetRenderState(D3DRS_FOGENABLE, FALSE);
    dev->SetRenderState(D3DRS_LIGHTING, FALSE);
    dev->SetRenderState(D3DRS_SPECULARENABLE, FALSE);
    dev->SetRenderState(D3DRS_SRGBWRITEENABLE, FALSE);
    dev->SetRenderState(D3DRS_COLORWRITEENABLE, 0xF);
    dev->SetVertexShader(nullptr);
    dev->SetPixelShader(nullptr);
    dev->SetFVF(D3DFVF_XYZRHW | D3DFVF_DIFFUSE | D3DFVF_TEX1);
    dev->SetTexture(0, tex);
    dev->SetTextureStageState(0, D3DTSS_COLOROP, D3DTOP_MODULATE);
    dev->SetTextureStageState(0, D3DTSS_COLORARG1, D3DTA_TEXTURE);
    dev->SetTextureStageState(0, D3DTSS_COLORARG2, D3DTA_DIFFUSE);
    dev->SetTextureStageState(0, D3DTSS_ALPHAOP, D3DTOP_SELECTARG1);
    dev->SetTextureStageState(0, D3DTSS_ALPHAARG1, D3DTA_DIFFUSE);
    dev->SetTextureStageState(0, D3DTSS_TEXCOORDINDEX, 0);
    dev->SetTextureStageState(0, D3DTSS_TEXTURETRANSFORMFLAGS, D3DTTFF_DISABLE);
    dev->SetTextureStageState(1, D3DTSS_COLOROP, D3DTOP_DISABLE);
    dev->SetTextureStageState(1, D3DTSS_ALPHAOP, D3DTOP_DISABLE);
    dev->SetSamplerState(0, D3DSAMP_MINFILTER, D3DTEXF_LINEAR);
    dev->SetSamplerState(0, D3DSAMP_MAGFILTER, D3DTEXF_LINEAR);
    dev->SetSamplerState(0, D3DSAMP_MIPFILTER, D3DTEXF_NONE);
    dev->SetSamplerState(0, D3DSAMP_ADDRESSU, address);
    dev->SetSamplerState(0, D3DSAMP_ADDRESSV, address);
    dev->SetSamplerState(0, D3DSAMP_SRGBTEXTURE, FALSE);
    D3DVIEWPORT9 vp{0, 0, desc.Width, desc.Height, 0.0f, 1.0f};
    dev->SetViewport(&vp);
    bool ok = false;
    if (SUCCEEDED(dev->BeginScene())) {
        ok = SUCCEEDED(dev->DrawPrimitiveUP(D3DPT_TRIANGLELIST, n / 3, verts, sizeof(BarVertex)));
        dev->EndScene();
    }
    g_barState->Apply();
    dev->SetViewport(&oldVp);
    if (target) {
        if (target != bb) dev->SetRenderTarget(0, target);
        target->Release();
    }
    return ok;
}

// Cost of the bars, logged once after 300 frames when the environment variable DS2_MENUBARS_STATS is set: CPU time of the calls and
// GPU time between two timestamp queries around them (the queries are polled right away, which stalls the CPU - measurement only).
struct BarStats {
    int frames = 0;
    double cpuMs = 0, gpuMs = 0;
    int gpuSamples = 0;
    bool done = false;
    int enabled = -1;
};
BarStats g_stats;

bool MakeQuery(IDirect3DDevice9* dev, D3DQUERYTYPE type, IDirect3DQuery9** q) { return *q || SUCCEEDED(dev->CreateQuery(type, q)); }

template <typename T>
bool PollQuery(IDirect3DQuery9* q, T* out) {
    for (int i = 0; i < 2000000; ++i) {
        HRESULT hr = q->GetData(out, sizeof(T), D3DGETDATA_FLUSH);
        if (hr == S_OK) return true;
        if (FAILED(hr)) return false;
    }
    return false;
}

}  // namespace

bool DrawBarsMeasured(IDirect3DDevice9* dev, IDirect3DSurface9* bb, const D3DSURFACE_DESC& desc, const RECT& d, const BarFrame& frame) {
    if (g_stats.enabled < 0) {
        char v[8] = "";
        g_stats.enabled = GetEnvironmentVariableA("DS2_MENUBARS_STATS", v, sizeof(v)) > 0 ? (v[0] == 'c' ? 2 : 1) : 0;   // "cpu": no GPU queries
    }
    if (!g_stats.enabled || g_stats.done) return DrawBars(dev, bb, desc, d, frame);
    bool gpu = g_stats.enabled == 1 && MakeQuery(dev, D3DQUERYTYPE_TIMESTAMPDISJOINT, &g_qDisjoint) && MakeQuery(dev, D3DQUERYTYPE_TIMESTAMP, &g_qStart) &&
               MakeQuery(dev, D3DQUERYTYPE_TIMESTAMP, &g_qEnd) && MakeQuery(dev, D3DQUERYTYPE_TIMESTAMPFREQ, &g_qFreq);
    LARGE_INTEGER f, t0, t1;
    QueryPerformanceFrequency(&f);
    if (gpu) {
        g_qDisjoint->Issue(D3DISSUE_BEGIN);
        g_qFreq->Issue(D3DISSUE_END);
        g_qStart->Issue(D3DISSUE_END);
    }
    QueryPerformanceCounter(&t0);
    bool ok = DrawBars(dev, bb, desc, d, frame);
    QueryPerformanceCounter(&t1);
    g_stats.cpuMs += (t1.QuadPart - t0.QuadPart) * 1000.0 / f.QuadPart;
    if (gpu) {
        g_qEnd->Issue(D3DISSUE_END);
        g_qDisjoint->Issue(D3DISSUE_END);
        BOOL disjoint = TRUE;
        UINT64 a = 0, b = 0, freq = 0;
        if (PollQuery(g_qDisjoint, &disjoint) && !disjoint && PollQuery(g_qStart, &a) && PollQuery(g_qEnd, &b) && PollQuery(g_qFreq, &freq) &&
            freq) {
            g_stats.gpuMs += static_cast<double>(b - a) * 1000.0 / static_cast<double>(freq);
            ++g_stats.gpuSamples;
        }
    }
    if (++g_stats.frames >= 300) {
        g_stats.done = true;
        ds2::log().Detail("display: MenuBars stats over %d frames: CPU %.3f ms/frame, GPU %.3f ms/frame (%d timestamp samples)", g_stats.frames,
                         g_stats.cpuMs / g_stats.frames, g_stats.gpuSamples ? g_stats.gpuMs / g_stats.gpuSamples : -1.0, g_stats.gpuSamples);
    }
    return ok;
}

}  // namespace widescreen::menus
