// Finer glow ([Graphics] FinerGlow=512, 0 = the stock glow; 64..2048, a power of two), DS2Graphics.
//
// The game draws the bloom around crystals, lanterns and magic into two square render targets whose size is the effect file's
// own `GLOW_TEX_SIZE = 256` (world/global/effects/shaders/glow.fx; Broken World's glow.fx is a different file), blurs them with
// 13 taps of 1/256 of the picture and adds the result over the screen (docs/graphics/before-after.md). The engine takes the
// targets' size from the effect when it loads it. This patches the effect's source text in memory, between the engine reading
// glow.fx and handing it to the Direct3D effect compiler: the same glow (same radius, strength, Gaussian) on an N x N grid - the
// stock Gaussian at the finer texel grid, merged in pairs so that two bilinear reads cover one pair of texels (13 taps at 512,
// 25 at 1024; the shader model allows 32 reads), the two glow samplers set to linear filtering. It is what tools/finerglow.py
// (--style smooth) wrote into Mods\FinerGlow; nothing is written to disk, nothing of GPG's shader is stored here, and no game
// file changes. Cosmetic and local: other players need nothing.
//
// Hook: the engine function that calls D3DXCreateEffect (Steam sub_5323c0 = thiscall(source text, length, third), retn 0xc; Broken World has the
// same code with D3DX linked in statically), found by its first bytes. Only an effect whose text has the glow's own
// definitions is touched; anything unexpected leaves the game's text alone (log line).
#include "../common/livefeature.h"
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <regex>
#include <string>
#include <string_view>
#include <vector>

namespace {

constexpr int kStockSize = 256;
constexpr double kStockSigma = 2.0;
constexpr int kStockRadius = 6;

int g_size = 512;
bool g_logged = false;

struct Tap {
    double offset, weight;
};

// The stock Gaussian on a size x size grid as (offset in texels, weight) for bilinear reads: the centre texel, then the pairs
// (1,2) (3,4) ... on each side, each read at the weighted position between its two texels.
std::vector<Tap> SmoothTaps(int size) {
    double sigma = kStockSigma * size / kStockSize;
    int radius = kStockRadius * size / kStockSize;
    std::vector<double> g(radius + 1);
    for (int j = 0; j <= radius; ++j) g[j] = std::exp(-double(j) * j / (2 * sigma * sigma));
    double side = 0;
    for (int j = 1; j <= radius; ++j) side += g[j];
    double total = g[0] + 2 * side;
    const double stockSum = 0.199471 + 2 * (0.176033 + 0.120985 + 0.064759 + 0.026995 + 0.008764 + 0.002216);   // keep the stock strength
    std::vector<double> w(radius + 1);
    for (int j = 0; j <= radius; ++j) w[j] = g[j] / total * stockSum;
    std::vector<Tap> taps = {{0.0, w[0]}};
    for (int j = 1; j <= radius;) {
        if (j + 1 <= radius) {
            double wt = w[j] + w[j + 1];
            taps.push_back({(j * w[j] + (j + 1) * w[j + 1]) / wt, wt});
            j += 2;
        } else {
            taps.push_back({double(j), w[j]});
            ++j;
        }
    }
    return taps;
}

std::string SmoothBlock(int size, bool crlf) {
    std::vector<Tap> taps = SmoothTaps(size), sided;
    for (size_t i = taps.size() - 1; i >= 1; --i) sided.push_back({-taps[i].offset, taps[i].weight});
    sided.push_back(taps[0]);
    for (size_t i = 1; i < taps.size(); ++i) sided.push_back(taps[i]);
    const char* nl = crlf ? "\r\n" : "\n";
    char line[96];
    std::string out;
    sprintf_s(line, "static const int bloomSize = %d;", static_cast<int>(sided.size()));
    out += line;
    out += nl;
    out += "static const float2 TexelCoordsBloom[bloomSize] = ";
    out += nl;
    out += "{";
    out += nl;
    for (const Tap& t : sided) {
        sprintf_s(line, "\t{ %+.6f / GLOW_TEX_SIZE, 0 },", t.offset);
        out += line;
        out += nl;
    }
    out += "};";
    out += nl;
    out += nl;
    out += "static const float BloomWeights[bloomSize] = ";
    out += nl;
    out += "{";
    out += nl;
    for (const Tap& t : sided) {
        sprintf_s(line, "    %.6f * GLOW_STRENGTH,", t.weight);
        out += line;
        out += nl;
    }
    out += "};";
    return out;
}

// The text of the glow effect with a size x size glow, or empty if this is not (the stock) glow.fx.
std::string Patch(const std::string& src, int size, const char** why) {
    static const std::regex sizeLine(R"((static\s+const\s+float\s+GLOW_TEX_SIZE\s*=\s*)(\d+)(\.0*)?(\s*;))");
    static const std::regex sampler(R"((sampler\s+SS_Glow(?:One|Two)\s*=\s*sampler_state\s*\{)(\s*)(Texture\s*=\s*<GlowTexture(?:One|Two)>\s*;))");
    std::smatch m;
    if (!std::regex_search(src, m, sizeLine)) {
        *why = "no GLOW_TEX_SIZE";
        return {};
    }
    if (std::atoi(m[2].str().c_str()) != kStockSize) {
        *why = "GLOW_TEX_SIZE is not the stock 256 (already patched, e.g. by Mods\\FinerGlow)";
        return {};
    }
    std::string out = m.prefix().str() + m[1].str() + std::to_string(size) + m[4].str() + m.suffix().str();   // (not a "$1512" format string)
    size_t samplers = std::distance(std::sregex_iterator(out.begin(), out.end(), sampler), std::sregex_iterator());
    if (samplers != 2) {
        *why = "the two glow samplers were not found";
        return {};
    }
    out = std::regex_replace(out, sampler, "$1$2MinFilter = LINEAR; MagFilter = LINEAR;$2$3");
    // the blur tap table: from "static const int bloomSize = 13;" through the closing "};" of BloomWeights
    static const std::regex table(R"(static\s+const\s+int\s+bloomSize\s*=\s*13\s*;)");
    std::smatch k;
    size_t a = 0, b = std::string::npos;
    bool found13 = std::regex_search(out, k, table);
    if (found13) a = static_cast<size_t>(k.position(0));
    if (found13) {
        size_t w = out.find("BloomWeights", a);
        size_t open = w == std::string::npos ? w : out.find('{', w);
        size_t close = open == std::string::npos ? open : out.find('}', open);
        size_t semi = close == std::string::npos ? close : out.find(';', close);
        if (semi != std::string::npos) b = semi + 1;
    }
    if (!found13 || b == std::string::npos) {
        *why = "the 13-tap blur table was not found";
        return {};
    }
    out.replace(a, b - a, SmoothBlock(size, out.find("\r\n") != std::string::npos));
    return out;
}

unsigned Crc32(const std::string& s) {   // of the patched text, so a log line can be checked against tools/finerglow.py's output
    unsigned crc = 0xFFFFFFFFu;
    for (unsigned char c : s) {
        crc ^= c;
        for (int k = 0; k < 8; ++k) crc = (crc >> 1) ^ (0xEDB88320u & (0u - (crc & 1)));
    }
    return ~crc;
}

using LoadEffect_t = int(__fastcall*)(void* self, void* edx, const char* source, unsigned length, void* third);   // "retn 0xc": three stack arguments
LoadEffect_t g_loadEffect = nullptr;

int __fastcall HookLoadEffect(void* self, void* edx, const char* source, unsigned length, void* third) {
    if (g_size && source && length > 100 && length < (1u << 20) && !IsBadReadPtr(source, length) && std::memchr(source, 'G', length) &&
        std::string_view(source, length).find("GLOW_TEX_SIZE") != std::string_view::npos) {
        const char* why = "";
        std::string patched = Patch(std::string(source, length), g_size, &why);
        if (!patched.empty()) {
            if (!g_logged) {
                g_logged = true;
                ds2::log().Write("glow: finer glow %dx%d applied to the glow effect (%d -> %d bytes, %d taps, crc %08X)", g_size, g_size, static_cast<int>(length),
                                 static_cast<int>(patched.size()), static_cast<int>(SmoothTaps(g_size).size() * 2 - 1), Crc32(patched));
            }
            // NUL-terminated like the engine's own text; never freed (the engine may keep looking at it; a few KB per device)
            char* keep = new char[patched.size() + 1];
            std::memcpy(keep, patched.data(), patched.size());
            keep[patched.size()] = 0;
            return g_loadEffect(self, edx, keep, static_cast<unsigned>(patched.size()), third);
        }
        ds2::log().Write("glow: finer glow not applied (%s), the game's glow stays", why);
    }
    return g_loadEffect(self, edx, source, length, third);
}

// 0 = the game's own glow. An impossible size is the same, with a log line.
void SetSize(int size) {
    g_logged = false;
    g_size = size;
    if (size && (size < 64 || size > 2048 || (size & (size - 1)))) {
        ds2::log().Write("SKIP glow: FinerGlow=%d is not a power of two from 64 to 2048 (0 = off)", size);
        g_size = 0;
    }
}

void InstallHook();
ds2::LiveFeature g_feature("Graphics", "FinerGlow", InstallHook);

}  // namespace

namespace gfx::glow {

void Install(const ds2::Ini& ini) {
    SetSize(ini.Int("Graphics", "FinerGlow", 512, "Display"));
    // An older install's data mod (tools/finerglow.py): harmless (its glow.fx is not the stock text, so this leaves it alone), obsolete.
    char exe[MAX_PATH], mod[MAX_PATH];
    GetModuleFileNameA(nullptr, exe, MAX_PATH);
    if (char* s = std::strrchr(exe, '\\')) *s = 0;
    sprintf_s(mod, "%s\\Mods\\FinerGlow", exe);
    if (GetFileAttributesA(mod) == INVALID_FILE_ATTRIBUTES && ds2::ExeKind() == ds2::Exe::BrokenWorld) {
        if (char* s = std::strrchr(exe, '\\')) *s = 0;
        sprintf_s(mod, "%s\\Mods\\FinerGlow", exe);
    }
    if (GetFileAttributesA(mod) != INVALID_FILE_ATTRIBUTES)
        ds2::log().Write("glow: %s exists (an older install's finer glow data mod): DS2Graphics does it in memory now, you can delete that folder", mod);
    g_feature.Start(g_size != 0);
}

// The effect loader reads g_size each time the game loads its effects (when the renderer is set up again or its resources are restored).
int ApplyLive(const char* key, const char* value) {
    if (_stricmp(key, "FinerGlow") != 0) return 0;
    SetSize(std::atoi(value));
    return ds2::LiveFeature::Apply("Graphics", key, value);
}

}  // namespace gfx::glow

namespace {

void InstallHook() {
    // "push ebp; mov ebp,esp; sub esp,0x34c; push ebx/esi/edi; mov esi,ecx; push 0x98; mov [ebp-0x1c],esi; call <alloc>; add esp,4;
    // test eax,eax; je; mov ecx,eax; call <ctor>; mov ebx,eax; jmp; xor ebx,ebx; mov eax,[esi]; lea edx,[ebp-0x4c]; push edx;
    // mov edx,[ebp+8]; lea ecx,[ebx+4]; push ecx; mov ecx,[ebp+0xc]; push 0": the engine's effect loader (Steam 0x5323c0).
    DWORD fn = ds2::FindUnique("55 8B EC 81 EC 4C 03 00 00 53 56 57 8B F1 68 98 00 00 00 89 75 E4 E8 ?? ?? ?? ?? 83 C4 04 85 C0 74 0B 8B C8 E8 ?? ?? ?? ?? 8B D8 EB 02 33 DB 8B 06");
    if (!fn) {
        ds2::log().Write("SKIP glow: the engine's effect loader was not found, the game's glow stays");
        return;
    }
    const BYTE expect[9] = {0x55, 0x8B, 0xEC, 0x81, 0xEC, 0x4C, 0x03, 0x00, 0x00};
    g_loadEffect = reinterpret_cast<LoadEffect_t>(ds2::Detour(fn, expect, sizeof(expect), reinterpret_cast<void*>(HookLoadEffect), "glow: effect loader (finer glow)"));
}

}  // namespace
