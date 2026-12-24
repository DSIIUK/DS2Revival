// Reconstruct fixed party portraits from the game's BC3 upload. No files,
// actor lookups or assumptions about which member currently occupies a slot.
#include "portrait_fixed.h"
#include <algorithm>
#include <cmath>
#include <memory>
#include <new>
#include <emmintrin.h>

namespace widescreen::fixed {
namespace {
// FNV-1a over level zero, 16 rows of 16 blocks without pitch padding.
// Keys below omit b_gui_ig_. See the portrait skill for the template census.
constexpr struct {
    uint64_t hash;
    const char* name;
} portraits[] = {
    {0xd0339948b504e6d8ULL, "Objects/i_ic_c_amren"},     {0x5b49bcfdfb02999dULL, "Objects/i_ic_c_deru"},
    {0xf6dbc2cdc493695dULL, "Objects/i_ic_c_eva"},       {0x18f10eadf3bacfc3ULL, "Objects/i_ic_c_lothar"},
    {0x334dcd86b4038d35ULL, "Objects/i_ic_c_sartan"},    {0x3b98bf423da7617bULL, "Objects/i_ic_c_taar"},
    {0x57560b387eb4a4c7ULL, "Objects/i_ic_c_vix"},       {0xd4727db067ff7734ULL, "Objects/m_i_edm-054"},
    {0x259d55beaf9e8316ULL, "Objects/m_i_edm-p-004"},    {0x8e5dd8cd7ccfde02ULL, "Objects/m_i_edm-p-012"},
    {0x84f161481b5ebbd2ULL, "Objects/m_i_edm-p-014"},    {0x77fffc0f0191dcb5ULL, "Objects/m_i_edm-p-038"},
    {0x0b2e4d3478a390a3ULL, "Objects/m_i_edm-p-054"},    {0x98b935e25505002fULL, "Objects/m_i_edm-p-060"},
    {0xde4ccc6807e1d8bbULL, "Objects/m_i_edm-p-062"},    {0xe87848d87d725e77ULL, "Objects/m_i_edm-p-064"},
    {0xad710dc5a1ac86f5ULL, "Objects/m_i_edm-p-na-pm"},  {0x44f871c60ae7e85cULL, "Objects/m_i_p-e-drevin"},
    {0x5b5c9eccc2b9c025ULL, "Objects/m_i_p-e-finala02"}, {0x4c6991988af535edULL, "xObjects/i_ic_c_amren"},
    {0x279662de71c62063ULL, "xObjects/i_ic_c_celebhel"}, {0x0a47357573265eb8ULL, "xObjects/i_ic_c_deru"},
    {0x56e1412ac195f04cULL, "xObjects/i_ic_c_eva"},      {0x38b1ebfa45952d9aULL, "xObjects/i_ic_c_lothar"},
    {0x8d77a0a32080af73ULL, "xObjects/i_ic_c_ressa"},    {0x25a644e6bb4cae2fULL, "xObjects/i_ic_c_sartan"},
    {0x8ef64b2e5e63653eULL, "xObjects/i_ic_c_vix"},      {0xacaffb6d5acb3e04ULL, "xObjects/i_ic_c_yoren"},
    {0x66bef15a9a7518d9ULL, "xObjects/m_i_na_kohl"},     {0xe066b0c93df2b28fULL, "xObjects/m_i_na_pr"},
    {0xec62a158fc90497fULL, "xObjects/m_i_p-e-drevin"},
};

struct Colour {
    float r, g, b, a;
    Colour operator+(Colour p) const { return {r + p.r, g + p.g, b + p.b, a + p.a}; }
    Colour operator-(Colour p) const { return {r - p.r, g - p.g, b - p.b, a - p.a}; }
    Colour operator*(float k) const { return {r * k, g * k, b * k, a * k}; }
    float Y() const { return .25f * r + .625f * g + .125f * b; }
};

Colour Endpoint(unsigned c) { return {float(c >> 11) * 255 / 31, float((c >> 5) & 63) * 255 / 63, float(c & 31) * 255 / 31, 255}; }

template <class T> struct Grid {
    T pixels[64][64];
    const T& At(int x, int y) const { return pixels[std::clamp(y, 0, 63)][std::clamp(x, 0, 63)]; }
};

// BC3 always uses four RGB colours, including when the endpoints are reversed.
// Work in premultiplied colour so empty blocks cannot tint ears or whiskers.
void Decode(const uint8_t* p, int pitch, Grid<Colour>& out) {
    for (int y = 0; y < 64; y += 4)
        for (int x = 0; x < 64; x += 4) {
            const uint8_t* b = p + (y / 4) * pitch + (x / 4) * 16;
            float alpha[8] = {float(b[0]), float(b[1]), 0, 0, 0, 0, 0, 255};
            const int n = b[0] > b[1] ? 7 : 5;
            for (int i = 1; i < n; i++)
                alpha[i + 1] = ((n - i) * alpha[0] + i * alpha[1]) / n;
            Colour c[4] = {Endpoint(b[8] + 256 * b[9]), Endpoint(b[10] + 256 * b[11])};
            c[2] = (c[0] * 2 + c[1]) * (1.f / 3);
            c[3] = (c[1] * 2 + c[0]) * (1.f / 3);
            for (int j = 0; j < 4; j++)
                for (int i = 0; i < 4; i++) {
                    int bit = 3 * (4 * j + i);
                    unsigned ids = b[2 + bit / 8] + 256 * b[3 + bit / 8];
                    float a = alpha[(ids >> (bit % 8)) & 7];
                    out.pixels[y + j][x + i] = c[(b[12 + j] >> (i * 2)) & 3] * (a / 255);
                }
        }
}

// Structure tensor. The gradient of coverage is independent of brightness
// (a dark lock of hair against a transparent background is still a contour).
struct Axis {
    float xx, xy, yy;
    Axis operator+(Axis t) const { return {xx + t.xx, xy + t.xy, yy + t.yy}; }
    Axis operator*(float k) const { return {xx * k, xy * k, yy * k}; }
};

struct Work {
    Grid<Colour> raw, clean;
    Colour padded[68][68];
    Grid<Axis> gradient, metric;

    void Prepare() {
        for (int y = 0; y < 64; y++)
            for (int x = 0; x < 64; x++) {
                Colour p = raw.At(x, y), sum{};
                float mass = 0;
                // BC3 quantises chroma over whole blocks. Smooth it within similar
                // tones, retaining the luminance of small eyes and specular glints.
                for (int j = -1; j <= 1; j++)
                    for (int i = -1; i <= 1; i++) {
                        Colour q = raw.At(x + i, y + j), d = q - p;
                        float v = d.Y(), w = 1.f / (1.f + .002f * v * v + .002f * d.a * d.a + .0002f * (d.r * d.r + d.g * d.g + d.b * d.b));
                        sum = sum + d * w;
                        mass += w;
                    }
                Colour d = sum * (1.f / mass);
                float l = d.Y();
                clean.pixels[y][x] = p + d * .68f - Colour{l, l, l, d.a} * .47f;
                Colour dx = raw.At(x + 1, y) - raw.At(x - 1, y), dy = raw.At(x, y + 1) - raw.At(x, y - 1);
                float a = dx.Y(), b = dy.Y();
                gradient.pixels[y][x] = {a * a + .36f * dx.a * dx.a, a * b + .36f * dx.a * dy.a, b * b + .36f * dy.a * dy.a};
            }
        for (int y = 0; y < 64; y++)
            for (int x = 0; x < 64; x++) {
                Axis g{};
                for (int j = -1; j <= 1; j++)
                    for (int i = -1; i <= 1; i++)
                        g = g + gradient.At(x + i, y + j) * float((2 - std::abs(i)) * (2 - std::abs(j)));
                // Squared distance in the local ellipse. Lower the weight of
                // samples across a contour and extend support along its tangent.
                float a = g.xx - g.yy, b = 2 * g.xy;
                float k = 1.f / (g.xx + g.yy + 1600.f);
                float coherence = std::sqrt(a * a + b * b) * k;
                float base = .95f + .21f * coherence;
                metric.pixels[y][x] = {base + .76f * a * k, .76f * b * k, base - .76f * a * k};
            }
        // Restore local contrast after deblocking. Sharpen luminance only,
        // taper at the silhouette, and extend the edge for the 4x4 footprint.
        for (int y = -2; y < 66; y++)
            for (int x = -2; x < 66; x++) {
                Colour p = clean.At(x, y);
                Colour m = (clean.At(x - 1, y) + clean.At(x + 1, y) + clean.At(x, y - 1) + clean.At(x, y + 1)) * .25f;
                float detail = .60f * (p.Y() * m.a - m.Y() * p.a) / 255;
                float lift = detail / (1 + std::abs(detail) / 28);
                padded[y + 2][x + 2] = p + Colour{lift, lift, lift, 0};
            }
    }

    Colour Sample(int x, int y, float u, float v) const {
        Colour a = padded[y + 2][x + 2], b = padded[y + 2][x + 3], c = padded[y + 3][x + 2], d = padded[y + 3][x + 3];
        if (a.a + b.a + c.a + d.a < .5f) return {};
        Axis top = metric.At(x, y) * (1 - u) + metric.At(x + 1, y) * u;
        Axis bot = metric.At(x, y + 1) * (1 - u) + metric.At(x + 1, y + 1) * u;
        Axis m = top * (1 - v) + bot * v;
        // Compact radial kernel (1-r/4)^4 (1-r), r = squared elliptical
        // distance, limited to the four nearest colours to avoid halos.
        // Evaluate the four distances of a row together. Accumulate all RGBA
        // channels at the same weights, including coverage.
        const __m128 one = _mm_set1_ps(1), dx = _mm_sub_ps(_mm_setr_ps(-1, 0, 1, 2), _mm_set1_ps(u));
        const __m128 xx = _mm_mul_ps(_mm_mul_ps(dx, dx), _mm_set1_ps(m.xx));
        const __m128 xy = _mm_mul_ps(dx, _mm_set1_ps(2 * m.xy));
        __m128 sum = _mm_setzero_ps(), mass = _mm_setzero_ps();
        for (int j = -1; j <= 2; j++) {
            float dy = j - v;
            auto r = _mm_add_ps(xx, _mm_add_ps(_mm_mul_ps(xy, _mm_set1_ps(dy)), _mm_set1_ps(dy * dy * m.yy)));
            auto t = _mm_max_ps(_mm_setzero_ps(), _mm_sub_ps(one, _mm_mul_ps(_mm_set1_ps(.25f), r)));
            auto t2 = _mm_mul_ps(t, t);
            auto w = _mm_mul_ps(_mm_mul_ps(t2, t2), _mm_sub_ps(one, r));
            mass = _mm_add_ps(mass, w);
            const Colour* q = &padded[y + j + 2][x + 1];
            auto c0 = _mm_mul_ps(_mm_loadu_ps(&q[0].r), _mm_shuffle_ps(w, w, 0x00));
            auto c1 = _mm_mul_ps(_mm_loadu_ps(&q[1].r), _mm_shuffle_ps(w, w, 0x55));
            auto c2 = _mm_mul_ps(_mm_loadu_ps(&q[2].r), _mm_shuffle_ps(w, w, 0xaa));
            auto c3 = _mm_mul_ps(_mm_loadu_ps(&q[3].r), _mm_shuffle_ps(w, w, 0xff));
            sum = _mm_add_ps(sum, _mm_add_ps(_mm_add_ps(c0, c1), _mm_add_ps(c2, c3)));
        }
        mass = _mm_add_ps(mass, _mm_shuffle_ps(mass, mass, 0x4e));
        mass = _mm_add_ps(mass, _mm_shuffle_ps(mass, mass, 0xb1));
        Colour p;
        _mm_storeu_ps(&p.r, _mm_div_ps(sum, _mm_max_ps(mass, _mm_set1_ps(.01f))));
        auto limit = [](float z, float f, float g, float h, float l) {
            return std::clamp(z, std::min(std::min(f, g), std::min(h, l)), std::max(std::max(f, g), std::max(h, l)));
        };
        return {limit(p.r, a.r, b.r, c.r, d.r), limit(p.g, a.g, b.g, c.g, d.g), limit(p.b, a.b, b.b, c.b, d.b),
                limit(p.a, a.a, b.a, c.a, d.a)};
    }
};

uint32_t Pack(Colour c) {
    if (c.a < .5f) return 0;
    auto byte = [](float v) { return uint32_t(std::clamp(v + .5f, 0.f, 255.f)); };
    float k = 255 / c.a;
    return byte(c.a) << 24 | byte(c.r * k) << 16 | byte(c.g * k) << 8 | byte(c.b * k);
}
} // namespace

const char* Identify(const uint8_t* data, int pitch) {
    if (!data || pitch < 256) return nullptr;
    uint64_t h = 14695981039346656037ULL;
    for (int j = 0; j < 16; j++)
        for (int i = 0; i < 256; i++)
            h = (h ^ data[j * pitch + i]) * 1099511628211ULL;
    for (auto& p : portraits)
        if (h == p.hash) return p.name;
    return nullptr;
}

bool Reconstruct(const uint8_t* data, int pitch, uint32_t* dst, int stride) {
    if (!data || pitch < 256 || !dst || stride < 256) return false;
    std::unique_ptr<Work> work(new (std::nothrow) Work);
    if (!work) return false;
    Decode(data, pitch, work->raw);
    work->Prepare();
    for (int y = 0; y < 256; y++)
        for (int x = 0; x < 256; x++) {
            int i = (x + 2) / 4 - 1, j = (y + 2) / 4 - 1;
            dst[y * stride + x] = Pack(work->Sample(i, j, x * .25f - .375f - i, y * .25f - .375f - j));
        }
    return true;
}
} // namespace widescreen::fixed
