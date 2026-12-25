// Larger versions of the game's bitmap font atlases (HudText, see hudtext.cpp). Pure pixel code: no Direct3D, no game memory.
//
// An atlas is a grid of cells, one per character byte; a K times larger atlas keeps the cell layout (every cell K times bigger at
// K times the position), so the game's quads and text measuring stay exactly as they are. The sources below differ only in how the
// pixels of a cell are made:
//   B1  smart upscale of the game's own cell pixels (EPX/Scale2x twice, or xBRZ-style edge-directed scaling), then a Lanczos resample to K
//   B2  a signed distance field rebuilt from the cell's coverage, rendered crisp at K
//   TTF a TrueType face (GDI, FR_PRIVATE) drawn glyph by glyph into the cell, fitted to the bounding box of the game's own glyph
#pragma once
#include <cstdint>
#include <vector>

namespace widescreen::hudatlas {

struct Cell {
    int x = 0, y = 0, w = 0;   // left edge, memory row of the first row, width (atlas pixels); w == 0: no such character
};

struct Source {
    int w = 0, h = 0, cellH = 0;
    const uint32_t* px = nullptr;   // 0xAARRGGBB, straight alpha, row 0 first in memory (glyphs upright)
    Cell cell[256];
    bool Has(int c) const {
        const Cell& k = cell[c];
        return k.w > 0 && k.x >= 0 && k.y >= 0 && k.x + k.w <= w && k.y + cellH <= h;
    }
};

enum class Upscale { Epx, Xbrz };

struct Tunables {
    float sdfLevel = 0;     // B2: coverage threshold of the contour (0 = by cell height)
    float sdfRamp = 0;      // B2: width of the anti-aliased edge in target pixels (0 = by cell height)
    float sdfSigma = 0.08f; // B2: blur of the supersampled coverage (atlas pixels)
    int sdfSuper = 6;       // B2: supersampling factor
    float ttfBold = 1.9f;   // TTF: coverage gain after the blur
    float ttfBlur = 0.32f;  // TTF: blur (in K units)
};
extern Tunables g_tune;

// out: (w*K) x (h*K) pixels, 0xAARRGGBB straight alpha. False if the source is unusable.
bool BuildB1(const Source& s, int K, Upscale u, std::vector<uint32_t>& out);
bool BuildB2(const Source& s, int K, std::vector<uint32_t>& out);

struct TtfFace;
TtfFace* LoadTtf(const wchar_t* path);   // AddFontResourceEx(FR_PRIVATE) + the family name from the file; null on failure
void FreeTtf(TtfFace* f);
// Per-atlas drawing choices of BuildTtf.
struct TtfStyle {
    bool smallCaps = false;   // the atlas's lowercase cells hold small capitals (SmallCapsAtlas): draw the face's capital into them
    bool fringeBox = false;   // the glyph is fitted to the game's ink box including the soft fringe just outside its solid part (Slyph; Ringbearer and Village keep the plain box)
    bool lightDots = false;  // glyphs whose ink box is at most 3x3 atlas pixels (full stop, middle dot, apostrophe) get less of the extra weight, so they do not turn into blobs
    bool shadow = true;      // a light atlas without a dark outline gets a soft dark shadow under the glyph (Village); off for a face that has none
    bool edgeCoverage = false; // the glyph is fitted to the game's ink box minus the part of its outermost columns the game's anti-aliasing leaves dim (Ringbearer: a dim last column drawn
                               // as a solid one makes the T's crossbar touch the next letter)
    bool capOutline = false; // the dark outline of a cell is never stronger, in any pixel column, than the game's own cell is there (Ringbearer): neighbouring cells overlap by
                             // the text's kerning (3 pixels at 16 px), and the next cell's outline is drawn over the right end of this one's ink (the T's crossbar before an I)
    bool capitalsOnly = false; // the face's lowercase are small capitals (Ringbearer): every a-z glyph is fitted to one band of the atlas (the median x-height letter),
                               // not to its own ink box, whose height varies with how dim the game's top row is (12 px: f i l t u w x a pixel short) and, in an atlas
                               // with real lowercase (9 px), with ascenders, dots and descenders ("ThEy LooK LiKe ThIS", Finoderi 2026-12-10, Options > Revival)
};
// True when the atlas's lowercase letters are small capitals: the ascender letters (b d h k l) are as tall as the x-height letters (x z v w) in the
// game's own cells (the 16 px Slyph atlases: 9 and 9 pixels; the 12 px ones, real lowercase: 8 and 5). Decided from the atlas, not from its name.
bool SmallCapsAtlas(const Source& s);
// What BuildTtf measured for one drawn cell (offline check, tools/hudatlas_clipcheck): the share of the glyph's own coverage (before the shadow / outline) and of
// all drawn alpha that falls outside the cell rectangle, where the game's quad (one cell of the atlas) cannot show it.
struct ClipStat {
    int c = 0;               // Windows-1252 byte
    float lostGlyph = 0;     // coverage mass outside the cell / total coverage mass
    float lostAll = 0;       // the same for the final alpha (glyph + shadow or outline)
    float overL = 0, overR = 0;   // atlas pixels the drawn alpha (>= 0.1) reaches past the left / right edge of the game's own glyph footprint (its alpha > 0 columns)
};
// True when the atlas's glyphs are dark ink with no lit strokes at all (the Slyph -black atlases: pure alpha, colour 0): the ink is then found by
// its alpha, the glyph keeps the atlas's own dark colour and no outline or shadow is made.
bool DarkInkAtlas(const Source& s);
// gain, blur: 0 = the tunables. base: an atlas of the same size (such as BuildB1's) to start from: a cell with ink in the game's atlas but no glyph
// in the face keeps the base's pixels, and its byte is appended to `fallback` (without a base such a cell stays empty).
bool BuildTtf(const Source& s, int K, TtfFace& f, std::vector<uint32_t>& out, float gain = 0, float blur = 0, const std::vector<uint32_t>* base = nullptr,
              std::vector<int>* fallback = nullptr, const TtfStyle* style = nullptr, std::vector<ClipStat>* clip = nullptr);
// Draw the glyph of Unicode character `unicode` for the Windows-1252 byte `c` (-1: the face has no glyph for c; the fallback stays). Per-face
// corrections for a font whose character map differs from the original's.
void TtfSubstitute(TtfFace& f, int c, int unicode);

// Edge sharpness of one text line's coverage: the 10-90 percent edge width in pixels along the rows (median over edges); see hudatlas_test.
}  // namespace widescreen::hudatlas
