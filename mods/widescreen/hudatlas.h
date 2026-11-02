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
bool BuildTtf(const Source& s, int K, TtfFace& f, std::vector<uint32_t>& out, float gain = 0, float blur = 0);   // gain, blur: 0 = the tunables

// Edge sharpness of one text line's coverage: the 10-90 percent edge width in pixels along the rows (median over edges); see hudatlas_test.
}  // namespace widescreen::hudatlas
