// Clearer water and ice ([Graphics] FinerWater=1024, 0 = the game's own), DS2Graphics.
//
// What lies under water is drawn into a picture of its own first, 512x256 pixels, and the surface (world/global/effects/shaders/water.fx, for Broken
// World the expansion's own) shows that picture, bent by the waves, across the whole screen: at 3440 pixels wide one of its pixels covers seven.
// ice.fx does the same with 512x512. The engine takes the size from the effect's text when it loads it. This writes a larger size into that text in
// memory. The surface reads the picture by its share of the screen, not by pixels, so waves, colours and strength stay the same.
// 1024 is the default: the bottom gets its structure back and the surface keeps its calm look; 2048 shows every fold of the waves.
// Nothing is written to disk, nothing of GPG's shader is stored here. Only your own screen changes.
#include "../common/patch.h"
#include "../shaders/effecttext.h"
#include <cstdlib>
#include <regex>
#include <string>
#include <string_view>

namespace {

constexpr int kStockWidth = 512;
int g_width = 1024;

// The text with a larger picture in its refraction texture; empty: not one of the two effects, or not as the game ships it.
std::string PatchRefraction(const char* source, unsigned length) {
    if (!g_width || std::string_view(source, length).find("tRefraction") == std::string_view::npos) return {};
    static const std::regex block(R"((texture\s+tRefraction\s*<[^>]*?\bint\s+width\s*=\s*)(\d+)(\s*;[^>]*?\bint\s+height\s*=\s*)(\d+)(\s*;))");
    const std::string src(source, length);
    std::smatch m;
    if (!std::regex_search(src, m, block)) return {};
    const int width = std::atoi(m[2].str().c_str()), height = std::atoi(m[4].str().c_str());
    if (width != kStockWidth || height <= 0 || height > width) {
        ds2::log().Write("water: the picture under the surface is %dx%d, not the game's size: left alone", width, height);
        return {};
    }
    const int newHeight = height * g_width / width;
    ds2::log().Write("water: %s: the picture under the surface is %dx%d instead of %dx%d", src.find("underwater") != std::string::npos ? "water" : "ice", g_width, newHeight,
                     width, height);
    return m.prefix().str() + m[1].str() + std::to_string(g_width) + m[3].str() + std::to_string(newHeight) + m[5].str() + m.suffix().str();
}

void SetWidth(int width) {
    g_width = width;
    if (width && width != 1024 && width != 2048) {
        ds2::log().Write("SKIP water: FinerWater=%d is not 1024 or 2048 (0 = off)", width);
        g_width = 0;
    }
}

}  // namespace

namespace gfx::water {

void Install(const ds2::Ini& ini) {
    SetWidth(ini.Int("Graphics", "FinerWater", 1024, "Display"));
    if (g_width) gfx::effecttext::Add(PatchRefraction);
}

// Read each time the game loads its effects, like FinerGlow.
int ApplyLive(const char* key, const char* value) {
    if (_stricmp(key, "FinerWater") != 0) return 0;
    SetWidth(std::atoi(value));
    return !g_width || gfx::effecttext::Add(PatchRefraction) ? 1 : -1;
}

}  // namespace gfx::water
