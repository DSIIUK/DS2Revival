#pragma once
// The positions of a number slider and the typed-number rules of the Revival page. Pure arithmetic (no engine calls), so tools/test_options_numpos.py
// compiles this header on its own and checks every number row of the generated table.
//
// Why not "every step of the row": a range such as 10..3600 in steps of 1 has 3591 positions. The slider has to stay usable with the mouse (a
// track of about 80 interface units) and with the pad (one D-pad press moves (positions - 1) / 20 positions, at least one: with 37 positions or
// fewer a press is one position), so the page offers a short list of positions and the text box beside the slider takes any other value.
// The old page cut the step to a multiple (98 for 10..3600): the positions were 10, 108, 206 ... and the default 60 was never one of them.
// The list now always holds the minimum, the maximum and the default, and the values in between are round numbers.
#include "settings_table.h"
#include <algorithm>
#include <cfloat>
#include <cmath>
#include <cstdlib>
#include <cstdio>
#include <string>
#include <vector>

namespace options {
namespace numpos {

constexpr int kMaxPositions = 36;   // positions of a slider, not counting the "Default" position of an optional row

// The game sets the x87 unit to 24-bit precision with truncation. Inside it 0.05 * 4 is 0.19999999 and "%.2f" prints 0.19, so the slider of
// "Sharpening" had no position for its default 0.20 (seen in game, not in a normal process). Everything here runs under a guard that puts the
// unit to 53 bits and round-to-nearest for the length of the call and puts the game's setting back.
struct FpuGuard {
#ifdef _M_IX86
    unsigned old = 0;
    FpuGuard() { _controlfp_s(&old, 0, 0); unsigned t; _controlfp_s(&t, _PC_53 | _RC_NEAR, _MCW_PC | _MCW_RC); }
    ~FpuGuard() { unsigned t; _controlfp_s(&t, old, _MCW_PC | _MCW_RC); }
    FpuGuard(const FpuGuard&) = delete;
    FpuGuard& operator=(const FpuGuard&) = delete;
#endif
};

inline double Round(double v, double unit) { return unit > 0 ? std::floor(v / unit + 0.5) * unit : v; }
// Formatted from an integer count of 10^-decimals units, so the text does not depend on the printf rounding or the FPU mode.
inline std::string Format(double v, int decimals) {
    FpuGuard guard;
    long long scale = 1;
    for (int i = 0; i < decimals; ++i) scale *= 10;
    const long long n = static_cast<long long>(std::floor(std::fabs(v) * static_cast<double>(scale) + 0.5));
    char b[64];
    const char* sign = (v < 0 && n != 0) ? "-" : "";
    if (decimals > 0) std::snprintf(b, sizeof(b), "%s%lld.%0*lld", sign, n / scale, decimals, n % scale);
    else std::snprintf(b, sizeof(b), "%s%lld", sign, n);
    return b;
}
inline bool NumberText(const char* text, double* out) {
    FpuGuard guard;
    if (!text || !*text) return false;
    char* end;
    const double v = std::strtod(text, &end);
    if (*end) return false;
    if (out) *out = v;
    return true;
}
// Round numbers around 1: 1, 1.5, 2, 3, 4, 5, 6, 8 times a power of ten.
inline const std::vector<double>& NiceSeries() {
    static const std::vector<double> s = {1, 1.5, 2, 3, 4, 5, 6, 8};
    return s;
}
// A step width of the form 1, 2 or 5 times a power of ten, not below base.
inline double NiceStepAtLeast(double want, double base) {
    double p = std::pow(10.0, std::floor(std::log10(std::max(want, 1e-9))));
    for (double m : {1.0, 2.0, 5.0, 10.0}) if (p * m >= want * (1 - 1e-9)) return std::max(p * m, base);
    return std::max(p * 10, base);
}
inline std::vector<double> Positions(double mn, double mx, double step, double def, bool hasDef) {
    FpuGuard guard;
    std::vector<double> v;
    const double eps = step * 1e-6;
    const int n = static_cast<int>(std::floor((mx - mn) / step + 0.5)) + 1;
    if (n <= kMaxPositions) {
        for (int k = 0; k < n; ++k) v.push_back(std::min(mn + k * step, mx));
    } else {
        const bool wide = mn > 0 ? mx / mn > 60.0 : mx / step > 5000.0;
        v.push_back(mn);
        double unit = step;   // values are rounded to this
        if (wide) {   // 1, 1.5, 2, 3, 4, 5, 6, 8, 10, 15 ... through the whole range
            const double lo = mn > 0 ? mn : std::max(step, mx * 1e-4);
            for (double dec = std::pow(10.0, std::floor(std::log10(lo)) - 1); dec <= mx * 10; dec *= 10)
                for (double m : NiceSeries()) {
                    const double x = Round(m * dec, step);
                    if (x > mn + eps && x < mx - eps && x >= lo - eps) v.push_back(x);
                }
        } else {   // evenly: the smallest round width that keeps the count in bounds; the next round width if that one puts both ends on the grid
            auto make = [&](double w, bool anchored) {
                std::vector<double> t;
                if (anchored) { for (double x = mn + w; x < mx - eps; x += w) t.push_back(Round(x, step)); }
                else {
                    for (double x = std::ceil((mn + eps) / w) * w; x < mx - eps; x += w) t.push_back(Round(x, step));
                    if (!t.empty() && t.front() - mn < w * 0.5 - eps) t.erase(t.begin());   // a position hugging the minimum goes
                    if (!t.empty() && mx - t.back() < w * 0.5 - eps) t.pop_back();         // ... and one hugging the maximum
                }
                return t;
            };
            auto clean = [&](double w) { const double k = (mx - mn) / w; return std::fabs(k - std::floor(k + 0.5)) < 1e-6; };
            double w = NiceStepAtLeast((mx - mn) / (kMaxPositions - 1), step);
            while (static_cast<int>(make(w, clean(w)).size()) + 2 > kMaxPositions) w = NiceStepAtLeast(w * 1.01, step);
            if (!clean(w)) { const double w1 = NiceStepAtLeast(w * 1.01, step); if (w1 <= w * 2.6 && clean(w1)) w = w1; }
            const std::vector<double> t = make(w, clean(w));
            v.insert(v.end(), t.begin(), t.end());
            unit = w;
        }
        v.push_back(mx);
        (void)unit;
    }
    if (hasDef && def >= mn - eps && def <= mx + eps) {
        // the default is always a position; a neighbour closer than a quarter of the local gap gives way (never the minimum or maximum)
        std::vector<double> t;
        double below = mn, above = mx;
        for (double x : v) { if (x < def - eps) below = x; else if (x > def + eps) { above = x; break; } }
        const double gap = above - below;
        for (double x : v)
            if (std::fabs(x - def) > eps && (x == mn || x == mx || std::fabs(x - def) >= gap / 4)) t.push_back(x);
        t.push_back(def);
        v = t;
    }
    std::sort(v.begin(), v.end());
    std::vector<double> u;
    for (double x : v) if (u.empty() || x - u.back() > eps) u.push_back(x);
    return u;
}
inline std::vector<double> Positions(const revivalui_gen::Row& g) {
    double d = 0;
    const bool has = NumberText(g.def, &d);
    return Positions(g.mn, g.mx, g.step, d, has);
}
// Typed text -> the value to keep. Accepts an optional sign, digits and one point; clamps to [mn, mx] and rounds to the row's step.
// false = not a number (the row keeps its value). clamped = the number was outside the range.
inline bool Parse(const revivalui_gen::Row& g, const std::string& raw, std::string& out, bool* clamped) {
    FpuGuard guard;
    std::string t;
    for (char c : raw) if (c != ' ' && c != '\t') t += c;
    if (t.empty()) return false;
    size_t i = (t[0] == '-' || t[0] == '+') ? 1 : 0;
    int digits = 0, points = 0;
    for (size_t k = i; k < t.size(); ++k) {
        if (t[k] >= '0' && t[k] <= '9') ++digits;
        else if (t[k] == '.' && ++points == 1) {}
        else return false;
    }
    if (!digits || t.size() > 24) return false;
    double v = std::strtod(t.c_str(), nullptr);
    const bool out_of_range = v < g.mn || v > g.mx;
    v = std::min(std::max(v, g.mn), g.mx);
    v = std::min(std::max(g.mn + Round(v - g.mn, g.step), g.mn), g.mx);
    if (clamped) *clamped = out_of_range;
    out = Format(v, g.decimals);
    return true;
}

}  // namespace numpos
}  // namespace options
