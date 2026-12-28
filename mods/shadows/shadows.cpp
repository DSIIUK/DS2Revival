// The shadows of characters and objects ([Graphics] ShadowSize, CleanShadows), DS2Graphics.
//
// How the game makes one: it draws the object's silhouette, seen from the light, into one shared picture ("target"), draws that through the
// effect "ShadowBlur" into the object's own picture and lays that over the ground, darkening it. All three have the same size.
//
//   ShadowSize=game (default; or 512, 1024, 2048, 4096): the size of the objects' pictures. The game takes it from system_detail.gas
//     (shadow_tex_size of the video-memory class closest to the card's, 256 on modern cards). The device set-up (Steam 0x50e1b0 region,
//     "best matching video mode record") copies the record's shadow size into the renderer (+0x784) that the shadow code later reads; our
//     stub puts the chosen size in the register just before that store, so system_detail.gas stays untouched.
//
//   CleanShadows=1 (default 0): crisp, smooth edges. The game's blur reads 12 fixed points spread over up to 2% of the picture, whatever its
//     size: at the head end the outline shows several times over, at the feet end (where the spread is 0) it has bare pixel steps. With the
//     setting on, the silhouette is drawn twice as large as the object's picture, and the blur's pixel shader is replaced by our own: 16
//     evenly spread points over at most 0.8%, never less than one pixel of the result, so every edge is averaged and none is smeared. The
//     objects' pictures are 512 unless ShadowSize names another size. The effect's text is changed in memory on its way to the Direct3D
//     effect compiler (mods/shaders/effecttext.cpp); nothing of the game's shader is stored here, and a mod's own effect is left alone.
//
// Both apply the next time a game is loaded: the game makes the objects' pictures and loads its effects anew then. The shared target it
// makes only once, when it starts; EnsureTarget replaces it when its size no longer fits.
#include "../common/patch.h"
#include "../shaders/effecttext.h"
#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <string>
#include <string_view>

namespace {

DWORD g_shadowSize = 0;   // what the stub writes: 0 = leave the game's value
DWORD g_shadowTramp = 0;  // the original lea + mov, then back
DWORD g_wantedSize = 0;   // [Graphics] ShadowSize, 0 = game
bool g_clean = false;     // [Graphics] CleanShadows
bool g_cleanLoaded = false;   // the blur the game is using now is ours (set when the effect is loaded)

void Choose() { g_shadowSize = g_wantedSize ? g_wantedSize : g_clean ? 512 : 0; }

// ---- size of the objects' pictures ----------------------------------------------------------------------
// "push eax; lea ecx,[edi+0x798]; mov [edi+0x784],edx; call ..." in the video-mode selection: edx = the chosen record's
// shadow_tex_size. The stub replaces edx when a size is configured, then runs the original two instructions.
void InstallSize() {
    const DWORD site = ds2::FindUnique("50 8D 8F 98 07 00 00 89 97 84 07 00 00 E8 ?? ?? ?? ??");
    if (!site) {
        ds2::log().Write("SKIP graphics: shadow size - video mode selection not found");
        return;
    }
    // cmp dword ptr [g_shadowSize], 0 / je +6 / mov edx, [g_shadowSize] / jmp dword ptr [g_shadowTramp]
    BYTE code[24];
    BYTE* c = code;
    auto put32 = [&](DWORD v) { std::memcpy(c, &v, 4); c += 4; };
    *c++ = 0x83; *c++ = 0x3D; put32(reinterpret_cast<DWORD>(&g_shadowSize)); *c++ = 0x00;
    *c++ = 0x74; *c++ = 0x06;
    *c++ = 0x8B; *c++ = 0x15; put32(reinterpret_cast<DWORD>(&g_shadowSize));
    *c++ = 0xFF; *c++ = 0x25; put32(reinterpret_cast<DWORD>(&g_shadowTramp));
    void* stub = VirtualAlloc(nullptr, 64, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
    if (!stub) return;
    std::memcpy(stub, code, c - code);
    const BYTE expect[12] = {0x8D, 0x8F, 0x98, 0x07, 0x00, 0x00, 0x89, 0x97, 0x84, 0x07, 0x00, 0x00};
    void* tramp = ds2::Detour(site + 1, expect, sizeof(expect), stub, "graphics: shadow texture size (ShadowSize, CleanShadows)");
    if (tramp) g_shadowTramp = reinterpret_cast<DWORD>(tramp);
}

// ---- the shared target ----------------------------------------------------------------------------------
using CreateBlankTexture_t = unsigned(__fastcall*)(void* rapi, void* edx, int w, int h, DWORD color, int optimize, int alpha, int matchPrimary, int renderTarget, int isNew);
using FindShader_t = void*(__fastcall*)(void* mgr, void* edx, const void* name);
CreateBlankTexture_t g_createTexture = nullptr;
FindShader_t g_findShader = nullptr;
const void* g_blurName = nullptr;   // the game's own static string "ShadowBlur"
DWORD g_targetTramp = 0;

struct Target { DWORD size, handle; };
Target g_targets[8];   // the ones made so far: a size that comes back is used again (a handle is never freed: the engine may still name it)
int g_targetCount = 0;
DWORD g_failedSize = 0;

// Before a silhouette is drawn: makes the shared target the size that belongs to the objects' pictures and the blur in use.
void __cdecl EnsureTarget(BYTE* siege, BYTE* rapi) {
    DWORD& handle = *reinterpret_cast<DWORD*>(siege + 0x1f4);
    DWORD& size = *reinterpret_cast<DWORD*>(siege + 0x1f8);
    const DWORD object = *reinterpret_cast<const DWORD*>(rapi + 0x784);
    const DWORD want = g_cleanLoaded ? (std::min)(object * 2, 4096ul) : object;
    if (size == want || want < 64 || want == g_failedSize) return;
    if (size * 2 == object && !g_findShader(*reinterpret_cast<void**>(rapi + 0x10a8), nullptr, g_blurName)) return;   // the game's choice without a blur
    int at = -1;
    for (int i = 0; i < g_targetCount; ++i)
        if (g_targets[i].handle == handle) at = i;
    if (at < 0) {   // the game made a new one (at its start, or a new renderer): what we knew is gone
        g_targets[0] = {size, handle};
        g_targetCount = 1;
    }
    for (int i = 0; i < g_targetCount; ++i)
        if (g_targets[i].size == want) {
            size = want;
            handle = g_targets[i].handle;
            return;
        }
    const DWORD made = g_targetCount < 8 ? g_createTexture(rapi, nullptr, want, want, 0xFFFFFFFF, 0, 0, 1, 1, 0) : 0;
    if (!made) {
        g_failedSize = want;
        ds2::log().Write("graphics: no %lux%lu picture for shadow silhouettes, staying at %lux%lu", want, want, size, size);
        return;
    }
    ds2::log().Write("graphics: shadow silhouettes %lux%lu (were %lux%lu), shadows %lux%lu", want, want, size, size, object, object);
    g_targets[g_targetCount++] = {want, made};
    size = want;
    handle = made;
}

void InstallTarget() {
    // SiegeEngine::AttachRenderer (Steam 0x6b7626, Broken World 0x6c98c6): the renderer's size -> the target's size, the look for the effect
    // "ShadowBlur", the target. It names the three things we call.
    const DWORD attach = ds2::FindUnique("8B 86 84 07 00 00 89 87 F8 01 00 00 8B 8E A8 10 00 00 68 ?? ?? ?? ?? E8 ?? ?? ?? ?? 85 C0 75 0E "
                                         "8B 8E 84 07 00 00 D1 E9 89 8F F8 01 00 00 8B 87 F8 01 00 00 6A 00 6A 01 6A 01 6A 00 6A 00 6A FF 50 50 8B CE E8 ?? ?? ?? ??");
    // SiegeWalker::GenerateShadow (Steam 0x6d9b74, Broken World 0x6ec064): "mov eax,[eax+0x1f4]" (eax = the siege engine, esi = the
    // renderer), then the target is set for the silhouette.
    const DWORD site = ds2::FindUnique("8B 80 F4 01 00 00 6A 00 6A 01 50 8B CE E8 ?? ?? ?? ?? 84 C0 0F 84");
    if (!attach || !site) {
        ds2::log().Write("SKIP graphics: shadow silhouettes - %s not found, their size changes at the next start only", attach ? "the drawing code" : "the set-up code");
        return;
    }
    auto target = [](DWORD call) { return call + 5 + *reinterpret_cast<const DWORD*>(call + 1); };
    g_blurName = *reinterpret_cast<const void* const*>(attach + 0x13);
    g_findShader = reinterpret_cast<FindShader_t>(target(attach + 0x17));
    g_createTexture = reinterpret_cast<CreateBlankTexture_t>(target(attach + 0x44));
    // pushad / push esi / push eax / call EnsureTarget / add esp, 8 / popad / jmp dword ptr [g_targetTramp]
    BYTE* stub = static_cast<BYTE*>(VirtualAlloc(nullptr, 64, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE));
    if (!stub) return;
    BYTE* c = stub;
    auto put32 = [&](DWORD v) { std::memcpy(c, &v, 4); c += 4; };
    *c++ = 0x60; *c++ = 0x56; *c++ = 0x50;
    *c++ = 0xE8; put32(reinterpret_cast<DWORD>(&EnsureTarget) - (reinterpret_cast<DWORD>(c) + 4));
    *c++ = 0x83; *c++ = 0xC4; *c++ = 0x08; *c++ = 0x61;
    *c++ = 0xFF; *c++ = 0x25; put32(reinterpret_cast<DWORD>(&g_targetTramp));
    const BYTE expect[6] = {0x8B, 0x80, 0xF4, 0x01, 0x00, 0x00};
    void* tramp = ds2::Detour(site, expect, sizeof(expect), stub, "graphics: shadow silhouette size (ShadowSize, CleanShadows)");
    if (tramp) g_targetTramp = reinterpret_cast<DWORD>(tramp);
}

// ---- the blur -------------------------------------------------------------------------------------------
constexpr int kPoints = 16;          // even; ps_2_0 allows 32 texture reads
constexpr unsigned kStockCrc = 0x51EB47EFu;   // of the game's shadowblur.fx
constexpr double kSpread = 0.008;    // of the picture, at the end far from the feet

// Our pixel shader: the average of kPoints points spread evenly over a disc (each on its own ring, a golden angle further). The effect's
// picture has the feet at y = 1; there and wherever the disc would be smaller, it covers one pixel of the result.
std::string CleanBlur(DWORD size) {
    char line[200];
    sprintf_s(line, "float4 ps_shadow_blur( float2 at : TEXCOORD0 ) : COLOR\n{\n float r = max( %.6f * (1.0f - at.y), %.6f );\n float s = 0.0f;\n", kSpread, 1.0 / size);
    std::string out = line;
    auto point = [](int i, double& x, double& y) {
        const double angle = i * 3.14159265358979 * (3.0 - std::sqrt(5.0)), ring = std::sqrt((i + 0.5) / kPoints);
        x = ring * std::cos(angle);
        y = ring * std::sin(angle);
    };
    for (int i = 0; i < kPoints; i += 2) {
        double x0, y0, x1, y1;
        point(i, x0, y0);
        point(i + 1, x1, y1);
        sprintf_s(line, " { float4 o = float4( %.6f, %.6f, %.6f, %.6f ) * r; s += tex2D( ShadowMap, at + o.xy ).r + tex2D( ShadowMap, at + o.wz ).r; }\n", x0, y0, y1, x1);
        out += line;
    }
    sprintf_s(line, " s *= %.8f;\n return float4( s, s, s, s );\n}", 1.0 / kPoints);
    return out + line;
}

unsigned Crc32(const char* s, unsigned n) {
    unsigned crc = 0xFFFFFFFFu;
    for (unsigned i = 0; i < n; ++i) {
        crc ^= static_cast<unsigned char>(s[i]);
        for (int k = 0; k < 8; ++k) crc = (crc >> 1) ^ (0xEDB88320u & (0u - (crc & 1)));
    }
    return ~crc;
}

std::string PatchBlur(const char* source, unsigned length) {
    const std::string_view text(source, length);
    const size_t name = text.find("ps_shadow_blur");
    if (name == std::string_view::npos) return {};
    g_cleanLoaded = false;
    if (!g_clean) return {};
    // the game's file (both games load the same one); any other is a mod's, and stays
    const size_t begin = text.rfind('\n', name) + 1, open = text.find('{', name), end = text.find("\n}", name);
    if (length != 2124 || Crc32(source, length) != kStockCrc || open == std::string_view::npos || end == std::string_view::npos || end < open) {
        ds2::log().Write("SKIP graphics: CleanShadows - the game's shadow blur is not the known one (%u bytes, crc %08X), it stays", length, Crc32(source, length));
        return {};
    }
    std::string out(text.substr(0, begin));
    out += CleanBlur(g_shadowSize);
    out += text.substr(end + 2);
    g_cleanLoaded = true;
    ds2::log().Write("graphics: clean shadows, the blur has %d points over %.1f%% (shadows %lux%lu)", kPoints, kSpread * 100, g_shadowSize, g_shadowSize);
    return out;
}

// Puts in what the two settings need, once; past that the variables above decide. False = nothing went in.
bool Install() {
    if (g_shadowSize && !g_shadowTramp) ds2::live::InstallNow(InstallSize);
    if (g_shadowSize && !g_targetTramp) ds2::live::InstallNow(InstallTarget);
    if (g_clean && !gfx::effecttext::Add(PatchBlur)) return false;
    return !g_shadowSize || g_shadowTramp;
}

}  // namespace

namespace gfx::tweaks {

void SetShadowSize(const char* value) {
    DWORD size = static_cast<DWORD>(std::atoi(value));
    if (_stricmp(value, "game") != 0 && value[0] && (size < 64 || size > 4096 || (size & (size - 1)))) {
        ds2::log().Write("SKIP graphics: ShadowSize=%s is not a power of two from 64 to 4096", value);
        size = 0;
    }
    g_wantedSize = size;
    Choose();
    if (size) ds2::log().Write("graphics: shadow textures %lux%lu (ShadowSize)", size, size);
}

void ConfigureShadows(const char* size, bool clean) {
    g_clean = clean;
    SetShadowSize(size);
    Install();
}

// 1 = used the next time a game is loaded, -1 = a patch did not go in, 0 = another setting.
int ApplyShadowsLive(const char* key, const char* value) {
    if (!_stricmp(key, "ShadowSize")) SetShadowSize(value);
    else if (!_stricmp(key, "CleanShadows")) {
        g_clean = std::atoi(value) != 0;
        Choose();
    } else return 0;
    ds2::live::Running() = true;
    return Install() ? 1 : -1;
}

}  // namespace gfx::tweaks
