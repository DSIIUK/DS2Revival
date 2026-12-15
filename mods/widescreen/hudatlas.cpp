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
    Px own{1, 1, 1, 1};   // the colour of the solid ink whatever its brightness: what an atlas with no lit stroke (a dark-ink atlas) is drawn in
    if (c >= 0) {
        const Img im = GetCell(s, c, 0);
        double sr = 0, sg = 0, sb = 0, sn = 0;
        for (int y = 0; y < s.cellH; ++y) {
            double r = 0, g = 0, b = 0, n = 0;
            for (int x = 0; x < im.w; ++x) {
                const Px& p = im.at(x, y);
                if (p.a > 0.8f) sr += p.r, sg += p.g, sb += p.b, sn += 1;
                if (p.a > 0.8f && Lum(p) > 0.4f) r += p.r, g += p.g, b += p.b, n += 1;
            }
            if (n > 0) rows[y] = {static_cast<float>(r / n), static_cast<float>(g / n), static_cast<float>(b / n), 1}, ok[y] = 1, ar += r / n, ag += g / n, ab += b / n, an += 1;
        }
        if (sn > 0) own = {static_cast<float>(sr / sn), static_cast<float>(sg / sn), static_cast<float>(sb / sn), 1};
    }
    for (int y = 0; y < s.cellH; ++y) {
        if (ok[y]) continue;
        int best = -1;
        for (int j = 0; j < s.cellH; ++j)
            if (ok[j] && (best < 0 || std::abs(j - y) < std::abs(best - y))) best = j;
        rows[y] = best >= 0 ? rows[best] : own;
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
    std::vector<unsigned char> data;   // the file (its cmap is read here: GDI's own character mapping is not trusted for symbol-encoded fonts)
    struct CmapTable {
        int plat = 0, enc = 0, format = 0;
        size_t off = 0;   // offset of the subtable in `data`
    };
    std::vector<CmapTable> cmaps;   // in the order they are tried: (3,10), (3,1), (0,*), (3,0), (1,0)
    std::map<int, int> subst;       // Windows-1252 byte -> Unicode character whose glyph is drawn instead (-1: no glyph, the fallback cell stays)
    struct Glyph {
        int w = 0, h = 0;
        std::vector<float> cov;   // cropped to the ink's bounding box
    };
    std::map<int, Glyph> cache;   // by character byte (Windows-1252)
};

namespace {
const int kEm = 360;   // render size (pixels per em) of the glyphs before they are fitted down

bool LoadFileBytes(const wchar_t* path, std::vector<unsigned char>& d) {
    HANDLE h = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    DWORD sz = GetFileSize(h, nullptr), got = 0;
    if (sz == INVALID_FILE_SIZE || sz > (64u << 20)) {
        CloseHandle(h);
        return false;
    }
    d.resize(sz);
    const BOOL ok = ReadFile(h, d.data(), sz, &got, nullptr);
    CloseHandle(h);
    return ok && got >= 12;
}

size_t U16(const std::vector<unsigned char>& d, size_t o) { return o + 2 <= d.size() ? (static_cast<size_t>(d[o]) << 8) | d[o + 1] : 0; }
size_t U32(const std::vector<unsigned char>& d, size_t o) {
    return o + 4 <= d.size() ? (static_cast<size_t>(d[o]) << 24) | (static_cast<size_t>(d[o + 1]) << 16) | (static_cast<size_t>(d[o + 2]) << 8) | d[o + 3] : 0;
}

size_t TableOffset(const std::vector<unsigned char>& d, const char* tag) {
    const size_t nt = U16(d, 4);
    for (size_t i = 0; i < nt; ++i) {
        const size_t rec = 12 + 16 * i;
        if (rec + 16 > d.size()) break;
        if (std::memcmp(&d[rec], tag, 4) == 0) return U32(d, rec + 8);
    }
    return 0;
}

bool ReadFamily(const std::vector<unsigned char>& d, std::wstring& family) {
    const size_t off = TableOffset(d, "name");
    if (!off) return false;
    const size_t n = U16(d, off + 2), so = off + U16(d, off + 4);
    for (size_t j = 0; j < n; ++j) {
        const size_t r = off + 6 + 12 * j;
        if (U16(d, r + 6) != 1) continue;   // family
        const size_t plat = U16(d, r), len = U16(d, r + 8), str = so + U16(d, r + 10);
        if (str + len > d.size()) continue;
        if (plat == 3) {
            family.clear();
            for (size_t k = 0; k + 1 < len; k += 2) family.push_back(static_cast<wchar_t>(U16(d, str + k)));
            return !family.empty();
        }
        if (plat == 1 && family.empty())
            for (size_t k = 0; k < len; ++k) family.push_back(static_cast<wchar_t>(d[str + k]));
    }
    return !family.empty();
}

// The usable character maps of the file, best first: Unicode (3,10) (3,1) (0,*), then Symbol (3,0), then Mac Roman (1,0).
void ReadCmaps(TtfFace& f) {
    const std::vector<unsigned char>& d = f.data;
    const size_t off = TableOffset(d, "cmap");
    if (!off) return;
    const size_t n = U16(d, off + 2);
    struct Rank {
        int rank;
        TtfFace::CmapTable t;
    };
    std::vector<Rank> found;
    for (size_t i = 0; i < n; ++i) {
        const size_t r = off + 4 + 8 * i;
        TtfFace::CmapTable t;
        t.plat = static_cast<int>(U16(d, r)), t.enc = static_cast<int>(U16(d, r + 2)), t.off = off + U32(d, r + 4);
        if (t.off + 4 > d.size()) continue;
        t.format = static_cast<int>(U16(d, t.off));
        if (t.format != 0 && t.format != 4 && t.format != 6 && t.format != 12) continue;
        int rank = -1;
        if (t.plat == 3 && t.enc == 10) rank = 0;
        else if (t.plat == 3 && t.enc == 1) rank = 1;
        else if (t.plat == 0) rank = 2;
        else if (t.plat == 3 && t.enc == 0) rank = 3;
        else if (t.plat == 1 && t.enc == 0) rank = 4;
        if (rank >= 0) found.push_back({rank, t});
    }
    std::stable_sort(found.begin(), found.end(), [](const Rank& a, const Rank& b) { return a.rank < b.rank; });
    for (const Rank& r : found) f.cmaps.push_back(r.t);
}

// Glyph index of `code` in one cmap subtable (0 = none).
int CmapLookup(const std::vector<unsigned char>& d, const TtfFace::CmapTable& t, unsigned code) {
    const size_t o = t.off;
    switch (t.format) {
    case 0:
        return code < 256 && o + 6 + code < d.size() ? d[o + 6 + code] : 0;
    case 6: {
        const size_t first = U16(d, o + 6), cnt = U16(d, o + 8);
        return code >= first && code < first + cnt ? static_cast<int>(U16(d, o + 10 + 2 * (code - first))) : 0;
    }
    case 12: {
        const size_t groups = U32(d, o + 12);
        const size_t room = d.size() > o + 16 ? (d.size() - o - 16) / 12 : 0;   // a damaged count cannot loop past the file
        for (size_t g = 0; g < groups && g < room; ++g) {
            const size_t r = o + 16 + 12 * g, a = U32(d, r), b = U32(d, r + 4);
            if (code >= a && code <= b) return static_cast<int>(U32(d, r + 8) + (code - a));
        }
        return 0;
    }
    case 4: {
        if (code > 0xFFFF) return 0;
        const size_t segX2 = U16(d, o + 6), endO = o + 14, startO = endO + segX2 + 2, deltaO = startO + segX2, rangeO = deltaO + segX2;
        for (size_t s2 = 0; s2 < segX2; s2 += 2) {
            if (code > U16(d, endO + s2)) continue;
            const size_t start = U16(d, startO + s2);
            if (code < start) return 0;
            const size_t ro = U16(d, rangeO + s2), delta = U16(d, deltaO + s2);
            if (!ro) return static_cast<int>((code + delta) & 0xFFFF);
            const size_t gi = U16(d, rangeO + s2 + ro + 2 * (code - start));
            return gi ? static_cast<int>((gi + delta) & 0xFFFF) : 0;
        }
        return 0;
    }
    }
    return 0;
}

// The glyph for Unicode character wc (the Windows-1252 byte `c`): by the best cmap that has it. A Symbol (3,0) map is keyed by the
// character itself, by its byte, or by 0xF000 + byte; a Mac (1,0) map by the Mac Roman byte. 0 = the font has no such character.
int GlyphIndexOf(const TtfFace& f, unsigned wc, int c) {
    for (const TtfFace::CmapTable& t : f.cmaps) {
        int g = 0;
        if (t.plat == 3 && t.enc == 0) {
            if (!(g = CmapLookup(f.data, t, wc)) && c >= 0 && c < 256 && !(g = CmapLookup(f.data, t, static_cast<unsigned>(c))))
                g = CmapLookup(f.data, t, 0xF000u + static_cast<unsigned>(c));
        } else if (t.plat == 1) {
            wchar_t w = static_cast<wchar_t>(wc);
            char mac = 0;
            BOOL lossy = FALSE;
            if (wc < 0x10000 && WideCharToMultiByte(10000, 0, &w, 1, &mac, 1, nullptr, &lossy) == 1 && !lossy)
                g = CmapLookup(f.data, t, static_cast<unsigned char>(mac));
        } else {
            g = CmapLookup(f.data, t, wc);
        }
        if (g > 0) return g;
    }
    return 0;
}
}  // namespace

TtfFace* LoadTtf(const wchar_t* path) {
    auto f = new TtfFace();
    f->path = path;
    if (!LoadFileBytes(path, f->data) || !ReadFamily(f->data, f->family) || AddFontResourceExW(path, FR_PRIVATE, nullptr) == 0) {
        delete f;
        return nullptr;
    }
    f->added = true;
    ReadCmaps(*f);
    return f;
}

void TtfSubstitute(TtfFace& f, int c, int unicode) { f.subst[c] = unicode; }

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
    // The glyph is looked up in the file's own cmap (a Symbol-encoded font shows boxes through GDI's mapping): by the substitution of
    // this face if it has one, then by the character. A font whose cmap could not be read is drawn by character, as before.
    int glyph = -1;
    if (!f.cmaps.empty()) {
        unsigned code = wc;
        auto sub = f.subst.find(c);
        if (sub != f.subst.end()) {
            if (sub->second < 0) return nullptr;
            code = static_cast<unsigned>(sub->second);
        }
        glyph = GlyphIndexOf(f, code, sub != f.subst.end() ? -1 : c);
        if (glyph <= 0) return nullptr;
    }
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
        if (glyph > 0) {
            const WORD gi = static_cast<WORD>(glyph);
            ExtTextOutW(dc, kEm / 2, kEm + kEm / 4, ETO_GLYPH_INDEX, nullptr, reinterpret_cast<LPCWSTR>(&gi), 1, nullptr);
        } else {
            TextOutW(dc, kEm / 2, kEm + kEm / 4, &wc, 1);
        }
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

// Bounding box of the lit ink of a cell (alpha >= 0.4, luminance > 0.2) in cell pixels; in a dark-ink atlas (no lit stroke at all) every
// pixel with alpha >= 0.4 is ink.
bool InkBox(const Img& im, int& x0, int& x1, int& y0, int& y1, bool byAlpha = false) {
    x0 = y0 = 1 << 20, x1 = y1 = -1;
    for (int y = 0; y < im.h; ++y)
        for (int x = 0; x < im.w; ++x) {
            const Px& p = im.at(x, y);
            if (p.a >= 0.4f && (byAlpha || Lum(p) > 0.2f)) x0 = std::min(x0, x), x1 = std::max(x1, x + 1), y0 = std::min(y0, y), y1 = std::max(y1, y + 1);
        }
    return x1 > x0 && y1 > y0;
}

// The Windows-1252 byte of the capital that a small-capitals atlas draws in the cell of lowercase byte c (c itself when it is no lowercase letter).
int SmallCapitalOf(int c) {
    if (c >= 'a' && c <= 'z') return c - 32;
    if (c >= 0xE0 && c <= 0xFE && c != 0xF7) return c - 32;   // accented lowercase -> accented capital (the eth, thorn and o-slash too)
    switch (c) {
    case 0xFF: return 0x9F;   // y diaeresis -> Y diaeresis (U+0178)
    case 0x9A: return 0x8A;   // s caron
    case 0x9C: return 0x8C;   // oe ligature
    case 0x9E: return 0x8E;   // z caron
    }
    return c;
}
}  // namespace

bool DarkInkAtlas(const Source& s) {
    long solid = 0, lit = 0;
    for (int c = 32; c < 256; ++c) {
        if (!s.Has(c)) continue;
        const Cell& k = s.cell[c];
        for (int y = 0; y < s.cellH; ++y)
            for (int x = 0; x < k.w; ++x) {
                const uint32_t v = s.px[static_cast<size_t>(k.y + y) * s.w + k.x + x];
                if ((v >> 24) < 205 || (((v >> 16) & 255) == 255 && ((v >> 8) & 255) == 0 && (v & 255) == 255)) continue;   // not solid; (the magenta marker)
                ++solid;
                if ((((v >> 16) & 255) * 0.3f + ((v >> 8) & 255) * 0.59f + (v & 255) * 0.11f) / 255.0f > 0.2f) ++lit;
            }
    }
    return solid > 0 && lit == 0;
}

bool SmallCapsAtlas(const Source& s) {
    auto height = [&](int c) -> int {
        if (!s.Has(c)) return -1;
        const Img im = GetCell(s, c, 0);
        int x0, x1, y0, y1;
        return InkBox(im, x0, x1, y0, y1, true) ? y1 - y0 : -1;
    };
    auto median = [&](const char* letters) -> float {
        std::vector<int> h;
        for (const char* l = letters; *l; ++l)
            if (const int v = height(*l); v > 0) h.push_back(v);
        if (h.size() < 2) return -1;
        std::sort(h.begin(), h.end());
        return h.size() % 2 ? static_cast<float>(h[h.size() / 2]) : (h[h.size() / 2 - 1] + h[h.size() / 2]) / 2.0f;
    };
    const float asc = median("bdhkl"), xh = median("xzvw");
    return asc > 0 && xh > 0 && asc - xh <= 1.0f;
}

bool BuildTtf(const Source& s, int K, TtfFace& f, std::vector<uint32_t>& out, float gain, float blurAmt, const std::vector<uint32_t>* base,
              std::vector<int>* fallback, const TtfStyle* style, std::vector<ClipStat>* clip) {
    if (!s.px || s.w <= 0 || s.h <= 0 || K < 1) return false;
    const size_t total = static_cast<size_t>(s.w) * K * s.h * K;
    if (base && base->size() == total) out = *base;   // cells the face has no glyph for keep the base atlas's version
    else out.assign(total, 0);
    const int W = s.w * K, H = s.cellH * K;
    const std::vector<Px> rows = RowColours(s);
    // A dark-ink atlas (no lit stroke at all, the Slyph -black atlases) has its ink found by alpha, keeps its own dark colour (RowColours) and
    // gets neither the dark outline nor the shadow that lit atlases get.
    const bool darkInk = DarkInkAtlas(s);
    const bool dark = HasDarkOutline(s) && !darkInk;
    const bool shadow = (!style || style->shadow) && !darkInk;
    const bool smallCaps = style && style->smallCaps;
    const bool capOutline = style && style->capOutline;
    const int pad = 3;
    // capitalsOnly: one band for every a-z glyph, the median top and bottom of the ink boxes of the letters with neither ascender nor descender. The game's own
    // ink boxes are not one height even where its letters are: in the 12 px gold atlas the top row of f i l t u w x is too dim for InkBox, so fitted one by one
    // they came out a pixel (a seventh) shorter than e n s ("MENu sIDE PiCTuRE"). In an atlas with real lowercase (the ascender letters start above the band:
    // 9 px, whose ascenders are one pixel tall, 7 rows against 6; not SmallCapsAtlas, which allows that pixel) the band also cuts the ascenders, dots and
    // descenders off: fitted to the box of b d f h i k l t the small capital came out a full capital. In a small-capitals atlas a glyph that reaches below the
    // band (the tails of j and q) keeps its own bottom.
    bool xBand = false, realLower = false;
    float xTop = 0, xBot = 0;
    if (style && style->capitalsOnly) {
        auto medians = [&](const char* letters, int& top, int& bot) {
            std::vector<int> tops, bots;
            for (const char* l = letters; *l; ++l) {
                int x0, x1, y0, y1;
                if (s.Has(*l) && InkBox(GetCell(s, *l, 0), x0, x1, y0, y1, darkInk)) tops.push_back(y0), bots.push_back(y1);
            }
            if (tops.size() < 3) return false;
            std::sort(tops.begin(), tops.end());
            std::sort(bots.begin(), bots.end());
            top = tops[tops.size() / 2], bot = bots[bots.size() / 2];
            return true;
        };
        int xt, xb, at, ab;
        if (medians("acemnorsuvwxz", xt, xb) && xb > xt) {
            xBand = true, xTop = static_cast<float>(xt), xBot = static_cast<float>(xb);
            realLower = medians("bdhkl", at, ab) && at < xt;
        }
    }
    int cells = 0;
    for (int c = 32; c < 256; ++c) {
        if (!s.Has(c) || c == 32) continue;
        const Img im = GetCell(s, c, 0);
        int bx0, bx1, by0, by1;
        if (!InkBox(im, bx0, bx1, by0, by1, darkInk)) continue;
        const TtfFace::Glyph* g = GlyphOf(f, smallCaps ? SmallCapitalOf(c) : c);   // small capitals: the lowercase cell holds the capital
        if (!g) {
            if (fallback) fallback->push_back(c);
            continue;
        }
        ++cells;
        if (base)   // replace the whole cell, not blend into the base's pixels
            for (int y = 0; y < s.cellH * K; ++y)
                std::fill_n(&out[static_cast<size_t>(s.cell[c].y * K + y) * W + s.cell[c].x * K], s.cell[c].w * K, 0u);
        const int cw = s.cell[c].w * K;
        // the glyph fitted into the K-scaled bounding box of the game's glyph
        // With style->fringeBox the box also covers the soft fringe the game's glyph has just outside its solid part (the 0.4 alpha threshold
        // of InkBox cuts it off): the line of pixels next to the box on each side adds its strongest alpha over 0.4 (at most one atlas pixel). Without it a
        // letter whose stroke ends in such a fringe (the t's crossbar, the right foot of c a s u z) is drawn up to 0.7 px narrower than the
        // game's and its neighbours stand apart ("artifac t").
        float fx0 = static_cast<float>(bx0), fx1 = static_cast<float>(bx1), fy0 = static_cast<float>(by0), fy1 = static_cast<float>(by1);
        if (style && style->fringeBox && (bx1 - bx0 > 3 || by1 - by0 > 3)) {   // (not a dot or a tick: its soft ring would make it a blob)
            auto fringe = [&](bool column, int fixed, int lo, int hi) {   // strongest alpha of one outside line, spanning [lo, hi) of the box
                float m = 0;
                for (int i = lo; i < hi; ++i) m = std::max(m, column ? im.at(fixed, i).a : im.at(i, fixed).a);
                return std::min(m / 0.4f, 1.0f);   // the game draws a faint pixel as a whole pixel: 0.4 (the box threshold) and up counts as one
            };
            if (bx0 > 0) fx0 -= fringe(true, bx0 - 1, by0, by1);
            if (bx1 < im.w) fx1 += fringe(true, bx1, by0, by1);
            if (by0 > 0) fy0 -= fringe(false, by0 - 1, bx0, bx1);
            if (by1 < im.h) fy1 += fringe(false, by1, bx0, bx1);
        }
        if (style && style->edgeCoverage && !darkInk && bx1 - bx0 > 3) {
            // The game's glyph ends in a dim anti-aliased column as often as in a solid one: the share of the column's brightest lit pixel against the next columns' brightest
            // is how much of that column the stroke covers. A glyph fitted to the whole box draws that column solid and runs into its neighbour.
            auto colLum = [&](int x) {
                float m = 0;
                for (int y = by0; y < by1; ++y) {
                    const Px& p = im.at(x, y);
                    if (p.a >= 0.4f) m = std::max(m, Lum(p));
                }
                return m;
            };
            const float l0 = colLum(bx0), r0 = std::max(colLum(bx0 + 1), colLum(bx0 + 2));
            const float l1 = colLum(bx1 - 1), r1 = std::max(colLum(bx1 - 2), colLum(bx1 - 3));
            if (r0 > 0) fx0 += 1.0f - std::min(1.0f, std::max(0.25f, l0 / r0));
            if (r1 > 0) fx1 -= 1.0f - std::min(1.0f, std::max(0.25f, l1 / r1));
        }
        if (xBand && c >= 'a' && c <= 'z') {   // a small capital, as tall as the x-height letters (see xBand)
            fy0 = xTop;
            fy1 = realLower ? xBot : std::max(xBot, fy1);
        }
        const int ox = static_cast<int>(std::lround(fx0 * K)), oy = static_cast<int>(std::lround(fy0 * K));
        const int tw = std::max(1, static_cast<int>(std::lround(fx1 * K)) - ox), th = std::max(1, static_cast<int>(std::lround(fy1 * K)) - oy);
        Img src(g->w, g->h);
        for (size_t i = 0; i < g->cov.size(); ++i) src.p[i].a = g->cov[i];
        const Img fit = Resample(src, tw, th, Kernel::Box);   // area average: 8-bit coverage of a large render
        // coverage in the padded K-scaled cell
        const int pw = cw + 2 * pad * K, ph = H + 2 * pad * K;
        std::vector<float> cov(static_cast<size_t>(pw) * ph, 0.0f);
        for (int y = 0; y < th; ++y)
            for (int x = 0; x < tw; ++x) {
                const int dx = ox + x + pad * K, dy = oy + y + pad * K;
                if (dx >= 0 && dy >= 0 && dx < pw && dy < ph) cov[static_cast<size_t>(dy) * pw + dx] = fit.at(x, y).a;
            }
        // the atlas glyphs are heavier than the face's regular weight: embolden a little
        std::vector<float> a = cov;
        float blurK = blurAmt > 0 ? blurAmt : g_tune.ttfBlur, gainK = gain > 0 ? gain : g_tune.ttfBold;
        if (style && style->lightDots && bx1 - bx0 <= 3 && by1 - by0 <= 3) blurK *= 0.5f, gainK = 1.0f + (gainK - 1.0f) * 0.3f;   // a dot or a tick: no extra weight
        Gauss(a, pw, ph, blurK * K);
        for (float& v : a) v = std::min(1.0f, v * gainK);
        Img pm(pw, ph);
        // capOutline: the strongest alpha of each pixel column of the game's own cell (its outline's soft edge included): a K texel wide step per column, as the
        // game's pixel is
        std::vector<float> colMax(static_cast<size_t>(im.w), 0.0f);
        if (capOutline)
            for (int y = 0; y < im.h; ++y)
                for (int x = 0; x < im.w; ++x) colMax[x] = std::max(colMax[x], im.at(x, y).a);
        auto envAt = [&](int x) {   // x: texel column of the padded patch
            const int col = (x - pad * K) / K;
            return x < pad * K || col >= im.w ? 0.0f : colMax[col];
        };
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
                    float outline = dil[i] * 0.9f * (1 - a[i]);
                    if (capOutline) outline = std::min(outline, envAt(x));
                    Px p = {rc.r * a[i] + 0.04f * outline, rc.g * a[i] + 0.04f * outline, rc.b * a[i] + 0.04f * outline, std::min(1.0f, a[i] + outline)};
                    if (capOutline) {   // beside the game's ink box the glyph's own blur must not be stronger than the game's cell is there either
                        const int col = (x - pad * K) / K;
                        const float cap = envAt(x);
                        if ((x < pad * K + bx0 * K || col >= bx1) && p.a > cap) {
                            const float k = cap / p.a;
                            p = {p.r * k, p.g * k, p.b * k, cap};
                        }
                    }
                    pm.at(x, y) = p;
                }
        } else {
            const int sh = std::max(1, static_cast<int>(std::lround(K * 0.8f)));
            for (int y = 0; y < ph; ++y)
                for (int x = 0; x < pw; ++x) {
                    const size_t i = static_cast<size_t>(y) * pw + x;
                    const Px& rc = rows[std::min(s.cellH - 1, std::max(0, (y - pad * K) / K))];
                    const float sa = (x >= sh && y >= sh) ? a[static_cast<size_t>(y - sh) * pw + x - sh] : 0.0f;
                    pm.at(x, y) = {rc.r * a[i], rc.g * a[i], rc.b * a[i], std::min(1.0f, a[i] + (shadow ? sa * 0.55f * (1 - a[i]) : 0.0f))};
                }
        }
        if (clip) {   // ink outside the cell rectangle (inside the padded patch) is never shown: the quad is one cell
            double inG = 0, allG = 0, inA = 0, allA = 0;
            for (int y = 0; y < ph; ++y)
                for (int x = 0; x < pw; ++x) {
                    const bool in = x >= pad * K && x < pad * K + cw && y >= pad * K && y < pad * K + H;
                    const size_t i = static_cast<size_t>(y) * pw + x;
                    allG += a[i], allA += pm.at(x, y).a;
                    if (in) inG += a[i], inA += pm.at(x, y).a;
                }
            ClipStat st;
            st.c = c;
            st.lostGlyph = allG > 0 ? static_cast<float>((allG - inG) / allG) : 0.0f;
            st.lostAll = allA > 0 ? static_cast<float>((allA - inA) / allA) : 0.0f;
            // the game's own footprint of this cell (columns with any alpha, its outline included) against the columns our alpha >= 0.1 reaches
            int f0 = im.w, f1 = -1, d0 = pw, d1 = -1;
            for (int y = 0; y < im.h; ++y)
                for (int x = 0; x < im.w; ++x)
                    if (im.at(x, y).a > 0.02f) f0 = std::min(f0, x), f1 = std::max(f1, x + 1);
            for (int y = 0; y < ph; ++y)
                for (int x = 0; x < pw; ++x)
                    if (pm.at(x, y).a >= 0.1f) d0 = std::min(d0, x - pad * K), d1 = std::max(d1, x - pad * K + 1);
            if (f1 > f0 && d1 > d0) {
                st.overL = std::max(0.0f, static_cast<float>(f0 * K - d0) / K);
                st.overR = std::max(0.0f, static_cast<float>(d1 - f1 * K) / K);
            }
            clip->push_back(st);
        }
        PutPremul(out, W + 0, s, c, K, pm, pad);
    }
    BleedColour(out, W, s.h * K);
    return cells > 0;
}

}  // namespace widescreen::hudatlas
