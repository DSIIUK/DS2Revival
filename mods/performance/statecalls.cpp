// DS2Fixes: drop the Direct3D state calls that repeat what the device already holds, and save and restore the states of the game's effects from
// the same bookkeeping instead of Direct3D's state blocks.
//
// Evidence (docs/analysis/fps-profiling.md): Broken World draws the ground of many areas (and its water) with D3DX effects. Every time one is
// taken up and put down (236 times a frame at the Dryad Outpost) D3DX captures five state blocks and applies them again (1,196 of each a frame), and the
// game then sends 108 states of its own (Rapi::RestoreStates, Steam 0x502440, Broken World 0x510710): of 34,500 render, texture stage and
// sampler state calls a frame 86% repeat the value that is set. Together 11% of the frame there.
//
// How: the calls are followed at the device's vtable (g_rs, g_tss, g_ss, textures, shaders, shader constants = what the device holds).
//  - A render, stage or sampler state that is already set is not sent again. Not touched: the render states drivers use as commands
//    (POINTSIZE = the RESZ resolve of our SSAO, ADAPTIVETESS_* = alpha to coverage and others): there the same value twice means something.
//  - A state block recorded between BeginStateBlock and EndStateBlock (that is how D3DX makes them) that holds nothing but followed kinds is
//    captured by noting those values, and applied by setting back the ones that differ now. The rules are Direct3D's: exactly the recorded
//    states, with the values of the last capture; textures and shaders are kept alive by a reference meanwhile. Any other block is left to
//    Direct3D, and what it changed is forgotten.
//  - Only while the frames use many effects (kBusySaves): elsewhere the bookkeeping would cost more than it saves.
//  - RestoreStates compares its 108 cached states with what the device holds and sends the others.
// Forgotten as a whole: at every Present (so a tool that draws over the game cannot leave a wrong value behind for longer than a frame), at
// device creation and Reset, after a block we do not know, after a call from a thread other than the presenting one.
//
// [Fixes] SkipRepeatedStates = 1 (default), 0 = off; Broken World only. Tests (environment): DS2_STATECALLS_CHECK=1 asks the device after every skipped call and
// every restore, and fills the constants an effect leaves behind with nonsense; 2 lets Direct3D save and restore
// as well and compares the two results; 3 is 1 in every frame, not only in those with many effects. DS2_STATECALLS_STATS=1 logs the counts.
#include "../common/plugin.h"
#include "../common/d3dhub.h"
#include "../common/vtable_hook.h"
#include <intrin.h>
#include <cstring>
#include <vector>

void* TexFillDoor(void* method);   // texfill.cpp
bool TextureWatched(IUnknown* tex);
DWORD TextureDeaths();

namespace {

using Dev = IDirect3DDevice9;
using Block9 = IDirect3DStateBlock9;
using SetRS_t = HRESULT(STDMETHODCALLTYPE*)(Dev*, DWORD, DWORD);
using SetStage_t = HRESULT(STDMETHODCALLTYPE*)(Dev*, DWORD, DWORD, DWORD);
using SetTex_t = HRESULT(STDMETHODCALLTYPE*)(Dev*, DWORD, IUnknown*);
using SetShader_t = HRESULT(STDMETHODCALLTYPE*)(Dev*, IUnknown*);
using SetConst_t = HRESULT(STDMETHODCALLTYPE*)(Dev*, UINT, const float*, UINT);
using Begin_t = HRESULT(STDMETHODCALLTYPE*)(Dev*);
using End_t = HRESULT(STDMETHODCALLTYPE*)(Dev*, Block9**);
using Create_t = HRESULT(STDMETHODCALLTYPE*)(Dev*, DWORD, Block9**);
using Block_t = HRESULT(STDMETHODCALLTYPE*)(Block9*);
using Release_t = ULONG(STDMETHODCALLTYPE*)(Block9*);

HRESULT STDMETHODCALLTYPE HookRS(Dev*, DWORD, DWORD);
HRESULT STDMETHODCALLTYPE HookTSS(Dev*, DWORD, DWORD, DWORD);
HRESULT STDMETHODCALLTYPE HookSS(Dev*, DWORD, DWORD, DWORD);
HRESULT STDMETHODCALLTYPE HookTex(Dev*, DWORD, IUnknown*);
HRESULT STDMETHODCALLTYPE HookVS(Dev*, IUnknown*);
HRESULT STDMETHODCALLTYPE HookPS(Dev*, IUnknown*);
HRESULT STDMETHODCALLTYPE HookVSC(Dev*, UINT, const float*, UINT);
HRESULT STDMETHODCALLTYPE HookPSC(Dev*, UINT, const float*, UINT);
HRESULT STDMETHODCALLTYPE HookBegin(Dev*);
HRESULT STDMETHODCALLTYPE HookEnd(Dev*, Block9**);
HRESULT STDMETHODCALLTYPE HookCreate(Dev*, DWORD, Block9**);
HRESULT STDMETHODCALLTYPE HookCapture(Block9*);
HRESULT STDMETHODCALLTYPE HookApply(Block9*);
ULONG STDMETHODCALLTYPE HookRelease(Block9*);

ds2::VtableHook g_hRS(57, reinterpret_cast<void*>(HookRS)), g_hTSS(67, reinterpret_cast<void*>(HookTSS)), g_hSS(69, reinterpret_cast<void*>(HookSS)),
    g_hTex(65, reinterpret_cast<void*>(HookTex)), g_hVS(92, reinterpret_cast<void*>(HookVS)), g_hPS(107, reinterpret_cast<void*>(HookPS)),
    g_hVSC(94, reinterpret_cast<void*>(HookVSC)), g_hPSC(109, reinterpret_cast<void*>(HookPSC)), g_hCreate(59, reinterpret_cast<void*>(HookCreate)),
    g_hBegin(60, reinterpret_cast<void*>(HookBegin)), g_hEnd(61, reinterpret_cast<void*>(HookEnd));
ds2::VtableHook g_hRelease(2, reinterpret_cast<void*>(HookRelease)), g_hCapture(4, reinterpret_cast<void*>(HookCapture)),
    g_hApply(5, reinterpret_cast<void*>(HookApply));   // IDirect3DStateBlock9

// What lies below each hook on the device in use (VtableHook looks it up in its list every time; these run ten thousand times a frame).
struct Below { SetRS_t rs; SetStage_t tss, ss; SetTex_t tex; SetShader_t vs, ps; SetConst_t vsc, psc; } g_below;
Dev* g_belowDev = nullptr;
#define BELOW(d, field, hook, type) ((d) == g_belowDev ? g_below.field : (hook).Original<type>(d))

// ---- what the device holds. An entry counts while its gen is the current one; ++g_gen forgets everything. -----------------------------------
constexpr int kRSN = 210, kTSSN = 33, kSSN = 14, kStages = 8, kSamplers = 16, kVSCN = 256, kPSCN = 224;
struct Value { DWORD v, gen; };
struct Pointer { IUnknown* p; DWORD gen; };   // (no reference: the device holds one while it is set)
struct Const { float f[4]; DWORD gen; };
Value g_rs[kRSN], g_tss[kStages][kTSSN], g_ss[kSamplers][kSSN];
Pointer g_tex[kSamplers], g_vs, g_ps;
struct Alive { bool watched; DWORD deaths; } g_texAlive[kSamplers];   // is the texture known to live still? (TextureWatched, when it was set)
Const g_vsc[kVSCN], g_psc[kPSCN];
DWORD g_gen = 1;
DWORD g_touched[kSamplers];     // counts the changes of a stage's states (stage states and sampler states of the same number)
Dev* g_dev = nullptr;
volatile LONG g_dirty = 0;      // set by any other thread: forget everything before the next use
volatile DWORD g_mainTid = 0;   // the thread that presents
bool g_wanted = false;          // the setting
bool g_on = false;              // at work in this frame: wanted, and the frames use enough effects (OnFrame)
bool g_installed = false, g_stats = false, g_always = false;
unsigned g_saves = 0;           // state blocks captured in this frame, by us or by Direct3D
// Following every call costs 0.7% of a frame, an effect's five saves and restores save 0.026%: it pays from about 27 effects a frame. Areas of Broken
// World with the shining ground have 155 to 265, the others and the Steam game none or a few.
constexpr unsigned kBusySaves = 200;    // 40 effects
constexpr unsigned kStayFrames = 120;   // (no to and fro at the edge)
int g_check = 0;                // 1 = ask the device after every call that is not sent; 2 = also let Direct3D save and restore, and compare

struct Counts { unsigned long long seen[3], skipped[3], captures, applies, sent, realCaptures, realApplies, gameRestores, mismatches, checked; } g_c;
bool g_expectNothing = false;   // check mode: the game's own RestoreStates runs after ours and must find nothing left to send (but what another thread just made us forget)
unsigned g_frames;

DWORD ThisThread() { return __readfsdword(0x24); }

void Forget() {
    if (++g_gen == 0) g_gen = 1;
}

// Render states with a meaning beyond their value: vendor commands sent through them. Never filtered, never followed.
bool Command(DWORD t) { return t == D3DRS_POINTSIZE || (t >= D3DRS_ADAPTIVETESS_X && t <= D3DRS_ENABLEADAPTIVETESSELLATION); }

void Mismatch(const char* what, DWORD a, DWORD b, DWORD want, DWORD have) {
    if (++g_c.mismatches <= 60) ds2::log().Write("StateCalls CHECK MISMATCH: %s %lu.%lu: expected %08lX, the device has %08lX", what, a, b, want, have);
}

// ---- recorded state blocks --------------------------------------------------------------------------------------------------------------------
enum Kind : BYTE { kRS, kTSS, kSS, kTex, kVS, kPS, kVSC, kPSC };
struct Item {
    Kind kind;
    BYTE a;           // stage, sampler
    WORD b, n;        // state / first register, number of registers
    WORD at;          // index of the first register in Block::f
    DWORD v;
    IUnknown* p;      // referenced
};
struct Block {
    Block9* id;
    Dev* dev;
    Block* next;
    bool plain;       // nothing but followed kinds in it
    bool ours;        // its last capture was ours: Direct3D's copy is older
    std::vector<Item> items;
    std::vector<float> f;
};
constexpr unsigned kBuckets = 256;
Block* g_blocks[kBuckets];
unsigned Bucket(const Block9* b) { return (reinterpret_cast<UINT_PTR>(b) >> 4 ^ reinterpret_cast<UINT_PTR>(b) >> 12) % kBuckets; }
Block* Find(const Block9* b) {
    Block* k = g_blocks[Bucket(b)];
    while (k && k->id != b) k = k->next;
    return k;
}
void Remove(const Block9* b) {
    for (Block** at = &g_blocks[Bucket(b)]; *at; at = &(*at)->next)
        if ((*at)->id == b) {
            Block* k = *at;
            *at = k->next;
            for (Item& i : k->items)
                if (i.p) i.p->Release();
            delete k;
            return;
        }
}

Block* g_rec = nullptr;          // being recorded (by g_recTid)
DWORD g_recTid = 0;
void Record(Kind kind, DWORD a, DWORD b, DWORD n, bool plain) {
    if (!plain) g_rec->plain = false;
    for (const Item& i : g_rec->items)
        if (i.kind == kind && i.a == a && i.b == b && i.n >= n) return;
    g_rec->items.push_back({kind, static_cast<BYTE>(a), static_cast<WORD>(b), static_cast<WORD>(n), static_cast<WORD>(g_rec->f.size() / 4), 0, nullptr});
    if (n) g_rec->f.resize(g_rec->f.size() + n * 4);
}

// The setters a block of ours must not contain: while a block is recorded their slots of the device's table hold these, which only note it.
void* g_saved[128];
template <int S> HRESULT STDMETHODCALLTYPE Other1(Dev* d, DWORD a) {
    if (g_rec && ThisThread() == g_recTid) g_rec->plain = false;
    return reinterpret_cast<HRESULT(STDMETHODCALLTYPE*)(Dev*, DWORD)>(g_saved[S])(d, a);
}
template <int S> HRESULT STDMETHODCALLTYPE Other2(Dev* d, DWORD a, DWORD b) {
    if (g_rec && ThisThread() == g_recTid) g_rec->plain = false;
    return reinterpret_cast<HRESULT(STDMETHODCALLTYPE*)(Dev*, DWORD, DWORD)>(g_saved[S])(d, a, b);
}
template <int S> HRESULT STDMETHODCALLTYPE Other3(Dev* d, DWORD a, DWORD b, DWORD c) {
    if (g_rec && ThisThread() == g_recTid) g_rec->plain = false;
    return reinterpret_cast<HRESULT(STDMETHODCALLTYPE*)(Dev*, DWORD, DWORD, DWORD)>(g_saved[S])(d, a, b, c);
}
template <int S> HRESULT STDMETHODCALLTYPE Other4(Dev* d, DWORD a, DWORD b, DWORD c, DWORD e) {
    if (g_rec && ThisThread() == g_recTid) g_rec->plain = false;
    return reinterpret_cast<HRESULT(STDMETHODCALLTYPE*)(Dev*, DWORD, DWORD, DWORD, DWORD)>(g_saved[S])(d, a, b, c, e);
}
const struct { int slot; void* fn; } kOthers[] = {
    {44, reinterpret_cast<void*>(Other2<44>)},   // SetTransform
    {46, reinterpret_cast<void*>(Other2<46>)},   // MultiplyTransform
    {47, reinterpret_cast<void*>(Other1<47>)},   // SetViewport
    {49, reinterpret_cast<void*>(Other1<49>)},   // SetMaterial
    {51, reinterpret_cast<void*>(Other2<51>)},   // SetLight
    {53, reinterpret_cast<void*>(Other2<53>)},   // LightEnable
    {55, reinterpret_cast<void*>(Other2<55>)},   // SetClipPlane
    {73, reinterpret_cast<void*>(Other1<73>)},   // SetCurrentTexturePalette
    {75, reinterpret_cast<void*>(Other1<75>)},   // SetScissorRect
    {79, reinterpret_cast<void*>(Other1<79>)},   // SetNPatchMode
    {87, reinterpret_cast<void*>(Other1<87>)},   // SetVertexDeclaration
    {89, reinterpret_cast<void*>(Other1<89>)},   // SetFVF
    {96, reinterpret_cast<void*>(Other3<96>)},   // SetVertexShaderConstantI
    {98, reinterpret_cast<void*>(Other3<98>)},   // SetVertexShaderConstantB
    {100, reinterpret_cast<void*>(Other4<100>)}, // SetStreamSource
    {102, reinterpret_cast<void*>(Other2<102>)}, // SetStreamSourceFreq
    {104, reinterpret_cast<void*>(Other1<104>)}, // SetIndices
    {111, reinterpret_cast<void*>(Other3<111>)}, // SetPixelShaderConstantI
    {113, reinterpret_cast<void*>(Other3<113>)}, // SetPixelShaderConstantB
};
constexpr int kFirstOther = 44, kLastOther = 113;
bool WatchOthers(Dev* d, bool on) {
    void** t = *reinterpret_cast<void***>(d);
    DWORD old;
    if (!VirtualProtect(&t[kFirstOther], (kLastOther - kFirstOther + 1) * sizeof(void*), PAGE_READWRITE, &old)) return false;
    for (const auto& o : kOthers) {
        if (on) {
            g_saved[o.slot] = t[o.slot];
            t[o.slot] = o.fn;
        } else if (t[o.slot] == o.fn) {
            t[o.slot] = g_saved[o.slot];
        }
    }
    VirtualProtect(&t[kFirstOther], (kLastOther - kFirstOther + 1) * sizeof(void*), old, &old);
    return true;
}

// ---- the setters ------------------------------------------------------------------------------------------------------------------------------
enum class Path { Follow, Pass, Record };
Path Enter(Dev* d) {
    const DWORD me = ThisThread();
    if (g_rec && me == g_recTid) return Path::Record;
    if (me != g_mainTid) {
        if (g_mainTid) InterlockedExchange(&g_dirty, 1);
        return Path::Pass;
    }
    if (g_dirty) {
        InterlockedExchange(&g_dirty, 0);
        Forget();
    }
    if (d != g_dev) {
        Forget();
        g_dev = d;
    }
    return Path::Follow;
}

// Not at work: every call goes straight on (a recording is noted all the same, so that every block is known when it is at work again).
bool Off() { return !g_on && !g_rec; }

HRESULT STDMETHODCALLTYPE HookRS(Dev* d, DWORD t, DWORD v) {
    const SetRS_t orig = BELOW(d, rs, g_hRS, SetRS_t);
    if (Off()) return BELOW(d, rs, g_hRS, SetRS_t)(d, t, v);
    const Path p = Enter(d);
    if (p == Path::Record) Record(kRS, 0, t, 0, t < kRSN && !Command(t));
    if (p != Path::Follow || t >= kRSN || Command(t)) return orig(d, t, v);
    Value& s = g_rs[t];
    if (g_stats) ++g_c.seen[0];
    if (g_on && s.gen == g_gen && s.v == v) {
        if (g_stats) ++g_c.skipped[0];
        if (g_check) {
            DWORD now = 0;
            if (++g_c.checked, SUCCEEDED(d->GetRenderState(static_cast<D3DRENDERSTATETYPE>(t), &now)) && now != v) Mismatch("render state", t, 0, v, now);
        }
        return D3D_OK;
    }
    if (g_expectNothing && s.gen == g_gen) Mismatch("left for the game: render state", t, 0, v, s.v);
    const HRESULT hr = orig(d, t, v);
    s = {v, SUCCEEDED(hr) ? g_gen : 0};
    return hr;
}

HRESULT STDMETHODCALLTYPE HookTSS(Dev* d, DWORD stage, DWORD t, DWORD v) {
    const SetStage_t orig = BELOW(d, tss, g_hTSS, SetStage_t);
    if (Off()) return BELOW(d, tss, g_hTSS, SetStage_t)(d, stage, t, v);
    const Path p = Enter(d);
    const bool known = stage < kStages && t < kTSSN;
    if (p == Path::Record) Record(kTSS, stage, t, 0, known);
    if (p != Path::Follow || !known) return orig(d, stage, t, v);
    Value& s = g_tss[stage][t];
    if (g_stats) ++g_c.seen[1];
    if (g_on && s.gen == g_gen && s.v == v) {
        if (g_stats) ++g_c.skipped[1];
        if (g_check) {
            DWORD now = 0;
            if (++g_c.checked, SUCCEEDED(d->GetTextureStageState(stage, static_cast<D3DTEXTURESTAGESTATETYPE>(t), &now)) && now != v) Mismatch("stage state", stage, t, v, now);
        }
        return D3D_OK;
    }
    if (g_expectNothing && s.gen == g_gen) Mismatch("left for the game: stage state", stage, t, v, s.v);
    const HRESULT hr = orig(d, stage, t, v);
    ++g_touched[stage];
    s = {v, SUCCEEDED(hr) ? g_gen : 0};
    return hr;
}

HRESULT STDMETHODCALLTYPE HookSS(Dev* d, DWORD sampler, DWORD t, DWORD v) {
    const SetStage_t orig = BELOW(d, ss, g_hSS, SetStage_t);
    if (Off()) return BELOW(d, ss, g_hSS, SetStage_t)(d, sampler, t, v);
    const Path p = Enter(d);
    const bool known = sampler < kSamplers && t < kSSN;
    if (p == Path::Record) Record(kSS, sampler & 0xFF, t, 0, known);
    if (p != Path::Follow || !known) return orig(d, sampler, t, v);
    Value& s = g_ss[sampler][t];
    if (g_stats) ++g_c.seen[2];
    if (g_on && s.gen == g_gen && s.v == v) {
        if (g_stats) ++g_c.skipped[2];
        if (g_check) {
            DWORD now = 0;
            if (++g_c.checked, SUCCEEDED(d->GetSamplerState(sampler, static_cast<D3DSAMPLERSTATETYPE>(t), &now)) && now != v) Mismatch("sampler state", sampler, t, v, now);
        }
        return D3D_OK;
    }
    if (g_expectNothing && s.gen == g_gen) Mismatch("left for the game: sampler state", sampler, t, v, s.v);
    const HRESULT hr = orig(d, sampler, t, v);
    ++g_touched[sampler];
    s = {v, SUCCEEDED(hr) ? g_gen : 0};
    return hr;
}

// Textures, shaders and constants are only followed: every call goes on (a plugin above or Direct3D may have work to do for the same texture).
HRESULT STDMETHODCALLTYPE HookTex(Dev* d, DWORD sampler, IUnknown* tex) {
    if (Off()) return BELOW(d, tex, g_hTex, SetTex_t)(d, sampler, tex);
    const Path p = Enter(d);
    const HRESULT hr = BELOW(d, tex, g_hTex, SetTex_t)(d, sampler, tex);
    if (p == Path::Record) Record(kTex, sampler & 0xFF, 0, 0, sampler < kSamplers);
    else if (p == Path::Follow && sampler < kSamplers) g_tex[sampler] = {tex, SUCCEEDED(hr) ? g_gen : 0}, g_texAlive[sampler] = {TextureWatched(tex), TextureDeaths()};
    return hr;
}
HRESULT STDMETHODCALLTYPE HookVS(Dev* d, IUnknown* s) {
    if (Off()) return BELOW(d, vs, g_hVS, SetShader_t)(d, s);
    const Path p = Enter(d);
    const HRESULT hr = BELOW(d, vs, g_hVS, SetShader_t)(d, s);
    if (p == Path::Record) Record(kVS, 0, 0, 0, true);
    else if (p == Path::Follow) g_vs = {s, SUCCEEDED(hr) ? g_gen : 0};
    return hr;
}
HRESULT STDMETHODCALLTYPE HookPS(Dev* d, IUnknown* s) {
    if (Off()) return BELOW(d, ps, g_hPS, SetShader_t)(d, s);
    const Path p = Enter(d);
    const HRESULT hr = BELOW(d, ps, g_hPS, SetShader_t)(d, s);
    if (p == Path::Record) Record(kPS, 0, 0, 0, true);
    else if (p == Path::Follow) g_ps = {s, SUCCEEDED(hr) ? g_gen : 0};
    return hr;
}
void Follow(Const* c, UINT total, UINT first, const float* f, UINT n, bool ok) {
    if (first >= total) return;
    if (n > total - first) n = total - first, ok = false;
    for (UINT i = 0; i < n; ++i) {
        if (ok) std::memcpy(c[first + i].f, f + i * 4, 16);
        c[first + i].gen = ok ? g_gen : 0;
    }
}
HRESULT STDMETHODCALLTYPE HookVSC(Dev* d, UINT first, const float* f, UINT n) {
    if (Off()) return BELOW(d, vsc, g_hVSC, SetConst_t)(d, first, f, n);
    const Path p = Enter(d);
    const HRESULT hr = BELOW(d, vsc, g_hVSC, SetConst_t)(d, first, f, n);
    if (p == Path::Record) Record(kVSC, 0, first, n, n && first < kVSCN && n <= kVSCN - first);
    else if (p == Path::Follow) Follow(g_vsc, kVSCN, first, f, n, SUCCEEDED(hr));
    return hr;
}
HRESULT STDMETHODCALLTYPE HookPSC(Dev* d, UINT first, const float* f, UINT n) {
    if (Off()) return BELOW(d, psc, g_hPSC, SetConst_t)(d, first, f, n);
    const Path p = Enter(d);
    const HRESULT hr = BELOW(d, psc, g_hPSC, SetConst_t)(d, first, f, n);
    if (p == Path::Record) Record(kPSC, 0, first, n, n && first < kPSCN && n <= kPSCN - first);
    else if (p == Path::Follow) Follow(g_psc, kPSCN, first, f, n, SUCCEEDED(hr));
    return hr;
}

// ---- the device's table ------------------------------------------------------------------------------------------------------------------------
// Without the wrapper of the borderless modes ([Display] Mode=off) the game holds Direct3D's own device, whose table lies in the object, and Direct3D
// writes that table anew when a recording begins and ends (and in a new device's first frames): the hooks are gone then, in the middle of a frame.
const struct { int slot; void* fn; } kOwn[] = {{57, reinterpret_cast<void*>(HookRS)}, {67, reinterpret_cast<void*>(HookTSS)}, {69, reinterpret_cast<void*>(HookSS)}, {65, reinterpret_cast<void*>(HookTex)},
    {92, reinterpret_cast<void*>(HookVS)}, {107, reinterpret_cast<void*>(HookPS)}, {94, reinterpret_cast<void*>(HookVSC)}, {109, reinterpret_cast<void*>(HookPSC)}, {61, reinterpret_cast<void*>(HookEnd)}};
constexpr int kOwnN = 9, kSetters = 8;
static_assert(sizeof(Below) == kSetters * sizeof(void*), "the order of kOwn is Below's");
void* g_table[kSetters];        // the setters' slots as they were when they were last looked at in this frame (another plugin's hook may lie on ours)
bool g_tableKnown = false;

void** Table(Dev* d) { return *reinterpret_cast<void***>(d); }
void Install(Dev* d);

// Are the setters still followed? Asked before every save and restore: they rest on having seen every call.
bool Followed(Dev* d) {
    void* const* t = Table(d);
    if (g_tableKnown) {
        bool same = true;
        for (int i = 0; i < kSetters; ++i) same &= t[kOwn[i].slot] == g_table[i];
        if (same) return true;
    } else {
        bool ours = true;
        for (int i = 0; i < kSetters; ++i) ours = ours && (t[kOwn[i].slot] == kOwn[i].fn || ds2::PluginCode(t[kOwn[i].slot]));
        if (ours) {
            for (int i = 0; i < kSetters; ++i) g_table[i] = t[kOwn[i].slot];
            g_tableKnown = true;
            return true;
        }
    }
    static unsigned long lost;
    if (++lost <= 3) ds2::log().Write("SkipRepeatedStates: Direct3D wrote the device's table anew within a frame; this frame is left to it");
    g_on = false;      // (the next frame puts the hooks back)
    Forget();
    return false;
}

// ---- recording --------------------------------------------------------------------------------------------------------------------------------
void* g_recBelow[kOwnN];        // what Direct3D wrote into our slots for the time of the recording; null = our hook was left in place
Below g_belowBefore;

void EndRecording(Dev* d) {     // our bookkeeping of it
    WatchOthers(d, false);
    void** t = Table(d);
    for (int i = 0; i < kOwnN; ++i) {
        DWORD old;
        void** slot = &t[kOwn[i].slot];
        if (g_recBelow[i] && *slot == kOwn[i].fn && VirtualProtect(slot, sizeof(void*), PAGE_READWRITE, &old)) {
            *slot = g_recBelow[i];
            VirtualProtect(slot, sizeof(void*), old, &old);
        }
        g_recBelow[i] = nullptr;
    }
    g_below = g_belowBefore;
    g_rec = nullptr;
}

HRESULT STDMETHODCALLTYPE HookBegin(Dev* d) {
    void** t = Table(d);
    void* before[kOwnN];
    for (int i = 0; i < kOwnN; ++i) before[i] = t[kOwn[i].slot];
    const HRESULT hr = g_hBegin.Original<Begin_t>(d)(d);
    const DWORD me = ThisThread();
    if (FAILED(hr) || g_rec || (g_mainTid && me != g_mainTid)) return hr;
    if (d != g_belowDev) Install(d);
    g_recTid = me;
    g_rec = new Block{nullptr, d, nullptr, true, false, {}, {}};
    g_belowBefore = g_below;
    for (int i = 0; i < kOwnN; ++i) {
        DWORD old;
        void** slot = &t[kOwn[i].slot];
        g_recBelow[i] = nullptr;
        if (*slot == before[i] || *slot == kOwn[i].fn) continue;
        if (!VirtualProtect(slot, sizeof(void*), PAGE_READWRITE, &old)) {
            g_rec->plain = false;
            continue;
        }
        g_recBelow[i] = *slot;
        if (i < kSetters) reinterpret_cast<void**>(&g_below)[i] = TexFillDoor(*slot);
        *slot = kOwn[i].fn;
        VirtualProtect(slot, sizeof(void*), old, &old);
    }
    if (!WatchOthers(d, true)) g_rec->plain = false;
    return hr;
}
HRESULT STDMETHODCALLTYPE HookEnd(Dev* d, Block9** out) {
    Block* k = g_rec && ThisThread() == g_recTid && g_rec->dev == d ? g_rec : nullptr;
    End_t end = g_hEnd.Original<End_t>(d);
    if (k) {
        if (g_recBelow[kSetters]) end = reinterpret_cast<End_t>(g_recBelow[kSetters]);
        EndRecording(d);
    }
    const HRESULT hr = end(d, out);
    if (SUCCEEDED(hr) && out && *out && (!g_mainTid || ThisThread() == g_mainTid)) Remove(*out);   // (an older block at the same address)
    if (!k) return hr;
    Install(d);        // (Direct3D may have written the table once more)
    g_tableKnown = false;
    Forget();
    if (FAILED(hr) || !out || !*out) {
        delete k;
        return hr;
    }
    k->id = *out;
    Block*& head = g_blocks[Bucket(*out)];
    k->next = head;
    head = k;
    if (g_check || g_stats) ds2::log().Write("StateCalls: block %p recorded: %u states, %s", static_cast<void*>(*out), static_cast<unsigned>(k->items.size()), k->plain ? "followed" : "left to Direct3D");
    return hr;
}
HRESULT STDMETHODCALLTYPE HookCreate(Dev* d, DWORD type, Block9** out) {
    const HRESULT hr = g_hCreate.Original<Create_t>(d)(d, type, out);
    if (SUCCEEDED(hr) && out && *out && (!g_mainTid || ThisThread() == g_mainTid)) Remove(*out);
    return hr;
}
ULONG STDMETHODCALLTYPE HookRelease(Block9* b) {
    const ULONG n = g_hRelease.Original<Release_t>(b)(b);
    if (!n && (!g_mainTid || ThisThread() == g_mainTid)) Remove(b);
    return n;
}

// ---- saving and restoring ---------------------------------------------------------------------------------------------------------------------
void Keep(IUnknown*& held, IUnknown* now) {
    if (held == now) return;
    if (now) now->AddRef();
    if (held) held->Release();
    held = now;
}

// What the device holds for this item, asked for when it is not known. false = the device would not say.
bool Know(Dev* d, const Item& i) {
    switch (i.kind) {
        case kRS: {
            Value& s = g_rs[i.b];
            if (s.gen != g_gen) s.gen = SUCCEEDED(d->GetRenderState(static_cast<D3DRENDERSTATETYPE>(i.b), &s.v)) ? g_gen : 0;
            return s.gen == g_gen;
        }
        case kTSS: {
            Value& s = g_tss[i.a][i.b];
            if (s.gen != g_gen) s.gen = SUCCEEDED(d->GetTextureStageState(i.a, static_cast<D3DTEXTURESTAGESTATETYPE>(i.b), &s.v)) ? g_gen : 0;
            return s.gen == g_gen;
        }
        case kSS: {
            Value& s = g_ss[i.a][i.b];
            if (s.gen != g_gen) s.gen = SUCCEEDED(d->GetSamplerState(i.a, static_cast<D3DSAMPLERSTATETYPE>(i.b), &s.v)) ? g_gen : 0;
            return s.gen == g_gen;
        }
        case kTex: {
            Pointer& s = g_tex[i.a];
            if (s.gen == g_gen) return true;
            IDirect3DBaseTexture9* t = nullptr;
            if (FAILED(d->GetTexture(i.a, &t))) return false;
            s = {t, g_gen};
            g_texAlive[i.a] = {true, TextureDeaths()};
            if (t) t->Release();   // (the device's own reference stays)
            return true;
        }
        case kVS: {
            if (g_vs.gen == g_gen) return true;
            IDirect3DVertexShader9* t = nullptr;
            if (FAILED(d->GetVertexShader(&t))) return false;
            g_vs = {t, g_gen};
            if (t) t->Release();
            return true;
        }
        case kPS: {
            if (g_ps.gen == g_gen) return true;
            IDirect3DPixelShader9* t = nullptr;
            if (FAILED(d->GetPixelShader(&t))) return false;
            g_ps = {t, g_gen};
            if (t) t->Release();
            return true;
        }
        case kVSC:
        case kPSC: {
            Const* c = (i.kind == kVSC ? g_vsc : g_psc) + i.b;
            for (WORD r = 0; r < i.n; ++r) {
                if (c[r].gen == g_gen) continue;
                if (FAILED(i.kind == kVSC ? d->GetVertexShaderConstantF(i.b + r, c[r].f, 1) : d->GetPixelShaderConstantF(i.b + r, c[r].f, 1))) return false;
                c[r].gen = g_gen;
            }
            return true;
        }
    }
    return false;
}

void Save(Block& k, Item& i) {
    switch (i.kind) {
        case kRS: i.v = g_rs[i.b].v; break;
        case kTSS: i.v = g_tss[i.a][i.b].v; break;
        case kSS: i.v = g_ss[i.a][i.b].v; break;
        case kTex: {
            // The pointer the game set is only good as long as the texture lives, and with the flip model the device holds its twin, not the texture itself: the
            // game can have let go of it since. Seldom, so only then is the device asked: what it answers is alive. (A pointer this block holds already is, too.)
            Pointer& s = g_tex[i.a];
            Alive& a = g_texAlive[i.a];
            if (s.p && s.p != i.p && !(a.watched && a.deaths == TextureDeaths())) {
                IDirect3DBaseTexture9* t = nullptr;
                k.dev->GetTexture(i.a, &t);
                s.p = t;
                a = {true, TextureDeaths()};
                Keep(i.p, t);
                if (t) t->Release();
            } else {
                Keep(i.p, s.p);
            }
            break;
        }
        case kVS: Keep(i.p, g_vs.p); break;
        case kPS: Keep(i.p, g_ps.p); break;
        case kVSC:
        case kPSC: {
            const Const* c = (i.kind == kVSC ? g_vsc : g_psc) + i.b;
            for (WORD r = 0; r < i.n; ++r) std::memcpy(&k.f[(i.at + r) * 4], c[r].f, 16);
            break;
        }
    }
}

// Sets one item back unless the device holds it. The call goes to what lies below our hook, as Direct3D's own Apply would.
void Restore(Dev* d, Block& k, const Item& i) {
    switch (i.kind) {
        case kRS: {
            Value& s = g_rs[i.b];
            if (s.gen == g_gen && s.v == i.v) return;
            s = {i.v, SUCCEEDED(BELOW(d, rs, g_hRS, SetRS_t)(d, i.b, i.v)) ? g_gen : 0};
            break;
        }
        case kTSS: {
            Value& s = g_tss[i.a][i.b];
            if (s.gen == g_gen && s.v == i.v) return;
            ++g_touched[i.a];
            s = {i.v, SUCCEEDED(BELOW(d, tss, g_hTSS, SetStage_t)(d, i.a, i.b, i.v)) ? g_gen : 0};
            break;
        }
        case kSS: {
            Value& s = g_ss[i.a][i.b];
            if (s.gen == g_gen && s.v == i.v) return;
            ++g_touched[i.a];
            s = {i.v, SUCCEEDED(BELOW(d, ss, g_hSS, SetStage_t)(d, i.a, i.b, i.v)) ? g_gen : 0};
            break;
        }
        case kTex: {
            Pointer& s = g_tex[i.a];
            if (s.gen == g_gen && s.p == i.p) return;
            s = {i.p, SUCCEEDED(BELOW(d, tex, g_hTex, SetTex_t)(d, i.a, i.p)) ? g_gen : 0};
            g_texAlive[i.a] = {TextureWatched(i.p), TextureDeaths()};
            break;
        }
        case kVS:
            if (g_vs.gen == g_gen && g_vs.p == i.p) return;
            g_vs = {i.p, SUCCEEDED(BELOW(d, vs, g_hVS, SetShader_t)(d, i.p)) ? g_gen : 0};
            break;
        case kPS:
            if (g_ps.gen == g_gen && g_ps.p == i.p) return;
            g_ps = {i.p, SUCCEEDED(BELOW(d, ps, g_hPS, SetShader_t)(d, i.p)) ? g_gen : 0};
            break;
        case kVSC:
        case kPSC: {
            Const* c = (i.kind == kVSC ? g_vsc : g_psc) + i.b;
            const float* f = &k.f[i.at * 4];
            bool same = true;
            for (WORD r = 0; r < i.n && same; ++r) same = c[r].gen == g_gen && std::memcmp(c[r].f, f + r * 4, 16) == 0;
            if (same) return;
            const HRESULT hr = i.kind == kVSC ? BELOW(d, vsc, g_hVSC, SetConst_t)(d, i.b, f, i.n) : BELOW(d, psc, g_hPSC, SetConst_t)(d, i.b, f, i.n);
            Follow(i.kind == kVSC ? g_vsc : g_psc, i.kind == kVSC ? kVSCN : kPSCN, i.b, f, i.n, SUCCEEDED(hr));
            break;
        }
    }
    if (g_stats) ++g_c.sent;
}

// Inside ShaderTechnique::Reset (EndPass, End = our Apply, RestoreStates) the states RestoreStates sets are left to it: it sends the game's value for
// all of them whatever End put there, so End would only set the value from before the effect for nothing.
// Shader constants stay as the effect left them: without a shader they mean nothing, and whoever sets a shader sets its constants (D3DX at every
// BeginPass, our own passes too).
bool g_inReset = false;
bool LeftToGame(const Item& i) {
    if (i.kind == kTSS) return i.b == D3DTSS_COLOROP || i.b == D3DTSS_ALPHAOP || i.b == D3DTSS_COLORARG1 || i.b == D3DTSS_COLORARG2 || i.b == D3DTSS_ALPHAARG1 || i.b == D3DTSS_ALPHAARG2 ||
                               i.b == D3DTSS_TEXCOORDINDEX || i.b == D3DTSS_TEXTURETRANSFORMFLAGS;
    if (i.kind == kSS) return i.a < kStages && (i.b == D3DSAMP_ADDRESSU || i.b == D3DSAMP_ADDRESSV || i.b == D3DSAMP_MAGFILTER || i.b == D3DSAMP_MINFILTER || i.b == D3DSAMP_MIPFILTER);
    if (i.kind == kRS) return i.b == D3DRS_SRCBLEND || i.b == D3DRS_DESTBLEND || i.b == D3DRS_ALPHATESTENABLE || i.b == D3DRS_ALPHABLENDENABLE;
    return i.kind == kVSC || i.kind == kPSC;
}

void ForgetItem(const Item& i) {
    if (i.kind == kRS && i.b < kRSN) g_rs[i.b].gen = 0;
    if (i.kind == kTSS && i.a < kStages && i.b < kTSSN) g_tss[i.a][i.b].gen = 0, ++g_touched[i.a];
    if (i.kind == kSS && i.a < kSamplers && i.b < kSSN) g_ss[i.a][i.b].gen = 0, ++g_touched[i.a];
    if (i.kind == kTex && i.a < kSamplers) g_tex[i.a].gen = 0;
    if (i.kind == kVS) g_vs.gen = 0;
    if (i.kind == kPS) g_ps.gen = 0;
    for (WORD r = 0; r < i.n; ++r) {
        if (i.kind == kVSC && i.b + r < kVSCN) g_vsc[i.b + r].gen = 0;
        if (i.kind == kPSC && i.b + r < kPSCN) g_psc[i.b + r].gen = 0;
    }
}

// Test: everything the block holds, as the device has it now (and the vertex format, which a block with a vertex shader could touch).
std::vector<DWORD> Ask(Dev* d, const Block& k) {
    std::vector<DWORD> out;
    for (const Item& i : k.items) {
        DWORD v = 0;
        if (i.kind == kRS) d->GetRenderState(static_cast<D3DRENDERSTATETYPE>(i.b), &v);
        if (i.kind == kTSS) d->GetTextureStageState(i.a, static_cast<D3DTEXTURESTAGESTATETYPE>(i.b), &v);
        if (i.kind == kSS) d->GetSamplerState(i.a, static_cast<D3DSAMPLERSTATETYPE>(i.b), &v);
        IUnknown* p = nullptr;
        if (i.kind == kTex) d->GetTexture(i.a, reinterpret_cast<IDirect3DBaseTexture9**>(&p));
        if (i.kind == kVS) d->GetVertexShader(reinterpret_cast<IDirect3DVertexShader9**>(&p));
        if (i.kind == kPS) d->GetPixelShader(reinterpret_cast<IDirect3DPixelShader9**>(&p));
        if (p) p->Release(), v = reinterpret_cast<DWORD>(p);
        out.push_back(v);
        for (WORD r = 0; r < i.n; ++r) {
            DWORD f[4] = {};
            if (i.kind == kVSC) d->GetVertexShaderConstantF(i.b + r, reinterpret_cast<float*>(f), 1);
            else d->GetPixelShaderConstantF(i.b + r, reinterpret_cast<float*>(f), 1);
            out.insert(out.end(), f, f + 4);
        }
    }
    DWORD fvf = 0;
    d->GetFVF(&fvf);
    out.push_back(fvf);
    return out;
}

// The block, when it may be handled here: known, and called by the presenting thread on the device we follow.
Block* Ours(Block9* b) {
    if (!g_mainTid || ThisThread() != g_mainTid || g_rec) return nullptr;
    Block* k = Find(b);
    return k && Enter(k->dev) == Path::Follow ? k : nullptr;
}

HRESULT STDMETHODCALLTYPE HookCapture(Block9* b) {
    const Block_t orig = g_hCapture.Original<Block_t>(b);
    ++g_saves;   // (from any thread; a lost count does no harm)
    Block* k = Ours(b);
    if (k && k->plain && g_on && Followed(k->dev)) {
        bool ok = true;
        for (const Item& i : k->items) ok = ok && Know(k->dev, i);
        if (ok) {
            for (Item& i : k->items) Save(*k, i);
            k->ours = true;
            if (g_stats) ++g_c.captures;
            return g_check == 2 ? orig(b) : D3D_OK;
        }
    }
    if (g_stats) ++g_c.realCaptures;
    const HRESULT hr = orig(b);
    if (k && SUCCEEDED(hr)) k->ours = false;
    return hr;
}

// Test: nobody may count on the constants an effect left behind; with these values the picture would fall apart.
void Spoil(Dev* d, const Item& i) {
    const std::vector<float> f(i.n * 4u, 1e30f);
    if (i.kind == kVSC) BELOW(d, vsc, g_hVSC, SetConst_t)(d, i.b, f.data(), i.n);
    else BELOW(d, psc, g_hPSC, SetConst_t)(d, i.b, f.data(), i.n);
    ForgetItem(i);
}

HRESULT STDMETHODCALLTYPE HookApply(Block9* b) {
    const Block_t orig = g_hApply.Original<Block_t>(b);
    Block* k = Ours(b);
    if (k && k->ours) {
        if (g_on) Followed(k->dev);
        if (!g_on) Forget();   // (saved before the switch went off or the hooks were lost: every value is sent)
        const bool defer = g_inReset && g_on && g_check != 2;
        for (const Item& i : k->items)
            if (!defer || !LeftToGame(i)) Restore(k->dev, *k, i);
            else if (g_check && i.n) Spoil(k->dev, i);
        if (g_stats) ++g_c.applies;
        if (g_check == 1) {   // every other value is back?
            const std::vector<DWORD> now = Ask(k->dev, *k);
            size_t at = 0;
            for (const Item& i : k->items) {
                const DWORD v = i.kind <= kSS ? i.v : i.kind <= kPS ? reinterpret_cast<DWORD>(i.p) : 0;
                if (i.kind == kTex) {   // (a layer below may hand the device a twin of the texture: the FlipModel hub does. Setting it once more must change nothing.)
                    IDirect3DBaseTexture9* t = nullptr;
                    g_hTex.Original<SetTex_t>(k->dev)(k->dev, i.a, i.p);
                    if (SUCCEEDED(k->dev->GetTexture(i.a, &t)) && ++g_c.checked && reinterpret_cast<DWORD>(t) != now[at]) Mismatch("restored texture", i.a, 0, reinterpret_cast<DWORD>(t), now[at]);
                    if (t) t->Release();
                } else if (i.kind <= kPS && !(defer && LeftToGame(i)) && ++g_c.checked && now[at] != v) {
                    Mismatch("restored state", i.kind, i.b, v, now[at]);
                }
                if (i.n && !defer && std::memcmp(&k->f[i.at * 4], &now[at + 1], i.n * 16) != 0) Mismatch("restored constants", i.kind, i.b, 0, 0);
                at += 1 + i.n * 4;
            }
        }
        if (g_check != 2) return D3D_OK;
        const std::vector<DWORD> mine = Ask(k->dev, *k);
        const HRESULT hr = orig(b);
        const std::vector<DWORD> theirs = Ask(k->dev, *k);
        g_c.checked += mine.size();
        for (size_t n = 0; n < mine.size(); ++n)
            if (mine[n] != theirs[n]) Mismatch("restored value", static_cast<DWORD>(n), static_cast<DWORD>(k->items.size()), theirs[n], mine[n]);
        return hr;
    }
    if (g_stats) ++g_c.realApplies;
    const HRESULT hr = orig(b);
    if (k) {
        for (const Item& i : k->items) ForgetItem(i);
    } else if (g_mainTid && ThisThread() == g_mainTid) {
        Forget();
    } else {
        InterlockedExchange(&g_dirty, 1);
    }
    return hr;
}

// ---- the game's own restore: Rapi::RestoreStates, after every use of an effect ----------------------------------------------------------------
// It sends 13 cached states of each of the 8 stages and four render states (Steam 0x502440, Broken World 0x510710, the same instructions and
// offsets). Here only those go out that the device does not hold; in the same order and through the device's table, so every plugin sees them.
using RestoreStates_t = void(__fastcall*)(BYTE* rapi, void* edx);
RestoreStates_t g_restoreStates = nullptr;
constexpr char kRestorePattern[] = "53 56 8B D9 57 33 F6 8D BB D0 08 00 00 8D 49 00 8B 57 F8 8B 83 C0 06 00 00 8B 08 6A 00 52 6A 01 56 50 FF 91 0C 01 00 00";
constexpr BYTE kRestorePrologue[] = {0x53, 0x56, 0x8B, 0xD9, 0x57};
constexpr DWORD kOffDevice = 0x6C0, kOffAlphaBlend = 0x7CA, kOffStages = 0x8C8, kOffAlphaTest = 0xA68, kOffSrcBlend = 0xA6C, kOffDestBlend = 0xA70;
struct StageStates { DWORD v[13]; };
const struct { bool sampler; BYTE type; } kStageOrder[13] = {
    {false, D3DTSS_COLOROP}, {false, D3DTSS_ALPHAOP}, {true, D3DSAMP_ADDRESSU}, {true, D3DSAMP_ADDRESSV}, {true, D3DSAMP_MAGFILTER}, {true, D3DSAMP_MINFILTER}, {true, D3DSAMP_MIPFILTER},
    {false, D3DTSS_COLORARG1}, {false, D3DTSS_COLORARG2}, {false, D3DTSS_ALPHAARG1}, {false, D3DTSS_ALPHAARG2}, {false, D3DTSS_TEXCOORDINDEX}, {false, D3DTSS_TEXTURETRANSFORMFLAGS}};

// A filter the game asks for does not reach the device as it is: DS2Graphics makes linear minification anisotropic and adds the anisotropy and the
// mip bias (mods/filtering/samplers.cpp). So for the two filters it is remembered what a request led to; it is repeated unless all of that still holds.
struct Asked { DWORD want, gen; Value got, aniso, bias; } g_asked[kStages][2];
bool Same(const Value& a, const Value& b) { return a.gen == g_gen && b.gen == g_gen && a.v == b.v; }

void SendFilter(Dev* d, DWORD stage, DWORD type, DWORD want) {
    Asked& a = g_asked[stage][type == D3DSAMP_MIPFILTER];
    const Value* s = g_ss[stage];
    if (a.gen == g_gen && a.want == want && Same(a.got, s[type]) && Same(a.aniso, s[D3DSAMP_MAXANISOTROPY]) && Same(a.bias, s[D3DSAMP_MIPMAPLODBIAS])) return;
    d->SetSamplerState(stage, static_cast<D3DSAMPLERSTATETYPE>(type), want);
    const Item aniso = {kSS, static_cast<BYTE>(stage), D3DSAMP_MAXANISOTROPY}, bias = {kSS, static_cast<BYTE>(stage), D3DSAMP_MIPMAPLODBIAS};
    Know(d, aniso), Know(d, bias);
    a = {want, g_gen, s[type], s[D3DSAMP_MAXANISOTROPY], s[D3DSAMP_MIPMAPLODBIAS]};
}

void SendRS(Dev* d, D3DRENDERSTATETYPE t, DWORD v) {
    const Value& s = g_rs[t];
    if (s.gen != g_gen || s.v != v) d->SetRenderState(t, v);
}

void __fastcall HookRestoreStates(BYTE* rapi, void* edx) {
    Dev* d = *reinterpret_cast<Dev**>(rapi + kOffDevice);
    if (!g_on || !d || d != g_dev || ThisThread() != g_mainTid || Enter(d) != Path::Follow || !Followed(d)) {
        g_restoreStates(rapi, edx);
        return;
    }
    const auto* cache = reinterpret_cast<const StageStates*>(rapi + kOffStages);
    static struct { StageStates sent; DWORD gen, touched; } last[kStages];   // a stage the device and the game left alone since the last time
    for (DWORD stage = 0; stage < kStages; ++stage) {
        auto& l = last[stage];
        if (l.gen == g_gen && l.touched == g_touched[stage] && std::memcmp(&l.sent, &cache[stage], sizeof(l.sent)) == 0) continue;
        for (int i = 0; i < 13; ++i) {
            const DWORD want = cache[stage].v[i], type = kStageOrder[i].type;
            if (!kStageOrder[i].sampler) {
                const Value& s = g_tss[stage][type];
                if (s.gen != g_gen || s.v != want) d->SetTextureStageState(stage, static_cast<D3DTEXTURESTAGESTATETYPE>(type), want);
            } else if (type == D3DSAMP_MINFILTER || type == D3DSAMP_MIPFILTER) {
                SendFilter(d, stage, type, want);
            } else {
                const Value& s = g_ss[stage][type];
                if (s.gen != g_gen || s.v != want) d->SetSamplerState(stage, static_cast<D3DSAMPLERSTATETYPE>(type), want);
            }
        }
        l = {cache[stage], g_gen, g_touched[stage]};
    }
    SendRS(d, D3DRS_SRCBLEND, *reinterpret_cast<DWORD*>(rapi + kOffSrcBlend));
    SendRS(d, D3DRS_DESTBLEND, *reinterpret_cast<DWORD*>(rapi + kOffDestBlend));
    SendRS(d, D3DRS_ALPHATESTENABLE, rapi[kOffAlphaTest] ? TRUE : FALSE);
    SendRS(d, D3DRS_ALPHABLENDENABLE, rapi[kOffAlphaBlend] ? TRUE : FALSE);
    if (g_stats) ++g_c.gameRestores;
    if (g_check) {
        g_expectNothing = true;
        g_restoreStates(rapi, edx);
        g_expectNothing = false;
    }
}

// ShaderTechnique::Reset (Steam 0x52e950, Broken World 0x52e4a0): EndPass, End, and RestoreStates as its last jump.
using Reset_t = void(__fastcall*)(void* technique, void* edx);
Reset_t g_reset = nullptr;
constexpr char kResetPattern[] = "56 8B F1 83 7E 24 FF 74 21 8B 46 08 8B 40 04 8B 08 6A 00 50 FF 91 08 01 00 00 50 E8 ?? ?? ?? ?? 83 C4 08";
constexpr BYTE kResetPrologue[] = {0x56, 0x8B, 0xF1, 0x83, 0x7E, 0x24, 0xFF};
void __fastcall HookReset(void* technique, void* edx) {
    // (only when RestoreStates will run here for sure: on the thread, the device and with the switch our version of it needs)
    g_inReset = g_on && g_dev && g_mainTid && ThisThread() == g_mainTid && !g_dirty && Followed(g_dev);
    g_reset(technique, edx);
    g_inReset = false;
}

// ---- the hub's events -------------------------------------------------------------------------------------------------------------------------
void Install(Dev* d) {
    for (ds2::VtableHook* h : {&g_hRS, &g_hTSS, &g_hSS, &g_hTex, &g_hVS, &g_hPS, &g_hVSC, &g_hPSC, &g_hCreate, &g_hBegin, &g_hEnd}) h->Install(d);
    g_below = {g_hRS.Original<SetRS_t>(d), g_hTSS.Original<SetStage_t>(d), g_hSS.Original<SetStage_t>(d), g_hTex.Original<SetTex_t>(d),
               g_hVS.Original<SetShader_t>(d), g_hPS.Original<SetShader_t>(d), g_hVSC.Original<SetConst_t>(d), g_hPSC.Original<SetConst_t>(d)};
    for (int i = 0; i < kSetters; ++i) reinterpret_cast<void**>(&g_below)[i] = TexFillDoor(reinterpret_cast<void**>(&g_below)[i]);   // (SkipDeviceLock: not while the loader is inside)
    g_belowDev = d;
    static Dev* done;
    if (done == d) return;
    Block9* sb = nullptr;   // a throwaway block: all of them share the class's table
    if (SUCCEEDED(d->CreateStateBlock(D3DSBT_PIXELSTATE, &sb)) && sb) {
        g_hRelease.Install(sb);
        g_hCapture.Install(sb);
        g_hApply.Install(sb);
        sb->Release();
        done = d;
    }
}
void OnCreated(Dev* d, const D3DPRESENT_PARAMETERS*, bool) {
    InterlockedExchange(&g_dirty, 1);
    Install(d);
}
void OnBeforeReset(Dev*) { InterlockedExchange(&g_dirty, 1); }
void OnFrame(Dev* d) {
    if (g_mainTid != ThisThread()) {   // (the very first frame can come from another thread than the game's)
        if (g_mainTid) ds2::log().Write("StateCalls: frames now come from thread %lu, before from %lu", ThisThread(), static_cast<DWORD>(g_mainTid));
        g_mainTid = ThisThread();
    }
    if (g_rec && g_recTid == ThisThread()) {   // (nobody records across a frame: its end went past us)
        ds2::log().Write("SkipRepeatedStates: a recording without an end was given up");
        Block* k = g_rec;
        if (k->dev == d) EndRecording(d);
        g_rec = nullptr;
        delete k;
    }
    Install(d);
    g_tableKnown = false;
    Forget();
    static unsigned stay;
    if (g_saves >= kBusySaves) stay = kStayFrames;
    else if (stay) --stay;
    g_saves = 0;
    g_on = g_wanted && (stay || g_always);
    if ((g_stats || g_check) && ++g_frames % 600 == 0) {
        const double n = 600;
        ds2::log().Write("StateCalls: per frame: render states %.0f (%.0f not sent), stage states %.0f (%.0f), sampler states %.0f (%.0f); saves %.0f, restores %.0f with %.0f states sent, the game's restore %.0f; by Direct3D: "
                         "saves %.1f, restores %.1f; %llu checks, %llu mismatches",
                         g_c.seen[0] / n, g_c.skipped[0] / n, g_c.seen[1] / n, g_c.skipped[1] / n, g_c.seen[2] / n, g_c.skipped[2] / n, g_c.captures / n, g_c.applies / n, g_c.sent / n, g_c.gameRestores / n,
                         g_c.realCaptures / n, g_c.realApplies / n, g_c.checked, g_c.mismatches);
        const unsigned long long checked = g_c.checked, bad = g_c.mismatches;
        g_c = {};
        g_c.checked = checked, g_c.mismatches = bad;
    }
}

}  // namespace

bool StateCallsSetter(const void* fn) {   // for the gate (texfill.cpp)
    for (int i = 0; i < kSetters; ++i)
        if (kOwn[i].fn == fn) return true;
    return false;
}

void InstallStateCalls() {
    // The Steam game never uses enough effects (its water about 14 a frame): the hooks would only be in the way there. A check mode puts them in anyway.
    if (ds2::ExeKind() != ds2::Exe::BrokenWorld && !GetEnvironmentVariableA("DS2_STATECALLS_CHECK", nullptr, 0)) return;
    const ds2::d3dhub::Api* hub = ds2::d3dhub::Connect("DS2Fixes");
    if (!hub) {
        ds2::log().Write("SKIP SkipRepeatedStates: no usable d3d hub");
        return;
    }
    char check[8] = {};
    if (GetEnvironmentVariableA("DS2_STATECALLS_CHECK", check, sizeof(check))) g_check = check[0] == '2' ? 2 : 1, g_always = check[0] != '1';
    g_stats = g_check != 0 || GetEnvironmentVariableA("DS2_STATECALLS_STATS", nullptr, 0) != 0;
    ds2::d3dhub::Callbacks cb;
    cb.name = "DS2Fixes state calls";
    cb.priority = 5;   // (early: our hooks lie below the other plugins', next to the device)
    cb.Created = OnCreated;
    cb.BeforeReset = OnBeforeReset;
    cb.AfterReset = OnCreated;
    cb.Frame = OnFrame;
    const DWORD need = ds2::d3dhub::kHaveDevice | ds2::d3dhub::kHavePresent;
    g_wanted = true;
    const DWORD have = hub->Register(&cb);
    g_installed = (have & need) == need;
    if (!g_installed) {
        g_wanted = false;
        ds2::log().Write("SKIP SkipRepeatedStates: the Direct3D hooks it needs are not all available (0x%lX of 0x%lX)", static_cast<unsigned long>(have), static_cast<unsigned long>(need));
        return;
    }
    if (const DWORD site = ds2::FindUnique(kRestorePattern))
        g_restoreStates = static_cast<RestoreStates_t>(ds2::Detour(site, kRestorePrologue, sizeof(kRestorePrologue), reinterpret_cast<void*>(HookRestoreStates), "Rapi::RestoreStates"));
    if (g_restoreStates)   // (Reset leaves work to our RestoreStates: only with it)
        if (const DWORD site = ds2::FindUnique(kResetPattern))
            g_reset = static_cast<Reset_t>(ds2::Detour(site, kResetPrologue, sizeof(kResetPrologue), reinterpret_cast<void*>(HookReset), "ShaderTechnique::Reset"));
    if (!g_restoreStates) ds2::log().Write("SkipRepeatedStates: the game's restore function was not found; its calls are filtered one by one");
    ds2::log().Write("SkipRepeatedStates: on (states already set are not sent again, effects save and restore only what they change)%s", g_check ? " [check mode]" : "");
}

int ApplySkipRepeatedStates(bool on) {
    if (ds2::ExeKind() != ds2::Exe::BrokenWorld && !g_installed) return 1;   // (nothing to do in this game)
    static bool tried = false;                       // (callbacks cannot be taken out: never register twice)
    if (on && !g_installed && !tried) tried = true, InstallStateCalls();   // (the next frame hooks the device there is)
    InterlockedExchange(&g_dirty, 1);
    g_wanted = on && g_installed;
    if (!g_wanted) g_on = false;                     // (a save made here is still restored here: Block::ours)
    return !on || g_installed ? 1 : -1;
}
