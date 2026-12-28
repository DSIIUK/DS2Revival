// Inside post.cpp's anonymous namespace. Optional extra passes for SSAO=lit.
// All light data stays on the GPU. Track up to four moving emissive draws.
#pragma once

namespace radiance {
struct Target {
    IDirect3DTexture9* tex = nullptr;
    IDirect3DSurface9* rt = nullptr;
    IDirect3DPixelShader9* ps = nullptr;
    UINT w = 0, h = 0;

    bool Init(IDirect3DDevice9* dev, UINT width, UINT height, const DWORD* code) {
        w = width;
        h = height;
        return SUCCEEDED(dev->CreateTexture(w, h, 1, D3DUSAGE_RENDERTARGET, D3DFMT_A16B16G16R16F,
                                            D3DPOOL_DEFAULT, &tex, nullptr)) &&
               SUCCEEDED(tex->GetSurfaceLevel(0, &rt)) && SUCCEEDED(dev->CreatePixelShader(code, &ps));
    }
    void Drop() {
        Release(ps);
        Release(rt);
        Release(tex);
    }
    bool Draw(IDirect3DDevice9* dev) const {
        const float size[] = {1.f / w, 1.f / h, float(w), float(h)};
        return SUCCEEDED(dev->SetVertexShaderConstantF(0, size, 1)) && Pass(dev, rt, false, g_fullVS, ps);
    }
};

Target field, bins, lights, bloom, halo, incident, reflected;
IDirect3DSurface9* depth = nullptr;
bool recorded = false, failed = false;

struct Source {
    unsigned id = 0;
    DWORD last = 0;
    float x = 0, y = 0, z = 0;
    bool seen = false;
    bool shadow = false;
    float anchor[3]{};
};
Source sources[4];
Target moments, casters;
IDirect3DVertexShader9* atlasVS = nullptr;
IDirect3DVertexShader9* momentVS = nullptr;
IDirect3DSurface9* casterDepth = nullptr;
bool blendMoments = false;
constexpr DWORD lifetime = 240;

void BeginFrame() {
    recorded = false;
    for (auto& s : sources) {
        s.seen = s.shadow = false;
        if (s.id && GetTickCount() - s.last >= lifetime) s = {};
    }
}
void ReleaseAtlas() {
    for (auto& s : sources) s = {};
    moments.Drop();
    casters.Drop();
    Release(atlasVS);
    Release(momentVS);
    Release(casterDepth);
}
bool PrepareAtlas(IDirect3DDevice9* dev) {
    IDirect3D9* api = nullptr;
    D3DDEVICE_CREATION_PARAMETERS cp{};
    D3DDISPLAYMODE display{};
    blendMoments = SUCCEEDED(dev->GetCreationParameters(&cp)) && SUCCEEDED(dev->GetDisplayMode(0,&display)) &&
        SUCCEEDED(dev->GetDirect3D(&api)) && SUCCEEDED(api->CheckDeviceFormat(cp.AdapterOrdinal,cp.DeviceType,display.Format,
        D3DUSAGE_RENDERTARGET | D3DUSAGE_QUERY_POSTPIXELSHADER_BLENDING,D3DRTYPE_TEXTURE,D3DFMT_A16B16G16R16F));
    Release(api);
    if (!moments.Init(dev, 384, 768, g_surfaceMomentPS) ||
        !casters.Init(dev, 1152, 768, g_surfaceCasterPS) ||
        FAILED(dev->CreateVertexShader(g_surfaceMomentVS, &momentVS)) ||
        FAILED(dev->CreateVertexShader(g_surfaceAtlasVS, &atlasVS)) ||
        FAILED(dev->CreateDepthStencilSurface(casters.w, casters.h, D3DFMT_D16, D3DMULTISAMPLE_NONE, 0, FALSE, &casterDepth, nullptr)))
        return false;
    return SUCCEEDED(dev->ColorFill(moments.rt, nullptr, 0)) && SUCCEEDED(dev->ColorFill(casters.rt, nullptr, 0));
}

float Distance2(const Source& s, const D3DMATRIX& w) {
    float x = s.x-w._41, y = s.y-w._42, z = s.z-w._43;
    return x*x+y*y+z*z;
}

// Match each submitted emitter once. A short hold bridges a draw skipped by
// game culling, never moving a stale light with the camera. No game pointers.
int Claim(unsigned id, const D3DMATRIX& w) {
    DWORD age = 0;
    float nearest = 4.f;
    int best = -1, oldest = -1;
    for (int i = 0; i < 4; ++i) {
        auto& s = sources[i];
        if (s.seen) continue;
        float d = Distance2(s, w);
        if (s.id == id && d < nearest) { best = i; nearest = d; }
        DWORD elapsed = s.id ? GetTickCount() - s.last : ~0u;
        if (oldest < 0 || elapsed > age) { oldest = i; age = elapsed; }
    }
    return best < 0 ? oldest : best;
}

template<class Draw>
void Bake(IDirect3DDevice9* dev, unsigned id, Draw draw) {
    if (!id && !sources[0].id && !sources[1].id && !sources[2].id && !sources[3].id) return;
    D3DMATRIX w{};
    if (FAILED(dev->GetTransform(D3DTS_WORLD, &w))) return;
    if (FAILED(dev->SetDepthStencilSurface(nullptr))) return;
    if (FAILED(dev->SetVertexShader(id ? momentVS : atlasVS))) return;
    dev->SetRenderState(D3DRS_CULLMODE, D3DCULL_NONE);
    dev->SetRenderState(D3DRS_ALPHABLENDENABLE, FALSE);
    dev->SetRenderState(D3DRS_CLIPPING, TRUE);
    dev->SetRenderState(D3DRS_CLIPPLANEENABLE, 0);
    if (id) {
        int slot = Claim(id, w);
        if (slot < 0 || FAILED(dev->SetRenderTarget(0, moments.rt)) || FAILED(dev->SetPixelShader(moments.ps))) return;
        const float centre[4] = {w._41,w._42,w._43,0};
        if (FAILED(dev->SetVertexShaderConstantF(12, centre, 1))) return;
        dev->SetRenderState(D3DRS_ZENABLE, FALSE);
        // Mirrored UVs can put both blade faces at the same texel.
        if (blendMoments) {
            dev->SetRenderState(D3DRS_SEPARATEALPHABLENDENABLE, FALSE);
            dev->SetRenderState(D3DRS_SRCBLEND, D3DBLEND_ONE);
            dev->SetRenderState(D3DRS_DESTBLEND, D3DBLEND_ONE);
            dev->SetRenderState(D3DRS_BLENDOP, D3DBLENDOP_ADD);
            dev->SetRenderState(D3DRS_ALPHABLENDENABLE, TRUE);
        }
        Source& s = sources[slot];
        bool same = s.id == id && Distance2(s,w) < .64f && s.shadow;
        auto old = s;
        s = {};
        for (DWORD side = 0; side < 2; ++side) {
            D3DVIEWPORT9 vp{side*192, DWORD(slot)*192, 192, 192, 0, 1};
            float term[4] = {1,float(side),0,0};
            if (FAILED(dev->SetViewport(&vp)) || FAILED(dev->Clear(0,nullptr,D3DCLEAR_TARGET,0,1,0)) ||
                FAILED(dev->SetPixelShaderConstantF(0,term,1)) || FAILED(draw())) return;
        }
        s = {id,GetTickCount(),w._41,w._42,w._43,true,same};
        if (same) std::memcpy(s.anchor,old.anchor,sizeof(s.anchor));
        return;
    }
    // Capture opaque HD casters immediately. The game's dynamic vertex and
    // index buffers can be discarded before the end of the world pass.
    for (DWORD slot = 0; slot < 4; ++slot) {
        auto& s = sources[slot];
        if (!s.id || Distance2(s,w) > 9.f) continue;
        if (FAILED(dev->SetRenderTarget(0, casters.rt)) || FAILED(dev->SetDepthStencilSurface(casterDepth)) ||
            FAILED(dev->SetPixelShader(casters.ps))) return;
        if (!s.shadow) {
            D3DRECT row{0,LONG(slot*192),LONG(casters.w),LONG((slot+1)*192)};
            if (FAILED(dev->Clear(1,&row,D3DCLEAR_TARGET|D3DCLEAR_ZBUFFER,0,1,0))) return;
            s.anchor[0] = s.x;
            s.anchor[1] = s.y + 1.5f;
            s.anchor[2] = s.z;
        }
        float anchor[4] = {s.anchor[0],s.anchor[1],s.anchor[2],1};
        if (FAILED(dev->SetVertexShaderConstantF(12,anchor,1))) return;
        dev->SetRenderState(D3DRS_ZWRITEENABLE, TRUE);
        for (DWORD face = 0; face < 6; ++face) {
            float basis[3][4]{};
            basis[0][(face+1)%3] = basis[1][(face+2)%3] = .25f;
            basis[2][face%3] = face < 3 ? .25f : -.25f;
            D3DVIEWPORT9 vp{face*192,slot*192,192,192,0,1};
            if (FAILED(dev->SetViewport(&vp)) || FAILED(dev->SetVertexShaderConstantF(13,basis[0],3)) ||
                FAILED(draw())) return;
        }
        s.shadow = true;
    }
}

bool WorldLights(IDirect3DDevice9* dev, const D3DMATRIX& v) {
    float eye[4][4]{}, offsets[4][4]{};
    bool live = false;
    for (int i=0; i<4; ++i) {
        const auto& s = sources[i];
        if (!s.id) continue;
        DWORD age = s.seen ? 0 : GetTickCount()-s.last;
        if (age>=lifetime) continue;
        live = true;
        for (int j=0;j<3;++j)
            eye[i][j]=s.x*v.m[0][j]+s.y*v.m[1][j]+s.z*v.m[2][j]+v.m[3][j];
        eye[i][3]=1.f-float(age)/lifetime;
        offsets[i][0]=s.x-s.anchor[0];
        offsets[i][1]=s.y-s.anchor[1];
        offsets[i][2]=s.z-s.anchor[2];
        offsets[i][3]=s.shadow ? 1.f : 0.f;
    }
    return SUCCEEDED(dev->SetPixelShaderConstantF(11,eye[0],4)) &&
           SUCCEEDED(dev->SetPixelShaderConstantF(15,offsets[0],4)) && live;
}

void ReleaseResources() {
    for (Target* target : {&field, &bins, &lights, &bloom, &halo, &incident, &reflected}) target->Drop();
    ReleaseAtlas();
    Release(depth);
    failed = recorded = false;
}

bool Prepare(IDirect3DDevice9* dev) {
    if (failed) return false;
    if (depth) return true;
    if (!field.Init(dev, 384, 216, g_surfaceFieldPS) ||
        !PrepareAtlas(dev) || !bins.Init(dev, 32, 64, g_ssaoBinPS) || !lights.Init(dev, 4, 8, g_ssaoMergePS) ||
        !bloom.Init(dev, field.w, field.h, g_ssaoBloomPS) ||
        !halo.Init(dev, field.w, field.h, g_ssaoHaloPS) ||
        !incident.Init(dev, field.w, field.h, g_ssaoLightPS) ||
        !reflected.Init(dev, field.w, field.h, g_ssaoReflectPS) ||
        FAILED(dev->CreateDepthStencilSurface(field.w, field.h, D3DFMT_D16, D3DMULTISAMPLE_NONE, 0, FALSE, &depth, nullptr))) {
        ReleaseResources();
        failed = true;
        ds2::log().Write("post: auxiliary lighting unavailable, using world lighting only");
        return false;
    }
    ds2::log().Write("post: HD material field %ux%u, 4 world emitters with posed shadows", field.w, field.h);
    return true;
}

// Called inside Material's state block, after the actual draw. Render targets and
// depth are not in D3DSBT_ALL. Restore them explicitly before the depth replay.
template<class Draw>
void Record(IDirect3DDevice9* dev, unsigned emitter, Draw draw) {
    if (g_internal || !Prepare(dev)) return;
    IDirect3DSurface9 *rt = nullptr, *ds = nullptr;
    g_internal = true;
    D3DVIEWPORT9 vp{};
    D3DSURFACE_DESC d{};
    if (SUCCEEDED(dev->GetRenderTarget(0, &rt)) && SUCCEEDED(dev->GetDepthStencilSurface(&ds)) &&
        SUCCEEDED(dev->GetViewport(&vp)) && SUCCEEDED(rt->GetDesc(&d)) &&
        !vp.X && !vp.Y && vp.Width == d.Width && vp.Height == d.Height &&
        (g_rtMs ? rt == g_ms.rt : ds == g_depthS)) {
        dev->SetDepthStencilSurface(nullptr);
        bool ok = SUCCEEDED(dev->SetRenderTarget(0, field.rt)) && SUCCEEDED(dev->SetDepthStencilSurface(depth)) &&
                  SUCCEEDED(dev->SetPixelShader(field.ps));
        dev->SetRenderState(D3DRS_SCISSORTESTENABLE, FALSE);
        dev->SetRenderState(D3DRS_ALPHATESTENABLE, FALSE);
        dev->SetRenderState(D3DRS_STENCILENABLE, FALSE);
        dev->SetRenderState(D3DRS_FOGENABLE, FALSE);
        dev->SetRenderState(D3DRS_COLORWRITEENABLE, 15);
        dev->SetRenderState(D3DRS_SRGBWRITEENABLE, FALSE);
        dev->SetRenderState(D3DRS_ZENABLE, D3DZB_TRUE);
        dev->SetRenderState(D3DRS_ZFUNC, D3DCMP_LESSEQUAL);
        if (ok && !recorded) ok = SUCCEEDED(dev->Clear(0, nullptr, D3DCLEAR_TARGET | D3DCLEAR_ZBUFFER, 0, 1, 0));
        if (ok && SUCCEEDED(draw())) {
            recorded = true;
            Bake(dev, emitter, draw);
        }
        dev->SetDepthStencilSurface(nullptr);
        dev->SetRenderTarget(0, rt);
        dev->SetDepthStencilSurface(ds);
        dev->SetViewport(&vp);
    }
    Release(rt);
    Release(ds);
    g_internal = false;
}

bool Illuminate(IDirect3DDevice9* dev, const float* metrics, const D3DMATRIX& view, IDirect3DTexture9* sceneDepth) {
    bool live = depth && WorldLights(dev, view);
    if (!recorded && live && FAILED(dev->ColorFill(field.rt, nullptr, 0))) live = false;
    DWORD fog = 0;
    dev->GetRenderState(D3DRS_FOGCOLOR, &fog);
    const float mood[] = {float((fog >> 16) & 255) / 255, float((fog >> 8) & 255) / 255,
                          float(fog & 255) / 255, recorded || live ? 1.f : 0.f};
    dev->SetPixelShaderConstantF(9, mood, 1);
    static DWORD previous = ~0u;
    static int count = 0;
    if (previous != fog && count < 12) {
        ds2::log().Write("post: world lighting, fog colour %08lx", fog);
        previous = fog;
        ++count;
    }
    if (!recorded && !live) {
        for (DWORD slot = 2; slot <= 6; ++slot) Sampler(dev, slot, g_color, D3DTEXF_POINT);
        return true;
    }
    if (!Sampler(dev, 6, sceneDepth, D3DTEXF_POINT)) return false;
    Sampler(dev, 2, field.tex, D3DTEXF_POINT);
    Sampler(dev, 7, moments.tex, D3DTEXF_POINT);
    Sampler(dev, 8, casters.tex, D3DTEXF_POINT);
    if (live) {
        bins.Draw(dev);
        Sampler(dev, 3, bins.tex, D3DTEXF_POINT);
        lights.Draw(dev);
    }
    Sampler(dev, 3, lights.tex, D3DTEXF_POINT);
    if (!incident.Draw(dev)) return false;
    Sampler(dev, 4, g_color, D3DTEXF_LINEAR);
    if (!reflected.Draw(dev) || !bloom.Draw(dev)) return false;
    Sampler(dev, 5, bloom.tex, D3DTEXF_POINT);
    halo.Draw(dev);
    Sampler(dev, 3, incident.tex, D3DTEXF_POINT);
    Sampler(dev, 4, reflected.tex, D3DTEXF_POINT);
    Sampler(dev, 5, halo.tex, D3DTEXF_POINT);
    dev->SetVertexShaderConstantF(0, metrics, 1);
    return true;
}
}  // namespace radiance
