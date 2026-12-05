// Graphics quality options the engine does not have ([Graphics] section, DS2Graphics; older files had them in [Display]):
//   Anisotropy=16 (default; 0/1 = off, or 2..16): the engine only knows bilinear/trilinear filtering
//     ("texture_filtering"), and DS2's tilted camera looks at the ground at a grazing angle, so ground textures
//     blur a few metres from the hero. IDirect3DDevice9::SetSamplerState (vtable slot 69) is hooked: a linear
//     minification filter becomes anisotropic (capped at the device's MaxAnisotropy) and a point mip filter
//     becomes linear (trilinear). Point filters (our sharp menu/HUD scaling, pixel art) are left alone.
//   Shaders=fix (default; game = untouched): the Video options save "shaders = advanced|standard|none"
//     (sub_42afe1), but the start-up code (Steam 0x4311b6, BW 0x433b90) reads "shaders" as a BOOLEAN and, if it
//     parses, switches both levels on regardless of the value; "advanced" does not parse, so the player's choice
//     is lost at every start and shaders (glow, water, specular...) stay off - also when the line is missing,
//     although GPG's system_detail.gas wants them on for ATI/NVIDIA/Intel. The call to the bool reader is
//     redirected to one that reads the string and sets the levels (UI config +0x25 standard, +0x26 advanced):
//     advanced/true -> both, standard -> standard, none/false -> off, missing -> advanced.
//   PortraitFix=1 (default; 0 = the game's own): black HUD portraits in multiplayer above 1280 pixels wide. The game makes
//     a hero's HUD portrait in the world by drawing the head into the back buffer at the screen centre and grabbing 64x64
//     pixels at (0.475 x width, 0.4617 x height) - exact at 800x600 - with hand-made corrections for 640x480, 1024x768
//     and 1280x1024 only (Steam 0x4f2adc..0x4f2be6, GoActor portrait generator). Elsewhere the grab misses the head
//     (at 1920x1080 it holds the face 28 px right and 18 px low of where it belongs; the HUD then shows only the black
//     around it). The head stays at the centre plus a fixed offset, so for any other size the grab is moved to
//     (width/2 - 20, height/2 - 23), which is what the 800x600 numbers mean. Single player is not affected (its portraits
//     are made in the 800x600 character screen and stored).
//     Broken World (2.2 exe) has a different generator (0x50089d): one grab of 256x256 pixels at the screen centre, and a draw
//     of the head whose scale is 2 - shellWidth/1024, right only at 1024x768 (portrait_bw.cpp: the width reads as 768/height
//     scaled for the draw, so the head is the 1024x768 picture at any size, single player and multiplayer).
//   ShadowSize=game (default; or 512, 1024, 2048, 4096): the size of the shadow textures. The game takes it from
//     system_detail.gas (shadow_tex_size of the video-memory class closest to the card's, 256 on modern cards: soft,
//     blocky shadows). The device set-up (Steam 0x50e1b0 region, "best matching video mode record") copies the
//     record's shadow size into the renderer (+0x784) that the shadow code later reads; our stub puts the chosen
//     size in the register just before that store, so system_detail.gas stays untouched.
#include "../common/patch.h"
#include "../common/vtable_hook.h"
#include <d3d9.h>
#include <cstdlib>
#include <cstring>

namespace {

int g_anisotropy = 16;
DWORD g_maxAnisotropy = 0;   // effective, from the device's caps
float g_lodBias = 0.0f;      // [Graphics] TextureLodBias: negative = sharper (higher-resolution) mip levels
bool g_logged = false;
DWORD g_deviceMaxAniso = 0;   // the device's MaxAnisotropy cap (0 = not known / not supported), kept for ApplyLive

using SetSamplerState_t = HRESULT(STDMETHODCALLTYPE*)(IDirect3DDevice9*, DWORD, D3DSAMPLERSTATETYPE, DWORD);
HRESULT STDMETHODCALLTYPE HookSetSamplerState(IDirect3DDevice9* dev, DWORD sampler, D3DSAMPLERSTATETYPE type, DWORD value);
ds2::VtableHook g_samplerHook(69, reinterpret_cast<void*>(HookSetSamplerState));

bool g_bypass = false;   // our own passes (post.cpp) set exactly the filters they need

HRESULT STDMETHODCALLTYPE HookSetSamplerState(IDirect3DDevice9* dev, DWORD sampler, D3DSAMPLERSTATETYPE type, DWORD value) {
    static unsigned calls = 0;   // diagnostics: a driver that swaps the device's table after creation would silence this hook
    ++calls;
    if (calls == 1 || calls == 5000 || calls == 100000 || calls == 1000000 || calls == 10000000)
        ds2::log().Detail("graphics: SetSamplerState hook call #%u", calls);
    auto real = g_samplerHook.Original<SetSamplerState_t>(dev);
    if (g_lodBias != 0.0f && !g_bypass && type == D3DSAMP_MIPFILTER && value != D3DTEXF_NONE) {
        DWORD bias;   // the state takes the float's bits
        std::memcpy(&bias, &g_lodBias, sizeof(bias));
        real(dev, sampler, D3DSAMP_MIPMAPLODBIAS, bias);
    }
    if (g_maxAnisotropy > 1 && !g_bypass) {
        if (type == D3DSAMP_MINFILTER && value == D3DTEXF_LINEAR) {
            real(dev, sampler, D3DSAMP_MAXANISOTROPY, g_maxAnisotropy);
            value = D3DTEXF_ANISOTROPIC;
        } else if (type == D3DSAMP_MIPFILTER && value == D3DTEXF_POINT) {
            value = D3DTEXF_LINEAR;
        } else if (type == D3DSAMP_MAXANISOTROPY && value < g_maxAnisotropy) {
            value = g_maxAnisotropy;
        }
    }
    return real(dev, sampler, type, value);
}

// ---- shaders setting --------------------------------------------------------------------------------
// The game's config reader (thiscall on the config, key, gpbstring* out) and gpbstring release (thiscall on
// the string), plus the empty-string constant: taken from the bool reader the start-up code calls.
using BoolGet_t = bool(__fastcall*)(void* configPlus4, void* edx, const char* key, bool* out);
using StrGet_t = bool(__fastcall*)(void* config, void* edx, const char* key, char** out);
using StrRelease_t = void(__fastcall*)(char** str, void* edx);
BoolGet_t g_boolGet;   // the original reader (Broken World: a thunk its protection resolves on the first call)
StrGet_t g_strGet;
StrRelease_t g_strRelease;
char* g_emptyString;
DWORD g_uiGlobal;   // address of the pointer whose +0x9c is the UI config (shader levels at +0x25/+0x26)
int g_readerState = 0;   // 0 = not looked at yet, 1 = usable, -1 = unexpected: keep the game's behaviour

DWORD FollowThunks(DWORD target);
bool Matches(DWORD addr, const char* pattern);

// Target of the call at `a`: "call rel32", or the forms Broken World's protection rewrites calls into in
// its relocated code: "push <return>; push <target>; ret" and "push <return>; jmp rel32". 0 if none.
DWORD CallTargetAt(DWORD a) {
    const BYTE* c = reinterpret_cast<const BYTE*>(a);
    if (c[0] == 0xE8) return a + 5 + *reinterpret_cast<const LONG*>(c + 1);
    if (c[0] == 0x68 && c[5] == 0x68 && c[10] == 0xC3) return *reinterpret_cast<const DWORD*>(c + 6);
    if (c[0] == 0x68 && c[5] == 0xE9) return a + 10 + *reinterpret_cast<const LONG*>(c + 6);
    return 0;
}

// The bool reader's code: "...; mov [ebp-4], <empty>; call <get string>; ...; lea ecx,[ebp-4]; call <release>".
// The calls are kept as they are (through Broken World's lazily resolved thunks).
bool ResolveReader() {
    DWORD r = FollowThunks(reinterpret_cast<DWORD>(g_boolGet));
    DWORD getter = 0, release = 0;
    if (Matches(r, "55 8B EC 51 53 8D 45 FC 50 FF 75 08 8D 41 FC F7 D9 1B C9 23 C8 C7 45 FC")) {
        getter = CallTargetAt(r + 0x1C);
        for (DWORD a = r + 0x30; a < r + 0x90 && !release; ++a)
            if (Matches(a, "8D 4D FC")) release = CallTargetAt(a + 3);
    }
    if (!getter || !release) {
        ds2::log().Write("SKIP graphics: shaders fix (unexpected config reader at %08lX), the game's own handling stays", r);
        return false;
    }
    g_emptyString = *reinterpret_cast<char* const*>(r + 0x18);
    g_strGet = reinterpret_cast<StrGet_t>(getter);
    g_strRelease = reinterpret_cast<StrRelease_t>(release);
    return true;
}

bool __fastcall ReadShadersSetting(void* configPlus4, void* edx, const char* key, bool* out) {
    if (g_readerState == 0) {
        bool dummy;
        g_boolGet(configPlus4, edx, key, &dummy);   // a first call resolves Broken World's thunk
        g_readerState = ResolveReader() ? 1 : -1;
    }
    if (g_readerState < 0) return g_boolGet(configPlus4, edx, key, out);
    char* str = g_emptyString;
    bool found = g_strGet(configPlus4 ? static_cast<char*>(configPlus4) - 4 : nullptr, nullptr, key, &str);
    bool standard = true, advanced = true;   // missing -> advanced, as system_detail.gas intends
    const char* value = found && str ? str : "";
    if (found) {
        if (_stricmp(value, "standard") == 0) {
            advanced = false;
        } else if (_stricmp(value, "none") == 0 || _stricmp(value, "false") == 0 || _stricmp(value, "0") == 0) {
            standard = advanced = false;
        }
    }
    ds2::log().Write("graphics: shaders %s (\"%s\"%s)", advanced ? "advanced" : standard ? "standard" : "off",
                     found ? value : "not set", found ? "" : ", default");
    g_strRelease(&str, nullptr);
    BYTE* ui = *reinterpret_cast<BYTE**>(*reinterpret_cast<DWORD*>(g_uiGlobal) + 0x9c);
    ui[0x25] = standard;
    ui[0x26] = advanced;
    return false;   // the caller then skips its own (value-blind) switch-on
}

// A rel32 CALL/JMP target, through "jmp [imm]" import-style thunks (Broken World's protected code).
DWORD FollowThunks(DWORD target) {
    for (int i = 0; i < 4; ++i) {
        const BYTE* c = reinterpret_cast<const BYTE*>(target);
        if (c[0] == 0xFF && c[1] == 0x25) {
            target = **reinterpret_cast<DWORD* const*>(c + 2);
        } else if (c[0] == 0xE9) {
            target = target + 5 + *reinterpret_cast<const LONG*>(c + 1);
        } else {
            break;
        }
    }
    return target;
}

// The bytes at addr match an IDA-style pattern ("55 8B ?? 51")?
bool Matches(DWORD addr, const char* pattern) {
    const BYTE* c = reinterpret_cast<const BYTE*>(addr);
    for (const char* p = pattern; *p;) {
        while (*p == ' ') ++p;
        if (!*p) break;
        if (p[0] != '?' && static_cast<BYTE>(std::strtoul(p, nullptr, 16)) != *c) return false;
        ++c;
        p += 2;
    }
    return true;
}

bool InstallShadersFix() {
    DWORD site = ds2::FindUnique("50 68 ?? ?? ?? ?? 83 C1 04 E8 ?? ?? ?? ?? 84 C0 74 2C A1 ?? ?? ?? ?? 8B 80 9C 00 00 00 38 58 26 75 06 0F 94 C1 88 48 26");
    if (!site || std::strcmp(*reinterpret_cast<const char* const*>(site + 2), "shaders") != 0) {
        ds2::log().Write("SKIP graphics: shaders start-up read not found");
        return false;
    }
    DWORD call = site + 9, reader = call + 5 + *reinterpret_cast<const LONG*>(call + 1);
    g_boolGet = reinterpret_cast<BoolGet_t>(reader);
    g_uiGlobal = *reinterpret_cast<const DWORD*>(site + 19);
    return ds2::RedirectCall(call, reader, reinterpret_cast<DWORD>(&ReadShadersSetting), "graphics: shaders setting read as advanced/standard/none");
}

// ---- HUD portrait grab ----------------------------------------------------------------------------------
// At 0x4f2be6 the grab rectangle (int left, top, right, bottom at [ebp-0x6c]) is final: "sub eax,[ebp-0x6c]; push eax;
// call <size check>" follows. A stub calls FixPortraitRect(rect) first, then runs those three instructions itself.
DWORD g_screenPtrAddr = 0;   // address of the pointer to the renderer's screen rectangle (+0xac/+0xb0 left/top, +0xb4/+0xb8 right/bottom)
bool g_portraitLogged = false;

void __cdecl FixPortraitRect(int* r) {
    const BYTE* screen = *reinterpret_cast<const BYTE* const*>(g_screenPtrAddr);
    if (!screen) return;
    int w = *reinterpret_cast<const int*>(screen + 0xb4) - *reinterpret_cast<const int*>(screen + 0xac);
    int h = *reinterpret_cast<const int*>(screen + 0xb8) - *reinterpret_cast<const int*>(screen + 0xb0);
    // the sizes the game corrects by hand (and 800x600, where the proportional formula is exact): leave them alone
    if ((w == 640 && h == 480) || (w == 800 && h == 600) || (w == 1024 && h == 768) || (w == 1280 && h == 1024)) return;
    r[0] = w / 2 - 20;
    r[1] = h / 2 - 23;
    r[2] = r[0] + 64;
    r[3] = r[1] + 64;
    if (!g_portraitLogged) {
        g_portraitLogged = true;
        ds2::log().Detail("graphics: HUD portrait grab for %dx%d moved to %d,%d", w, h, r[0], r[1]);
    }
}

bool InstallPortraitFix() {
    DWORD site = ds2::FindUnique("2B 45 94 50 E8 ?? ?? ?? ?? 85 C0 59 0F 84 ?? ?? ?? ?? 2B 7D 98 57 E8");
    DWORD screen = ds2::FindUnique("8B 35 ?? ?? ?? ?? 8B 86 B4 00 00 00 2B 86 AC 00 00 00 89 45 8C DB 45 8C D8 0D");
    if (!site || !screen) {
        ds2::log().Write("SKIP graphics: HUD portrait fix - grab code not found");
        return false;
    }
    g_screenPtrAddr = *reinterpret_cast<const DWORD*>(screen + 2);
    const DWORD sizeCheck = site + 9 + *reinterpret_cast<const LONG*>(site + 5);   // target of the call at site+4
    BYTE expect[9];
    std::memcpy(expect, reinterpret_cast<void*>(site), sizeof(expect));
    BYTE* stub = static_cast<BYTE*>(VirtualAlloc(nullptr, 64, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE));
    if (!stub) return false;
    BYTE* c = stub;
    auto rel = [&](DWORD target, BYTE* at) { return static_cast<LONG>(target - (reinterpret_cast<DWORD>(at) + 4)); };
    *c++ = 0x60;                                   // pushad
    *c++ = 0x8D; *c++ = 0x45; *c++ = 0x94;         // lea eax,[ebp-0x6c]
    *c++ = 0x50;                                   // push eax
    *c++ = 0xE8; { LONG v = rel(reinterpret_cast<DWORD>(&FixPortraitRect), c); std::memcpy(c, &v, 4); c += 4; }
    *c++ = 0x83; *c++ = 0xC4; *c++ = 0x04;         // add esp,4
    *c++ = 0x61;                                   // popad
    *c++ = 0x8B; *c++ = 0x45; *c++ = 0x9C;         // mov eax,[ebp-0x64]
    *c++ = 0x8B; *c++ = 0x7D; *c++ = 0xA0;         // mov edi,[ebp-0x60]
    *c++ = 0x2B; *c++ = 0x45; *c++ = 0x94;         // sub eax,[ebp-0x6c]
    *c++ = 0x50;                                   // push eax
    *c++ = 0xE8; { LONG v = rel(sizeCheck, c); std::memcpy(c, &v, 4); c += 4; }
    *c++ = 0xE9; { LONG v = rel(site + 9, c); std::memcpy(c, &v, 4); c += 4; }
    BYTE patch[9];
    std::memset(patch, 0x90, sizeof(patch));
    patch[0] = 0xE9;
    LONG jmp = rel(reinterpret_cast<DWORD>(stub), patch + 1);
    jmp = static_cast<LONG>(reinterpret_cast<DWORD>(stub) - (site + 5));
    std::memcpy(patch + 1, &jmp, 4);
    return ds2::PatchBytes(site, expect, patch, sizeof(patch), "graphics: HUD portrait grab at any resolution (PortraitFix)");
}

// ---- shadow texture size ------------------------------------------------------------------------------
// "push eax; lea ecx,[edi+0x798]; mov [edi+0x784],edx; call ..." in the video-mode selection: edx = the chosen
// record's shadow_tex_size. The stub replaces edx when a size is configured, then runs the original two instructions.
DWORD g_shadowSize = 0;   // 0 = leave the game's value
DWORD g_shadowTramp = 0;  // the original lea + mov, then back

bool InstallShadowSize(const char* value) {
    if (_stricmp(value, "game") == 0 || !value[0]) return false;
    DWORD size = static_cast<DWORD>(std::atoi(value));
    if (size < 64 || size > 4096 || (size & (size - 1))) {
        ds2::log().Write("SKIP graphics: ShadowSize=%s is not a power of two from 64 to 4096", value);
        return false;
    }
    DWORD site = ds2::FindUnique("50 8D 8F 98 07 00 00 89 97 84 07 00 00 E8 ?? ?? ?? ??");
    if (!site) {
        ds2::log().Write("SKIP graphics: shadow size - video mode selection not found");
        return false;
    }
    g_shadowSize = size;
    // cmp dword ptr [g_shadowSize], 0 / je +6 / mov edx, [g_shadowSize] / jmp dword ptr [g_shadowTramp]
    BYTE code[24];
    BYTE* c = code;
    auto put32 = [&](DWORD v) { std::memcpy(c, &v, 4); c += 4; };
    *c++ = 0x83; *c++ = 0x3D; put32(reinterpret_cast<DWORD>(&g_shadowSize)); *c++ = 0x00;
    *c++ = 0x74; *c++ = 0x06;
    *c++ = 0x8B; *c++ = 0x15; put32(reinterpret_cast<DWORD>(&g_shadowSize));
    *c++ = 0xFF; *c++ = 0x25; put32(reinterpret_cast<DWORD>(&g_shadowTramp));
    void* stub = VirtualAlloc(nullptr, 64, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
    if (!stub) return false;
    std::memcpy(stub, code, c - code);
    const BYTE expect[12] = {0x8D, 0x8F, 0x98, 0x07, 0x00, 0x00, 0x89, 0x97, 0x84, 0x07, 0x00, 0x00};
    char what[96];
    sprintf_s(what, "graphics: shadow textures %lux%lu (ShadowSize)", size, size);
    void* tramp = ds2::Detour(site + 1, expect, sizeof(expect), stub, what);
    if (!tramp) {
        g_shadowSize = 0;
        return false;
    }
    g_shadowTramp = reinterpret_cast<DWORD>(tramp);
    return true;
}

}  // namespace

namespace gfx::tweaks {

bool InstallPortraitFixBw();   // portrait_bw.cpp

void BypassFiltering(bool on) { g_bypass = on; }

// Installs the code patches (Shaders, PortraitFix, ShadowSize: no Direct3D needed) and reads the sampler settings; true =
// the sampler hook (Anisotropy, TextureLodBias) is wanted.
bool Wanted(const ds2::Ini& ini) {
    g_anisotropy = ini.Int("Graphics", "Anisotropy", 16, "Display");
    char shaders[16];
    ini.String("Graphics", "Shaders", "fix", shaders, sizeof(shaders), "Display");
    if (_stricmp(shaders, "game") != 0) InstallShadersFix();
    if (ini.Bool("Graphics", "PortraitFix", true, "Display")) {
        if (ds2::ExeKind() == ds2::Exe::BrokenWorld) InstallPortraitFixBw();   // portrait_bw.cpp: the 2.2 generator is another function
        else InstallPortraitFix();
    }
    char shadow[16];
    ini.String("Graphics", "ShadowSize", "game", shadow, sizeof(shadow), "Display");
    InstallShadowSize(shadow);
    char bias[16];
    ini.String("Graphics", "TextureLodBias", "0", bias, sizeof(bias), "Display");
    g_lodBias = static_cast<float>(std::atof(bias));
    return g_anisotropy > 1 || g_lodBias != 0.0f;
}

void Revalidate(IDirect3DDevice9* dev) {
    if (dev && (g_anisotropy > 1 || g_lodBias != 0.0f) && g_logged) g_samplerHook.Install(dev);
}

void DeviceCreated(IDirect3DDevice9* dev) {
    if ((g_anisotropy <= 1 && g_lodBias == 0.0f) || !dev) return;
    D3DCAPS9 caps{};
    if (g_anisotropy > 1 && SUCCEEDED(dev->GetDeviceCaps(&caps))) {
        g_deviceMaxAniso = caps.MaxAnisotropy;
        g_maxAnisotropy = static_cast<DWORD>(g_anisotropy) < caps.MaxAnisotropy ? g_anisotropy : caps.MaxAnisotropy;
        if (!(caps.TextureFilterCaps & D3DPTFILTERCAPS_MINFANISOTROPIC)) g_maxAnisotropy = 0;
    }
    if (!g_logged) {
        if (g_anisotropy > 1)
            ds2::log().Write(g_maxAnisotropy > 1 ? "graphics: %lux anisotropic filtering (device max %lu), trilinear mipmaps"
                                                 : "graphics: anisotropic filtering not supported (device max %lu)",
                             g_maxAnisotropy > 1 ? g_maxAnisotropy : caps.MaxAnisotropy, caps.MaxAnisotropy);
        if (g_lodBias != 0.0f) ds2::log().Write("graphics: texture LOD bias %.2f", g_lodBias);
        g_logged = true;
    }
    g_samplerHook.Install(dev);
}

// A setting changed while the game runs (DS2ApplyLiveSetting of DS2Graphics). The sampler hook reads g_lodBias and g_maxAnisotropy at
// every SetSamplerState call; the game sets its samplers again for every material, so a new value reaches the picture within a frame.
// -1 = the hook was never installed (both settings were off at start-up): a restart is needed.
int ApplyLive(const char* key, const char* value) {
    if (!_stricmp(key, "TextureLodBias")) {
        if (!g_logged) return -1;
        g_lodBias = static_cast<float>(std::atof(value));
        ds2::log().Write("graphics: TextureLodBias changed live to %.2f", g_lodBias);
        return 1;
    }
    if (!_stricmp(key, "Anisotropy")) {
        if (!g_logged || !g_deviceMaxAniso) return -1;
        g_anisotropy = std::atoi(value);
        g_maxAnisotropy = g_anisotropy > 1 ? (static_cast<DWORD>(g_anisotropy) < g_deviceMaxAniso ? g_anisotropy : g_deviceMaxAniso) : 0;
        ds2::log().Write("graphics: Anisotropy changed live to %d (effective %lu)", g_anisotropy, g_maxAnisotropy);
        return 1;
    }
    return 0;
}

}  // namespace gfx::tweaks
