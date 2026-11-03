// Text of translated games in the native interface (DS2Widescreen, [Display] HudTextLocalized = hd | sharp | game).
//
// A game with a LANGUAGE.DLL whose code page is not 1252 (Polish, Czech, Hungarian, Russian, Asian languages) draws no bitmap fonts: every UI
// string is rendered by the game itself through GDI (a TrueType font made from [gui_font_map]) into a small texture of the string, at the
// interface's layout size, and drawn as one quad per glyph (Steam v2.3 0x529a10, Broken World 0x5412c0: the 2D draw of a string; for a font
// whose [font+0xc24] is not null it looks the string up in the font's list of rendered strings, then draws an outline pass per '1' of the BorderMask
// and the body: docs/analysis/localisation-perf.md section 2). These textures are A8R8G8B8, sampled with the game's own filter
// (min 3 = anisotropic, mag 2 = linear): measured in Polish Broken World at 1920x1080 (HudScale 1.5), survey of one frame: 36 draws of
// 8x16 .. 64x16 textures with samp min 3 mag 2, against 170 of the DXT art with min 1 mag 1.
//
// In the HUD layer (HudRender=layer) such a texture was drawn 1:1 into the layer and the layer enlarged with the sharp bilinear composite, so
// the text was crisp. HudRender=native (the default since 1.4.3) draws the string's texture straight at the screen's size with the game's
// plain bilinear filter: 1.5x or 2x soft text (report 1.5.0, Polish Broken World: "the subtitle font has become a bit blurry").
//
// This file knows when the game is inside that 2D draw of a TrueType string (a detour that raises a flag for the call); hud.cpp's native draw
// uses the flag to pick the sampling of the string's texture:
//   sharp  the sharp bilinear pixel shader of the art (the look of the layer);
//   game   the game's own filter (plain bilinear: soft, the 1.5.0 look);
//   hd     sharp for now, wherever no larger texture can be made (the fallback of the HD text).
// English and the code page 1252 languages never reach a TrueType font: the flag stays down and nothing here is used.
#include "../common/patch.h"
#include <cstring>

namespace widescreen::hudloc {
namespace {

enum Mode { kHd = 0, kSharp = 1, kGame = 2 };
int g_setting = kHd;

using Draw2D_t = void*(__fastcall*)(void* font, void* edx, int a, int b, int c, int d, int e);   // ret 0x14
Draw2D_t g_draw2d = nullptr;
int g_depth = 0;          // TrueType string draws running (the draw calls itself for nothing; the counter is for safety)
unsigned long long g_calls = 0;

bool IsTtfFont(void* font) {
    __try {
        return *reinterpret_cast<void* const*>(static_cast<BYTE*>(font) + 0xc24) != nullptr;
    } __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}

void* __fastcall HookDraw2D(void* font, void* edx, int a, int b, int c, int d, int e) {
    const bool ttf = IsTtfFont(font);
    if (ttf) {
        ++g_depth;
        ++g_calls;
    }
    void* r = g_draw2d(font, edx, a, b, c, d, e);
    if (ttf) --g_depth;
    return r;
}

}  // namespace

bool Wanted(const ds2::Ini& ini) {
    char v[32];
    ini.String("Display", "HudTextLocalized", "hd", v, sizeof(v));
    g_setting = !_stricmp(v, "sharp") ? kSharp : !_stricmp(v, "game") ? kGame : kHd;
    return g_setting != kGame;
}

// Hook the 2D string draw (Steam v2.3 0x529a10, Broken World 0x5412c0; the same prologue: push ebp; mov ebp,esp; sub esp,1Ch).
bool Install() {
    if (g_draw2d) return true;
    const ds2::Exe exe = ds2::ExeKind();
    if (exe == ds2::Exe::Unknown) return false;
    static const BYTE expect[14] = {0x55, 0x8B, 0xEC, 0x83, 0xEC, 0x1C, 0x53, 0x56, 0x8B, 0xF1, 0x8B, 0x0E, 0x6A, 0x01};   // ...; mov ecx,[esi]; push 1 (then a call)
    g_draw2d = static_cast<Draw2D_t>(ds2::DetourOrChain(exe == ds2::Exe::Steam23 ? 0x529a10 : 0x5412c0, expect, sizeof(expect),
                                                        reinterpret_cast<void*>(HookDraw2D), "hudloc: TrueType string draw"));
    return g_draw2d != nullptr;
}

// A TrueType string (translated game) is being drawn by the game right now.
bool InTtfDraw() { return g_depth > 0; }

// What the native draw should do for the texture of such a string: 0 = sharp bilinear shader, 2 = the game's filter. `override_` is the control block's value (-1 = the setting).
int Sampling(int override_) {
    const int m = override_ >= 0 ? override_ : g_setting;
    return m == kGame ? 2 : 0;
}

}  // namespace widescreen::hudloc
