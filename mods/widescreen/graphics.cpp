// Graphics quality options the engine does not have ([Display] section, DS2Widescreen):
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
#include "../common/patch.h"
#include "../common/vtable_hook.h"
#include <d3d9.h>
#include <cstdlib>
#include <cstring>

namespace {

int g_anisotropy = 16;
DWORD g_maxAnisotropy = 0;   // effective, from the device's caps
float g_lodBias = 0.0f;      // [Display] TextureLodBias: negative = sharper (higher-resolution) mip levels
bool g_logged = false;

using SetSamplerState_t = HRESULT(STDMETHODCALLTYPE*)(IDirect3DDevice9*, DWORD, D3DSAMPLERSTATETYPE, DWORD);
HRESULT STDMETHODCALLTYPE HookSetSamplerState(IDirect3DDevice9* dev, DWORD sampler, D3DSAMPLERSTATETYPE type, DWORD value);
ds2::VtableHook g_samplerHook(69, reinterpret_cast<void*>(HookSetSamplerState));

bool g_bypass = false;   // our own passes (post.cpp) set exactly the filters they need

HRESULT STDMETHODCALLTYPE HookSetSamplerState(IDirect3DDevice9* dev, DWORD sampler, D3DSAMPLERSTATETYPE type, DWORD value) {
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

}  // namespace

namespace widescreen::graphics {

void BypassFiltering(bool on) { g_bypass = on; }

bool Wanted(const ds2::Ini& ini) {
    g_anisotropy = ini.Int("Display", "Anisotropy", 16);
    char shaders[16];
    ini.String("Display", "Shaders", "fix", shaders, sizeof(shaders));
    if (_stricmp(shaders, "game") != 0) InstallShadersFix();
    char bias[16];
    ini.String("Display", "TextureLodBias", "0", bias, sizeof(bias));
    g_lodBias = static_cast<float>(std::atof(bias));
    return g_anisotropy > 1 || g_lodBias != 0.0f;
}

void DeviceCreated(IDirect3DDevice9* dev) {
    if ((g_anisotropy <= 1 && g_lodBias == 0.0f) || !dev) return;
    D3DCAPS9 caps{};
    if (g_anisotropy > 1 && SUCCEEDED(dev->GetDeviceCaps(&caps))) {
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

}  // namespace widescreen::graphics
