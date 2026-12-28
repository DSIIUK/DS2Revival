// [Display] LootBeams: a column of light on rare, set and unique items lying on the ground.
//
// What it uses (all from the game itself, nothing is copied):
//  - the items: the hero's GoMind::GetItemsInSphere (exported, the same list the game's own pick-up code asks), every 0.3 s;
//  - the rarity: GoCommon::GetRarity of each item (exported). The item labels' code of the Steam exe (sub_490109) reads the same field
//    and shows "Rare" for 2 and "Unique" for 4; the value for a set item is measured in game (see kSet below and the log);
//  - the screen position: the renderer's own world-to-screen function, the last step of the call that places the item labels (found by the
//    signature hud.cpp uses), called for the item's place in the world and for a point 6 units above it;
//  - the drawing: one additive, untextured, pre-transformed triangle strip per item, at the hub's "3D world finished" point, so the
//    interface is drawn over it. There is no depth test (the column also shows through a wall or a tree): that is the point of a marker.
// Off (the default) nothing is hooked and nothing runs. Rarity of the item lists comes from the item's own data, not from its name.
#include "../common/plugin.h"
#include "../common/d3dhub.h"
#include "../common/patch.h"
#include <d3d9.h>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace widescreen::hud {
void* LabelProjection();   // hud.cpp: the game's item label projection when the scaled interface has taken over its call, else null
}

namespace {

constexpr int kRare = 2, kUnique = 4;   // ePClass values the item labels test (Steam sub_490109)
int g_setValue = 8;                     // ePClass of a set item (measured: normal 1, rare 2, unique 4, set 8: flag values)
int g_level = 0;                        // [Display] LootBeams: 1 = unique + set, 2 = also rare
bool g_ready = false, g_failed = false;

using ThisFn = void*(__fastcall*)(void* self, void* edx);
using Single_t = void*(__cdecl*)();
using Mind_t = void*(__fastcall*)(void* go, void* edx);
using Items_t = bool(__fastcall*)(void* mind, void* edx, float radius, void* coll);
using Rarity_t = int(__fastcall*)(void* common, void* edx);
using Goid_t = void*(__fastcall*)(void* go, void* edx);
using GoOf_t = void*(__fastcall*)(void* goid, void* edx);
using Screen_t = float*(__fastcall*)(void* rapi, void* edx, float out[3], const float world[3]);   // Rapi::GetScreenPosition

Single_t g_server;
ThisFn g_screenHero, g_getCommon, g_getPlacement, g_getPosition;
Mind_t g_getMind;
Items_t g_items;
Rarity_t g_rarity;
Goid_t g_goid;
GoOf_t g_goOf;
Screen_t g_screen;
BYTE** g_display;   // *g_display + 0x24C: the Rapi (the renderer)
// An object's position is relative to the map block (siege node) it stands in; the screen function wants world space.
typedef void*(__fastcall* FindNode_t)(void* engine, void* edx, const void* nodeHandle);
void** g_engine;
FindNode_t g_findNode;

DWORD CallTarget(const BYTE* at) { return *at == 0xE8 ? reinterpret_cast<DWORD>(at) + 5 + *reinterpret_cast<const LONG*>(at + 1) : 0; }

// The arithmetic of the node's NodeToWorldSpace: its 3x3 matrix (+0x98, rows) times the local position, plus its world position (+0x8C).
void NodeToWorld(const BYTE* node, const float* v, float out[3]) {
    const float* m = reinterpret_cast<const float*>(node + 0x98);
    const float* at = reinterpret_cast<const float*>(node + 0x8C);
    for (int i = 0; i < 3; ++i) out[i] = m[3 * i] * v[0] + m[3 * i + 1] * v[1] + m[3 * i + 2] * v[2] + at[i];
}

// GetSiegeDifference is exported by both games with the same code: it loads the engine (+6) and looks the node up (+0x15).
// The item label projection ends with "mov eax, [display]; mov ecx, [eax+24Ch]; lea; push; push; call Rapi::GetScreenPosition" (+0x49).
// The whole projection is not called: it takes the game's full 36-byte position and may write the node it looked up back into it.
bool ResolveWorldSpace() {
    const BYTE* p = reinterpret_cast<const BYTE*>(GetProcAddress(GetModuleHandleA(nullptr), "?GetSiegeDifference@@YAXAAUvector_3@@ABUSiegePos@@1@Z"));
    if (!p || p[6] != 0x8B || p[7] != 0x0D) return false;
    const DWORD find = CallTarget(p + 0x15);
    if (!find) return false;
    g_engine = *reinterpret_cast<void** const*>(p + 8);
    g_findNode = reinterpret_cast<FindNode_t>(find);
    return true;
}

struct Tracked {
    void* goid;
    int kind;   // 1 rare, 2 set, 3 unique
};
constexpr int kMax = 48;
Tracked g_list[kMax];
int g_count = 0;
DWORD g_lastScan = 0;
DWORD g_collBuf[16];   // the game's GopColl (a vector of Go*): begin, end, capacity ...
bool g_loggedKinds[16];

FARPROC Exp(const char* name) { return GetProcAddress(GetModuleHandleA(nullptr), name); }

bool Resolve() {
    g_server = reinterpret_cast<Single_t>(Exp("?FUBI_GetClassSingleton@Server@@SAPAV1@XZ"));
    if (!g_server) g_server = reinterpret_cast<Single_t>(Exp("?FUBI_GetClassSingleton@Server@@CAPAV1@XZ"));
    g_screenHero = reinterpret_cast<ThisFn>(Exp("?GetScreenHero@Server@@QAEPAVGo@@XZ"));
    g_getCommon = reinterpret_cast<ThisFn>(Exp("?GetCommon@Go@@QAEPAVGoCommon@@XZ"));
    g_getPlacement = reinterpret_cast<ThisFn>(Exp("?GetPlacement@Go@@QAEPAVGoPlacement@@XZ"));
    g_getPosition = reinterpret_cast<ThisFn>(Exp("?GetPosition@GoPlacement@@QBEABUSiegePos@@XZ"));
    g_getMind = reinterpret_cast<Mind_t>(Exp("?GetMind@Go@@QAEPAVGoMind@@XZ"));
    g_items = reinterpret_cast<Items_t>(Exp("?GetItemsInSphere@GoMind@@QBE_NMAAUGopColl@@@Z"));
    g_rarity = reinterpret_cast<Rarity_t>(Exp("?GetRarity@GoCommon@@QBE?AW4ePClass@@XZ"));
    g_goid = reinterpret_cast<Goid_t>(Exp("?GetGoid@Go@@QBEPBUGoid_@@XZ"));
    g_goOf = reinterpret_cast<GoOf_t>(Exp("?GetGo@Goid_@@ABEPAVGo@@XZ"));
    // "...call <world to screen>; fld [out+4]; push 0; call __ftol2" in the item label update (same signature as hud.cpp, both exes)
    const BYTE* label = static_cast<const BYTE*>(widescreen::hud::LabelProjection());
    const DWORD proj = label ? 0 : ds2::FindUnique("8D 85 38 FF FF FF 50 D8 45 80 D8 05 ?? ?? ?? ?? D9 45 D8 D8 C1 D9 5D D8 DD D8 E8 ?? ?? ?? ?? D9 85 3C FF FF FF 6A 00 E8");
    if (proj) {
        const DWORD site = proj + 26;
        label = reinterpret_cast<const BYTE*>(site + 5 + *reinterpret_cast<const LONG*>(site + 1));
    }
    static const BYTE kRapi[] = {0x8B, 0x88, 0x4C, 0x02, 0x00, 0x00};
    if (label && label[0x49] == 0xA1 && !std::memcmp(label + 0x4E, kRapi, sizeof(kRapi))) {
        g_display = *reinterpret_cast<BYTE** const*>(label + 0x4A);
        g_screen = reinterpret_cast<Screen_t>(CallTarget(label + 0x59));
    }
    return g_server && g_screenHero && g_getCommon && g_getPlacement && g_getPosition && g_getMind && g_items && g_rarity && g_goid && g_goOf && g_screen && ResolveWorldSpace();
}

int KindOf(int rarity) {
    if (rarity == kUnique) return 3;
    if (rarity == g_setValue) return 2;
    if (rarity == kRare && g_level >= 2) return 1;
    return 0;
}

void Scan() {
    g_count = 0;
    void* srv = g_server();
    void* hero = srv ? g_screenHero(srv, nullptr) : nullptr;
    void* mind = hero ? g_getMind(hero, nullptr) : nullptr;
    if (!mind) return;
    DWORD* c = g_collBuf;
    if (c[0]) c[1] = c[0];   // keep the game's buffer, empty the list
    g_items(mind, nullptr, 45.0f, c);
    const DWORD* first = reinterpret_cast<const DWORD*>(c[0]);
    const DWORD* last = reinterpret_cast<const DWORD*>(c[1]);
    if (!first || last < first || last - first > 4000) return;
    for (const DWORD* p = first; p != last && g_count < kMax; ++p) {
        void* go = reinterpret_cast<void*>(*p);
        void* common = go ? g_getCommon(go, nullptr) : nullptr;
        if (!common) continue;
        const int r = g_rarity(common, nullptr);
        if (r >= 0 && r < 16 && !g_loggedKinds[r]) {
            g_loggedKinds[r] = true;
            ds2::log().Detail("lootbeams: an item on the ground with rarity value %d", r);
        }
        const int k = KindOf(r);
        if (k) g_list[g_count++] = {g_goid(go, nullptr), k};
    }
}

struct V {
    float x, y, z, rhw;
    DWORD c;
};

DWORD Col(int kind, float a) {
    BYTE r, g, b;
    if (kind == 3) { r = 255; g = 170; b = 40; }        // unique: gold
    else if (kind == 2) { r = 70; g = 255; b = 110; }   // set: green
    else { r = 255; g = 245; b = 120; }                 // rare: pale yellow
    if (a < 0) a = 0;
    if (a > 1) a = 1;
    return (static_cast<DWORD>(a * 255) << 24) | (r << 16) | (g << 8) | b;
}

void WorldFinished(IDirect3DDevice9* dev) {
    if (!g_level || !g_ready || g_failed || !dev) return;
    const DWORD now = GetTickCount();
    if (now - g_lastScan > 300) {
        g_lastScan = now;
        __try { Scan(); } __except (EXCEPTION_EXECUTE_HANDLER) {
            g_failed = true;
            ds2::log().Write("lootbeams: the item list call failed: loot beams off for this session");
            return;
        }
    }
    if (!g_count) return;
    D3DVIEWPORT9 vp{};
    if (FAILED(dev->GetViewport(&vp))) return;
    V verts[kMax * 18];
    int n = 0;
    const float pulse = 0.78f + 0.22f * std::sin(now * 0.004f);
    __try {
        void* rapi = *g_display ? *reinterpret_cast<void**>(*g_display + 0x24C) : nullptr;
        for (int i = 0; rapi && i < g_count; ++i) {
            void* go = g_goOf(g_list[i].goid, nullptr);
            if (!go) continue;
            void* pl = g_getPlacement(go, nullptr);
            const BYTE* pos = pl ? static_cast<const BYTE*>(g_getPosition(pl, nullptr)) : nullptr;
            if (!pos) continue;
            const void* node = *g_engine ? g_findNode(*g_engine, nullptr, pos + 16) : nullptr;   // SiegePos: x, y, z, a spare dword, the node
            if (!node) continue;
            float base[3], top[3], ob[3] = {}, ot[3] = {};
            NodeToWorld(static_cast<const BYTE*>(node), reinterpret_cast<const float*>(pos), base);
            std::memcpy(top, base, sizeof(top));
            top[1] += 6.0f;
            g_screen(rapi, nullptr, ob, base);
            g_screen(rapi, nullptr, ot, top);
            const float bx = ob[0], by = ob[1], tx = ot[0], ty = ot[1];
            if (!(by - ty > 4.0f) || by - ty > static_cast<float>(vp.Height) * 2) continue;   // behind the camera flips the order; absurd = bad projection
            if (bx < -200 || bx > vp.Width + 200 || by < -50 || by > vp.Height + 400) continue;
            const float len = by - ty, w = len * 0.11f + 2.0f;
            const int k = g_list[i].kind;
            V q[4] = {{bx - w, by, 0, 1, Col(k, 0.9f * pulse)}, {bx + w, by, 0, 1, Col(k, 0.9f * pulse)},
                      {tx - w * 0.35f, ty, 0, 1, Col(k, 0.0f)}, {tx + w * 0.35f, ty, 0, 1, Col(k, 0.0f)}};
            verts[n++] = q[0]; verts[n++] = q[1]; verts[n++] = q[2];
            verts[n++] = q[1]; verts[n++] = q[3]; verts[n++] = q[2];
            // a glow on the ground: a flat diamond around the foot
            const float gw = len * 0.42f, gh = len * 0.14f;
            const DWORD gc = Col(k, 0.55f * pulse), g0 = Col(k, 0.0f);
            V f[5] = {{bx, by, 0, 1, gc}, {bx - gw, by, 0, 1, g0}, {bx, by - gh, 0, 1, g0}, {bx + gw, by, 0, 1, g0}, {bx, by + gh, 0, 1, g0}};
            verts[n++] = f[0]; verts[n++] = f[1]; verts[n++] = f[2];
            verts[n++] = f[0]; verts[n++] = f[2]; verts[n++] = f[3];
            verts[n++] = f[0]; verts[n++] = f[3]; verts[n++] = f[4];
            verts[n++] = f[0]; verts[n++] = f[4]; verts[n++] = f[1];
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        g_failed = true;
        ds2::log().Write("lootbeams: the projection call failed: loot beams off for this session");
        return;
    }
    if (!n) return;
    IDirect3DStateBlock9* sb = nullptr;
    if (FAILED(dev->CreateStateBlock(D3DSBT_ALL, &sb)) || !sb) return;
    dev->SetPixelShader(nullptr);
    dev->SetVertexShader(nullptr);
    dev->SetTexture(0, nullptr);
    dev->SetFVF(D3DFVF_XYZRHW | D3DFVF_DIFFUSE);
    dev->SetTextureStageState(0, D3DTSS_COLOROP, D3DTOP_SELECTARG1);
    dev->SetTextureStageState(0, D3DTSS_COLORARG1, D3DTA_DIFFUSE);
    dev->SetTextureStageState(0, D3DTSS_ALPHAOP, D3DTOP_SELECTARG1);
    dev->SetTextureStageState(0, D3DTSS_ALPHAARG1, D3DTA_DIFFUSE);
    dev->SetTextureStageState(1, D3DTSS_COLOROP, D3DTOP_DISABLE);
    dev->SetTextureStageState(1, D3DTSS_ALPHAOP, D3DTOP_DISABLE);
    dev->SetRenderState(D3DRS_ZENABLE, FALSE);
    dev->SetRenderState(D3DRS_ZWRITEENABLE, FALSE);
    dev->SetRenderState(D3DRS_CULLMODE, D3DCULL_NONE);
    dev->SetRenderState(D3DRS_LIGHTING, FALSE);
    dev->SetRenderState(D3DRS_FOGENABLE, FALSE);
    dev->SetRenderState(D3DRS_ALPHATESTENABLE, FALSE);
    dev->SetRenderState(D3DRS_STENCILENABLE, FALSE);
    dev->SetRenderState(D3DRS_SCISSORTESTENABLE, FALSE);
    dev->SetRenderState(D3DRS_ALPHABLENDENABLE, TRUE);
    dev->SetRenderState(D3DRS_SRCBLEND, D3DBLEND_SRCALPHA);
    dev->SetRenderState(D3DRS_DESTBLEND, D3DBLEND_ONE);
    dev->DrawPrimitiveUP(D3DPT_TRIANGLELIST, n / 3, verts, sizeof(V));
    sb->Apply();
    sb->Release();
    static bool first = true;
    if (first) {
        first = false;
        ds2::log().Write("lootbeams: first frame with %d beam(s) drawn", g_count);
    }
}

}  // namespace

namespace widescreen::lootbeams {

// [Display] LootBeams: 0 = off, 1 = unique and set items, 2 = also rare items.
static void SetLevel(const char* v) {
    const int n = std::atoi(v);
    g_level = n < 0 ? 0 : n > 2 ? 2 : n;
}

bool Wanted(const ds2::Ini& ini) {
    char v[16];
    ini.String("Display", "LootBeams", "0", v, sizeof(v));
    SetLevel(v);
    return g_level > 0;
}

// The settings page: the level is read at every frame. -1 = the drawing hook is not there (the log says why): the next start.
int ApplyLive(const char* value) {
    if (!g_ready) return -1;
    SetLevel(value);
    g_count = 0;
    g_lastScan = 0;   // the next frame looks for items at once
    return 1;
}

bool Register(const ds2::d3dhub::Api* hub) {
    if (!Resolve()) {
        ds2::log().Write("SKIP lootbeams: the game functions it needs were not found (item list, rarity or the world-to-screen call)");
        return false;
    }
    ds2::d3dhub::Callbacks cb;
    cb.name = "DS2Widescreen loot beams";
    cb.priority = 50;   // after the HUD scale (0), before the anti-aliasing (100): the beam is in the world picture
    cb.WorldFinished = WorldFinished;
    const DWORD have = hub->Register(&cb);
    if (!(have & ds2::d3dhub::kHaveWorld)) {
        ds2::log().Write("SKIP lootbeams: the world-finished point is not available");
        return false;
    }
    g_ready = true;
    if (g_level) ds2::log().Write("lootbeams: LootBeams=%d (%s)", g_level, g_level >= 2 ? "rare, set and unique items" : "set and unique items");
    return true;
}

}  // namespace widescreen::lootbeams
