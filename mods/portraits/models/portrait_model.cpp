// Offscreen portraits from a companion's custom head and base suit, or a
// pet's whole model. Use the authored bind pose, independent of world lighting,
// mouse input, combat animation, party order and the live actor's equipment.
#include "portrait_model.h"
#include <algorithm>
#include <cmath>
#include <cstring>
#include <vector>

namespace portrait {
namespace {
struct Camera {
    float y, z, span, yaw, pitch;   // the point in the middle, the width shown, degrees
    float x = 0, roll = 0;          // picture offset to the right (same units as y), clockwise tilt in degrees
};
struct Subject {
    const char *icon, *mesh, *skin, *suit, *cloth;
    Camera camera, cameraBW;   // Broken World has its own pictures of seven companions and shows another part of every icon
    bool expansion;
};
// Paths relative to art/{meshes,bitmaps}/characters. The keys come from
// the party templates' portrait_icon, custom_head and aspect texture slots.
// Use the expansion's separate pack mule even though its icon is shared.
// The cameras are fitted to the game's own 64x64 icons (angle, size and place):
// see "Cameras" in the portrait skill's references/models.md.
// clang-format off
constexpr Subject subjects[] = {
    {"i_ic_c_amren", "good_a_heroes/armor_2/helmets/elf_male/m_c_gah_amr_hlmt_em_amren", "good_a_heroes/elf_male/b_c_gah_em_skin_amren", "male/m_c_gah_amr_suit_ma_a1", "male/type1/b_c_gah_amr_suit_ma_a1_012_12", {1.688f, 0.030f, 0.253f, 5.0f, -8.0f, -0.001f, 0.0f}, {1.675f, 0.030f, 0.268f, 5.0f, -8.0f, -0.002f, 0.0f}, false},
    {"i_ic_c_deru", "good_a_heroes/armor_2/helmets/dryad/m_c_gah_amr_hlmt_dd_deru", "good_a_heroes/dryad/b_c_gah_dd_head_deru_01_31", "female/m_c_gah_amr_suit_fa_a1", "female/type1/b_c_gah_amr_suit_fa_a1_012_31", {1.597f, 0.020f, 0.277f, 10.0f, 4.0f, 0.004f, 0.0f}, {1.580f, 0.020f, 0.298f, 10.0f, 4.0f, 0.004f, 0.0f}, false},
    {"m_i_p-e-drevin", "good_a_heroes/armor_2/helmets/elf_male/m_c_gah_amr_hlmt_em_head-03", "good_a_heroes/elf_male/b_c_gah_em_skin_03_12_npc", "male/m_c_gah_amr_suit_ma_a1", "male/type1/b_c_gah_amr_suit_ma_a1_012_12", {1.717f, -0.040f, 0.293f, 18.0f, 9.0f, 0.000f, 3.0f}, {1.700f, -0.040f, 0.318f, 18.0f, 9.0f, 0.000f, 3.0f}, false},
    {"m_i_p-e-finala02", "good_a_heroes/armor_2/helmets/elf_female/m_c_gah_amr_hlmt_ef_finala", "good_a_heroes/elf_female/b_c_gah_ef_skin_finala", "female/m_c_gah_amr_suit_fa_a1", "female/type1/b_c_gah_amr_suit_fa_a1_012_12", {1.617f, 0.040f, 0.223f, 2.0f, 9.0f, -0.021f, 1.0f}, {1.612f, 0.040f, 0.226f, 2.0f, 9.0f, -0.014f, 1.0f}, false},
    {"i_ic_c_lothar", "good_a_heroes/armor_2/helmets/half_giant/m_c_gah_amr_hlmt_hg_lothar", "good_a_heroes/half_giant/b_c_gah_hg_skin_lothar", "half-giant/m_c_gah_amr_suit_hg_a1", "half-giant/type1/b_c_gah_amr_suit_hg_a1_012_23", {1.681f, 0.030f, 0.255f, 11.5f, -1.0f, -0.002f, 0.0f}, {1.667f, 0.030f, 0.274f, 11.5f, -1.0f, -0.001f, 0.0f}, false},
    {"i_ic_c_eva", "good_a_heroes/armor_2/helmets/human_female/m_c_gah_amr_hlmt_hf_evangeline", "good_a_heroes/human_female/b_c_gah_hf_skin_evangeline", "female/m_c_gah_amr_suit_fa_a1", "female/type1/b_c_gah_amr_suit_fa_a1_012_01", {1.580f, 0.020f, 0.232f, 10.0f, -1.0f, -0.024f, 4.0f}, {1.565f, 0.020f, 0.249f, 10.0f, -1.0f, -0.024f, 4.0f}, false},
    {"i_ic_c_sartan", "good_a_heroes/armor_2/helmets/half_giant/m_c_gah_amr_hlmt_hg_sartan", "good_a_heroes/half_giant/b_c_gah_hg_skin_sartan", "half-giant/m_c_gah_amr_suit_hg_a1", "half-giant/type1/b_c_gah_amr_suit_hg_a1_012_23", {1.692f, 0.020f, 0.236f, 11.0f, -4.0f, 0.007f, 0.0f}, {1.676f, 0.020f, 0.256f, 11.0f, -4.0f, 0.011f, 0.0f}, false},
    {"i_ic_c_taar", "good_a_heroes/armor_2/helmets/dryad/m_c_gah_amr_hlmt_dd_taar", "good_a_heroes/dryad/b_c_gah_dd_head_taar", "female/m_c_gah_amr_suit_fa_a1", "female/type1/b_c_gah_amr_suit_fa_a1_012_33", {1.603f, 0.020f, 0.222f, -12.0f, 1.0f, -0.006f, -5.0f}, {1.598f, 0.020f, 0.225f, -12.0f, 1.0f, 0.002f, -5.0f}, false},
    {"i_ic_c_vix", "good_a_heroes/armor_2/helmets/human_male/m_c_gah_amr_hlmt_hm_head_vix", "good_a_heroes/human_male/b_c_gah_hm_skin_vix", "male/m_c_gah_amr_suit_ma_a1", "male/type1/b_c_gah_amr_suit_ma_a1_012_01", {1.690f, 0.010f, 0.243f, 3.0f, -10.0f, -0.001f, 0.0f}, {1.673f, 0.010f, 0.260f, 3.0f, -10.0f, -0.001f, 0.0f}, false},
    {"m_i_edm-054", "evil_d_monsters/054/m_c_edm_054_pos_1", "evil_d_monsters/b_c_edm_054_02", nullptr, nullptr, {0.822f, 0.060f, 0.122f, -2.0f, 21.0f, -0.006f, 0.0f}, {0.819f, 0.060f, 0.124f, -2.0f, 21.0f, -0.002f, 0.0f}, false},
    {"m_i_edm-p-014", "evil_d_monsters/014/m_c_edm_014_pos_1", "evil_d_monsters/b_c_edm_014-02", nullptr, nullptr, {0.991f, 0.716f, 0.353f, 43.0f, 4.0f, -0.036f, 1.0f}, {0.983f, 0.716f, 0.357f, 43.0f, 4.0f, -0.024f, 1.0f}, false},
    {"m_i_edm-p-060", "evil_d_monsters/060/m_c_edm_060_pos_1", "evil_d_monsters/b_c_edm_060", nullptr, nullptr, {1.188f, 0.071f, 0.182f, 54.0f, -16.0f, -0.029f, -1.0f}, {1.184f, 0.071f, 0.184f, 54.0f, -16.0f, -0.023f, -1.0f}, false},
    {"m_i_edm-p-062", "evil_d_monsters/062/m_c_edm_062_pos_1", "evil_d_monsters/b_c_edm_62", nullptr, nullptr, {2.521f, 0.090f, 0.479f, 48.0f, -7.0f, 0.029f, 0.0f}, {2.510f, 0.090f, 0.484f, 48.0f, -7.0f, 0.046f, 0.0f}, false},
    {"m_i_edm-p-054", "evil_d_monsters/054/m_c_edm_054_pos_1", "evil_d_monsters/b_c_edm_054", nullptr, nullptr, {0.840f, 0.074f, 0.140f, 31.0f, 7.0f, 0.005f, 1.0f}, {0.837f, 0.074f, 0.142f, 31.0f, 7.0f, 0.010f, 1.0f}, false},
    {"m_i_edm-p-004", "evil_d_monsters/004/m_c_edm_004_pos_1", "evil_d_monsters/b_c_edm_004-02", nullptr, nullptr, {0.922f, 0.570f, 0.581f, 52.0f, 12.0f, 0.070f, 0.0f}, {0.909f, 0.570f, 0.587f, 52.0f, 12.0f, 0.090f, 0.0f}, false},
    {"m_i_edm-p-038", "evil_d_monsters/038/m_c_edm_038_pos_1", "evil_d_monsters/b_c_edm_038-02", nullptr, nullptr, {1.047f, 0.322f, 0.312f, 37.0f, -13.0f, -0.038f, 1.0f}, {1.040f, 0.322f, 0.315f, 37.0f, -13.0f, -0.027f, 1.0f}, false},
    {"m_i_edm-p-na-pm", "neutral_ambients/pack_mule/m_c_na_pm_pos_1", "neutral_ambients/b_c_na_pm_skin_02", nullptr, nullptr, {1.138f, 1.170f, 0.520f, 31.0f, -8.0f, -0.015f, -2.0f}, {1.126f, 1.170f, 0.526f, 31.0f, -8.0f, 0.002f, -2.0f}, false},
    {"m_i_edm-p-064", "evil_d_monsters/064/m_c_edm_064_pos_1", "evil_d_monsters/b_c_edm_64", nullptr, nullptr, {2.227f, 1.265f, 1.170f, 48.0f, -1.0f, 0.020f, -1.0f}, {2.201f, 1.265f, 1.183f, 48.0f, -1.0f, 0.060f, -1.0f}, false},
    {"m_i_edm-p-012", "evil_d_monsters/012/m_c_edm_012_pos_1", "evil_d_monsters/b_c_edm_012-02", nullptr, nullptr, {0.507f, 0.366f, 0.342f, 38.0f, 10.0f, -0.110f, 1.0f}, {0.500f, 0.366f, 0.346f, 38.0f, 10.0f, -0.099f, 1.0f}, false},
    {"i_ic_c_yoren", "good_a_heroes/armor_2/helmets/dwarf_male/m_c_gah_amr_hlmt_dm_yoren", "good_a_heroes/dwarf_male/b_c_gah_dm_skin_yoren", "dwarf_male/m_c_gah_amr_suit_dm_a4", "dwarf_male/type4/b_c_gah_amr_suit_dm_a4_016_41", {}, {1.663f, 0.030f, 0.450f, 42.0f, -3.0f, -0.010f, 1.0f}, true},
    {"i_ic_c_ressa", "good_a_heroes/armor_2/helmets/elf_female/m_c_gah_amr_hlmt_ef_ressa", "good_a_heroes/elf_female/b_c_gah_ef_skin_ressa", "female/m_c_gah_amr_suit_fa_a1", "female/type1/b_c_gah_amr_suit_fa_a1_012_13", {}, {1.564f, 0.010f, 0.306f, -5.0f, -6.0f, -0.012f, 3.0f}, true},
    {"i_ic_c_celebhel", "good_a_heroes/armor_2/helmets/elf_male/m_c_gah_amr_hlmt_em_head-01", "good_a_heroes/elf_male/b_c_gah_em_npc-003", "male/m_c_gah_amr_suit_ma_a1", "male/type1/b_c_gah_amr_suit_ma_a1_012_11", {}, {1.659f, 0.000f, 0.356f, -4.0f, -1.0f, 0.010f, -2.0f}, true},
    {"m_i_na_kohl", "evil_a_monsters/007/m_c_eam_007_pos_1", "neutral_ambients/b_c_na_kohl_pet", nullptr, nullptr, {}, {2.020f, 1.386f, 1.341f, 34.0f, 2.0f, 0.105f, 3.0f}, true},
    {"m_i_edm-p-na-pm", "neutral_ambients/packmule2/m_c_na_pm2_pos_1", "neutral_ambients/b_c_na_pm02_skin_01", nullptr, nullptr, {}, {1.137f, 1.070f, 0.635f, 31.0f, -8.0f, 0.071f, -2.0f}, true},
    {"m_i_na_pr", "neutral_ambients/packram/m_c_na_pr_pos_1", "neutral_ambients/b_c_na_pkrm01", nullptr, nullptr, {}, {1.477f, 1.085f, 1.288f, 32.0f, 9.0f, 0.308f, -3.0f}, true},
};
// clang-format on

struct Invalid {};
void Require(bool ok) {
    if (!ok) throw Invalid{};
}

struct Reader {
    const char* p;
    size_t left;
    const char* Take(size_t n) {
        Require(n <= left);
        const char* start = p;
        p += n;
        left -= n;
        return start;
    }
    uint32_t Word() {
        uint32_t n;
        std::memcpy(&n, Take(4), 4);
        return n;
    }
    uint32_t Count(uint32_t limit = 65536) {
        uint32_t n = Word();
        Require(n <= limit);
        return n;
    }
    void Tag(const char* s) {
        Require(std::memcmp(Take(4), s, 4) == 0);
        Word();
    }
    float Float() {
        float v;
        std::memcpy(&v, Take(4), 4);
        Require(std::abs(v) < 1000);
        return v;
    }
};

struct RGB {
    float r, g, b, a;
    RGB operator+(RGB t) const { return {r + t.r, g + t.g, b + t.b, a + t.a}; }
    RGB operator*(float k) const { return {r * k, g * k, b * k, a * k}; }
};
RGB Endpoint(unsigned n) { return {float(n >> 11) * 255 / 31, float(n >> 5 & 63) * 255 / 63, float(n & 31) * 255 / 31, 255}; }
struct Texture {
    int w = 0, h = 0;
    std::vector<uint32_t> pixels;
    void Load(const Read& read, const std::string& name, bool opaque = false) {
        std::string data;
        Require(read("art/bitmaps/characters/" + name + ".dds", data));
        Reader r{data.data(), data.size()};
        Require(!memcmp(r.Take(4), "DDS ", 4) && r.Word() == 124);
        r.Take(4);
        h = r.Count(2048);
        w = r.Count(2048);
        Require(w >= 4 && h >= 4 && !(w & (w - 1)) && !(h & (h - 1)));
        r.Take(56);
        Require(r.Word() == 32 && (r.Word() & 4));  // DDS_PIXELFORMAT with a FourCC
        Require(!memcmp(r.Take(4), "DXT5", 4));
        r.Take(40);
        Require(r.left >= size_t(w * h));
        pixels.resize(w * h);
        for (int y = 0; y < h; y += 4)
            for (int x = 0; x < w; x += 4) {
                const auto* b = reinterpret_cast<const uint8_t*>(r.Take(16));
                int a[8] = {b[0], b[1], 0, 0, 0, 0, 0, 255};
                int n = a[0] > a[1] ? 7 : 5;
                for (int i = 1; i < n; i++)
                    a[i + 1] = ((n - i) * a[0] + i * a[1] + n / 2) / n;
                RGB c[4] = {Endpoint(b[8] + 256 * b[9]), Endpoint(b[10] + 256 * b[11])};
                c[2] = (c[0] * 2 + c[1]) * (1.f / 3);
                c[3] = (c[1] * 2 + c[0]) * (1.f / 3);
                for (int j = 0; j < 4; j++)
                    for (int i = 0; i < 4; i++) {
                        int bit = 3 * (4 * j + i);
                        unsigned ids = b[2 + bit / 8] + 256 * b[3 + bit / 8];
                        unsigned alpha = opaque ? 255 : a[(ids >> (bit % 8)) & 7];
                        auto col = c[(b[12 + j] >> (i * 2)) & 3];
                        pixels[(y + j) * w + x + i] =
                            alpha << 24 | unsigned(col.r + .5f) << 16 | unsigned(col.g + .5f) << 8 | unsigned(col.b + .5f);
                    }
            }
    }
    RGB Texel(int x, int y) const {
        unsigned p = pixels[(y & (h - 1)) * w + (x & (w - 1))];
        return {float((p >> 16) & 255), float((p >> 8) & 255), float(p & 255), float(p >> 24)};
    }
    RGB Sample(float u, float v) const {
        u = u * w - .5f;
        v = v * h - .5f;
        int x = int(std::floor(u)), y = int(std::floor(v));
        float a = u - x, b = v - y;
        return (Texel(x, y) * (1 - a) + Texel(x + 1, y) * a) * (1 - b) + (Texel(x, y + 1) * (1 - a) + Texel(x + 1, y + 1) * a) * b;
    }
};

struct V {
    float x, y, z;
    float Dot(V v) const { return x * v.x + y * v.y + z * v.z; }
};
V Point(Reader& r) { return {r.Float(), r.Float(), r.Float()}; }
struct Vertex {
    V p, n;
    float u, v, light;
};
constexpr int side = 512;
struct Target {
    struct Pixel {
        float depth = -1e6f;
        uint32_t colour = 0;
    };
    std::vector<Pixel> pixels = std::vector<Pixel>(side * side);
    std::vector<V> neck;
    Camera cam;
    V right, up, eye;
    int budget = 32000000;
    bool shoulders = false;   // the suit is being drawn
    explicit Target(Camera c) : cam(c) {
        const float theta = c.yaw * .017453293f, phi = c.pitch * .017453293f;
        float s = std::sin(theta), t = std::cos(theta), a = std::sin(phi), b = std::cos(phi);
        right = {t, 0, s};
        up = {a * s, b, -a * t};
        eye = {-s * b, a, t * b};
        const float g = c.roll * .017453293f, cg = std::cos(g), sg = std::sin(g);
        const V r0 = right, u0 = up;
        right = {r0.x * cg + u0.x * sg, r0.y * cg + u0.y * sg, r0.z * cg + u0.z * sg};
        up = {u0.x * cg - r0.x * sg, u0.y * cg - r0.y * sg, u0.z * cg - r0.z * sg};
    }
    void Project(Vertex& v) const {
        V p = {v.p.x, v.p.y - cam.y, v.p.z - cam.z};
        v.p = {side * (.5f + (right.Dot(p) + cam.x) / cam.span) - .5f, side * (.5f - up.Dot(p) / cam.span) - .5f, eye.Dot(p)};
        float nx = right.Dot(v.n), ny = up.Dot(v.n), nz = eye.Dot(v.n);
        float key = std::max(0.f, -.36f * nx + .54f * ny + .76f * nz);
        float rim = std::max(0.f, .75f * nx + .47f * ny - .46f * nz);
        v.light = std::clamp(.59f + .66f * key + .29f * rim + .08f * ny, .47f, 1.36f);
    }
    void Draw(const Vertex& a, const Vertex& b, const Vertex& c, const Texture& tex) {
        V p = a.p, q = b.p, r = c.p;
        float det = (q.x - p.x) * (r.y - p.y) - (q.y - p.y) * (r.x - p.x);
        if (std::abs(det) < .001f) return;
        int x0 = std::max(0, int(std::ceil(std::min({p.x, q.x, r.x})))),
            x1 = std::min(side - 1, int(std::floor(std::max({p.x, q.x, r.x}))));
        int y0 = std::max(0, int(std::ceil(std::min({p.y, q.y, r.y})))),
            y1 = std::min(side - 1, int(std::floor(std::max({p.y, q.y, r.y}))));
        if (x1 < x0 || y1 < y0) return;
        budget -= (x1 - x0 + 1) * (y1 - y0 + 1);
        Require(budget >= 0);
        float bx = (r.y - p.y) / det, by = (p.x - r.x) / det, cx = (p.y - q.y) / det, cy = (q.x - p.x) / det;
        for (int y = y0; y <= y1; y++)
            for (int x = x0; x <= x1; x++) {
                float u = (x - p.x) * bx + (y - p.y) * by, v = (x - p.x) * cx + (y - p.y) * cy, w = 1 - u - v;
                if (std::min({w, u, v}) < -.00001f) continue;
                auto& dst = pixels[y * side + x];
                float z = p.z * w + q.z * u + r.z * v;
                if (z <= dst.depth) continue;
                RGB t = tex.Sample(a.u * w + b.u * u + c.u * v, a.v * w + b.v * u + c.v * v);
                if (t.a < 96) continue;
                // Gentle falloff across the shoulders keeps the face prominent. Never on a face or a pet.
                float tY = shoulders ? std::max(0.f, (y - 332.f) / 180.f) : 0.f;
                float light = (a.light * w + b.light * u + c.light * v) * (1.f - .42f * tY * tY);
                auto channel = [light](float f) { return unsigned(std::min(255.f, f * light + .5f)); };
                dst = {z, 0xff000000u | channel(t.r) << 16 | channel(t.g) << 8 | channel(t.b)};
            }
    }
    bool Resolve(uint32_t* out) const {
        int filled = 0;
        for (int y = 0; y < 256; y++)
            for (int x = 0; x < 256; x++) {
                const Pixel* p = &pixels[2 * y * side + 2 * x];
                unsigned r = 0, g = 0, b = 0, n = 0;
                for (int i : {0, 1, side, side + 1})
                    if (unsigned col = p[i].colour) {
                        ++n;
                        r += (col >> 16) & 255;
                        g += (col >> 8) & 255;
                        b += col & 255;
                    }
                out[y * 256 + x] = n ? ((255 * n + 2) / 4) << 24 | ((r + n / 2) / n) << 16 | ((g + n / 2) / n) << 8 | (b + n / 2) / n : 0;
                if (n && r + g + b > 30 && x > 64 && x < 192 && y > 64 && y < 192) ++filled;
            }
        return filled > 1500;
    }
};

// Version 5.x ASP bind geometry. BVMP assigns the actual BVTX positions
// to split WCRN corners. Triangle indices are local to each BSMM span.
void Mesh(const Read& read, const std::string& name, Target& frame, const Texture& skin, const Texture* hair = nullptr, bool torso = false) {
    std::string data;
    Require(read("art/meshes/characters/" + name + ".asp", data));
    Reader r{data.data(), data.size()};
    Require(!memcmp(r.Take(4), "BMSH", 4) && (r.Word() & 255) == 5);
    unsigned names = r.Count(1 << 20), bones = r.Count(512);
    r.Word();
    r.Word();
    unsigned subs = r.Count(32);
    Require(subs > 0);
    r.Word();
    r.Take(names);
    r.Tag("BONH");
    r.Take(12 * bones);
    for (unsigned sub = 0; sub < subs; ++sub) {
        r.Tag("BSUB");
        r.Word();
        r.Word();
        unsigned nv = r.Count(), nc = r.Count(), nf = r.Count();
        // Yoren's head includes two unused submeshes after the face and hair.
        Require((nv && nc && nf) || (sub && !nf));
        r.Tag("BSMM");
        struct Material {
            unsigned slot, faces, start, count;
        };
        std::vector<Material> mats(r.Count(32));
        for (auto& m : mats) {
            m.slot = r.Word();
            m.faces = r.Count(nf);
        }
        r.Tag("BVTX");
        Require(r.Word() == nv);
        std::vector<V> positions(nv);
        for (V& p : positions)
            p = Point(r);

        if (r.left >= 4 && !memcmp(r.p, "BCRN", 4)) {
            r.Tag("BCRN");
            r.Take(32 * r.Count());
        }
        r.Tag("WCRN");
        Require(r.Word() == nc);
        std::vector<Vertex> vertices(nc);
        for (auto& v : vertices) {
            v.p = Point(r);
            r.Take(20);
            v.n = Point(r);
            r.Word();
            v.u = r.Float();
            v.v = r.Float();
        }
        r.Tag("BVMP");
        Reader vertexMap = r;
        for (unsigned i = 0; i < nv; ++i)
            r.Take(4 * r.Count(nc));
        r.Tag("BTRI");
        Require(r.Word() == nf);
        for (auto& m : mats) {
            m.start = r.Count(nc);
            m.count = r.Count(nc - m.start);
        }
        Reader indices = r;
        r.Take(12 * nf);
        r.Tag("BVWL");
        for (unsigned i = 0; i < bones; i++)
            r.Take(8 * r.Count());
        r.Tag("STCH");
        bool joined = false;
        for (unsigned j = r.Count(); j; --j) {
            bool neck = !memcmp(r.Take(4), "NECK", 4);
            unsigned n = r.Count(nv);
            if (!neck) {
                r.Take(4 * n);
                continue;
            }
            // Bind origins differ between e.g. Yoren's custom head and suit.
            // Translate the suit by the mean separation, then join the seam.
            std::vector<unsigned> ids(n);
            for (auto& i : ids) {
                i = r.Word();
                Require(i < nv);
            }
            if (!torso) {
                for (unsigned i : ids)
                    frame.neck.push_back(positions[i]);
                continue;
            }
            Require(!joined && n && n == frame.neck.size());
            joined = true;
            V delta{};
            for (unsigned i = 0; i < n; i++) {
                V a = frame.neck[i], b = positions[ids[i]];
                delta.x += a.x - b.x;
                delta.y += a.y - b.y;
                delta.z += a.z - b.z;
            }
            for (auto& p : positions) {
                p.x += delta.x / n;
                p.y += delta.y / n;
                p.z += delta.z / n;
            }
            for (unsigned i = 0; i < n; i++)
                positions[ids[i]] = frame.neck[i];
        }
        Require(!torso || joined);
        frame.shoulders = torso;
        for (V p : positions)
            for (unsigned j = vertexMap.Count(nc); j; --j) {
                unsigned i = vertexMap.Word();
                Require(i < nc);
                vertices[i].p = p;
            }
        for (auto& v : vertices)
            frame.Project(v);
        for (auto& m : mats) {
            Require(m.faces <= nf);
            nf -= m.faces;
            const Texture& tex = (hair && m.slot == 1) ? *hair : skin;
            auto next = [&]() -> const Vertex& {
                unsigned i = indices.Word();
                Require(i < m.count);
                return vertices[m.start + i];
            };
            for (unsigned j = 0; j < m.faces; j++) {
                const Vertex& a = next();
                const Vertex& b = next();
                const Vertex& c = next();
                frame.Draw(a, b, c, tex);
            }
        }
        Require(nf == 0);
        // The suit's later submeshes include a stock head. Use just its
        // shoulders so the companion keeps their own head and hair.
        if (torso) return;
    }
}
} // namespace

bool Render(const char* icon, bool expansion, const Read& read, uint32_t* out) {
    if (!icon || !read || !out) return false;
    try {
        const Subject* match = nullptr;
        for (const Subject& s : subjects)
            if ((expansion || !s.expansion) && !std::strcmp(icon, s.icon)) match = &s;
        if (!match) return false;
        const Subject& s = *match;
        Target target(expansion ? s.cameraBW : s.camera);
        Texture skin, hair;
        const bool dwarf = !std::strcmp(icon, "i_ic_c_yoren");
        if (dwarf) hair.Load(read, "good_a_heroes/dwarf_male/b_c_gah_dm_hair_yoren");
        bool reflective = !std::strcmp(icon, "m_i_edm-p-062") || !std::strcmp(icon, "m_i_edm-p-004");
        skin.Load(read, s.skin, reflective);
        Mesh(read, s.mesh, target, skin, dwarf ? &hair : nullptr);
        if (s.suit) {
            constexpr const char* suits = "good_a_heroes/armor_2/suits/";
            std::string cloth = std::string(suits) + s.cloth;
            if (expansion && (!strcmp(icon, "i_ic_c_amren") || !strcmp(icon, "m_i_p-e-drevin"))) cloth.back() = '1';
            Texture shirt;
            shirt.Load(read, cloth, true);
            Mesh(read, std::string(suits) + s.suit, target, shirt, nullptr, true);
        }
        return target.Resolve(out);
    } catch (...) {
        return false;
    }
}
} // namespace portrait
