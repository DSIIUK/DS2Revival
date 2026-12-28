// Shader model 3 lighting for explicitly authored glTF surfaces. The original CPU skinning,
// depth, alpha test and per-vertex game light still drive the draw.
#include "../common/plugin.h"
#include "../common/hd_surface.h"
#include "../common/d3dflip.h"
#include "surface.h"
#include "surface_shaders.h"
#include <vector>
#include <cstdio>

namespace gfx::surface {
namespace {
struct Map {
    hd::Surface key;
    const wchar_t* path;
    IDirect3DTexture9* texture = nullptr;
    IDirect3DTexture9* emission = nullptr;
    bool tried = false;
};
std::vector<Map> maps;
IDirect3DVertexShader9* vs = nullptr;
IDirect3DPixelShader9* ps = nullptr;
bool triedShaders = false;
constexpr GUID tag = {0x8734411d, 0x378a, 0x4db3, {0x90, 0x18, 0x38, 0x15, 0x51, 0x30, 0x21, 0x91}};

template<class T> void Drop(T*& p) {
    if (p) p->Release();
    p = nullptr;
}

bool MatchSize(const hd::Surface& a, const hd::Surface& b) {
    return a.width == b.width && a.height == b.height && a.bgra == b.bgra;
}

// Read non-dynamic textures of registered dimensions once. Store an index, never
// a texture pointer (the game's texture allocator can reuse addresses).
unsigned Identify(IDirect3DTexture9* tx) {
    DWORD n = sizeof(unsigned);
    unsigned index = 0;
    if (SUCCEEDED(tx->GetPrivateData(tag, &index, &n)) && n == sizeof(index)) return index;
    D3DSURFACE_DESC d{};
    if (FAILED(tx->GetLevelDesc(0, &d)) || d.Usage & (D3DUSAGE_DYNAMIC | D3DUSAGE_RENDERTARGET) ||
        (d.Format != D3DFMT_DXT5 && d.Format != D3DFMT_A8R8G8B8)) return 0;
    hd::Surface id;
    id.width = d.Width;
    id.height = d.Height;
    id.bgra = d.Format == D3DFMT_A8R8G8B8;
    bool candidate = false;
    for (const auto& m : maps) if (MatchSize(id, m.key)) { candidate = true; break; }
    if (candidate) {
        D3DLOCKED_RECT lock{};
        IDirect3DTexture9* readable = ds2::d3dhub::flip::impl::ShadowOf(tx);   // (low latency mode: the bound texture is in video memory and cannot be read)
        if (FAILED(readable->LockRect(0, &lock, nullptr, D3DLOCK_READONLY))) return 0;
        id.Identify(static_cast<const uint8_t*>(lock.pBits), lock.Pitch);
        readable->UnlockRect(0);
        for (unsigned i = 0; i < maps.size(); ++i) {
            const auto& key = maps[i].key;
            if (!MatchSize(id, key) || key.a != id.a || key.b != id.b) continue;
            if (index) {
                ds2::log().Write("SKIP glTF lighting: multiple surfaces for base %08x", id.a);
                index = 0;
                break;
            }
            index = i + 1;
        }
    }
    tx->SetPrivateData(tag, &index, sizeof(index), 0);
    return index;
}

// The file holds R, G, B, A. Not every driver takes D3DFMT_A8B8G8R8 (AMD's refuses it), so red and blue change places here.
bool ReadChain(IDirect3DDevice9* dev, FILE* f, UINT w, UINT h, IDirect3DTexture9** out) {
    HRESULT hr = dev->CreateTexture(w, h, 0, 0, D3DFMT_A8R8G8B8, D3DPOOL_MANAGED, out, nullptr);
    bool ok = SUCCEEDED(hr);
    for (UINT i = 0; ok && i < (*out)->GetLevelCount(); ++i) {
        D3DLOCKED_RECT l{};
        if (FAILED(hr = (*out)->LockRect(i, &l, nullptr, 0))) { ok = false; break; }
        for (UINT y = 0; ok && y < h; ++y) {
            auto* row = reinterpret_cast<uint32_t*>(static_cast<BYTE*>(l.pBits) + l.Pitch * y);
            ok = fread(row, 4, w, f) == w;
            for (UINT x = 0; ok && x < w; ++x) row[x] = (row[x] & 0xFF00FF00) | (row[x] >> 16 & 0xFF) | (row[x] & 0xFF) << 16;
        }
        ok = SUCCEEDED((*out)->UnlockRect(i)) && ok;
        if (w > 1) w /= 2;
        if (h > 1) h /= 2;
    }
    if (!ok) ds2::log().Write("glTF lighting: a %ux%u map was not read (0x%08lX)", w, h, static_cast<unsigned long>(hr));
    return ok;
}

bool Load(IDirect3DDevice9* dev, Map& m) {
    if (!triedShaders) {
        triedShaders = true;
        if (FAILED(dev->CreateVertexShader(g_surfaceSurfaceVS, &vs)) || FAILED(dev->CreatePixelShader(g_surfaceSurfacePS, &ps)))
            ds2::log().Write("SKIP glTF lighting: shader model 3 unavailable");
    }
    if (!vs || !ps) return false;
    if (m.tried) return m.texture != nullptr;
    m.tried = true;
    FILE* f = nullptr;
    if (_wfopen_s(&f, m.path, L"rb")) return false;
    hd::Surface header;
    bool ok = fread(&header, sizeof header, 1, f) == 1 && !std::memcmp(&header, &m.key, sizeof header) &&
              ReadChain(dev, f, header.mapWidth, header.mapHeight, &m.texture) &&
              (!header.emitWidth || ReadChain(dev, f, header.emitWidth, header.emitHeight, &m.emission));
    fclose(f);
    if (!ok) {
        Drop(m.texture);
        Drop(m.emission);
    }
    ds2::log().Write("glTF lighting: %08x %ux%u emission %ux%u %s", m.key.a, m.key.mapWidth, m.key.mapHeight,
                      m.key.emitWidth, m.key.emitHeight, ok ? "ready" : "SKIP");
    return ok;
}
}  // namespace

void Discover() {
    HMODULE loader = GetModuleHandleW(L"DS2ModLoader.asi");
    if (!loader) return;
    using Lookup = const wchar_t* (__cdecl*)(unsigned, hd::Surface*);
    auto lookup = reinterpret_cast<Lookup>(GetProcAddress(loader, "DS2SurfaceV2"));
    if (!lookup) return;
    for (unsigned i = 0;; ++i) {
        hd::Surface key;
        const wchar_t* path = lookup(i, &key);
        if (!path) break;
        auto valid = [](uint32_t n) { return n && !(n & (n - 1)) && n <= 2048; };
        if (key.version == 2 && valid(key.mapWidth) && valid(key.mapHeight) &&
            ((!key.emitWidth && !key.emitHeight) || (valid(key.emitWidth) && valid(key.emitHeight))))
            maps.push_back({key, path});
    }
    if (Active()) ds2::log().Write("glTF lighting: %u authored surfaces", unsigned(maps.size()));
}

void ReleaseAll() {
    for (auto& m : maps) {
        Drop(m.texture);
        Drop(m.emission);
    }
    maps.clear();
    Drop(vs);
    Drop(ps);
    triedShaders = false;
}

bool Active() { return !maps.empty(); }

Material::Material(IDirect3DDevice9* dev) {
    if (!dev || maps.empty()) return;
    DWORD fvf = 0, blend = 0, write = 0, op = 0;
    if (FAILED(dev->GetFVF(&fvf)) || fvf != (D3DFVF_XYZ | D3DFVF_DIFFUSE | D3DFVF_TEX1) ||
        FAILED(dev->GetRenderState(D3DRS_ALPHABLENDENABLE, &blend)) || blend ||
        FAILED(dev->GetRenderState(D3DRS_ZWRITEENABLE, &write)) || !write ||
        FAILED(dev->GetTextureStageState(0, D3DTSS_COLOROP, &op)) || op != D3DTOP_MODULATE) return;
    IDirect3DBaseTexture9* base = nullptr;
    if (FAILED(dev->GetTexture(0, &base)) || !base) return;
    unsigned index = base->GetType() == D3DRTYPE_TEXTURE ? Identify(static_cast<IDirect3DTexture9*>(base)) : 0;
    base->Release();
    if (!index || index > maps.size()) return;
    auto stage = [dev](DWORD slot, D3DTEXTURESTAGESTATETYPE field, DWORD expected) {
        DWORD value = 0;
        return SUCCEEDED(dev->GetTextureStageState(slot, field, &value)) && value == expected;
    };
    if (!stage(0, D3DTSS_COLORARG1, D3DTA_TEXTURE) || !stage(0, D3DTSS_COLORARG2, D3DTA_DIFFUSE) ||
        !stage(0, D3DTSS_ALPHAOP, D3DTOP_SELECTARG1) || !stage(0, D3DTSS_ALPHAARG1, D3DTA_TEXTURE) ||
        !stage(1, D3DTSS_COLOROP, D3DTOP_DISABLE) || !stage(0, D3DTSS_TEXCOORDINDEX, 0) ||
        !stage(0, D3DTSS_TEXTURETRANSFORMFLAGS, D3DTTFF_DISABLE)) return;
    IDirect3DVertexShader9* oldVs = nullptr;
    IDirect3DPixelShader9* oldPs = nullptr;
    bool fixed = SUCCEEDED(dev->GetVertexShader(&oldVs)) && SUCCEEDED(dev->GetPixelShader(&oldPs)) && !oldVs && !oldPs;
    Drop(oldVs);
    Drop(oldPs);
    Map& map = maps[index - 1];
    if (!fixed || !Load(dev, map)) return;
    D3DMATRIX w, v, p;
    if (FAILED(dev->GetTransform(D3DTS_WORLD, &w)) || FAILED(dev->GetTransform(D3DTS_VIEW, &v)) ||
        FAILED(dev->GetTransform(D3DTS_PROJECTION, &p)) || FAILED(dev->CreateStateBlock(D3DSBT_ALL, &state))) return;
    if (map.emission) source = index;
    const float emissive[4] = {map.emission ? 1.0f : 0.0f, 0, 0, 0};
    if (FAILED(dev->SetPixelShaderConstantF(0, emissive, 1)) ||
        FAILED(dev->SetTexture(2, map.emission ? map.emission : map.texture)) ||
        FAILED(dev->SetVertexShader(vs)) || FAILED(dev->SetPixelShader(ps)) ||
        FAILED(dev->SetVertexShaderConstantF(0, &w._11, 4)) || FAILED(dev->SetVertexShaderConstantF(4, &v._11, 4)) ||
        FAILED(dev->SetVertexShaderConstantF(8, &p._11, 4)) || FAILED(dev->SetTexture(1, map.texture))) {
        state->Apply();
        Drop(state);
        return;
    }
    for (DWORD slot = 1; slot <= 2; ++slot) {
        dev->SetSamplerState(slot, D3DSAMP_MAGFILTER, D3DTEXF_LINEAR);
        dev->SetSamplerState(slot, D3DSAMP_MINFILTER, D3DTEXF_LINEAR);
        dev->SetSamplerState(slot, D3DSAMP_MIPFILTER, D3DTEXF_LINEAR);
        dev->SetSamplerState(slot, D3DSAMP_SRGBTEXTURE, 0);
        dev->SetSamplerState(slot, D3DSAMP_ADDRESSU, D3DTADDRESS_WRAP);
        dev->SetSamplerState(slot, D3DSAMP_ADDRESSV, D3DTADDRESS_WRAP);
    }
}

Material::~Material() {
    if (state) state->Apply();
    Drop(state);
}
}  // namespace gfx::surface
