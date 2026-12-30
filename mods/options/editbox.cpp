// The game's edit box, both exes: a crash guard for texts wider than their box, and the width of a text in the box's font.
#include "editbox.h"
#include "../common/plugin.h"
#include <cstring>

namespace options {

namespace {

constexpr int kFontOff = 0x1D4;   // UIEditBox: its font
using Measure_t = void(__thiscall*)(void* font, const char* text, int* width, int* height);
Measure_t g_measure;

DWORD CallAt(DWORD site) {
    const BYTE* p = reinterpret_cast<const BYTE*>(site);
    return p[0] == 0xE8 ? site + 5 + *reinterpret_cast<const LONG*>(p + 1) : 0;
}

// While a text is wider than the box and the first shown character (ebx) is before the caret (eax), the game moves the first character on by 8.
// With 1 to 7 characters left that passes the caret: the length of the rest (eax - ebx) is negative and the copy of the text runs off its memory.
// With exactly 8 left nothing of the text stays visible. Here such a last step is one character; all other steps are the game's own.
__declspec(naked) void ScrollStep() {
    __asm {
        lea ecx, [ebx + 8]
        cmp ecx, eax
        jl take
        lea ecx, [ebx + 1]
    take:
        mov ebx, ecx
        ret
    }
}

}  // namespace

bool GuardEditBoxScroll() {
    // mov ebx,[esi+1A0h] / mov eax,[esi+19Ch] / add ebx,8 / mov ecx,ebx / sub eax,ecx / push eax / push ecx
    const DWORD at = ds2::FindUnique("8B 9E A0 01 00 00 8B 86 9C 01 00 00 83 C3 08 8B CB 2B C1 50 51");
    if (!at) { ds2::log().Write("SKIP edit box scroll guard: the code was not found"); return false; }
    const DWORD site = at + 12;
    const BYTE expect[5] = {0x83, 0xC3, 0x08, 0x8B, 0xCB};
    BYTE call[5] = {0xE8};
    const LONG rel = static_cast<LONG>(reinterpret_cast<DWORD>(&ScrollStep) - (site + 5));
    std::memcpy(call + 1, &rel, 4);
    if (!ds2::PatchBytes(site, expect, call, sizeof(call), "edit box: a text wider than its box does not crash the game")) return false;
    // The text measurement right behind it: mov ecx,[esi+1D4h] / call (wide string), whose body calls the plain one with (font, text, &width, &height).
    const BYTE font[6] = {0x8B, 0x8E, 0xD4, 0x01, 0x00, 0x00}, inner[4] = {0x51, 0x52, 0x8B, 0xCE};
    const DWORD wide = std::memcmp(reinterpret_cast<const void*>(site + 0x44), font, sizeof(font)) == 0 ? CallAt(site + 0x4A) : 0;
    if (wide && std::memcmp(reinterpret_cast<const void*>(wide + 0x20), inner, sizeof(inner)) == 0) g_measure = reinterpret_cast<Measure_t>(CallAt(wide + 0x24));
    if (!g_measure) ds2::log().Write("SKIP edit box text width: the code was not found");
    return true;
}

int EditTextWidth(void* editBox, const char* text) {
    return editBox ? FontTextWidth(*reinterpret_cast<void**>(static_cast<BYTE*>(editBox) + kFontOff), text) : 0;
}

int FontTextWidth(void* font, const char* text) {
    if (!g_measure || !font) return 0;
    int w = 0, h = 0;
    g_measure(font, text, &w, &h);
    return w;
}

}  // namespace options
