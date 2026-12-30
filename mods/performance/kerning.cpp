#include "../common/plugin.h"

#include <cstring>
#include <memory>
#include <vector>

// --- [Fixes] BatchText: the distance between two letters, from a table ----------------------------------------------------------
// The sheet fonts of the game have a list of letter pairs that stand closer together or further apart. RapiFont::GetKern (Steam 0x524a30) is asked for every
// letter that is measured or printed, and looks the pair up in a tree of trees: 0.8 to 1.2% of the main thread in the town of act 3, where names and numbers
// are on screen (docs/analysis/fps-profiling.md). Here the game's own function is asked once for all 256 followers of a letter, and its answers are kept.
// The pairs are read when a font is made (RapiFont::LoadKerning, 0x529550, their only writer): then every table is dropped. A font of Windows' has no pairs and does not
// come through there, so the size of the font's tree, its root and its answer for all other pairs are compared as well: a new font in the place of an old one never gets
// the old one's distances. One thread uses the tables, the first that asks; any other gets the game's function.
// Broken World's compiler put the function into its callers; there it takes 0.2 to 0.4%, and it is left alone.

namespace {

using GetKern_t = int(__fastcall*)(void* font, void* edx, DWORD first, DWORD second);
using LoadKerning_t = void(__fastcall*)(void* font, void* edx, const void* address);
GetKern_t g_kern;
LoadKerning_t g_load;

struct Pairs {   // RapiFont +0xc48: the tree's root, the number of first letters, the answer for a pair that is not in it
    DWORD root, letters, other;
    bool operator!=(const Pairs& p) const { return root != p.root || letters != p.letters || other != p.other; }
};
struct Font {
    void* font = nullptr;
    Pairs pairs{};
    std::unique_ptr<int[]> row[256];   // by the first letter; made when it is first asked for
};
std::vector<std::unique_ptr<Font>> g_fonts;
Font* g_last = nullptr;
volatile DWORD g_owner = 0;    // the thread that uses the tables
volatile LONG g_stale = 0;     // a font was made: drop them
bool g_check = false;          // tests (DS2_KERN_CHECK): ask the game's function every time, and compare
unsigned g_asked = 0, g_wrong = 0;

DWORD Tid() { return __readfsdword(0x24); }
const Pairs* PairsOf(const void* font) { return reinterpret_cast<const Pairs*>(static_cast<const BYTE*>(font) + 0xc48); }

__declspec(noinline) Font* Find(void* font) {
    for (auto& f : g_fonts)
        if (f->font == font) return g_last = f.get();
    g_fonts.push_back(std::make_unique<Font>());
    g_fonts.back()->font = font;
    g_fonts.back()->pairs = *PairsOf(font);
    return g_last = g_fonts.back().get();
}

__declspec(noinline) const int* Fill(Font& f, BYTE first) {
    auto row = std::make_unique<int[]>(256);
    for (DWORD second = 0; second < 256; ++second) row[second] = g_kern(f.font, nullptr, first, second);
    f.row[first] = std::move(row);
    return f.row[first].get();
}

void Check(void* font, DWORD first, DWORD second, int ours) {
    const int game = g_kern(font, nullptr, first, second);
    if (game != ours && ++g_wrong <= 20) ds2::log().Write("letter distances CHECK: font %p, %02lX %02lX: %d, the game says %d", font, first & 0xFF, second & 0xFF, ours, game);
    if (++g_asked % 200000 == 0) ds2::log().Write("letter distances: %u checked, %u wrong, %u fonts", g_asked, g_wrong, static_cast<unsigned>(g_fonts.size()));
}

// (the callers leave rubbish above the letters' bytes)
int __fastcall HookGetKern(void* font, void*, DWORD first, DWORD second) {
    if (Tid() != g_owner && InterlockedCompareExchange(&g_owner, Tid(), 0) != 0) return g_kern(font, nullptr, first, second);
    if (g_stale) {
        InterlockedExchange(&g_stale, 0);
        g_last = nullptr;
        g_fonts.clear();
    }
    Font* f = g_last;
    if (!f || f->font != font) f = Find(font);
    if (f->pairs != *PairsOf(font)) {
        for (auto& row : f->row) row.reset();
        f->pairs = *PairsOf(font);
    }
    const int* row = f->row[first & 0xFF].get();
    if (!row) row = Fill(*f, static_cast<BYTE>(first));
    const int kern = row[second & 0xFF];
    if (g_check) Check(font, first, second, kern);
    return kern;
}

void __fastcall HookLoadKerning(void* font, void*, const void* address) {
    g_load(font, nullptr, address);
    InterlockedExchange(&g_stale, 1);
}

}  // namespace

void KerningChanged(bool) { InterlockedExchange(&g_stale, 1); }   // (switched on again: a font may have been made meanwhile)

void InstallKerning() {
    const DWORD get = ds2::FindUnique("55 8B EC 51 56 8B F1 8B 86 4C 0C 00 00 85 C0 75 0D 8B 86 50 0C 00 00 5E 8B E5 5D C2 08 00");
    const DWORD load = ds2::FindUnique("55 8B EC 81 EC 90 00 00 00 8B 45 08 56 8B F1 8B 08 57 51 8D 4D B4 89 75 80 E8");
    if (!get || !load) {
        ds2::log().Write("letter distances: this exe has them inside its text functions (Broken World does), they stay as they are");
        return;
    }
    g_check = GetEnvironmentVariableA("DS2_KERN_CHECK", nullptr, 0) != 0;
    constexpr BYTE kGet[] = {0x55, 0x8B, 0xEC, 0x51, 0x56, 0x8B, 0xF1}, kLoad[] = {0x55, 0x8B, 0xEC, 0x81, 0xEC, 0x90, 0x00, 0x00, 0x00};
    g_load = reinterpret_cast<LoadKerning_t>(ds2::Detour(load, kLoad, sizeof(kLoad), reinterpret_cast<void*>(HookLoadKerning), "letter distances: a font is made"));
    if (!g_load) return;
    g_kern = reinterpret_cast<GetKern_t>(ds2::Detour(get, kGet, sizeof(kGet), reinterpret_cast<void*>(HookGetKern), "letter distances from a table"));
}
