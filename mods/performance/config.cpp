#include "../common/plugin.h"

namespace {

// --- The per-frame registry read of "recon_controls" ------------------------------------------------------------------------
// The party members' per-frame update (Steam sub_8605cb, also sub_462b67 / sub_463fe7 on input) reads the bool setting "recon_controls"
// through the game's config reader (sub_40aa7b, __thiscall: this = the settings store, key, out, default; returns whether a value was
// found). The store asks its sources in turn, two of them registry keys that do not hold the value, so every read is two RegOpenKeyEx calls
// (NtOpenKeyEx: 1.4-2.2% of the main thread in the profile). The answer is kept for a second; a write to the registry through the exe's own
// import drops it at once, so a setting changed that way is seen in the next frame. Steam v2.3 only: the Broken World exe reaches the
// reader through a thunk table and is left alone.
using ConfigBool_t = char(__fastcall*)(void* self, void* edx, const char* key, char* out, const char* def);
using RegSetValueExA_t = LSTATUS(WINAPI*)(HKEY, LPCSTR, DWORD, DWORD, const BYTE*, DWORD);
ConfigBool_t g_configBool;
RegSetValueExA_t g_RegSetValueExA;
volatile LONG g_registryWrites;
// push ebp; mov ebp,esp; push esi; mov esi,[ebp+0Ch]; push esi; push [ebp+8]
constexpr BYTE kConfigBoolPrologue[] = {0x55, 0x8B, 0xEC, 0x56, 0x8B, 0x75, 0x0C, 0x56, 0xFF, 0x75, 0x08};
constexpr char kConfigBoolPattern[] = "55 8B EC 56 8B 75 0C 56 FF 75 08 E8 ?? ?? ?? ?? 84 C0 75 0B 8B 45 10 8A 00 88 06 32 C0 EB 02 B0 01 5E 5D C2 0C 00";
struct ReconCache {
    void* self;
    DWORD tick;
    LONG writes;
    bool valid, found;
    char value;
} g_recon;

LSTATUS WINAPI HookRegSetValueExA(HKEY key, LPCSTR name, DWORD res, DWORD type, const BYTE* data, DWORD size) {
    InterlockedIncrement(&g_registryWrites);
    return g_RegSetValueExA(key, name, res, type, data, size);
}

char __fastcall CachedConfigBool(void* self, void* edx, const char* key, char* out, const char* def) {
    if (std::strcmp(key, "recon_controls") != 0) return g_configBool(self, edx, key, out, def);
    const DWORD now = GetTickCount();
    if (g_recon.valid && g_recon.self == self && g_recon.writes == g_registryWrites && now - g_recon.tick < 1000) {
        *out = g_recon.found ? g_recon.value : *def;   // (no value: the caller's default, which may differ between callers)
        return g_recon.found;
    }
    const char found = g_configBool(self, edx, key, out, def);
    g_recon = {self, now, g_registryWrites, true, found != 0, *out};
    return found;
}

}  // namespace

void InstallConfigCache() {
    if (ds2::ExeKind() != ds2::Exe::Steam23) return;
    DWORD site = ds2::FindUnique(kConfigBoolPattern);
    if (!site) {
        ds2::log().Write("SKIP config read cache: the reader was not found");
        return;
    }
    g_RegSetValueExA = static_cast<RegSetValueExA_t>(
        ds2::HookImport("ADVAPI32.dll", "RegSetValueExA", reinterpret_cast<void*>(HookRegSetValueExA), "RegSetValueExA (config read cache)"));
    if (!g_RegSetValueExA) return;   // no way to see a settings change: leave the reads alone
    g_configBool = static_cast<ConfigBool_t>(ds2::Detour(site, kConfigBoolPrologue, sizeof(kConfigBoolPrologue),
                                                          reinterpret_cast<void*>(CachedConfigBool), "config read cache (recon_controls)"));
}

bool ConfigCacheWhole() { return g_configBool != nullptr; }
