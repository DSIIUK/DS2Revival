// See hudatlas.h. All of this is own code written from the algorithms' descriptions (Scale2x/EPX, Felzenszwalb's distance transform,
// separable resampling); nothing from the game and no font file is embedded.
#include "hudatlas.h"
#include <windows.h>
#include <algorithm>
#include <cmath>
#include <cstring>
#include <map>
#include <string>

namespace widescreen::hudatlas {

Tunables g_tune;

namespace {

struct Px {
    float r = 0, g = 0, b = 0, a = 0;
};

struct Img {
    int w = 0, h = 0;
    std::vector<Px> p;
    Img() = default;
    Img(int W, int H) : w(W), h(H), p(static_cast<size_t>(W) * H) {}
    Px& at(int x, int y) { return p[static_cast<size_t>(y) * w + x]; }
    const Px& at(int x, int y) const { return p[static_cast<size_t>(y) * w + x]; }
};

float Lum(const Px& p) { return p.r * 0.3f + p.g * 0.59f + p.b * 0.11f; }

// One cell with `pad` transparent pixels around it, straight colour. The magenta marker pixel (the game's cell delimiter) is dropped.
Img GetCell(const Source& s, int c, int pad) {
    const Cell& k = s.cell[c];
    Img im(k.w + 2 * pad, s.cellH + 2 * pad);
    for (int y = 0; y < s.cellH; ++y)
        for (int x = 0; x < k.w; ++x) {
            const uint32_t v = s.px[static_cast<size_t>(k.y + y) * s.w + k.x + x];
            const int r = (v >> 16) & 255, g = (v >> 8) & 255, b = v & 255;
            if (r == 255 && g == 0 && b == 255) continue;
            Px& o = im.at(x + pad, y + pad);
            o.a = (v >> 24) / 255.0f;
            if (o.a > 0) o.r = r / 255.0f, o.g = g / 255.0f, o.b = b / 255.0f;
        }
    return im;
}

uint8_t To8(float v) { return static_cast<uint8_t>(std::min(255.0f, std::max(0.0f, v * 255.0f + 0.5f))); }

// Writes the (cw*K) x (cellH*K) middle of a premultiplied image whose margin is `pad*K` into the atlas, straight alpha.
void PutPremul(std::vector<uint32_t>& dst, int W, const Source& s, int c, int K, const Img& pm, int pad) {
    const Cell& k = s.cell[c];
    for (int y = 0; y < s.cellH * K; ++y)
        for (int x = 0; x < k.w * K; ++x) {
            const Px& p = pm.at(x + pad * K, y + pad * K);
            if (p.a <= 0.002f) continue;
            const float inv = 1.0f / p.a;
            dst[static_cast<size_t>(k.y * K + y) * W + k.x * K + x] =
                (static_cast<uint32_t>(To8(p.a)) << 24) | (static_cast<uint32_t>(To8(p.r * inv)) << 16) | (static_cast<uint32_t>(To8(p.g * inv)) << 8) | To8(p.b * inv);
        }
}

// Transparent pixels take the colour of the nearest ink within 2 pixels, so bilinear filtering of a straight-alpha atlas shows no dark fringe.
void BleedColour(std::vector<uint32_t>& a, int W, int H) {
    std::vector<uint32_t> src = a;
    for (int y = 0; y < H; ++y)
        for (int x = 0; x < W; ++x) {
            if (src[static_cast<size_t>(y) * W + x] >> 24) continue;
            float r = 0, g = 0, b = 0, n = 0;
            for (int dy = -2; dy <= 2; ++dy)
                for (int dx = -2; dx <= 2; ++dx) {
                    const int xx = x + dx, yy = y + dy;
                    if (xx < 0 || yy < 0 || xx >= W || yy >= H) continue;
                    const uint32_t v = src[static_cast<size_t>(yy) * W + xx];
                    const float al = static_cast<float>(v >> 24);
                    if (al <= 0) continue;
                    const float wt = al / (1.0f + dx * dx + dy * dy);
                    r += ((v >> 16) & 255) * wt, g += ((v >> 8) & 255) * wt, b += (v & 255) * wt, n += wt;
                }
            if (n > 0)
                a[static_cast<size_t>(y) * W + x] = (static_cast<uint32_t>(r / n + 0.5f) << 16) | (static_cast<uint32_t>(g / n + 0.5f) << 8) | static_cast<uint32_t>(b / n + 0.5f);
        }
}

// ---- resampling ---------------------------------------------------------------------------------------------------------------
enum class Kernel { Lanczos3, CatmullRom, Box };

float KernelAt(Kernel k, float x) {
    x = std::fabs(x);
    switch (k) {
    case Kernel::Lanczos3: {
        if (x >= 3.0f) return 0;
        if (x < 1e-5f) return 1;
        const float px = 3.14159265f * x;
        return 3.0f * std::sin(px) * std::sin(px / 3.0f) / (px * px);
    }
    case Kernel::CatmullRom:
        if (x < 1.0f) return 1.5f * x * x * x - 2.5f * x * x + 1.0f;
        if (x < 2.0f) return -0.5f * x * x * x + 2.5f * x * x - 4.0f * x + 2.0f;
        return 0;
    default:
        return x < 0.5f ? 1.0f : 0.0f;
    }
}

struct Tap {
    int i0 = 0;
    std::vector<float> w;
};

std::vector<Tap> MakeTaps(int sn, int dn, Kernel k) {
    const float ratio = static_cast<float>(dn) / sn;
    const float fs = ratio < 1.0f ? ratio : 1.0f;   // downscaling widens the kernel
    const float support = (k == Kernel::Lanczos3 ? 3.0f : k == Kernel::CatmullRom ? 2.0f : 0.5f) / fs;
    std::vector<Tap> t(dn);
    for (int d = 0; d < dn; ++d) {
        const float centre = (d + 0.5f) / ratio - 0.5f;
        int a = static_cast<int>(std::ceil(centre - support)), b = static_cast<int>(std::floor(centre + support));
        Tap& tp = t[d];
        tp.i0 = a;
        double sum = 0;
        for (int i = a; i <= b; ++i) {
            const float w = KernelAt(k, (i - centre) * fs);
            tp.w.push_back(w);
            sum += w;
        }
        if (sum != 0)
            for (float& w : tp.w) w = static_cast<float>(w / sum);
    }
    return t;
}

// Separable resample of premultiplied float RGBA (edge pixels repeat).
Img Resample(const Img& s, int dw, int dh, Kernel k) {
    const std::vector<Tap> tx = MakeTaps(s.w, dw, k), ty = MakeTaps(s.h, dh, k);
    Img mid(dw, s.h);
    for (int y = 0; y < s.h; ++y)
        for (int x = 0; x < dw; ++x) {
            const Tap& t = tx[x];
            Px o;
            for (size_t j = 0; j < t.w.size(); ++j) {
                const Px& p = s.at(std::min(s.w - 1, std::max(0, t.i0 + static_cast<int>(j))), y);
                o.r += p.r * t.w[j], o.g += p.g * t.w[j], o.b += p.b * t.w[j], o.a += p.a * t.w[j];
            }
            mid.at(x, y) = o;
        }
    Img out(dw, dh);
    for (int y = 0; y < dh; ++y) {
        const Tap& t = ty[y];
        for (int x = 0; x < dw; ++x) {
            Px o;
            for (size_t j = 0; j < t.w.size(); ++j) {
                const Px& p = mid.at(x, std::min(s.h - 1, std::max(0, t.i0 + static_cast<int>(j))));
                o.r += p.r * t.w[j], o.g += p.g * t.w[j], o.b += p.b * t.w[j], o.a += p.a * t.w[j];
            }
            out.at(x, y) = o;
        }
    }
    return out;
}

Img Premul(const Img& s) {
    Img o = s;
    for (Px& p : o.p) p.r *= p.a, p.g *= p.a, p.b *= p.a;
    return o;
}

// ---- B1: Scale2x / EPX with a tolerance compare (the AdvanceMAME rule), on straight RGBA ------------------------------------
bool Eq(const Px& a, const Px& b, float tol) {
    return std::fabs(a.r - b.r) <= tol && std::fabs(a.g - b.g) <= tol && std::fabs(a.b - b.b) <= tol && std::fabs(a.a - b.a) <= tol;
}

Img Scale2x(const Img& s, float tol) {
    Img o(s.w * 2, s.h * 2);
    auto at = [&](int x, int y) -> const Px& { return s.at(std::min(s.w - 1, std::max(0, x)), std::min(s.h - 1, std::max(0, y))); };
    for (int y = 0; y < s.h; ++y)
        for (int x = 0; x < s.w; ++x) {
            const Px& P = s.at(x, y);
            const Px &A = at(x, y - 1), &D = at(x, y + 1), &C = at(x - 1, y), &B = at(x + 1, y);
            const bool eqCA = Eq(C, A, tol), eqAB = Eq(A, B, tol), eqDC = Eq(D, C, tol), eqBD = Eq(B, D, tol), eqCD = Eq(C, D, tol), eqAC = Eq(A, C, tol);
            o.at(2 * x, 2 * y) = (eqCA && !eqCD && !eqAB) ? A : P;
            o.at(2 * x + 1, 2 * y) = (eqAB && !eqAC && !eqBD) ? B : P;
            o.at(2 * x, 2 * y + 1) = (eqDC && !eqBD && !eqCA) ? C : P;
            o.at(2 * x + 1, 2 * y + 1) = (eqBD && !eqAB && !eqDC) ? D : P;
        }
    return o;
}

// ---- small image helpers ------------------------------------------------------------------------------------------------------
void Gauss(std::vector<float>& a, int w, int h, float sigma) {
    if (sigma < 0.05f) return;
    const int r = std::max(1, static_cast<int>(std::ceil(sigma * 3)));
    std::vector<float> k(2 * r + 1);
    float sum = 0;
    for (int i = -r; i <= r; ++i) sum += k[i + r] = std::exp(-0.5f * i * i / (sigma * sigma));
    for (float& v : k) v /= sum;
    std::vector<float> t(a.size());
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) {
            float v = 0;
            for (int i = -r; i <= r; ++i) v += a[static_cast<size_t>(y) * w + std::min(w - 1, std::max(0, x + i))] * k[i + r];
            t[static_cast<size_t>(y) * w + x] = v;
        }
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) {
            float v = 0;
            for (int i = -r; i <= r; ++i) v += t[static_cast<size_t>(std::min(h - 1, std::max(0, y + i))) * w + x] * k[i + r];
            a[static_cast<size_t>(y) * w + x] = v;
        }
}

// Squared Euclidean distance to the nearest `feature` pixel (Felzenszwalb & Huttenlocher), then the square root.
void Edt(const std::vector<char>& feature, int w, int h, std::vector<float>& out) {
    const float INF = 1e12f;
    out.assign(static_cast<size_t>(w) * h, 0);
    for (size_t i = 0; i < out.size(); ++i) out[i] = feature[i] ? 0.0f : INF;
    const int n = std::max(w, h);
    std::vector<float> f(n), d(n), z(n + 1);
    std::vector<int> v(n);
    auto pass = [&](int len, auto get, auto put) {
        for (int i = 0; i < len; ++i) f[i] = get(i);
        int k = 0;
        v[0] = 0;
        z[0] = -INF, z[1] = INF;
        for (int q = 1; q < len; ++q) {
            float s;
            for (;;) {
                const int p = v[k];
                s = ((f[q] + q * q) - (f[p] + p * p)) / (2.0f * q - 2.0f * p);
                if (s <= z[k] && k > 0) --k;
                else break;
            }
            ++k;
            v[k] = q, z[k] = s, z[k + 1] = INF;
        }
        k = 0;
        for (int q = 0; q < len; ++q) {
            while (z[k + 1] < q) ++k;
            const float dq = static_cast<float>(q - v[k]);
            d[q] = dq * dq + f[v[k]];
        }
        for (int i = 0; i < len; ++i) put(i, d[i]);
    };
    for (int x = 0; x < w; ++x) pass(h, [&](int y) { return out[static_cast<size_t>(y) * w + x]; }, [&](int y, float val) { out[static_cast<size_t>(y) * w + x] = val; });
    for (int y = 0; y < h; ++y) pass(w, [&](int x) { return out[static_cast<size_t>(y) * w + x]; }, [&](int x, float val) { out[static_cast<size_t>(y) * w + x] = val; });
    for (float& v2 : out) v2 = std::sqrt(v2);
}

float Bilinear(const std::vector<float>& a, int w, int h, float x, float y) {
    x = std::min(std::max(x, 0.0f), static_cast<float>(w - 1));
    y = std::min(std::max(y, 0.0f), static_cast<float>(h - 1));
    const int x0 = static_cast<int>(x), y0 = static_cast<int>(y), x1 = std::min(w - 1, x0 + 1), y1 = std::min(h - 1, y0 + 1);
    const float fx = x - x0, fy = y - y0;
    const float top = a[static_cast<size_t>(y0) * w + x0] * (1 - fx) + a[static_cast<size_t>(y0) * w + x1] * fx;
    const float bot = a[static_cast<size_t>(y1) * w + x0] * (1 - fx) + a[static_cast<size_t>(y1) * w + x1] * fx;
    return top * (1 - fy) + bot * fy;
}

bool HasDarkOutline(const Source& s) {
    long solid = 0, dark = 0;
    for (int c = 32; c < 256; ++c) {
        if (!s.Has(c)) continue;
        const Cell& k = s.cell[c];
        for (int y = 0; y < s.cellH; ++y)
            for (int x = 0; x < k.w; ++x) {
                const uint32_t v = s.px[static_cast<size_t>(k.y + y) * s.w + k.x + x];
                if ((v >> 24) < 205 || ((v >> 16) & 255) == 255) continue;   // not solid; (the magenta marker)
                ++solid;
                const float l = (((v >> 16) & 255) * 0.3f + ((v >> 8) & 255) * 0.59f + (v & 255) * 0.11f) / 255.0f;
                if (l < 0.2f) ++dark;
            }
    }
    return solid > 0 && dark * 20 > solid;
}

// The per-row colour (gold / white gradient) of the lit strokes of the 'H' cell, smoothed vertically.
std::vector<Px> RowColours(const Source& s) {
    std::vector<Px> rows(s.cellH);
    std::vector<char> ok(s.cellH, 0);
    const int c = s.Has('H') ? 'H' : (s.Has('I') ? 'I' : -1);
    double ar = 0, ag = 0, ab = 0, an = 0;
    if (c >= 0) {
        const Img im = GetCell(s, c, 0);
        for (int y = 0; y < s.cellH; ++y) {
            double r = 0, g = 0, b = 0, n = 0;
            for (int x = 0; x < im.w; ++x) {
                const Px& p = im.at(x, y);
                if (p.a > 0.8f && Lum(p) > 0.4f) r += p.r, g += p.g, b += p.b, n += 1;
            }
            if (n > 0) rows[y] = {static_cast<float>(r / n), static_cast<float>(g / n), static_cast<float>(b / n), 1}, ok[y] = 1, ar += r / n, ag += g / n, ab += b / n, an += 1;
        }
    }
    for (int y = 0; y < s.cellH; ++y) {
        if (ok[y]) continue;
        int best = -1;
        for (int j = 0; j < s.cellH; ++j)
            if (ok[j] && (best < 0 || std::abs(j - y) < std::abs(best - y))) best = j;
        rows[y] = best >= 0 ? rows[best] : Px{1, 1, 1, 1};
    }
    std::vector<Px> sm(s.cellH);
    for (int y = 0; y < s.cellH; ++y) {
        const Px &a = rows[std::max(0, y - 1)], &b = rows[y], &d = rows[std::min(s.cellH - 1, y + 1)];
        sm[y] = {(a.r + 2 * b.r + d.r) / 4, (a.g + 2 * b.g + d.g) / 4, (a.b + 2 * b.b + d.b) / 4, 1};
    }
    (void)ar, (void)ag, (void)ab, (void)an;
    return sm;
}

}  // namespace

// ---- B1 -----------------------------------------------------------------------------------------------------------------------
bool BuildB1(const Source& s, int K, Upscale u, std::vector<uint32_t>& out) {
    if (!s.px || s.w <= 0 || s.h <= 0 || K < 1) return false;
    (void)u;
    out.assign(static_cast<size_t>(s.w) * K * s.h * K, 0);
    const int pad = 2, W = s.w * K;
    const int passes = K <= 2 ? 1 : 2;
    int cells = 0;
    for (int c = 32; c < 256; ++c) {
        if (!s.Has(c)) continue;
        ++cells;
        Img im = GetCell(s, c, pad);
        Img up = im;
        for (int i = 0; i < passes; ++i) up = Scale2x(up, 0.22f);
        const int f = 1 << passes;
        Img pm = Premul(up);
        if (f != K) pm = Resample(pm, im.w * K, im.h * K, Kernel::Lanczos3);
        PutPremul(out, W, s, c, K, pm, pad);
    }
    BleedColour(out, W, s.h * K);
    return cells > 0;
}

// ---- B2 -----------------------------------------------------------------------------------------------------------------------
namespace {
// A crisp coverage layer from a coverage image `a` (cell patch, atlas pixels): supersample, blur, threshold, signed distance, sample at K.
std::vector<float> SdfLayer(const std::vector<float>& a, int w, int h, int K, int F, float sigma, float level, float ramp) {
    Img src(w, h);
    for (size_t i = 0; i < a.size(); ++i) src.p[i].a = a[i];
    Img hi = Resample(src, w * F, h * F, Kernel::CatmullRom);
    std::vector<float> cov(hi.p.size());
    for (size_t i = 0; i < cov.size(); ++i) cov[i] = hi.p[i].a;
    Gauss(cov, w * F, h * F, sigma * F);
    std::vector<char> inside(cov.size()), outside(cov.size());
    for (size_t i = 0; i < cov.size(); ++i) inside[i] = cov[i] >= level, outside[i] = !inside[i];
    std::vector<float> dOut, dIn;
    Edt(inside, w * F, h * F, dOut);   // distance of outside pixels to the shape
    Edt(outside, w * F, h * F, dIn);   // distance of inside pixels to the outside
    std::vector<float> sdf(cov.size());
    for (size_t i = 0; i < sdf.size(); ++i) sdf[i] = (dOut[i] - dIn[i]) / F;
    std::vector<float> o(static_cast<size_t>(w) * K * h * K);
    for (int y = 0; y < h * K; ++y)
        for (int x = 0; x < w * K; ++x) {
            const float d = Bilinear(sdf, w * F, h * F, ((x + 0.5f) / K) * F - 0.5f, ((y + 0.5f) / K) * F - 0.5f) * K;
            o[static_cast<size_t>(y) * w * K + x] = std::min(1.0f, std::max(0.0f, 0.5f - d / ramp));
        }
    return o;
}

// Colours of the cell's lit ink (or its dark outline) spread over the whole patch (nearest solid pixel within 4), straight RGB.
Img SpreadColour(const Img& im, bool wantLit) {
    Img o(im.w, im.h);
    std::vector<char> ok(im.p.size(), 0);
    for (size_t i = 0; i < im.p.size(); ++i) {
        const Px& p = im.p[i];
        ok[i] = p.a > 0.7f && (wantLit ? Lum(p) > 0.25f : Lum(p) <= 0.25f);
    }
    for (int y = 0; y < im.h; ++y)
        for (int x = 0; x < im.w; ++x) {
            float best = 1e9f;
            Px pick{0, 0, 0, 1};
            bool found = false;
            for (int dy = -4; dy <= 4; ++dy)
                for (int dx = -4; dx <= 4; ++dx) {
                    const int xx = x + dx, yy = y + dy;
                    if (xx < 0 || yy < 0 || xx >= im.w || yy >= im.h || !ok[static_cast<size_t>(yy) * im.w + xx]) continue;
                    const float d = static_cast<float>(dx * dx + dy * dy);
                    if (d < best) best = d, pick = im.at(xx, yy), found = true;
                }
            o.at(x, y) = found ? Px{pick.r, pick.g, pick.b, 1} : Px{0, 0, 0, 0};
        }
    return o;
}
}  // namespace

bool BuildB2(const Source& s, int K, std::vector<uint32_t>& out) {
    if (!s.px || s.w <= 0 || s.h <= 0 || K < 1) return false;
    out.assign(static_cast<size_t>(s.w) * K * s.h * K, 0);
    const int pad = 3, W = s.w * K, F = std::max(2, g_tune.sdfSuper);
    const bool small = s.cellH <= 12, mid = s.cellH <= 16;
    const float level = g_tune.sdfLevel > 0 ? g_tune.sdfLevel : (small ? 0.62f : mid ? 0.62f : 0.58f);
    const float ramp = g_tune.sdfRamp > 0 ? g_tune.sdfRamp : 0.8f;
    int cells = 0;
    for (int c = 32; c < 256; ++c) {
        if (!s.Has(c)) continue;
        ++cells;
        const Img im = GetCell(s, c, pad);
        const int w = im.w, h = im.h;
        std::vector<float> full(im.p.size()), body(im.p.size());
        for (size_t i = 0; i < im.p.size(); ++i) {
            const Px& p = im.p[i];
            full[i] = p.a;
            body[i] = p.a * std::min(1.0f, std::max(0.0f, (Lum(p) - 0.10f) / 0.12f));
        }
        const std::vector<float> fl = SdfLayer(full, w, h, K, F, g_tune.sdfSigma, level, ramp);
        const std::vector<float> bl = SdfLayer(body, w, h, K, F, g_tune.sdfSigma, level, ramp);
        const Img lit = SpreadColour(im, true), dark = SpreadColour(im, false);
        auto litUp = Resample(lit, w * K, h * K, Kernel::Box);   // nearest: the colours are already smooth gradients
        auto darkUp = Resample(dark, w * K, h * K, Kernel::Box);
        Img pm(w * K, h * K);
        for (int y = 0; y < h * K; ++y)
            for (int x = 0; x < w * K; ++x) {
                const size_t i = static_cast<size_t>(y) * w * K + x;
                const float f = fl[i], b = bl[i];
                const Px lc = litUp.at(x, y), dc = darkUp.at(x, y);
                const bool haveDark = dc.a > 0.5f;
                Px o;
                o.a = std::max(f, b);
                const float lw = b, dw = haveDark ? f * (1 - b) : 0;
                const float rest = haveDark ? 0 : f * (1 - b);   // no dark colour in this cell: the lit colour carries the outer layer
                o.r = lc.r * (lw + rest) + dc.r * dw;
                o.g = lc.g * (lw + rest) + dc.g * dw;
                o.b = lc.b * (lw + rest) + dc.b * dw;
                pm.at(x, y) = o;
            }
        PutPremul(out, W, s, c, K, pm, pad);
    }
    BleedColour(out, W, s.h * K);
    return cells > 0;
}

// ---- TTF ----------------------------------------------------------------------------------------------------------------------
struct TtfFace {
    std::wstring path, family;
    bool added = false;
    struct Glyph {
        int w = 0, h = 0;
        std::vector<float> cov;   // cropped to the ink's bounding box
    };
    std::map<int, Glyph> cache;   // by character byte (Windows-1252)
};

namespace {
const int kEm = 360;   // render size (pixels per em) of the glyphs before they are fitted down

bool ReadFamily(const wchar_t* path, std::wstring& family) {
    HANDLE h = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    DWORD sz = GetFileSize(h, nullptr), got = 0;
    std::vector<unsigned char> d(sz);
    const BOOL ok = ReadFile(h, d.data(), sz, &got, nullptr);
    CloseHandle(h);
    if (!ok || got < 12) return false;
    auto u16 = [&](size_t o) { return o + 2 <= d.size() ? (d[o] << 8) | d[o + 1] : 0; };
    auto u32 = [&](size_t o) { return o + 4 <= d.size() ? (static_cast<size_t>(d[o]) << 24) | (d[o + 1] << 16) | (d[o + 2] << 8) | d[o + 3] : 0; };
    const int nt = u16(4);
    for (int i = 0; i < nt; ++i) {
        const size_t rec = 12 + 16 * i;
        if (rec + 16 > d.size() || std::memcmp(&d[rec], "name", 4) != 0) continue;
        const size_t off = u32(rec + 8), n = u16(off + 2), so = off + u16(off + 4);
        for (size_t j = 0; j < n; ++j) {
            const size_t r = off + 6 + 12 * j;
            if (u16(r + 6) != 1) continue;   // family
            const int plat = u16(r), len = u16(r + 8), str = static_cast<int>(so + u16(r + 10));
            if (plat == 3) {
                family.clear();
                for (int k = 0; k + 1 < len; k += 2) family.push_back(static_cast<wchar_t>(u16(str + k)));
                return !family.empty();
            }
            if (plat == 1 && family.empty())
                for (int k = 0; k < len; ++k) family.push_back(static_cast<wchar_t>(d[str + k]));
        }
        return !family.empty();
    }
    return false;
}
}  // namespace

TtfFace* LoadTtf(const wchar_t* path) {
    auto f = new TtfFace();
    f->path = path;
    if (!ReadFamily(path, f->family) || AddFontResourceExW(path, FR_PRIVATE, nullptr) == 0) {
        delete f;
        return nullptr;
    }
    f->added = true;
    return f;
}

void FreeTtf(TtfFace* f) {
    if (!f) return;
    if (f->added) RemoveFontResourceExW(f->path.c_str(), FR_PRIVATE, nullptr);
    delete f;
}

namespace {
// The glyph of Windows-1252 byte c, rendered large and cropped to its ink.
const TtfFace::Glyph* GlyphOf(TtfFace& f, int c) {
    auto it = f.cache.find(c);
    if (it != f.cache.end()) return it->second.w ? &it->second : nullptr;
    TtfFace::Glyph& g = f.cache[c];
    wchar_t wc = 0;
    char ch = static_cast<char>(c);
    if (!MultiByteToWideChar(1252, 0, &ch, 1, &wc, 1) || wc == L' ' || wc == 0xA0) return nullptr;
    const int D = kEm * 2;
    HDC dc = CreateCompatibleDC(nullptr);
    if (!dc) return nullptr;
    BITMAPINFO bi{};
    bi.bmiHeader.biSize = sizeof(bi.bmiHeader);
    bi.bmiHeader.biWidth = D;
    bi.bmiHeader.biHeight = -D;
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    bi.bmiHeader.biCompression = BI_RGB;
    void* bits = nullptr;
    HBITMAP bmp = CreateDIBSection(dc, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
    HFONT font = CreateFontW(-kEm, 0, 0, 0, FW_NORMAL, 0, 0, 0, DEFAULT_CHARSET, OUT_TT_ONLY_PRECIS, CLIP_DEFAULT_PRECIS, ANTIALIASED_QUALITY, DEFAULT_PITCH | FF_DONTCARE,
                             f.family.c_str());
    if (bmp && bits && font) {
        HGDIOBJ ob = SelectObject(dc, bmp), of = SelectObject(dc, font);
        SetBkMode(dc, TRANSPARENT);
        SetTextColor(dc, RGB(255, 255, 255));
        SetTextAlign(dc, TA_LEFT | TA_BASELINE);
        std::memset(bits, 0, static_cast<size_t>(D) * D * 4);
        TextOutW(dc, kEm / 2, kEm + kEm / 4, &wc, 1);
        const uint32_t* px = static_cast<const uint32_t*>(bits);
        int x0 = D, y0 = D, x1 = -1, y1 = -1;
        for (int y = 0; y < D; ++y)
            for (int x = 0; x < D; ++x)
                if (((px[static_cast<size_t>(y) * D + x] >> 8) & 255) > 24) x0 = std::min(x0, x), x1 = std::max(x1, x), y0 = std::min(y0, y), y1 = std::max(y1, y);
        if (x1 >= x0 && y1 >= y0) {
            g.w = x1 - x0 + 1, g.h = y1 - y0 + 1;
            g.cov.resize(static_cast<size_t>(g.w) * g.h);
            for (int y = 0; y < g.h; ++y)
                for (int x = 0; x < g.w; ++x) g.cov[static_cast<size_t>(y) * g.w + x] = ((px[static_cast<size_t>(y + y0) * D + x + x0] >> 8) & 255) / 255.0f;
        }
        SelectObject(dc, of);
        SelectObject(dc, ob);
    }
    if (font) DeleteObject(font);
    if (bmp) DeleteObject(bmp);
    DeleteDC(dc);
    return g.w ? &g : nullptr;
}

// Bounding box of the lit ink of a cell (alpha >= 0.4, luminance > 0.2) in cell pixels.
bool InkBox(const Img& im, int& x0, int& x1, int& y0, int& y1) {
    x0 = y0 = 1 << 20, x1 = y1 = -1;
    for (int y = 0; y < im.h; ++y)
        for (int x = 0; x < im.w; ++x) {
            const Px& p = im.at(x, y);
            if (p.a >= 0.4f && Lum(p) > 0.2f) x0 = std::min(x0, x), x1 = std::max(x1, x + 1), y0 = std::min(y0, y), y1 = std::max(y1, y + 1);
        }
    return x1 > x0 && y1 > y0;
}
}  // namespace

bool BuildTtf(const Source& s, int K, TtfFace& f, std::vector<uint32_t>& out, float gain, float blurAmt) {
    if (!s.px || s.w <= 0 || s.h <= 0 || K < 1) return false;
    out.assign(static_cast<size_t>(s.w) * K * s.h * K, 0);
    const int W = s.w * K, H = s.cellH * K;
    const std::vector<Px> rows = RowColours(s);
    const bool dark = HasDarkOutline(s);
    const int pad = 3;
    int cells = 0;
    for (int c = 32; c < 256; ++c) {
        if (!s.Has(c) || c == 32) continue;
        const Img im = GetCell(s, c, 0);
        int bx0, bx1, by0, by1;
        if (!InkBox(im, bx0, bx1, by0, by1)) continue;
        const TtfFace::Glyph* g = GlyphOf(f, c);
        if (!g) continue;
        ++cells;
        const int cw = s.cell[c].w * K;
        // the glyph fitted into the K-scaled bounding box of the game's glyph
        const int tw = std::max(1, (bx1 - bx0) * K), th = std::max(1, (by1 - by0) * K);
        Img src(g->w, g->h);
        for (size_t i = 0; i < g->cov.size(); ++i) src.p[i].a = g->cov[i];
        const Img fit = Resample(src, tw, th, Kernel::Box);   // area average: 8-bit coverage of a large render
        // coverage in the padded K-scaled cell
        const int pw = cw + 2 * pad * K, ph = H + 2 * pad * K;
        std::vector<float> cov(static_cast<size_t>(pw) * ph, 0.0f);
        for (int y = 0; y < th; ++y)
            for (int x = 0; x < tw; ++x) {
                const int dx = bx0 * K + x + pad * K, dy = by0 * K + y + pad * K;
                if (dx >= 0 && dy >= 0 && dx < pw && dy < ph) cov[static_cast<size_t>(dy) * pw + dx] = fit.at(x, y).a;
            }
        // the atlas glyphs are heavier than the face's regular weight: embolden a little
        std::vector<float> a = cov;
        Gauss(a, pw, ph, (blurAmt > 0 ? blurAmt : g_tune.ttfBlur) * K);
        for (float& v : a) v = std::min(1.0f, v * (gain > 0 ? gain : g_tune.ttfBold));
        Img pm(pw, ph);
        if (dark) {
            const int r = std::max(1, static_cast<int>(std::lround(K * 0.9f)));
            std::vector<float> tmp(a.size()), dil(a.size());
            for (int y = 0; y < ph; ++y)
                for (int x = 0; x < pw; ++x) {
                    float m = 0;
                    for (int dx = -r; dx <= r; ++dx) m = std::max(m, a[static_cast<size_t>(y) * pw + std::min(pw - 1, std::max(0, x + dx))]);
                    tmp[static_cast<size_t>(y) * pw + x] = m;
                }
            for (int y = 0; y < ph; ++y)
                for (int x = 0; x < pw; ++x) {
                    float m = 0;
                    for (int dy = -r; dy <= r; ++dy) m = std::max(m, tmp[static_cast<size_t>(std::min(ph - 1, std::max(0, y + dy))) * pw + x]);
                    dil[static_cast<size_t>(y) * pw + x] = m;
                }
            for (int y = 0; y < ph; ++y)
                for (int x = 0; x < pw; ++x) {
                    const size_t i = static_cast<size_t>(y) * pw + x;
                    const Px& rc = rows[std::min(s.cellH - 1, std::max(0, (y - pad * K) / K))];
                    const float outline = dil[i] * 0.9f * (1 - a[i]);
                    pm.at(x, y) = {rc.r * a[i] + 0.04f * outline, rc.g * a[i] + 0.04f * outline, rc.b * a[i] + 0.04f * outline, std::min(1.0f, a[i] + outline)};
                }
        } else {
            const int sh = std::max(1, static_cast<int>(std::lround(K * 0.8f)));
            for (int y = 0; y < ph; ++y)
                for (int x = 0; x < pw; ++x) {
                    const size_t i = static_cast<size_t>(y) * pw + x;
                    const Px& rc = rows[std::min(s.cellH - 1, std::max(0, (y - pad * K) / K))];
                    const float sa = (x >= sh && y >= sh) ? a[static_cast<size_t>(y - sh) * pw + x - sh] : 0.0f;
                    pm.at(x, y) = {rc.r * a[i], rc.g * a[i], rc.b * a[i], std::min(1.0f, a[i] + sa * 0.55f * (1 - a[i]))};
                }
        }
        PutPremul(out, W + 0, s, c, K, pm, pad);
    }
    BleedColour(out, W, s.h * K);
    return cells > 0;
}

}  // namespace widescreen::hudatlas
