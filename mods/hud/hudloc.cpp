// Text of translated games in the native interface (DS2Widescreen, [Display] HudTextLocalized = hd | sharp | game).
//
// A game with a LANGUAGE.DLL whose code page is not 1252 (Polish, Czech, Hungarian, Russian, Asian languages) draws no bitmap fonts: every UI
// string is rendered by the game itself through GDI (a TrueType font made from [gui_font_map]) into a small texture of the string, at the
// interface's layout size, and drawn as one quad per line (Steam v2.3 0x529a10, Broken World 0x5412c0: the 2D draw of a string; for a font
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
//   hd     a texture of the same line rendered again at the screen's resolution (below); where none can be made, sharp.
// English and the code page 1252 languages never reach a TrueType font: the flag stays down and nothing here is used.
#include "../common/patch.h"
#include <d3d9.h>
#include <windows.h>
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <string>
#include <unordered_map>
#include <vector>

// The HD text (mode hd). How the game makes the picture of a string (Steam v2.3 VAs, Broken World in brackets; docs/handoff/hudtext-localized.md):
//   0x528af0 (0x5403a0) looks the string up in the font's list and on a miss splits it into lines narrower than ttf_texturewidth (256), and for
//   each line makes a power-of-two A8R8G8B8 texture, has 0x521b30 (0x5393e0) draw the line's characters into a GDI scratch surface, white on
//   black (every character: GetGlyphOutlineW in the font's HFONT at font+0xc24, 8-bit coverage mapped through a 65-byte table at font+0xc5c, blitted
//   at pen x + glyph origin, baseline = text metric ascent; the pen moves by gmCellIncX), then copies the scratch into the texture with
//   alpha = the grey value raised to 1/gamma (renderer+0xd98) and appends a 9-dword quad {texture id, x1, y1, x2, y2, u1, v1, u2, v2} to the
//   string's list (0x526e50 / 0x53e700). One line = one texture = one quad. The 2D draw (0x529a10) gives every quad its own triangle strip in
//   0x524080 (0x53b930), the outline passes being more calls of it at other offsets.
// So: 0x521b30 is hooked to remember the line (characters, pen start), 0x526e50 to pair it with the texture id of the quad that follows,
// and 0x524080 to know which quad (and so which id) the n-th draw call of the string is. In a native interface draw the texture is replaced by
// one made from the line again: the same characters, the same pen positions times the HUD scale, glyphs of the same face at the scale-fold
// height, the same coverage table, gamma and alpha rule, so a layout pixel is S x S texels (point sampled). To keep the original's flavour (the
// game's glyphs are hinted: one-pixel stems at full intensity, a slightly smaller cap height than the plain outline) three rules are applied the same
// way at every scale: the font's height is searched so the letters are S times the layout's hinted heights (HdFontFor), each glyph is centred on the
// layout glyph's black box (Compose), and the ink of a sample text, downsampled to layout size, is made equal to the game's own picture of it by a
// dilation of the grey values (WeightRadius, once per font and scale; 0 to 0.75 screen pixels). The outline passes (a dark
// translucent copy of the body at the nine 1-pixel offsets, only for fonts whose [gui_font_map] BorderMask has 1s) draw the same HD texture at S-pixel offsets.
namespace widescreen::hudloc {
void Release();
namespace {

enum Mode { kHd = 0, kSharp = 1, kGame = 2 };
int g_setting = kHd;

using Draw2D_t = void*(__fastcall*)(void* font, void* edx, int a, int b, int c, int d, int e);   // ret 0x14
using Glyphs_t = int(__fastcall*)(void* font, void* edx, HDC dc, int padX, int y, const wchar_t* str, int len);   // 0x521b30, ret 0x14
using Append_t = void*(__fastcall*)(void* vec, void* edx, void* record);   // 0x526e50, ret 4
using Body_t = int(__fastcall*)(void* font, void* edx, void* entry, int colour, int x, int y);   // 0x524080, ret 0x10
Draw2D_t g_draw2d = nullptr;
Glyphs_t g_glyphs = nullptr;
Append_t g_append = nullptr;
Body_t g_body = nullptr;
int g_depth = 0;          // TrueType string draws running
bool g_trace = false;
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

// ---- which line is behind which texture id -------------------------------------------------------------------------------------------------
struct Line {
    unsigned gen = 0;       // changes whenever the id is given to a new line (the game frees and reuses ids)
    void* font = nullptr;
    std::wstring text;
    int pad = 0;
};
std::unordered_map<int, Line> g_lines;
struct Pending {
    bool valid = false;
    void* font = nullptr;
    std::wstring text;
    int pad = 0;
} g_pending;
unsigned g_gen = 0;

int __fastcall HookGlyphs(void* font, void* edx, HDC dc, int padX, int y, const wchar_t* str, int len) {
    __try {
        if (str) {
            if (len < 0) len = static_cast<int>(wcsnlen(str, 4096));
            if (len > 0 && len < 4096) {
                g_pending.text.assign(str, len);
                g_pending.font = font;
                g_pending.pad = padX;
                g_pending.valid = true;
            }
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) { g_pending.valid = false; }
    return g_glyphs(font, edx, dc, padX, y, str, len);
}

void* __fastcall HookAppend(void* vec, void* edx, void* record) {
    if (g_pending.valid) {
        int id = -1;
        __try { id = *static_cast<int*>(record); } __except (EXCEPTION_EXECUTE_HANDLER) {}
        if (id >= 0 && id < 0x100000) {
            Line& l = g_lines[id];
            l.gen = ++g_gen;
            l.font = g_pending.font;
            l.text = g_pending.text;
            l.pad = g_pending.pad;
        }
        g_pending.valid = false;
    }
    return g_append(vec, edx, record);
}

// The quad list of the string being drawn (entry+8 .. +0xc, 0x24 bytes each) and how many draw calls of it have been seen.
BYTE* g_entry = nullptr;
int g_quad = 0;

int __fastcall HookBody(void* font, void* edx, void* entry, int colour, int x, int y) {
    BYTE* prev = g_entry;
    const int prevQuad = g_quad;
    static int traced = 0;
    if (g_trace && traced < 60) {   // test only (DS2_HUDLOC_TRACE=1): the passes of the first strings: colour (ARGB), position
        ++traced;
        ds2::log().Write("hudloc trace: body pass #%d colour %08X at %d,%d (draw depth %d)", traced, static_cast<unsigned>(colour), x, y, g_depth);
    }
    g_entry = static_cast<BYTE*>(entry);
    g_quad = 0;
    const int r = g_body(font, edx, entry, colour, x, y);
    g_entry = prev;
    g_quad = prevQuad;
    return r;
}

// ---- the HD textures ------------------------------------------------------------------------------------------------------------------------
struct Glyph {
    bool ok = false;
    int adv = 0;            // the game's pen advance (layout pixels)
    int lox = 0, lw = 0;    // the glyph's black box at the layout font: origin x from the pen and width (layout pixels)
    int ox = 0, oy = 0, w = 0, h = 0;   // the HD bitmap: origin and size (HD pixels)
    std::vector<uint8_t> cov;           // coverage 0..64, w * h
};
struct GlyphKey {
    HFONT font;
    wchar_t ch;
    int scale;   // 1/1000
    bool operator==(const GlyphKey& o) const { return font == o.font && ch == o.ch && scale == o.scale; }
};
struct GlyphKeyHash {
    size_t operator()(const GlyphKey& k) const { return reinterpret_cast<size_t>(k.font) * 31u + k.ch * 131u + static_cast<size_t>(k.scale); }
};
std::unordered_map<GlyphKey, Glyph, GlyphKeyHash> g_glyphCache;
std::unordered_map<unsigned long long, HFONT> g_hdFonts;   // (layout HFONT, scale in 1/1000) -> the scaled font
HDC g_dc = nullptr;

struct Hd {
    unsigned gen = 0;
    float sx = 0, sy = 0;
    IDirect3DTexture9* tex = nullptr;
    unsigned bytes = 0;
    DWORD last = 0;
    bool failed = false;
};
std::unordered_map<int, Hd> g_hd;
IDirect3DDevice9* g_dev = nullptr;
unsigned long long g_built = 0, g_failedBuilds = 0, g_swaps = 0;
double g_buildMs = 0, g_lastLogMs = 0;
unsigned long long g_bytes = 0;
DWORD g_lastSweep = 0;

double Ms() {
    LARGE_INTEGER f, c;
    QueryPerformanceFrequency(&f);
    QueryPerformanceCounter(&c);
    return 1000.0 * static_cast<double>(c.QuadPart) / static_cast<double>(f.QuadPart);
}

void FreeHd(Hd& h) {
    if (h.tex) h.tex->Release();
    g_bytes -= h.bytes;
    h.tex = nullptr;
    h.bytes = 0;
}

// Test knobs (env DS2_HUDLOC_TUNE="fit=1,dil=0.5,..."; read in Install).
struct Tune {
    int center = 1;     // glyphs placed by the centre of their black box (see Compose)
    int fit = 1;        // the scaled font's height is chosen so the capital and x-height match the layout font's hinted ones times the scale
    float dil = 0.0f;   // a fixed dilation in screen pixels (distance weighted) instead of the calibrated one
    float target = 1.1f;   // the ink of the HD sample relative to the game's own picture of it (see WeightRadius)
};
Tune g_tune;

// The sum of the black-box heights of a few letters at the font selected into g_dc (cap, x, ascender and descender heights).
int SampleHeights(HFONT font) {
    static const wchar_t kSample[] = L"HxdpO";
    const MAT2 id = {{0, 1}, {0, 0}, {0, 0}, {0, 1}};
    HGDIOBJ old = SelectObject(g_dc, font);
    int sum = 0;
    for (const wchar_t* c = kSample; *c; ++c) {
        GLYPHMETRICS gm{};
        if (GetGlyphOutlineW(g_dc, *c, GGO_METRICS, &gm, 0, nullptr, &id) != GDI_ERROR) sum += static_cast<int>(gm.gmBlackBoxY);
    }
    SelectObject(g_dc, old);
    return sum;
}

// The layout font scaled by s: the same face and style at s times the size. Hinting makes the layout glyphs a pixel smaller or larger than the
// plain scaling would give (cap height 7 where 8 was expected), so the height is searched until the letters are s times the layout's heights.
HFONT HdFontFor(HFONT layout, float s) {
    const int sk = static_cast<int>(s * 1000.0f + 0.5f);
    const unsigned long long key = (static_cast<unsigned long long>(reinterpret_cast<uintptr_t>(layout)) << 20) ^ static_cast<unsigned long long>(sk);
    auto it = g_hdFonts.find(key);
    if (it != g_hdFonts.end()) return it->second;
    LOGFONTA lf{};
    HFONT f = nullptr;
    if (GetObjectA(layout, sizeof(lf), &lf) == static_cast<int>(sizeof(lf)) && lf.lfHeight) {
        const LONG h0 = lf.lfHeight;
        if (lf.lfWidth) lf.lfWidth = static_cast<LONG>(std::lround(static_cast<float>(lf.lfWidth) * s));
        const int want = g_tune.fit ? SampleHeights(layout) : 0;
        int bestErr = 1 << 30;
        const int sign = h0 < 0 ? -1 : 1;
        const int base = static_cast<int>(std::lround(std::abs(static_cast<float>(h0)) * s));
        for (int d = g_tune.fit ? -std::max(2, base / 4) : 0; d <= 0; ++d) {   // sizes from the plain scaling downwards
            lf.lfHeight = sign * (base + d);
            if (!lf.lfHeight) continue;
            HFONT cand = CreateFontIndirectA(&lf);
            if (!cand) continue;
            int err = 0;
            if (g_tune.fit) {
                const int got = SampleHeights(cand);
                err = std::abs(got * 100 - static_cast<int>(std::lround(want * s * 100.0f)));
            }
            if (err <= bestErr) {
                if (f) DeleteObject(f);
                f = cand;
                bestErr = err;
            } else {
                DeleteObject(cand);
            }
            if (!g_tune.fit) break;
        }
    }
    g_hdFonts[key] = f;
    return f;
}

// One character at the layout font (pen advance) and at the scaled font (8-bit coverage bitmap).
const Glyph& GlyphFor(HFONT layout, HFONT hdFont, wchar_t ch, float s) {
    GlyphKey k{layout, ch, static_cast<int>(s * 1000.0f + 0.5f)};
    auto it = g_glyphCache.find(k);
    if (it != g_glyphCache.end()) return it->second;
    if (g_glyphCache.size() > 20000) g_glyphCache.clear();
    Glyph& g = g_glyphCache[k];
    const MAT2 id = {{0, 1}, {0, 0}, {0, 0}, {0, 1}};
    GLYPHMETRICS gm{};
    HGDIOBJ old = SelectObject(g_dc, layout);
    const DWORD m = GetGlyphOutlineW(g_dc, ch, GGO_METRICS, &gm, 0, nullptr, &id);
    g.adv = m == GDI_ERROR ? 0 : gm.gmCellIncX;
    if (m != GDI_ERROR) {
        g.lox = gm.gmptGlyphOrigin.x;
        g.lw = static_cast<int>(gm.gmBlackBoxX);
    }
    SelectObject(g_dc, hdFont);
    GLYPHMETRICS hm{};
    const DWORD sz = GetGlyphOutlineW(g_dc, ch, GGO_GRAY8_BITMAP, &hm, 0, nullptr, &id);
    g.ok = true;
    if (sz != GDI_ERROR && sz > 0 && sz < 0x400000) {
        std::vector<uint8_t> raw(sz);
        if (GetGlyphOutlineW(g_dc, ch, GGO_GRAY8_BITMAP, &hm, sz, raw.data(), &id) != GDI_ERROR && hm.gmBlackBoxX && hm.gmBlackBoxY) {
            g.w = static_cast<int>(hm.gmBlackBoxX);
            g.h = static_cast<int>(hm.gmBlackBoxY);
            g.ox = hm.gmptGlyphOrigin.x;
            g.oy = hm.gmptGlyphOrigin.y;
            const int pitch = (g.w + 3) & ~3;
            g.cov.assign(static_cast<size_t>(g.w) * g.h, 0);
            if (static_cast<size_t>(pitch) * g.h <= raw.size())
                for (int y = 0; y < g.h; ++y)
                    for (int x = 0; x < g.w; ++x) g.cov[static_cast<size_t>(y) * g.w + x] = std::min<uint8_t>(64, raw[static_cast<size_t>(y) * pitch + x]);
            else
                g.cov.clear();
        }
    }
    SelectObject(g_dc, old);
    return g;
}

// The font's GDI font, glyph format, coverage table and the renderer's gamma (game memory, guarded).
bool ReadFont(void* fontPtr, HFONT* layout, int* quality, BYTE* table, float* gamma) {
    BYTE* font = static_cast<BYTE*>(fontPtr);
    __try {
        *layout = *reinterpret_cast<HFONT*>(font + 0xc24);
        *quality = *reinterpret_cast<int*>(font + 0xc58);
        std::memcpy(table, font + 0xc5c, 65);
        BYTE* renderer = *reinterpret_cast<BYTE**>(font);
        *gamma = *reinterpret_cast<float*>(renderer + 0xd98);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}

char g_dumpDir[MAX_PATH] = "";   // test only (env DS2_HUDLOC_DUMP): every built line is written there for offline comparison with the game's own texture

void Dump(const std::vector<uint32_t>& px, int id, const Line& ln, UINT texW, UINT texH, UINT W, UINT H, float s, const BYTE* table, float gamma, const std::vector<uint8_t>& cov) {
    static int n = 0;
    char path[MAX_PATH];
    wsprintfA(path, "%s\\line_%04d_%d.bin", g_dumpDir, n++, id);
    HANDLE f = CreateFileA(path, GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (f == INVALID_HANDLE_VALUE) return;
    DWORD w;
    const int hdr[6] = {0x32434F4C, static_cast<int>(texW), static_cast<int>(texH), static_cast<int>(W), static_cast<int>(H), ln.pad};
    WriteFile(f, hdr, sizeof(hdr), &w, nullptr);
    WriteFile(f, &s, 4, &w, nullptr);
    WriteFile(f, &gamma, 4, &w, nullptr);
    WriteFile(f, table, 65, &w, nullptr);
    const int len = static_cast<int>(ln.text.size());
    WriteFile(f, &len, 4, &w, nullptr);
    WriteFile(f, ln.text.data(), len * 2, &w, nullptr);
    WriteFile(f, px.data(), static_cast<DWORD>(px.size() * 4), &w, nullptr);
    WriteFile(f, cov.data(), static_cast<DWORD>(cov.size()), &w, nullptr);
    CloseHandle(f);
}

// Grows the ink by r screen pixels all round (a fractional radius: a neighbour at distance d contributes its coverage times clamp(r + 1 - d, 0, 1)).
void Dilate(std::vector<uint8_t>& cov, UINT W, UINT H, float r, float maxv = 64.0f) {
    const int R = static_cast<int>(std::ceil(r));
    std::vector<uint8_t> out(cov);
    for (int y = 0; y < static_cast<int>(H); ++y)
        for (int x = 0; x < static_cast<int>(W); ++x) {
            float best = cov[static_cast<size_t>(y) * W + x];
            for (int dy = -R; dy <= R; ++dy)
                for (int dx = -R; dx <= R; ++dx) {
                    if (!dx && !dy) continue;
                    const int xx = x + dx, yy = y + dy;
                    if (xx < 0 || yy < 0 || xx >= static_cast<int>(W) || yy >= static_cast<int>(H)) continue;
                    const float w = std::min(1.0f, std::max(0.0f, r + 1.0f - std::sqrt(static_cast<float>(dx * dx + dy * dy))));
                    if (w <= 0.0f) continue;
                    best = std::max(best, w * cov[static_cast<size_t>(yy) * W + xx]);
                }
            out[static_cast<size_t>(y) * W + x] = static_cast<uint8_t>(std::min(maxv, best + 0.5f));
        }
    cov.swap(out);
}

// One line of text as 8-bit coverage (0..64) at scale sx, sy: the pen positions are the game's (layout pixels, times the scale), and each glyph is placed so
// that the centre of its black box is where the centre of the layout font's glyph box is. The layout font is hinted to whole pixels, so its glyphs are
// narrower or wider than the plain outline's, and placing the left edge instead made pairs look tight or loose.
void Compose(const std::wstring& text, int pad, HFONT layout, HFONT hdFont, float s, float sx, int baseline, UINT W, UINT H, std::vector<uint8_t>& cov) {
    cov.assign(static_cast<size_t>(W) * H, 0);
    int pen = pad;
    for (wchar_t ch : text) {
        const Glyph& g = GlyphFor(layout, hdFont, ch, s);
        if (!g.cov.empty()) {
            const int left = g_tune.center && g.lw > 0 ? static_cast<int>(std::lround((pen + g.lox + 0.5 * g.lw) * sx - 0.5 * g.w)) : static_cast<int>(std::lround(pen * sx)) + g.ox;
            const int top = baseline - g.oy;
            for (int y = 0; y < g.h; ++y) {
                const int ty = top + y;
                if (ty < 0 || ty >= static_cast<int>(H)) continue;
                for (int x = 0; x < g.w; ++x) {
                    const int tx = left + x;
                    if (tx < 0 || tx >= static_cast<int>(W)) continue;
                    const int c = g.cov[static_cast<size_t>(y) * g.w + x];
                    if (!c) continue;
                    uint8_t& d = cov[static_cast<size_t>(ty) * W + tx];
                    if (c > d) d = static_cast<uint8_t>(c);
                }
            }
        }
        pen += g.adv;
    }
}

// The game's own picture of a line (grey values 0..255 at layout size): the layout font, each glyph bitmap blitted over what is there, the coverage table.
void ComposeRef(const std::wstring& text, int pad, HFONT layout, int ascent, UINT texW, UINT texH, const BYTE* table, int levels, std::vector<uint8_t>& g1) {
    g1.assign(static_cast<size_t>(texW) * texH, 0);
    int pen = pad;
    for (wchar_t ch : text) {
        const Glyph& g = GlyphFor(layout, layout, ch, 1.0f);
        const int dx = pen + g.ox, dy = ascent - g.oy;
        for (int y = 0; y < g.h && !g.cov.empty(); ++y)
            for (int x = 0; x < g.w; ++x) {
                const int tx = dx + x, ty = dy + y;
                if (tx < 0 || ty < 0 || tx >= static_cast<int>(texW) || ty >= static_cast<int>(texH)) continue;
                const int c = g.cov[static_cast<size_t>(y) * g.w + x];
                g1[static_cast<size_t>(ty) * texW + tx] = table[levels == 65 ? c : static_cast<int>(std::lround(c * (levels - 1) / 64.0))];
            }
        pen += g.adv;
    }
}

// What a pixel of grey g adds to the picture: alpha times the colour modulation (both are g when the renderer's gamma is 1).
double InkOf(const std::vector<uint8_t>& grey, float gamma) {
    double sum = 0;
    const bool plain = gamma == 1.0f || gamma == 0.0f;
    for (uint8_t v : grey) {
        if (!v) continue;
        const double a = plain ? v / 255.0 : std::min(1.0, std::pow(v / 255.0, 1.0 / gamma));
        sum += a * (v / 255.0);
    }
    return sum;
}

// How much to grow the HD ink so that a line weighs what the game's own picture of it weighs: a sample text is made both ways (the game's way at layout size,
// ours at the scale), the ink of ours, downsampled to layout size, is compared with the game's, and the radius of the dilation (in screen pixels, on the grey values after
// the game's table) is searched until they are equal. Per font and scale, once. The layout glyphs are hinted to whole-pixel stems (one layout pixel = s screen
// pixels wide), the plain outline at s times the size has stems of about one screen pixel: at s = 1.5 that is a third less ink, at 2 about none.
float WeightRadius(HFONT layout, HFONT hdFont, float s, float sx, float sy, const BYTE* table, int levels, float gamma, const TEXTMETRICA& tm) {
    if (g_tune.dil > 0.0f) return g_tune.dil;
    static std::unordered_map<unsigned long long, float> cache;
    const unsigned long long key = (static_cast<unsigned long long>(reinterpret_cast<uintptr_t>(layout)) << 20) ^ static_cast<unsigned long long>(s * 1000.0f + 0.5f);
    auto it = cache.find(key);
    if (it != cache.end()) return it->second;
    static const wchar_t kSample[] = L"Hxdpgneaoilmtwr OI0123456789 ęłśżćńó Wielka mikstura many";
    const std::wstring text = kSample;
    int adv = 0;
    for (wchar_t ch : text) adv += GlyphFor(layout, hdFont, ch, s).adv;
    const UINT texW = static_cast<UINT>(adv + 8), texH = static_cast<UINT>(tm.tmHeight + 6);
    const UINT W = static_cast<UINT>(std::ceil(texW * sx)), H = static_cast<UINT>(std::ceil(texH * sy));
    std::vector<uint8_t> ref;
    ComposeRef(text, 2, layout, tm.tmAscent, texW, texH, table, levels, ref);
    const double target = InkOf(ref, gamma) * g_tune.target;
    std::vector<uint8_t> grey;
    Compose(text, 2, layout, hdFont, s, sx, static_cast<int>(std::lround(tm.tmAscent * sy)), W, H, grey);
    for (uint8_t& v : grey) v = table[levels == 65 ? v : static_cast<int>(std::lround(v * (levels - 1) / 64.0))];
    const double scale = 1.0 / (sx * sy);
    float r = 0.0f;
    if (InkOf(grey, gamma) * scale < target) {
        float lo = 0.0f, hi = 0.75f;
        for (int i = 0; i < 9; ++i) {
            const float mid = 0.5f * (lo + hi);
            std::vector<uint8_t> t(grey);
            Dilate(t, W, H, mid, 255.0f);
            if (InkOf(t, gamma) * scale < target) lo = mid;
            else hi = mid;
        }
        r = 0.5f * (lo + hi);
    }
    cache[key] = r;
    ds2::log().Write("hudloc: weight of the HD text at x%.2f: dilation %.2f screen px (sample ink %.1f at layout size, %.1f before)", s, r, target / g_tune.target, InkOf(grey, gamma) * scale);
    return r;
}

// Builds the HD texture of the line. false = leave the game's own picture.
bool Build(IDirect3DDevice9* dev, int id, const Line& ln, UINT texW, UINT texH, float sx, float sy, Hd& out) {
    HFONT layout = nullptr;
    int quality = 3;
    BYTE table[65] = {};
    float gamma = 1.0f;
    if (!ReadFont(ln.font, &layout, &quality, table, &gamma)) return false;
    if (!layout || ln.text.empty()) return false;
    static bool logged = false;
    if (!logged) {
        logged = true;
        ds2::log().Write("hudloc: font glyph format %d, coverage table 1/16/32/64 = %d/%d/%d/%d, gamma %.2f, pen start %d", quality, table[1], table[16], table[32], table[64], gamma, ln.pad);
    }
    if (!g_dc) g_dc = CreateCompatibleDC(nullptr);
    if (!g_dc) return false;
    const float s = 0.5f * (sx + sy);
    HFONT hdFont = HdFontFor(layout, s);
    if (!hdFont) return false;
    const UINT W = std::min<UINT>(4096, static_cast<UINT>(std::ceil(texW * sx - 0.001f))), H = std::min<UINT>(4096, static_cast<UINT>(std::ceil(texH * sy - 0.001f)));
    if (!W || !H) return false;
    // layout baseline: the game puts glyph origins at ascent - origin.y with y = 0
    HGDIOBJ old = SelectObject(g_dc, layout);
    TEXTMETRICA tm{};
    const BOOL tmOk = GetTextMetricsA(g_dc, &tm);
    SelectObject(g_dc, old);
    if (!tmOk) return false;
    const int baseline = static_cast<int>(std::lround(tm.tmAscent * sy));
    const int levels = quality == 1 ? 5 : quality == 2 ? 17 : quality == 0 ? 2 : 65;   // the game's palette size per glyph format (GRAY2 / GRAY4 / bitmap / GRAY8)
    const float radius = WeightRadius(layout, hdFont, s, sx, sy, table, levels, gamma, tm);
    std::vector<uint8_t> grey;
    Compose(ln.text, ln.pad, layout, hdFont, s, sx, baseline, W, H, grey);
    for (uint8_t& v : grey) {   // the game's palette: coverage level -> grey
        const int idx = levels == 65 ? v : static_cast<int>(std::lround(v * (levels - 1) / 64.0));
        v = table[idx];
    }
    if (radius > 0.0f) Dilate(grey, W, H, radius, 255.0f);
    if (g_dumpDir[0]) {   // the reference is made the way the game makes it (its own pictures are default-pool textures that cannot be read back)
        std::vector<uint8_t> g1;
        ComposeRef(ln.text, ln.pad, layout, tm.tmAscent, texW, texH, table, levels, g1);
        std::vector<uint32_t> ref(g1.size(), 0);
        for (size_t i = 0; i < g1.size(); ++i) {
            const uint32_t v = g1[i];
            const uint32_t a = (gamma == 1.0f || gamma == 0.0f) ? v : static_cast<uint32_t>(std::min(255.0f, 255.0f * std::pow(v / 255.0f, 1.0f / gamma)));
            ref[i] = v ? (a << 24) | (v << 16) | (v << 8) | v : 0u;
        }
        Dump(ref, id, ln, texW, texH, W, H, s, table, gamma, grey);   // grey: the final values (LOC2 files)
    }
    IDirect3DTexture9* tex = nullptr;
    if (FAILED(dev->CreateTexture(W, H, 1, 0, D3DFMT_A8R8G8B8, D3DPOOL_MANAGED, &tex, nullptr)) || !tex) return false;
    D3DLOCKED_RECT lr{};
    if (FAILED(tex->LockRect(0, &lr, nullptr, 0))) {
        tex->Release();
        return false;
    }
    uint8_t alphaOf[256];
    const bool plain = gamma == 1.0f || gamma == 0.0f;
    for (int i = 0; i < 256; ++i) alphaOf[i] = plain ? static_cast<uint8_t>(i) : static_cast<uint8_t>(std::min(255.0f, 255.0f * std::pow(i / 255.0f, 1.0f / gamma)));
    for (UINT y = 0; y < H; ++y) {
        uint32_t* row = reinterpret_cast<uint32_t*>(static_cast<BYTE*>(lr.pBits) + y * lr.Pitch);
        const uint8_t* src = &grey[static_cast<size_t>(y) * W];
        for (UINT x = 0; x < W; ++x) {
            const uint32_t v = src[x];
            row[x] = v ? (static_cast<uint32_t>(alphaOf[v]) << 24) | (v << 16) | (v << 8) | v : 0u;
        }
    }
    tex->UnlockRect(0);
    out.tex = tex;
    out.bytes = W * H * 4;
    g_bytes += out.bytes;
    return true;
}

void Sweep(DWORD now) {
    if (now - g_lastSweep < 1000) return;
    g_lastSweep = now;
    for (auto it = g_hd.begin(); it != g_hd.end();) {
        const bool old = now - it->second.last > 20000;
        if (old || (g_bytes > (96u << 20) && now - it->second.last > 2000)) {
            FreeHd(it->second);
            it = g_hd.erase(it);
        } else {
            ++it;
        }
    }
}

}  // namespace

static void Parse(const char* v) { g_setting = !_stricmp(v, "sharp") ? kSharp : !_stricmp(v, "game") ? kGame : kHd; }

bool Wanted(const ds2::Ini& ini) {
    char v[32];
    ini.String("Display", "HudTextLocalized", "hd", v, sizeof(v));
    Parse(v);
    return g_setting != kGame;
}

// Hook the 2D string draw (Steam v2.3 0x529a10, Broken World 0x5412c0; the same prologue: push ebp; mov ebp,esp; sub esp,1Ch) and, for the HD text,
// the line renderer, the quad append and the body draw (see the notes above).
bool Install() {
    if (g_draw2d && (g_setting != kHd || g_glyphs)) return true;   // (again while the game runs: the HD hooks added to the first one)
    GetEnvironmentVariableA("DS2_HUDLOC_DUMP", g_dumpDir, sizeof(g_dumpDir));
    g_trace = GetEnvironmentVariableA("DS2_HUDLOC_TRACE", nullptr, 0) != 0;
    char tune[96] = {};
    if (GetEnvironmentVariableA("DS2_HUDLOC_TUNE", tune, sizeof(tune))) {   // test only: "fit=0,dil=0.5"
        if (const char* p = std::strstr(tune, "fit=")) g_tune.fit = std::atoi(p + 4);
        if (const char* p = std::strstr(tune, "dil=")) g_tune.dil = static_cast<float>(std::atof(p + 4));
        if (const char* p = std::strstr(tune, "tgt=")) g_tune.target = static_cast<float>(std::atof(p + 4));
        if (const char* p = std::strstr(tune, "ctr=")) g_tune.center = std::atoi(p + 4);
    }
    const ds2::Exe exe = ds2::ExeKind();
    if (exe == ds2::Exe::Unknown) return false;
    const bool steam = exe == ds2::Exe::Steam23;
    static const BYTE expect[14] = {0x55, 0x8B, 0xEC, 0x83, 0xEC, 0x1C, 0x53, 0x56, 0x8B, 0xF1, 0x8B, 0x0E, 0x6A, 0x01};   // ...; mov ecx,[esi]; push 1 (then a call)
    if (!g_draw2d) g_draw2d = static_cast<Draw2D_t>(ds2::DetourOrChain(steam ? 0x529a10 : 0x5412c0, expect, sizeof(expect), reinterpret_cast<void*>(HookDraw2D),
                                                        "hudloc: TrueType string draw"));
    if (!g_draw2d || g_setting != kHd) return g_draw2d != nullptr;
    static const BYTE gl[12] = {0x55, 0x8B, 0xEC, 0x83, 0xEC, 0x5C, 0x53, 0x56, 0x8B, 0x75, 0x08, 0x57};   // push ebp; mov ebp,esp; sub esp,5Ch; push ebx; push esi; mov esi,[ebp+8]; push edi
    static const BYTE ap[12] = {0x55, 0x8B, 0xEC, 0x56, 0x8B, 0xF1, 0x57, 0x8B, 0x7E, 0x04, 0x85, 0xFF};   // push ebp; mov ebp,esp; push esi; mov esi,ecx; push edi; mov edi,[esi+4]; test edi,edi
    static const BYTE bd[10] = {0x55, 0x8B, 0xEC, 0x83, 0xEC, 0x38, 0x56, 0x8B, 0x75, 0x08};   // push ebp; mov ebp,esp; sub esp,38h; push esi; mov esi,[ebp+8]
    char mk[16] = {};
    GetEnvironmentVariableA("DS2_HUDLOC_SKIP", mk, sizeof(mk));   // test only: hooks left out (bit 1 line renderer, 2 quad append, 4 body draw)
    const int skip = std::atoi(mk);
    if (!(skip & 1)) g_glyphs = static_cast<Glyphs_t>(ds2::DetourOrChain(steam ? 0x521b30 : 0x5393e0, gl, sizeof(gl), reinterpret_cast<void*>(HookGlyphs), "hudloc: string line renderer"));
    if (!(skip & 2)) g_append = static_cast<Append_t>(ds2::DetourOrChain(steam ? 0x526e50 : 0x53e700, ap, sizeof(ap), reinterpret_cast<void*>(HookAppend), "hudloc: string quad append"));
    if (!(skip & 4)) g_body = static_cast<Body_t>(ds2::DetourOrChain(steam ? 0x524080 : 0x53b930, bd, sizeof(bd), reinterpret_cast<void*>(HookBody), "hudloc: string body draw"));
    if (skip) return true;
    if (!g_glyphs || !g_append || !g_body) {
        ds2::log().Write("hudloc: a hook of the HD text did not install (lines %p quads %p body %p): the text stays sharp", reinterpret_cast<void*>(g_glyphs),
                         reinterpret_cast<void*>(g_append), reinterpret_cast<void*>(g_body));
        g_body = nullptr;   // Swap() does nothing without the whole set
    }
    return true;
}

// The setting while the game runs: how a line is sampled is read at every draw. hd needs more hooks than the others (`hooks` = the native
// interface is in place); lines the game drew before them stay sharp until it makes them again. False = they did not install.
bool SetSampling(const char* value, bool hooks) {
    Parse(value);
    if (g_setting != kHd) Release();
    if (!hooks) return true;
    ds2::live::Running() = true;
    return Install() && (g_setting != kHd || g_body);
}

// A TrueType string (translated game) is being drawn by the game right now.
bool InTtfDraw() { return g_depth > 0; }

// The texture id of the quad the next draw call belongs to (called once per draw call while a string's body is being drawn), or -1.
int TakeQuad() {
    if (!g_entry) return -1;
    const int i = g_quad++;
    __try {
        const BYTE* b = *reinterpret_cast<BYTE* const*>(g_entry + 8);
        const BYTE* e = *reinterpret_cast<BYTE* const*>(g_entry + 0xc);
        if (!b || b + static_cast<size_t>(i + 1) * 0x24 > e) return -1;
        return *reinterpret_cast<const int*>(b + static_cast<size_t>(i) * 0x24);
    } __except (EXCEPTION_EXECUTE_HANDLER) { return -1; }
}

// What the native draw should do for the texture of such a string: 0 = hd, 1 = the sharp bilinear shader, 2 = the game's filter. `override_` is the control block's value (-1 = the setting).
int Sampling(int override_) {
    const int m = override_ >= 0 ? override_ : g_setting;
    return m == kGame ? 2 : m == kSharp ? 1 : 0;
}

// A native interface draw of the quad with texture id `id` is about to sample texture 0: binds the HD texture of its line in place of the
// game's (made on the first use) and returns the game's texture (referenced; the caller binds it back and releases it), or null.
IDirect3DBaseTexture9* Swap(IDirect3DDevice9* dev, float sx, float sy, int id, int override_) {
    if (id < 0 || Sampling(override_) != 0 || !g_body) return nullptr;
    auto li = g_lines.find(id);
    if (li == g_lines.end()) return nullptr;
    const DWORD now = GetTickCount();
    if (dev != g_dev) {
        Release();
        g_dev = dev;
    }
    Sweep(now);
    auto hi = g_hd.find(id);
    if (hi != g_hd.end() && (hi->second.gen != li->second.gen || hi->second.sx != sx || hi->second.sy != sy)) {
        FreeHd(hi->second);
        g_hd.erase(hi);
        hi = g_hd.end();
    }
    if (hi == g_hd.end()) hi = g_hd.emplace(id, Hd{}).first;
    Hd& h = hi->second;
    IDirect3DBaseTexture9* cur = nullptr;
    if (FAILED(dev->GetTexture(0, &cur)) || !cur) return nullptr;
    if (!h.tex && !h.failed) {
        h.gen = li->second.gen;
        h.sx = sx;
        h.sy = sy;
        h.failed = true;
        D3DSURFACE_DESC d{};
        if (cur->GetType() == D3DRTYPE_TEXTURE && SUCCEEDED(static_cast<IDirect3DTexture9*>(cur)->GetLevelDesc(0, &d)) && d.Format == D3DFMT_A8R8G8B8) {
            const double t0 = Ms();
            if (Build(dev, id, li->second, d.Width, d.Height, sx, sy, h)) h.failed = false;
            const double dt = Ms() - t0;
            g_buildMs += dt;
            if (h.failed) ++g_failedBuilds;
            else ++g_built;
            if (g_built + g_failedBuilds <= 3 || t0 - g_lastLogMs > 30000.0) {
                g_lastLogMs = t0;
                ds2::log().Write("hudloc: HD text: %llu strings built (%llu failed), %.1f ms in all (last %.2f ms, %ux%u -> x%.2f), %zu live, %.1f MB, %zu glyphs cached", g_built,
                                 g_failedBuilds, g_buildMs, dt, d.Width, d.Height, sx, g_hd.size(), g_bytes / 1048576.0, g_glyphCache.size());
            }
        }
    }
    h.last = now;
    if (!h.tex) {
        cur->Release();
        return nullptr;
    }
    dev->SetTexture(0, h.tex);
    ++g_swaps;
    return cur;
}

// The device was lost, reset or released: the textures go (they are made again when a string is drawn).
void Release() {
    for (auto& kv : g_hd) FreeHd(kv.second);
    g_hd.clear();
    g_dev = nullptr;
}

unsigned long long Swaps() { return g_swaps; }

}  // namespace widescreen::hudloc
