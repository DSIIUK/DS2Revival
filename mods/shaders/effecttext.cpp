#include "effecttext.h"
#include "../common/patch.h"
#include <cstring>

namespace {

using LoadEffect_t = int(__fastcall*)(void* self, void* edx, const char* source, unsigned length, void* third);   // "retn 0xc": three stack arguments
LoadEffect_t g_loadEffect = nullptr;
gfx::effecttext::Patch_t g_patches[4];
int g_n = 0;

int __fastcall HookLoadEffect(void* self, void* edx, const char* source, unsigned length, void* third) {
    // (No IsBadReadPtr here: the engine fills a file's pages when they are first touched, in its own exception filter, and that check would catch the
    // fault first and call a good text bad.)
    if (source && length > 100 && length < (1u << 20))
        for (int i = 0; i < g_n; ++i) {
            const std::string patched = g_patches[i](source, length);
            if (patched.empty()) continue;
            // NUL-terminated like the engine's own text; never freed (the engine may keep looking at it; a few KB per device)
            char* keep = new char[patched.size() + 1];
            std::memcpy(keep, patched.c_str(), patched.size() + 1);
            return g_loadEffect(self, edx, keep, static_cast<unsigned>(patched.size()), third);
        }
    return g_loadEffect(self, edx, source, length, third);
}

}  // namespace

namespace gfx::effecttext {

bool Add(Patch_t patch) {
    for (int i = 0; i < g_n; ++i)
        if (g_patches[i] == patch) return g_loadEffect != nullptr;
    if (g_n == 4) return false;
    g_patches[g_n++] = patch;
    if (g_loadEffect) return true;
    // "push ebp; mov ebp,esp; sub esp,0x34c; push ebx/esi/edi; mov esi,ecx; push 0x98; mov [ebp-0x1c],esi; call <alloc>; add esp,4;
    // test eax,eax; je; mov ecx,eax; call <ctor>; mov ebx,eax; jmp; xor ebx,ebx; mov eax,[esi]; lea edx,[ebp-0x4c]; push edx;
    // mov edx,[ebp+8]; lea ecx,[ebx+4]; push ecx; mov ecx,[ebp+0xc]; push 0": the engine function that calls D3DXCreateEffect
    // (Steam 0x5323c0, Broken World 0x532210: the same code with D3DX linked in statically).
    const DWORD fn = ds2::FindUnique("55 8B EC 81 EC 4C 03 00 00 53 56 57 8B F1 68 98 00 00 00 89 75 E4 E8 ?? ?? ?? ?? 83 C4 04 85 C0 74 0B 8B C8 E8 ?? ?? ?? ?? 8B D8 EB 02 33 DB 8B 06");
    if (!fn) {
        ds2::log().Write("SKIP effects: the engine's effect loader was not found, the game's own glow, water and shadow blur stay");
        return false;
    }
    static const BYTE expect[9] = {0x55, 0x8B, 0xEC, 0x81, 0xEC, 0x4C, 0x03, 0x00, 0x00};
    ds2::live::InstallNow([fn] {   // (also in the middle of a game: a setting switched on there; the hook then stays, the patchers look at their settings)
        g_loadEffect = reinterpret_cast<LoadEffect_t>(ds2::Detour(fn, expect, sizeof(expect), reinterpret_cast<void*>(HookLoadEffect), "effects: loader (finer glow, clearer water, clean shadows)"));
    });
    return g_loadEffect != nullptr;
}

}  // namespace gfx::effecttext
