// The spell book panel for [Fixes] AutocastSlots (autocast.cpp): it shows which places cast by themselves.
//
// The panel has ten places in one column: four chosen with a key, the automatic ones under a heading, the reserve under another. Dungeon
// Siege II shows two automatic places and Broken World four, with the same windows in other positions. So:
//   - six automatic places (both games): nothing is reserve any more; a copy of the game's own automatic heading stands in place of
//     the reserve heading, with its text and tooltip in the game's language;
//   - four places in Dungeon Siege II: the rows 7 and 8 and the reserve heading move to where Broken World has them.
// The places keep their windows and numbers, so clicking, dragging and the saved book are the game's. Every position is counted from what the
// game itself laid out (a row is a 30th of the distance between rows 5 and 6), and is put back when the setting is turned off.
#include "../common/plugin.h"
#include "../common/d3dhub.h"
#include <cstdio>
#include <cstring>
#include <vector>

namespace {

using Single = void*(__cdecl*)();
using Int0 = int(__thiscall*)(const void*);

struct Shell {
    Single get;
    void*(__thiscall* find)(void*, const char*, const char*);
    void*(__thiscall* create)(void*, const char*, const char*, const char*);
    Int0 x, y, w, h;
    void(__thiscall* rect)(void*, int, int, int, int, bool);      // left, right, top, bottom
    void(__thiscall* show)(void*, bool);
} s;

struct { void* slot; const char* name; } const kExports[] = {
    {&s.get, "?FUBI_GetClassSingleton@UIShell@@CAPAV1@XZ"},
    {&s.find, "?FindUIWindow@UIShell@@QAEPAVUIWindow@@PBD0@Z"},
    {&s.create, "?CreateUIWindow@UIShell@@QAEPAVUIWindow@@PBD00@Z"},
    {&s.x, "?GetPositionX@UIWindow@@QBEHXZ"},
    {&s.y, "?GetPositionY@UIWindow@@QBEHXZ"},
    {&s.w, "?GetWidth@UIWindow@@QBEHXZ"},
    {&s.h, "?GetHeight@UIWindow@@QBEHXZ"},
    {&s.rect, "?FUBI_RENAME_SetRect@UIWindow@@QAEXHHHH_N@Z"},
    {&s.show, "?FUBI_RENAME_SetVisible@UIWindow@@QAEX_N@Z"},
};

constexpr char kPanel[] = "character_spellbook_tab";
constexpr const char* kRow[] = {"spell_icon_select_%d", "spell_item_%d", "spell_slot_%d", "spell_slot_select_%d", "text_box_spell_%d"};

struct Moved { char name[24]; int dy; };
std::vector<Moved> g_moved;
void* g_done = nullptr;                                           // the row window the layout was made for: another one = the game made the panel anew
int g_count = 0, g_shown = 0;                                     // automatic places: wanted, and as the panel shows them

void* Window(const char* name) { return s.find(s.get(), name, kPanel); }

void Shift(const char* name, int dy) {
    void* const w = Window(name);
    if (w) s.rect(w, s.x(w), s.x(w) + s.w(w), s.y(w) + dy, s.y(w) + dy + s.h(w), false);
}

void Move(const char* name, int dy) {
    Moved m = {"", dy};
    strcpy_s(m.name, name);
    g_moved.push_back(m);
    Shift(name, dy);
}

void Show(const char* name, bool on) {
    if (void* const w = Window(name)) s.show(w, on);
}

void PutBack() {
    for (const Moved& m : g_moved) Shift(m.name, -m.dy);
    g_moved.clear();
    for (const char* const n : {"rev_book_auto", "rev_book_reserve", "rev_book_heading"}) Show(n, false);
    if (g_shown == 4) Show("window_book_bg_2", true);
    if (g_shown == 6) Show("text_spell_reserve", true);
    g_shown = 0;
}

// A copy of one of the panel's own windows, `dy` below it: a second and third plate of two rows (the game's four-row plate would have to be
// cut in two), or a second automatic heading.
bool Copy(const char* name, const char* of, int dy) {
    const void* const like = Window(of);
    if (!like) return false;
    char from[96];
    sprintf_s(from, "ui:interfaces:backend:character_spellbook_tab:character_spellbook_tab:%s", of);
    void* w = Window(name);
    if (!w) w = s.create(s.get(), kPanel, from, name);
    if (!w) return false;
    s.rect(w, s.x(like), s.x(like) + s.w(like), s.y(like) + dy, s.y(like) + dy + s.h(like), false);
    s.show(w, true);
    return true;
}

void Lay() {
    void* const row5 = Window("spell_slot_5");
    void* const row6 = Window("spell_slot_6");
    if (g_count == 6) {
        const void* const own = Window("text_spell_autocast");
        const void* const reserve = Window("text_spell_reserve");
        if (!own || !reserve || !Copy("rev_book_heading", "text_spell_autocast", s.y(reserve) - s.y(own))) return;
        Show("text_spell_reserve", false);
    } else {
        const float unit = (s.y(row6) - s.y(row5)) / 30.f;        // the panel's own pixels
        const auto px = [unit](float v) { return static_cast<int>(v * unit + (v < 0 ? -0.5f : 0.5f)); };
        if (!Window("window_book_bg_2") || !Copy("rev_book_auto", "window_book_bg_8", px(60)) || !Copy("rev_book_reserve", "window_book_bg_8", px(147))) return;
        Show("window_book_bg_2", false);
        // rows 7 to 10 stand at 85, 116, 146 and 176 below row 5; Broken World has them at 60, 90, 147 and 177
        constexpr float kBy[] = {-25.f, -26.f, 1.f, 1.f};
        char name[24];
        for (int k = 7; k <= 10; ++k)
            for (const char* const part : kRow) { sprintf_s(name, part, k); Move(name, px(kBy[k - 7])); }
        Move("window_book_bg_5", px(60));
        Move("text_spell_reserve", px(60));
    }
    g_shown = g_count;
    ds2::log().Write("AutocastSlots: the spell book shows %d automatic places", g_count);
}

void OnFrame(IDirect3DDevice9*) {
    if (!g_count && !g_shown) return;
    static DWORD last = 0;
    const DWORD now = GetTickCount();
    if (now - last < 100) return;
    last = now;
    void* const row = s.get() ? Window("spell_slot_5") : nullptr;
    if (!row || !Window("spell_slot_6")) { g_done = nullptr; return; }
    if (row != g_done) {                                          // a new panel, as the game lays it out
        g_moved.clear();
        g_shown = 0;
        g_done = row;
    } else if (g_shown == g_count) {
        return;
    }
    if (g_shown) PutBack();
    if (g_count) Lay();
}

bool Ready() {
    static int ready = -1;
    if (ready >= 0) return ready == 1;
    ready = 0;
    const HMODULE exe = GetModuleHandleA(nullptr);
    for (const auto& e : kExports) {
        FARPROC const f = GetProcAddress(exe, e.name);
        if (!f) { ds2::log().Write("AutocastSlots: the spell book stays as it is, %s is missing", e.name); return false; }
        std::memcpy(e.slot, &f, sizeof(f));
    }
    const ds2::d3dhub::Api* const hub = ds2::d3dhub::Connect("DS2Fixes");
    ds2::d3dhub::Callbacks cb;
    cb.name = "DS2Fixes spell book";
    cb.priority = ds2::d3dhub::kPrioHud;
    cb.Frame = OnFrame;
    if (!hub || !(hub->Register(&cb) & ds2::d3dhub::kHavePresent)) return false;
    ready = 1;
    return true;
}

}  // namespace

void ShowAutocastPlaces(int count) {
    if (count && !Ready()) return;
    g_count = count;
}
