// Crisp interface text at HudScale (off by default): [Display] HudText = bitmap | win | ttf | b1 | b2 | ofl (needs HudRender=native).
//
// The game's English interface fonts are bitmap atlases made at layout resolution (art/bitmaps/gui/fonts/*.raw: 256x128 to 512x512,
// one cell per character of the code page, cell positions found at load time). RapiFont draws one pre-transformed quad per glyph, the
// quad being the cell's size in layout pixels and its texture coordinates the cell's rectangle divided by the atlas size. So a
// bigger atlas with the same cell layout, K times the resolution, changes nothing in the layout (the game measures text with the cell
// widths, not with the texture) and gives the text K times the detail wherever the interface is drawn at screen resolution
// (HudRender=native).
//
// This file hooks RapiFont's draw-text call (to know which font object is drawing) and the font lookup by name (which face the font
// is), and when a native interface draw samples a font atlas, binds in its place an atlas of K times the size. How its cells are made
// is the mode (hudatlas.cpp has the pixel work):
//   game  the game's own atlas (no swap)
//   win   a Windows face (Palatino Linotype Bold) drawn by GDI into the cells, row colours from the game's cell, shadow
//   ttf   Ringbearer headings/labels from the original TrueType (HudTextFontFile), fitted glyph by glyph to the game's glyph boxes;
//         Village and Slyph (no TrueType exists) use b1
//   b1    the game's own atlas upscaled with an edge-preserving pixel-art filter
//   b2    a signed distance field rebuilt from the game's glyph coverage, rendered crisp
//   ofl   like ttf with another file (HudTextFontFile2: an OFL lookalike such as Cinzel) for the Ringbearer atlases
// Nothing of the game's data or fonts is copied: the atlases are generated at run time from the installed game's own texture.
#include "../common/patch.h"
#include "hudatlas.h"
#include <d3d9.h>
#include <windows.h>
#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <map>
#include <string>
#include <unordered_map>
#include <vector>

namespace widescreen::hudtext {
namespace {

// Atlas sources (ini value / the control block's `ttf` field, hud.cpp).
enum Mode { kGame = 0, kWin = 1, kTtf = 2, kB1 = 3, kB2 = 4, kOfl = 5, kModes = 6 };
const char* const kModeName[kModes] = {"game", "win", "ttf", "b1", "b2", "ofl"};
enum class Face { Other, Ringbearer, Village, Slyph };

int g_setting = kGame;
char g_face[LF_FACESIZE] = "Palatino Linotype";
int g_weight = 700;
float g_gamma = 0.7f;      // win: coverage ^ gamma: heavier strokes at small sizes
float g_stretch = 1.12f;   // win: glyphs narrower than their cell are widened up to this factor
float g_shadow = 0.55f;
int g_kSetting = 0;        // HudTextK: 0 = by the scale
char g_fontFile[MAX_PATH] = "";    // HudTextFontFile: the TrueType of mode ttf (the original Ringbearer); HudTextFontFile2: mode ofl
char g_fontFile2[MAX_PATH] = "";
float g_oflGain = 2.6f, g_oflBlur = 0.42f;   // the lookalike (Cinzel) is lighter than Ringbearer: more weight
hudatlas::TtfFace* g_ttf[2] = {};
bool g_ttfTried[2] = {};
void* g_font = nullptr;   // the RapiFont drawing text right now (null outside its draw call)

using DrawText_t = int(__fastcall*)(void* font, void* edx, int x, int y, const char* text, float scale, char flag);
DrawText_t g_drawText = nullptr;

int __fastcall HookDrawText(void* font, void* edx, int x, int y, const char* text, float scale, char flag) {
    void* prev = g_font;
    g_font = font;
    int r = g_drawText(font, edx, x, y, text, scale, flag);
    g_font = prev;
    return r;
}

// Font lookup by name (what UIText::SetFont calls; the name arrives as a gpbstring by value, i.e. its character pointer): the font
// object it returns is remembered with the name, which tells the face (Ringbearer / Village / Slyph) of every atlas.
using FontByName_t = void*(__fastcall*)(void* mgr, void* edx, const char* name, int arg8);   // ret 8
FontByName_t g_fontByName = nullptr;
std::unordered_map<void*, std::string> g_fontNames;

void* __fastcall HookFontByName(void* mgr, void* edx, const char* name, int arg8) {
    void* r = g_fontByName(mgr, edx, name, arg8);
    if (r && name && !IsBadStringPtrA(name, 96)) {
        const size_t n = strnlen(name, 95);
        if (n >= 4) g_fontNames[r].assign(name, n);
    }
    return r;
}

Face FaceOf(void* font) {
    auto it = g_fontNames.find(font);
    if (it == g_fontNames.end()) return Face::Other;
    std::string n = it->second;
    for (char& c : n) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    if (n.find("ringbearer") != std::string::npos) return Face::Ringbearer;
    if (n.find("village") != std::string::npos) return Face::Village;
    if (n.find("slyph") != std::string::npos) return Face::Slyph;
    return Face::Other;
}

// RapiFont fields (Steam v2.3, both the bitmap-atlas and the GDI font): cell height at [2], x at [3 + c], y at [0x103 + c], width at
// [0x203 + c] (atlas pixels, c = the character's byte), atlas size at [0x303], [0x304].
const int* F(void* font) { return static_cast<const int*>(font); }

struct Atlas {
    IDirect3DTexture9* tex = nullptr;
    UINT w = 0, h = 0;
    bool failed = false;
};
std::map<std::pair<void*, int>, Atlas> g_atlases;   // (the game's atlas texture, mode)
int g_builds = 0;
double g_buildMs = 0, g_swapMs = 0, g_lastStat = 0;   // costs: time in Build(), time in the per-draw Swap() (steady state), atlas memory
long g_swapCalls = 0;
double g_atlasMB = 0;

double Ms() {
    LARGE_INTEGER f, c;
    QueryPerformanceFrequency(&f);
    QueryPerformanceCounter(&c);
    return 1000.0 * static_cast<double>(c.QuadPart) / static_cast<double>(f.QuadPart);
}

uint8_t Alpha(uint32_t p) { return static_cast<uint8_t>(p >> 24); }

// The game's atlas as a hudatlas::Source: its pixels (glyphs upright, which rows hold a cell found by the ink) and cell table.
struct SourceBuf {
    std::vector<uint32_t> px;
    hudatlas::Source s;
    int mode = 0;   // which way the cells' y values count (see below)
};

bool MakeSource(void* font, IDirect3DTexture9* orig, SourceBuf& sb) {
    const int* f = F(font);
    const int cellH = f[2];
    const UINT aw = static_cast<UINT>(f[0x303]), ah = static_cast<UINT>(f[0x304]);
    D3DSURFACE_DESC d{};
    if (FAILED(orig->GetLevelDesc(0, &d)) || d.Width != aw || d.Height != ah || d.Format != D3DFMT_A8R8G8B8 || cellH <= 0 || cellH > 128) return false;
    D3DLOCKED_RECT lr{};
    if (FAILED(orig->LockRect(0, &lr, nullptr, D3DLOCK_READONLY))) return false;
    sb.px.resize(static_cast<size_t>(aw) * ah);
    for (UINT y = 0; y < ah; ++y) std::memcpy(&sb.px[static_cast<size_t>(y) * aw], static_cast<BYTE*>(lr.pBits) + y * lr.Pitch, aw * 4);
    orig->UnlockRect(0);

    // Which way is the atlas stored? RapiFont's quads use v = 1 - (y + h) / H for the top of a cell, so the cell is memory rows
    // [H - y - h, H - y); try that against [y, y + h) and keep the one that holds more ink.
    auto cellRow0 = [&](int c, int mode) { return mode == 0 ? static_cast<int>(ah) - f[0x103 + c] - cellH : f[0x103 + c]; };
    long ink[2] = {0, 0};
    for (int mode = 0; mode < 2; ++mode)
        for (int c = 32; c < 256; ++c) {
            const int cw = f[0x203 + c], cx = f[3 + c], cy = cellRow0(c, mode);
            if (cw <= 0 || cw > 256 || cx < 0 || cy < 0 || cx + cw > static_cast<int>(aw) || cy + cellH > static_cast<int>(ah)) continue;
            for (int y = 0; y < cellH; ++y)
                for (int x = 0; x < cw; ++x) ink[mode] += Alpha(sb.px[(cy + y) * aw + cx + x]) > 0x80;
        }
    sb.mode = ink[0] >= ink[1] ? 0 : 1;
    if (ink[sb.mode] < 50) return false;
    sb.s.w = static_cast<int>(aw), sb.s.h = static_cast<int>(ah), sb.s.cellH = cellH, sb.s.px = sb.px.data();
    for (int c = 32; c < 256; ++c) {
        const int cw = f[0x203 + c];
        if (cw > 0 && cw <= 256) sb.s.cell[c] = {f[3 + c], cellRow0(c, sb.mode), cw};
    }
    return true;
}

// ---- mode win: a Windows TrueType face drawn with GDI (the first prototype) ----------------------------------------------------
struct GdiGlyphs {
    HDC dc = nullptr;
    HBITMAP bmp = nullptr, oldBmp = nullptr;
    HFONT font = nullptr, oldFont = nullptr;
    uint32_t* bits = nullptr;
    int bw = 0, bh = 0;
    ~GdiGlyphs() {
        if (dc) {
            if (oldFont) SelectObject(dc, oldFont);
            if (oldBmp) SelectObject(dc, oldBmp);
            DeleteDC(dc);
        }
        if (font) DeleteObject(font);
        if (bmp) DeleteObject(bmp);
    }
    bool Open(int cw, int ch, int emPx) {
        dc = CreateCompatibleDC(nullptr);
        if (!dc) return false;
        BITMAPINFO bi{};
        bi.bmiHeader.biSize = sizeof(bi.bmiHeader);
        bi.bmiHeader.biWidth = bw = cw;
        bi.bmiHeader.biHeight = -(bh = ch);
        bi.bmiHeader.biPlanes = 1;
        bi.bmiHeader.biBitCount = 32;
        bi.bmiHeader.biCompression = BI_RGB;
        void* p = nullptr;
        bmp = CreateDIBSection(dc, &bi, DIB_RGB_COLORS, &p, nullptr, 0);
        if (!bmp || !p) return false;
        bits = static_cast<uint32_t*>(p);
        oldBmp = static_cast<HBITMAP>(SelectObject(dc, bmp));
        font = CreateFontA(-emPx, 0, 0, 0, g_weight, 0, 0, 0, DEFAULT_CHARSET, OUT_TT_ONLY_PRECIS, CLIP_DEFAULT_PRECIS,
                           ANTIALIASED_QUALITY, DEFAULT_PITCH | FF_DONTCARE, g_face);
        if (!font) return false;
        oldFont = static_cast<HFONT>(SelectObject(dc, font));
        SetBkMode(dc, TRANSPARENT);
        SetTextColor(dc, RGB(255, 255, 255));
        SetTextAlign(dc, TA_LEFT | TA_BASELINE);
        SetGraphicsMode(dc, GM_ADVANCED);
        return true;
    }
};

// The height of a capital H in GDI pixels for the face at 1000 px em (ratio to em for sizing).
float CapRatio() {
    HDC dc = CreateCompatibleDC(nullptr);
    if (!dc) return 0.7f;
    HFONT f = CreateFontA(-1000, 0, 0, 0, g_weight, 0, 0, 0, DEFAULT_CHARSET, OUT_TT_ONLY_PRECIS, CLIP_DEFAULT_PRECIS, ANTIALIASED_QUALITY,
                          DEFAULT_PITCH | FF_DONTCARE, g_face);
    float r = 0.7f;
    if (f) {
        HGDIOBJ old = SelectObject(dc, f);
        GLYPHMETRICS gm{};
        MAT2 m = {{0, 1}, {0, 0}, {0, 0}, {0, 1}};
        if (GetGlyphOutlineW(dc, L'H', GGO_METRICS, &gm, 0, nullptr, &m) != GDI_ERROR && gm.gmBlackBoxY) r = gm.gmBlackBoxY / 1000.0f;
        SelectObject(dc, old);
        DeleteObject(f);
    }
    DeleteDC(dc);
    return r;
}

bool BuildWin(const hudatlas::Source& s, int K, std::vector<uint32_t>& dst) {
    const int cellH = s.cellH;
    const UINT aw = static_cast<UINT>(s.w), ah = static_cast<UINT>(s.h);
    const std::vector<uint32_t> src(s.px, s.px + static_cast<size_t>(aw) * ah);

    // The original's capital H: top row, bottom row (to size the TrueType face and set its baseline).
    int capTop = -1, capBot = -1;
    if (s.Has('H')) {
        const hudatlas::Cell& k = s.cell['H'];
        for (int y = 0; y < cellH; ++y) {
            int n = 0;
            for (int x = 0; x < k.w; ++x) n += Alpha(src[(k.y + y) * aw + k.x + x]) > 0xA0;
            if (n >= 1) {
                if (capTop < 0) capTop = y;
                capBot = y;
            }
        }
    }
    if (capTop < 0 || capBot - capTop < 3) {
        capTop = std::max(1, cellH / 5);
        capBot = std::max(capTop + 3, cellH * 4 / 5);
    }
    const int capH = capBot - capTop + 1;
    const int baseline = capBot + 1;   // memory row below the last row of ink of an H (in cell rows)
    const int emPx = std::max(4, static_cast<int>(std::lround(capH * K / CapRatio())));
    const UINT W = aw * K, H = ah * K;
    dst.assign(static_cast<size_t>(W) * H, 0);

    // Average colour of the opaque pixels of the whole atlas (for cells without ink) and the tint's brightness.
    double sr = 0, sg = 0, sb = 0, sn = 0;
    for (uint32_t p : src)
        if (Alpha(p) > 0xC0) {
            sr += (p >> 16) & 0xFF, sg += (p >> 8) & 0xFF, sb += p & 0xFF, sn += 1;
        }
    const float gr = sn ? static_cast<float>(sr / sn) : 255.f, gg = sn ? static_cast<float>(sg / sn) : 255.f, gb = sn ? static_cast<float>(sb / sn) : 255.f;
    double sl = 0, sln = 0;
    for (uint32_t p : src)
        if (Alpha(p) > 0xC0) sl += ((p >> 16) & 0xFF) * 0.3 + ((p >> 8) & 0xFF) * 0.59 + (p & 0xFF) * 0.11, sln += 1;
    const float meanLuma = sln ? static_cast<float>(sl / sln) : 0.f;
    const bool light = (gr * 0.3f + gg * 0.59f + gb * 0.11f) > 90.0f;

    GdiGlyphs gdi;
    int maxCw = 0;
    for (int c = 32; c < 256; ++c) maxCw = std::max(maxCw, s.cell[c].w);
    if (!gdi.Open((maxCw + 4) * K, cellH * K, emPx)) return false;
    std::vector<uint8_t> cov;
    std::vector<float> rowR(cellH), rowG(cellH), rowB(cellH);
    const int sh = std::max(1, K / 2);   // shadow offset in hi-res pixels

    for (int c = 32; c < 256; ++c) {
        if (!s.Has(c)) continue;
        const int cw = s.cell[c].w, cx = s.cell[c].x, cy = s.cell[c].y;
        // row colours from the original cell
        std::vector<char> have(cellH, 0);
        for (int y = 0; y < cellH; ++y) {
            double r = 0, g = 0, b = 0, n = 0;
            for (int x = 0; x < cw; ++x) {   // the lit part of the stroke: pixels at least as bright as the atlas's mean ink (not the dark rim)
                const uint32_t p = src[(cy + y) * aw + cx + x];
                const float luma = ((p >> 16) & 0xFF) * 0.3f + ((p >> 8) & 0xFF) * 0.59f + (p & 0xFF) * 0.11f;
                if (Alpha(p) >= 0xC0 && luma >= meanLuma) {
                    r += (p >> 16) & 0xFF, g += (p >> 8) & 0xFF, b += p & 0xFF, n += 1;
                }
            }
            have[y] = n > 0;
            rowR[y] = n ? static_cast<float>(r / n) : gr;
            rowG[y] = n ? static_cast<float>(g / n) : gg;
            rowB[y] = n ? static_cast<float>(b / n) : gb;
        }
        for (int y = 1; y < cellH; ++y)
            if (!have[y] && have[y - 1]) rowR[y] = rowR[y - 1], rowG[y] = rowG[y - 1], rowB[y] = rowB[y - 1];
        for (int y = cellH - 2; y >= 0; --y)
            if (!have[y] && have[y + 1]) rowR[y] = rowR[y + 1], rowG[y] = rowG[y + 1], rowB[y] = rowB[y + 1];

        // the glyph by GDI: Windows-1252 byte -> UTF-16
        wchar_t wc = 0;
        char ch = static_cast<char>(c);
        if (!MultiByteToWideChar(1252, 0, &ch, 1, &wc, 1) || wc == L' ' || wc == 0xA0) continue;
        const int cwK = cw * K, chK = cellH * K;
        std::memset(gdi.bits, 0, static_cast<size_t>(gdi.bw) * gdi.bh * 4);
        INT adv = 0;
        GetCharWidth32W(gdi.dc, wc, wc, &adv);
        float sx = 1.0f;
        float xoff = 0;
        if (adv > cwK) sx = static_cast<float>(cwK) / adv;   // squeeze, never stretch
        else {
            sx = std::min(g_stretch, static_cast<float>(cwK) / std::max(1, static_cast<int>(adv)));
            xoff = (cwK - adv * sx) * 0.5f;
        }
        XFORM xf{sx, 0, 0, 1.0f, xoff, 0};
        SetWorldTransform(gdi.dc, &xf);
        TextOutW(gdi.dc, 0, baseline * K, &wc, 1);
        ModifyWorldTransform(gdi.dc, nullptr, MWT_IDENTITY);
        cov.assign(static_cast<size_t>(cwK) * chK, 0);
        for (int y = 0; y < chK; ++y)
            for (int x = 0; x < cwK; ++x) cov[y * cwK + x] = static_cast<uint8_t>((gdi.bits[y * gdi.bw + x] >> 8) & 0xFF);
        for (int y = 0; y < chK; ++y)
            for (int x = 0; x < cwK; ++x) {
                const float a = std::pow(cov[y * cwK + x] / 255.0f, g_gamma);
                float sa = 0;
                if (light && g_shadow > 0 && x >= sh && y >= sh) sa = std::pow(cov[(y - sh) * cwK + (x - sh)] / 255.0f, g_gamma) * g_shadow;
                const float oa = a + sa * (1.0f - a);
                if (oa <= 0.002f) continue;
                const int row = y / K;
                const float r = rowR[row] * a / oa, g = rowG[row] * a / oa, b = rowB[row] * a / oa;
                const uint32_t px = (static_cast<uint32_t>(std::min(255.0f, oa * 255.0f + 0.5f)) << 24) | (static_cast<uint32_t>(std::min(255.0f, r + 0.5f)) << 16) |
                                    (static_cast<uint32_t>(std::min(255.0f, g + 0.5f)) << 8) | static_cast<uint32_t>(std::min(255.0f, b + 0.5f));
                dst[static_cast<size_t>(cy * K + y) * W + cx * K + x] = px;
            }
    }
    return true;
}

// ---- the TrueType files of mode ttf / ofl -------------------------------------------------------------------------------------
hudatlas::TtfFace* TtfFor(int which) {
    if (!g_ttfTried[which]) {
        g_ttfTried[which] = true;
        const char* path = which ? g_fontFile2 : g_fontFile;
        if (*path) {
            wchar_t wp[MAX_PATH];
            if (MultiByteToWideChar(CP_ACP, 0, path, -1, wp, MAX_PATH)) g_ttf[which] = hudatlas::LoadTtf(wp);
            ds2::log().Write("hudtext: %s '%s' %s", which ? "HudTextFontFile2" : "HudTextFontFile", path, g_ttf[which] ? "loaded" : "FAILED to load");
        } else {
            ds2::log().Write("hudtext: no %s set", which ? "HudTextFontFile2" : "HudTextFontFile");
        }
    }
    return g_ttf[which];
}

bool Build(void* font, IDirect3DDevice9* dev, IDirect3DTexture9* orig, int K, int mode, Atlas& out) {
    const double t0 = Ms();
    SourceBuf sb;
    if (!MakeSource(font, orig, sb)) return false;
    const UINT W = static_cast<UINT>(sb.s.w * K), H = static_cast<UINT>(sb.s.h * K);
    if (W > 4096 || H > 4096) return false;
    std::vector<uint32_t> dst;
    const Face face = FaceOf(font);
    const char* how = kModeName[mode];
    bool ok = false;
    switch (mode) {
    case kWin:
        ok = BuildWin(sb.s, K, dst);
        break;
    case kTtf:
    case kOfl: {
        hudatlas::TtfFace* t = face == Face::Ringbearer ? TtfFor(mode == kOfl) : nullptr;
        if (t) ok = mode == kOfl ? hudatlas::BuildTtf(sb.s, K, *t, dst, g_oflGain, g_oflBlur) : hudatlas::BuildTtf(sb.s, K, *t, dst);
        else ok = hudatlas::BuildB1(sb.s, K, hudatlas::Upscale::Xbrz, dst), how = "b1 (no TrueType for this face)";
        break;
    }
    case kB2:
        ok = hudatlas::BuildB2(sb.s, K, dst);
        break;
    default:
        ok = hudatlas::BuildB1(sb.s, K, hudatlas::Upscale::Xbrz, dst);
        break;
    }
    if (!ok) return false;

    IDirect3DTexture9* tex = nullptr;
    if (FAILED(dev->CreateTexture(W, H, 1, 0, D3DFMT_A8R8G8B8, D3DPOOL_MANAGED, &tex, nullptr)) || !tex) return false;
    D3DLOCKED_RECT lr2{};
    if (FAILED(tex->LockRect(0, &lr2, nullptr, 0))) {
        tex->Release();
        return false;
    }
    for (UINT y = 0; y < H; ++y) std::memcpy(static_cast<BYTE*>(lr2.pBits) + y * lr2.Pitch, &dst[static_cast<size_t>(y) * W], W * 4);
    tex->UnlockRect(0);
    out.tex = tex;
    out.w = W;
    out.h = H;
    g_buildMs += Ms() - t0;
    g_atlasMB += W * H * 4 / 1048576.0;
    auto nm = g_fontNames.find(font);
    ds2::log().Write("hudtext: atlas %s %dx%d -> %ux%u (K=%d, mode %s via %s, cell %d) in %.1f ms, %.1f MB", nm != g_fontNames.end() ? nm->second.c_str() : "?", sb.s.w,
                     sb.s.h, W, H, K, kModeName[mode], how, sb.s.cellH, Ms() - t0, W * H * 4 / 1048576.0);
    return true;
}

}  // namespace

bool Wanted(const ds2::Ini& ini) {
    char v[32];
    ini.String("Display", "HudText", "ttf", v, sizeof(v));   // on by default since 1.4.3
    g_setting = kGame;
    if (!_stricmp(v, "truetype") || !_stricmp(v, "win")) g_setting = kWin;
    else
        for (int m = 2; m < kModes; ++m)
            if (!_stricmp(v, kModeName[m])) g_setting = m;
    ini.String("HudDev", "HudTextFont", "Palatino Linotype", g_face, sizeof(g_face));
    ini.String("Display", "HudTextFontFile", "scripts/fonts/Ringbearer/RINGM___.TTF", g_fontFile, sizeof(g_fontFile));
    ini.String("Display", "HudTextFontFile2", "scripts/fonts/Cinzel/Cinzel.ttf", g_fontFile2, sizeof(g_fontFile2));
    // A relative file name is from the folder of DS2Revival.ini (the main game folder, also for Broken World, whose working folder differs).
    for (char* f : {g_fontFile, g_fontFile2}) {
        for (char* c = f; *c; ++c)
            if (*c == '/') *c = '\\';
        if (!*f || f[0] == '\\' || (f[0] && f[1] == ':')) continue;
        char full[MAX_PATH];
        lstrcpynA(full, ini.Path(), MAX_PATH);
        char* slash = std::strrchr(full, '\\');
        if (!slash || static_cast<size_t>(slash + 1 - full) + std::strlen(f) >= MAX_PATH) continue;
        lstrcpynA(slash + 1, f, static_cast<int>(MAX_PATH - (slash + 1 - full)));
        lstrcpynA(f, full, MAX_PATH);
    }
    g_kSetting = ini.Int("HudDev", "HudTextK", 0);
    g_weight = ini.Int("HudDev", "HudTextWeight", 700);
    g_gamma = ini.Int("HudDev", "HudTextGamma", 70) / 100.0f;
    g_stretch = ini.Int("HudDev", "HudTextStretch", 112) / 100.0f;
    hudatlas::g_tune.sdfLevel = ini.Int("HudDev", "HudTextSdfLevel", 0) / 100.0f;
    hudatlas::g_tune.sdfRamp = ini.Int("HudDev", "HudTextSdfRamp", 0) / 100.0f;
    hudatlas::g_tune.ttfBold = ini.Int("HudDev", "HudTextTtfBold", 190) / 100.0f;
    return g_setting != kGame;
}

// The atlas source to use for this draw: the control block's value (>= 0) or the setting; 0 = the game's own atlas.
int Mode(int override_) {
    if (!g_drawText) return kGame;
    const int m = override_ >= 0 ? override_ : g_setting;
    return m > 0 && m < kModes ? m : kGame;
}

bool Install() {
    // RapiFont's draw-text function: push ebp; mov ebp,esp; sub esp,100h; push ebx; mov ebx,ecx; mov ecx,[ebx]; mov al,[ecx+7C4h]; ...
    const DWORD site = ds2::FindUnique("55 8B EC 81 EC 00 01 00 00 53 8B D9 8B 0B 8A 81 C4 07 00 00 84 C0 88 45 EF 74 07 6A 00 E8");
    if (!site) {
        ds2::log().Write("SKIP hudtext: RapiFont draw-text function not found");
        return false;
    }
    BYTE expect[9];
    std::memcpy(expect, reinterpret_cast<void*>(site), 9);
    g_drawText = static_cast<DrawText_t>(ds2::Detour(site, expect, 9, reinterpret_cast<void*>(&HookDrawText), "hudtext: RapiFont draw-text"));
    // the font lookup by name (thiscall, gpbstring by value): push ebp; mov ebp,esp; sub esp,488h; mov eax,[global]; push ebx; push esi; mov esi,[ebp+8]; ...
    const DWORD look = ds2::FindUnique("55 8B EC 81 EC 88 04 00 00 A1 ?? ?? ?? ?? 53 56 8B 75 08 89 45 FC 8D 46 F4 8B D9 83 38 00 57 C7 85 80 FB FF FF");
    if (look) {
        BYTE e2[9];
        std::memcpy(e2, reinterpret_cast<void*>(look), 9);
        g_fontByName = static_cast<FontByName_t>(ds2::Detour(look, e2, 9, reinterpret_cast<void*>(&HookFontByName), "hudtext: font lookup by name"));
    } else {
        ds2::log().Write("SKIP hudtext: font lookup by name not found (faces unknown: ttf/ofl fall back to b1)");
    }
    return g_drawText != nullptr;
}

// A native interface draw is about to sample texture 0: if that is a font atlas of the font drawing text, bind the large atlas of `mode` in
// its place. Returns the original texture (referenced; the caller binds it back and releases it) or null.
IDirect3DBaseTexture9* SwapImpl(IDirect3DDevice9* dev, float scale, int mode);
IDirect3DBaseTexture9* Swap(IDirect3DDevice9* dev, float scale, int mode) {
    if (!g_font || !g_drawText || mode <= kGame) return nullptr;
    const double t0 = Ms();
    const double b0 = g_buildMs;
    IDirect3DBaseTexture9* r = SwapImpl(dev, scale, mode);
    const double dt = Ms() - t0 - (g_buildMs - b0);   // atlas builds are counted apart
    g_swapMs += dt;
    ++g_swapCalls;
    if (t0 - g_lastStat > 20000.0 && g_swapCalls > 2000) {
        g_lastStat = t0;
        ds2::log().Write("hudtext: cost so far: %ld atlas swaps %.3f us each (steady state), builds %.0f ms in all, %.1f MB of atlases", g_swapCalls,
                         1000.0 * g_swapMs / g_swapCalls, g_buildMs, g_atlasMB);
    }
    return r;
}

IDirect3DBaseTexture9* SwapImpl(IDirect3DDevice9* dev, float scale, int mode) {
    IDirect3DBaseTexture9* cur = nullptr;
    if (FAILED(dev->GetTexture(0, &cur)) || !cur) return nullptr;
    if (cur->GetType() != D3DRTYPE_TEXTURE) {
        cur->Release();
        return nullptr;
    }
    auto key = std::make_pair(static_cast<void*>(cur), mode);
    auto it = g_atlases.find(key);
    if (it == g_atlases.end()) {
        Atlas a;
        const int K = g_kSetting > 0 ? std::min(8, g_kSetting) : std::max(2, std::min(6, static_cast<int>(std::ceil(scale * 1.5f - 0.01f))));
        if (g_builds < 600) {
            ++g_builds;
            if (!Build(g_font, dev, static_cast<IDirect3DTexture9*>(cur), K, mode, a)) a.failed = true;
        } else {
            a.failed = true;
        }
        it = g_atlases.emplace(key, a).first;
    }
    if (it->second.failed || !it->second.tex) {
        cur->Release();
        return nullptr;
    }
    dev->SetTexture(0, it->second.tex);
    return cur;
}

void Release() {
    for (auto& kv : g_atlases)
        if (kv.second.tex) kv.second.tex->Release();
    g_atlases.clear();
    g_builds = 0;
    g_atlasMB = 0;
}

}  // namespace widescreen::hudtext
