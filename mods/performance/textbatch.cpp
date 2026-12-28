#include "../common/plugin.h"

#include <d3d9.h>

#include <cstdint>

// --- [Fixes] BatchText: a line of the interface's text in one draw call --------------------------------------------------------
// The game prints a line of bitmap-font text (item names on the ground, tooltips, chat, dialogs) letter by letter: RapiFont::Print (Steam 0x524c40)
// collects the four corners of every letter in a list and then calls Rapi::DrawPrimitive once per letter: a texture bind, a vertex buffer lock and a
// draw call each, and with the scaled interface (hud.cpp) a shader, viewport and render target query around every one. A help window of 300 letters was
// 15% of the main thread (docs/analysis/fps-profiling.md). Here the call inside that loop draws all letters that are left as one triangle list, and the
// loop's own register is moved to the last of them, so the loop ends. Same corners, same order, same triangles, same state: the same picture.
// The loop is the same code in the Steam v2.3 and the Broken World exe (esi = the letter, edi = the end of the list, 0x70 bytes per letter). Point-sampled
// text is left alone: there hud.cpp looks at each letter's own quad. (The function's own "filter bilinearly" argument is gone by then: the compiler
// uses its stack slot for something else, so the device is asked.)

namespace {

struct Corner {   // the game's transformed vertex (FVF 0x144)
    float x, y, z, rhw;
    DWORD color;
    float u, v;
};
struct Letter {
    Corner c[4];   // a triangle strip: 0 1 2, 2 1 3
};
static_assert(sizeof(Corner) == 0x1c && sizeof(Letter) == 0x70, "the game's layout");

using DrawPrimitive_t = void(__fastcall*)(void* renderer, void* edx, int type, const void* vertices, unsigned count, unsigned format, unsigned* textures,
                                          unsigned textureCount);
DrawPrimitive_t g_draw;
constexpr unsigned kFormat = 0x144;
constexpr int kStrip = 5, kList = 4;   // D3DPT_TRIANGLESTRIP, D3DPT_TRIANGLELIST
constexpr int kBatch = 96;             // letters per call (16 KB of stack; the game's vertex buffer holds 16384 corners)

bool Filtered(void* renderer) {
    DWORD filter = D3DTEXF_POINT;
    IDirect3DDevice9* dev = *reinterpret_cast<IDirect3DDevice9**>(static_cast<BYTE*>(renderer) + 0x6c0);   // Rapi's device (the same place in both exes)
    return dev && SUCCEEDED(dev->GetSamplerState(0, D3DSAMP_MAGFILTER, &filter)) && filter != D3DTEXF_POINT;
}

// Draws the letters from `first` on; returns the last one drawn.
const Letter* __cdecl DrawLetters(void* renderer, const Letter* first, const Letter* end, unsigned* texture) {
    const std::ptrdiff_t left = end - first;
    if (left < 2 || !Filtered(renderer)) {
        g_draw(renderer, nullptr, kStrip, first, 4, kFormat, texture, 1);
        return first;
    }
    Corner list[kBatch * 6];
    const int n = left < kBatch ? static_cast<int>(left) : kBatch;
    Corner* out = list;
    for (int i = 0; i < n; ++i, out += 6) {
        const Corner* c = first[i].c;
        out[0] = c[0];
        out[1] = c[1];
        out[2] = c[2];
        out[3] = c[2];
        out[4] = c[1];
        out[5] = c[3];
    }
    g_draw(renderer, nullptr, kList, list, static_cast<unsigned>(n) * 6, kFormat, texture, 1);
    return first + (n - 1);
}

// In place of the call in the loop: ecx = the renderer, the stack holds the return address and the call's six arguments (popped by the callee).
__declspec(naked) void LetterCall() {
    __asm {
        push dword ptr [esp + 14h]   // the texture argument (ret, type, vertices, count, format, textures)
        push edi
        push esi
        push ecx
        call DrawLetters
        add esp, 10h
        mov esi, eax
        ret 18h
    }
}

}  // namespace

void InstallTextBatch() {
    // mov ecx,[ebx]; push 1; lea eax,[ebx+0C40h] / [ebx+4]; push eax; push 144h; push 4; push esi; push 5; call; add esi,70h; cmp esi,edi; jne
    struct Loop { const char* pattern; DWORD call; const char* what; };
    constexpr Loop kLoops[] = {
        {"8B 0B 6A 01 8D 83 40 0C 00 00 50 68 44 01 00 00 6A 04 56 6A 05 E8 ?? ?? ?? ?? 83 C6 70 3B F7 75", 21, "text in one draw call (shadows)"},
        {"8B 0B 6A 01 8D 43 04 50 68 44 01 00 00 6A 04 56 6A 05 E8 ?? ?? ?? ?? 83 C6 70 3B F7 75", 18, "text in one draw call (letters)"},
    };
    DWORD site[2] = {}, target[2] = {};
    for (int i = 0; i < 2; ++i) {
        const DWORD at = ds2::FindUnique(kLoops[i].pattern);
        if (!at) {
            ds2::log().Write("SKIP %s: the loop was not found", kLoops[i].what);
            return;
        }
        site[i] = at + kLoops[i].call;
        target[i] = site[i] + 5 + *reinterpret_cast<const DWORD*>(site[i] + 1);
    }
    if (target[0] != target[1]) {
        ds2::log().Write("SKIP text in one draw call: the two loops call different functions (%08lX, %08lX)", target[0], target[1]);
        return;
    }
    g_draw = reinterpret_cast<DrawPrimitive_t>(target[0]);
    for (int i = 0; i < 2; ++i) ds2::RedirectCall(site[i], target[i], reinterpret_cast<DWORD>(&LetterCall), kLoops[i].what);
}
