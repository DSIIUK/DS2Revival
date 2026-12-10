// DS2Fixes: Broken World's "Undead Azunite Archer Hero" is level 30 on Mercenary like its siblings, not level 45.
//
// The data (found 2026-12-09 from a player report, "Klim" on Steam: a level-45 Azunite Archer on the first difficulty): in Broken World's
// xLogic.ds2res (priority 8192, overrides the base Logic.ds2res) the template undead_soldier_ranged_boss_stats of
// world/contentdb/templates/actors/evil/a/undead_ranged.gas has monster_level 45 (Normal / Mercenary), 72 (Veteran), 98 (Elite). Its siblings
// undead_soldier_melee_boss_stats and undead_soldier_magic_boss_stats have 30 / 61 / 87, and Broken World raised the Veteran and Elite level
// of 493 of the 502 DS2 templates while leaving Mercenary alone, so this one is the only big Mercenary change: 45/72/98 is the prison undead's
// 44/71/97 plus one, a slip. Broken World's own map never uses the template; only DS2-campaign regions do (mini-boss pools of the Act 1 riddle
// dungeon and the Act 2 tombs), so it shows only when the DS2 campaign runs on Broken World's data (the Broken World exe).
// docs/roadmap/bug-fixes.md, R35.
//
// How it is fixed: the game's template database for a directory is a binary image (the directory's dir.lqd22 from the tank, or, when that
// is stale or switched off, the directory's .gas text compiled on the spot). One function builds that image for the database
// (Steam v2.3 0x636ac0, __thiscall(database, directory) retn 4, called only from the root loader 0x63659c) and hands back a heap copy
// whose size is the argument of its one allocator wrapper (0x683033). This plugin detours both: the allocator hook notes the size of the
// copy made inside the builder, and when the builder returns for the directory actors/evil/a, the image is searched for the exact stored
// line monster_level = (45 * #is_normal) + (72 * #is_veteran) + (98 * #is_elite) that follows the template's name within 2 KB; only then
// the three numbers are overwritten in place (30 / 61 / 87: the same number of characters, so no offset of the image moves). Any other
// directory, and any text that is not exactly that line in that template (the base game's Logic.ds2res has a different line, so the
// Steam game's own data is untouched by construction), passes through unchanged. No game file is changed; the plugin holds only the two
// short text signatures.
//
// Multiplayer: see R35 in docs/roadmap/bug-fixes.md for the measured content id.
//
// [Fixes] FixAzuniteArcherHero = 1 (default), 0 = off.
#include "../common/plugin.h"
#include <cstring>
#include <string_view>

namespace {

// __thiscall(database, directory) retn 4: written as __fastcall with the unused edx.
using BuildImage_t = void*(__fastcall*)(void* self, void* edx, const char* dir);
using Alloc_t = void*(__cdecl*)(size_t size);
BuildImage_t g_buildImage;
Alloc_t g_alloc;

// push ebp; mov ebp,esp; sub esp,0B4h  (the three whole instructions the detour moves)
constexpr BYTE kBuildPrologue[] = {0x55, 0x8B, 0xEC, 0x81, 0xEC, 0xB4, 0x00, 0x00, 0x00};
// the builder's first bytes up to the tests of the database option word (the empty-string global's address is a wildcard)
constexpr char kBuildPattern[] =
    "55 8B EC 81 EC B4 00 00 00 56 57 89 8D 5C FF FF FF C7 45 F8 ?? ?? ?? ?? 83 65 FC 00 83 65 F4 00 8B 85 5C FF FF FF 8B 40 08 25 80 00 00 00";
// the allocator wrapper: push ebp; mov ebp,esp; push ecx; push [ebp+8]; call <alloc>
constexpr BYTE kAllocPrologue[] = {0x55, 0x8B, 0xEC, 0x51, 0xFF, 0x75, 0x08};
constexpr BYTE kAllocTail[] = {0x59, 0x89, 0x45, 0xFC, 0x8B, 0x45, 0xFC, 0xC9, 0xC3};   // pop ecx; mov [ebp-4],eax; mov eax,[ebp-4]; leave; ret

// The stored line (key and value, NUL-separated and -terminated as the image holds them) and the template it must follow.
constexpr char kBadText[] = "monster_level\0(45 * #is_normal) + (72 * #is_veteran) + (98 * #is_elite)";   // + the literal's own NUL
constexpr char kGoodText[] = "monster_level\0(30 * #is_normal) + (61 * #is_veteran) + (87 * #is_elite)";
constexpr char kTemplateText[] = "undead_soldier_ranged_boss_stats";
constexpr std::string_view kBadLine(kBadText, sizeof(kBadText));
constexpr std::string_view kGoodLine(kGoodText, sizeof(kGoodText));
constexpr std::string_view kTemplate(kTemplateText, sizeof(kTemplateText) - 1);
static_assert(sizeof(kBadText) == sizeof(kGoodText), "the correction must not change the length");
constexpr size_t kTemplateWindow = 2048;

thread_local bool t_inBuild;
thread_local void* t_lastAlloc;
thread_local size_t t_lastSize;

void* __cdecl AllocHook(size_t size) {
    void* p = g_alloc(size);
    if (t_inBuild) {
        t_lastAlloc = p;
        t_lastSize = size;
    }
    return p;
}

// The directory is "...actors/evil/a" with either slash and an optional trailing one.
bool IsEvilADir(const char* dir) {
    if (!dir) return false;
    char low[512];
    size_t n = 0;
    for (; dir[n] && n + 1 < sizeof(low); ++n) {
        char c = dir[n] == '\\' ? '/' : dir[n];
        low[n] = c >= 'A' && c <= 'Z' ? static_cast<char>(c + 32) : c;
    }
    if (dir[n]) return false;
    while (n && low[n - 1] == '/') --n;
    constexpr char kTail[] = "/actors/evil/a";
    constexpr size_t len = sizeof(kTail) - 1;
    return n >= len && std::memcmp(low + n - len, kTail, len) == 0;
}

// True when the image held the line and it was corrected.
bool PatchImage(char* image, size_t size) {
    if (!image || size < 4096 || size > (64u << 20)) return false;
    const std::string_view img(image, size);
    const size_t at = img.find(kBadLine);
    if (at == std::string_view::npos || img.find(kBadLine, at + 1) != std::string_view::npos) return false;
    const size_t from = at > kTemplateWindow ? at - kTemplateWindow : 0;
    if (img.substr(from, at - from).find(kTemplate) == std::string_view::npos) return false;
    std::memcpy(image + at, kGoodLine.data(), kGoodLine.size());
    return true;
}

void* __fastcall BuildImageHook(void* self, void* edx, const char* dir) {
    const bool outer = !t_inBuild;
    if (outer) {
        t_inBuild = true;
        t_lastAlloc = nullptr;
        t_lastSize = 0;
    }
    void* image = g_buildImage(self, edx, dir);
    if (outer) {
        t_inBuild = false;
        if (image && image == t_lastAlloc && IsEvilADir(dir) && PatchImage(static_cast<char*>(image), t_lastSize))
            ds2::log().Write("fixes: '%s' Undead Azunite Archer Hero (undead_soldier_ranged_boss_stats) monster_level 45/72/98 -> 30/61/87 "
                             "(as the soldier and mage heroes)", dir);
    }
    return image;
}

// The allocator wrapper the builder calls: the target of the builder's first call whose target has the wrapper's shape; all such calls
// must go to the same function.
DWORD FindAllocator(DWORD build) {
    DWORD found = 0;
    const BYTE* code = reinterpret_cast<const BYTE*>(build);
    for (size_t i = 0; i + 5 <= 0x400; ++i) {
        if (code[i] != 0xE8) continue;
        const DWORD target = build + static_cast<DWORD>(i) + 5 + *reinterpret_cast<const LONG*>(code + i + 1);
        if (IsBadReadPtr(reinterpret_cast<const void*>(target), 32)) continue;
        const BYTE* t = reinterpret_cast<const BYTE*>(target);
        if (std::memcmp(t, kAllocPrologue, sizeof(kAllocPrologue)) != 0 || t[7] != 0xE8) continue;
        if (std::memcmp(t + 12, kAllocTail, sizeof(kAllocTail)) != 0) continue;
        if (found && found != target) return 0;
        found = target;
    }
    return found;
}

}  // namespace

void InstallAzuniteArcherHero(const ds2::Ini& ini) {
    if (!ini.Bool("Fixes", "FixAzuniteArcherHero", true)) return;
    const DWORD build = ds2::FindUnique(kBuildPattern);
    const DWORD alloc = build ? FindAllocator(build) : 0;
    if (!build || !alloc) {
        ds2::log().Write("SKIP FixAzuniteArcherHero: the template image builder was not found (different exe build?)");
        return;
    }
    g_alloc = static_cast<Alloc_t>(ds2::Detour(alloc, kAllocPrologue, sizeof(kAllocPrologue), reinterpret_cast<void*>(AllocHook),
                                               "FixAzuniteArcherHero (image allocation)"));
    if (!g_alloc) return;
    g_buildImage = static_cast<BuildImage_t>(ds2::Detour(build, kBuildPrologue, sizeof(kBuildPrologue), reinterpret_cast<void*>(BuildImageHook),
                                                          "FixAzuniteArcherHero (template image builder)"));
    if (g_buildImage) ds2::log().Detail("FixAzuniteArcherHero: image builder %08lX, allocator %08lX", build, alloc);
    // (when the second detour fails the allocator hook stays: it only records sizes while t_inBuild, which nothing sets)
}
