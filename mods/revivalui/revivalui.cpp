// DS2RevivalUI.asi - SPIKE (docs/handoff/ingame-settings-spike.md): a "Revival" page in the game's own Options menu.
//
// Nothing is shipped as a game file and no game data is copied. While the stock "options" interface is up the plugin
//   1. clones the stock "Game" tab into a fifth tab, "Revival" (UIShell::CreateUIWindow from the tab's own gas address); the clone
//      belongs to the same radio group, so the stock tabs switch it off and it switches them off;
//   2. builds the page in a blank interface "options_revival" from clones of the stock Video page's own widgets (label text, value
//      button, slider with its - / + marks), laid out like the stock pages (labels right-aligned at x 131..401, controls at 421..571);
//   3. hooks the UI event dispatcher's Notify slot: a clone carries the stock widget's notify message (the Revival tab sends
//      "show_options_game"), so the plugin takes every notify that comes from a window it made, and swallows it;
//   4. writes the chosen values into DS2Revival.ini when OK is pressed (settings_file.h: read, change the one line, atomic replace;
//      the player's other values and comments are kept; never created from scratch) and drops them on Cancel;
//   5. hands a live-capable value to the plugin that owns it (DS2ApplyLiveSetting export of DS2Widescreen).
// Everything is found through exported names or the code of exported functions, so the same file runs in both exes.
#include "../common/plugin.h"
#include "../common/d3dhub.h"
#include "../common/vtable_hook.h"
#include "settings_table.h"
#include "menu.h"
#include <algorithm>
#include <cmath>
#include <climits>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <map>
#include <set>
#include <tlhelp32.h>
#include <string>
#include <vector>
#include <shellapi.h>
#pragma comment(lib, "shell32.lib")

namespace {

using Singleton_t = void*(__cdecl*)();
using Find_t = void*(__thiscall*)(void* shell, const char* name, const char* iface);
using FindIface_t = void*(__thiscall*)(void* shell, const char* name);
using Create_t = void*(__thiscall*)(void* shell, const char* iface, const char* templateAddress, const char* name);
using SetRect_t = void(__thiscall*)(void* win, int left, int right, int top, int bottom, bool relative);
using SetVisible_t = void(__thiscall*)(void* win, bool on);
using GetText_t = void(__thiscall*)(const void* text, void* gpbstring);
using SetText_t =void(__thiscall*)(void* text, const void* gpbstring, bool resize);
using StrCtor_t = void*(__thiscall*)(void* self, const char* s);
using StrDtor_t = void(__fastcall*)(void* self);
using IfaceStr_t = void(__thiscall*)(void* shell, const void* gpbstring);
using IfaceBool_t = bool(__thiscall*)(void* shell, const void* gpbstring);
using ThisInt_t = int(__thiscall*)(void* self);
using Notify_t = void(__thiscall*)(void* dispatcher, const char** notify, void* window);
using GetBool_t = bool(__thiscall*)(void* self);
using SetBool_t = void(__thiscall*)(void* self, bool on);
using Live_t = int(__stdcall*)(const char* section, const char* key, const char* value);

template <class T> T Export(const char* name) { return reinterpret_cast<T>(GetProcAddress(GetModuleHandleA(nullptr), name)); }
DWORD CallTarget(DWORD site) {
    const BYTE* p = reinterpret_cast<const BYTE*>(site);
    return p[0] == 0xE8 ? site + 5 + *reinterpret_cast<const LONG*>(p + 1) : 0;
}
const BYTE kStrCtorHead[] = {0x55, 0x8B, 0xEC, 0x56, 0xFF, 0x75, 0x08, 0x8B, 0xF1, 0xC7, 0x06};
const BYTE kStrDtorHead[] = {0x56, 0x57, 0x8B, 0xF9, 0x8B, 0x07, 0xBE};

Singleton_t g_shellSingleton;
Find_t g_find;
Create_t g_create;
FindIface_t g_findIface;
SetRect_t g_setRect;
SetVisible_t g_setVisible;
SetText_t g_setText;
GetText_t g_getText;
using GetUIText_t = void*(__cdecl*)(void* window);
GetUIText_t g_getUIText;
StrCtor_t g_strCtor;
StrDtor_t g_strDtor;
IfaceStr_t g_addBlank, g_showOnTop, g_hideIface;
IfaceBool_t g_ifaceVisible;
ThisInt_t g_getPosX, g_getPosY, g_getW, g_getH;

ds2::Plugin g_plugin;
HWND g_wnd;
bool g_failed;

void* Shell() { return g_shellSingleton ? g_shellSingleton() : nullptr; }

// A string made by the game's own constructor (its allocator is up when the first frame is drawn).
struct GStr {
    alignas(8) BYTE b[16] = {};
    explicit GStr(const char* s) { g_strCtor(b, s); }
    ~GStr() { g_strDtor(b); }
    const void* p() const { return b; }
};

// ---- the interface's windows -------------------------------------------------------------------------------------------------
// GUInterface keeps its windows in a red-black tree (head at +0x2c, count at +0x30; node: left +0, parent +4, right +8, window +0x10,
// nil flag +0x15). A window knows its parent at +0x84 and its name (a gpbstring, i.e. a character pointer) at +0x9c: the same layout the
// controller plugin reads (it checks the offsets against the exported getters before it trusts them).
template <class T> T Rd(const void* p, int off) { return p && !IsBadReadPtr(static_cast<const BYTE*>(p) + off, sizeof(T)) ? *reinterpret_cast<const T*>(static_cast<const BYTE*>(p) + off) : T{}; }
void Walk(void* node, std::vector<void*>& out, int depth, int& budget) {
    if (!node || depth > 48 || --budget < 0 || Rd<BYTE>(node, 0x15)) return;
    Walk(Rd<void*>(node, 0), out, depth + 1, budget);
    out.push_back(Rd<void*>(node, 0x10));
    Walk(Rd<void*>(node, 8), out, depth + 1, budget);
}
std::vector<void*> Windows(void* iface) {
    std::vector<void*> v;
    void* head = Rd<void*>(iface, 0x2c);
    int budget = 4096;
    if (Rd<unsigned>(iface, 0x30) <= 2048) Walk(Rd<void*>(head, 4), v, 0, budget);
    return v;
}
const char* WinName(void* w) {
    const char* s = Rd<const char*>(w, 0x9c);
    return s && !IsBadReadPtr(s, 1) ? s : "";
}
void* ChildOf(void* iface, void* parent, const char* nameEnd) {   // the clone's child whose name ends with nameEnd
    for (void* w : Windows(iface))
        if (w && Rd<void*>(w, 0x84) == parent) {
            const char* n = WinName(w);
            size_t a = std::strlen(n), b = std::strlen(nameEnd);
            if (a >= b && std::strcmp(n + a - b, nameEnd) == 0) return w;
        }
    return nullptr;
}

[[maybe_unused]] void DumpTree(void* iface, void* parent, const char* tag) {   // diagnostics: the children of a window with their rectangles
    for (void* w : Windows(iface))
        if (w && Rd<void*>(w, 0x84) == parent)
            ds2::log().Write("revivalui: %s child '%s' %p at (%d,%d) size %dx%d", tag, WinName(w), w, g_getPosX(w), g_getPosY(w), g_getW(w), g_getH(w));
}
// What a stock text window shows right now (the game's own translation of it), as the bytes the game holds.
std::string GetText(void* textWin) {
    if (!textWin || !g_getText) return "";
    GStr g("");
    g_getText(textWin, g.b);
    const char* c = *reinterpret_cast<const char* const*>(g.b);
    return c && !IsBadReadPtr(c, 1) ? std::string(c, strnlen(c, 64)) : "";
}
void SetText(void* textWin, const std::string& s) {
    if (!textWin) return;
    GStr g(s.c_str());
    g_setText(textWin, g.p(), true);
}

// ---- the settings file ---------------------------------------------------------------------------------------------------------
std::string GetSetting(const char* section, const char* key) {
    std::string bytes, v;
    ds2::settings::Doc d;
    if (ds2::settings::ReadAll(g_plugin.ini, bytes) && ds2::settings::Parse(bytes, d) && ds2::settings::GetValue(d, section, key, v)) return ds2::settings::Trim(v);
    ds2::settings::Doc def = ds2::settings::DefaultDoc();
    if (ds2::settings::GetValue(def, section, key, v)) return ds2::settings::Trim(v);
    return "";
}
// One value into the player's file: the line is changed in place (or added to its section), everything else stays; the file is replaced
// atomically under the same named mutex the plugins' start-up uses. A file that does not exist is not made here (the plugins make it).
bool PutSettings(const std::vector<std::pair<std::pair<std::string, std::string>, std::string>>& changes) {
    ds2::settings::Lock lock(g_plugin.ini);
    if (!lock.held()) { ds2::log().Write("revivalui: settings file busy, nothing written"); return false; }
    std::string bytes;
    ds2::settings::Doc d;
    if (!ds2::settings::ReadAll(g_plugin.ini, bytes) || !ds2::settings::Parse(bytes, d)) {
        ds2::log().Write("revivalui: %s is missing or not editable (UTF-16?): nothing written", g_plugin.ini);
        return false;
    }
    for (const auto& c : changes) ds2::settings::SetValue(d, c.first.first, c.first.second, c.second);
    if (!ds2::settings::WriteFileAtomic(g_plugin.ini, ds2::settings::Serialize(d), true)) {
        ds2::log().Write("revivalui: could not write %s", g_plugin.ini);
        return false;
    }
    for (const auto& c : changes) ds2::log().Write("revivalui: wrote [%s] %s=%s", c.first.first.c_str(), c.first.second.c_str(), c.second.c_str());
    return true;
}

// ---- the page --------------------------------------------------------------------------------------------------------------------
// The rows come from mods/revivalui/settings_table.h, which tools/gen_revivalui_table.py makes from DS2Revival.ini and the settings overlay
// (every setting of the file that has a control; the generator's EXCLUDE lists the ones that have not, with the reason). The page shows
// one category at a time (selector at the top), kSlots rows at a time (page buttons under the rows), and the explanation of one row
// (the ini's own comment) in four lines at the bottom: the row the pad's focus is on, else the row last pressed.
namespace gen = revivalui_gen;
struct Choice { std::string text, value; };
struct Row {
    const gen::Row* g = nullptr;
    std::string ref;                // "Section.Key"
    std::vector<Choice> choices;    // switch: On / Off; choice: the list; number: the slider's positions (optional: "Default" first)
    int cur = 0;                    // the shown choice / slider position
    bool offGrid = false;           // a number whose file value is between two positions: shown as it is, kept until the slider moves
    std::string saved;              // ini value at load / after OK
    std::string pending;            // chosen, not written yet (valid when changed)
    bool changed = false;
    bool typedMode = false;         // Display.MaxFps only: the row is on its "Custom" button and a number box sits beside the button
    std::string customText;         // ... and this is what the box holds (digits; empty = the row keeps a named value such as refresh-2)
};
std::vector<Row> g_rows;
std::set<std::string> g_restartRows;   // rows saved but not applied in the running game (a restart is needed), by "Section.Key"
constexpr int kSlots = 6;
struct Slot {
    void *label = nullptr, *btn = nullptr, *btnText = nullptr, *slider = nullptr, *valText = nullptr, *sl = nullptr, *sr = nullptr, *st = nullptr;
    int row = -1;
    int bx = 0, by = 0, bw = 0, bh = 0;   // the button's full rectangle (the Frame rate row's button shrinks to make room for the box)
    bool bShrunk = false;
};
Slot g_slots[kSlots];
// The Frame rate limit number box (Display.MaxFps only): one edit box, a clone of the stock gold-amount box, moved beside the button of the
// slot that shows that row and shown only while the row is on its "Custom" button. Digits only (the template restricts to ascii 48..57), four characters, never permanent focus (a permanent focus would take every key).
void *g_fpsEdit, *g_fpsFrame;
std::string g_fpsShown;   // the text the page last put into the box; a different text in the box is the player's typing
bool g_fpsGrey;
DWORD g_fpsBoxAt, g_fpsOtherAt, g_fpsEnterAt;   // when a press last reached the box / any other window
bool g_fpsFocus, g_fpsClear, g_fpsBlur;   // the box holds the keyboard (set by a press on it); a press elsewhere ends it; clear = empty it at the next frame
bool g_fpsOnPage;     // the page shows the box (the Frame rate row is on screen)
bool g_fpsUnderTip;   // the box is hidden because the tooltip covers it (an edit box draws over the tooltip's interface, Finoderi 2026-12-07)
int g_fpsL, g_fpsR, g_fpsT, g_fpsB;   // the box's frame rectangle
constexpr int kFpsMax = 2000;
void *g_catLabel, *g_catPrev, *g_catBtn, *g_catBtnText, *g_catNext;
void *g_pageLabel, *g_pagePrev, *g_pageBtn, *g_pageBtnText, *g_pageNext;
void* g_help[4];
void *g_more, *g_moreText;   // the "More (n/m)" button: pages through a help text longer than three lines
int g_helpPage, g_helpShownRow = -2;
void *g_act[3], *g_actText[3];   // Open log / Open game folder / Restore defaults (while confirming: Restore / Cancel)
bool g_confirm, g_exclusive, g_settingSlider;
void* g_tab;
int g_cat, g_page, g_helpRow = -1;
int g_pageCount = 1;   // pages of the current category (RefreshPage); the page strip is hidden at 1
constexpr int kHelpCat = -2;   // g_helpRow while the mouse is over the category selector (it is no setting, so it has its own line)
const char* const kCatHelp = "Category: choose which group of settings this page shows.";
constexpr int kHelpPage = -3;   // the same for the page strip (Settings n-m / total, Page n / m and its arrows)
const char* const kPageHelp = "Pages: this category has more settings than fit on one page; use the arrows to see the rest.";
constexpr bool IsStripHelp(int r) { return r == kHelpCat || r == kHelpPage; }
unsigned g_labelColor = 0xFFFFFFFF, g_btnColor = 0xFFFFFFFF;
bool g_built, g_pageUp, g_loaded;
// The tooltip (shown after the mouse rests on one row for kTipDelayMs): a backdrop and kTipLines text lines, clones of stock widgets.
constexpr unsigned kTipDelayMs = 1000;
constexpr int kTipLines = 12;
constexpr size_t kTipChars = 38;   // characters per tooltip line
constexpr const char* kTipIface = "options_revival_tip";   // the tooltip lives in its own interface, shown on top of the page
void *g_tipFill, *g_tipBg, *g_tip[kTipLines];
bool g_tipUp, g_tipClick;   // g_tipClick: a mouse press was seen by the message hook
float g_charW = 7.0f;   // interface units per character of the page's font (measured from the help lines' width)
int g_lineH = 13, g_lblH = 12, g_pad = 6;

const char* UnitSuffix(const char* unit) {
    static const struct { const char* word; const char* suffix; } map[] = {{"seconds", " s"}, {"metres", " m"}, {"degrees", " deg"}, {"MB", " MB"}, {"pixels", " px"}};
    for (const auto& m : map)
        if (!std::strncmp(unit, m.word, std::strlen(m.word))) return m.suffix;
    return "";
}
std::string Fmt(double v, int dec) { char b[40]; std::snprintf(b, sizeof(b), "%.*f", dec, v); return b; }
bool SameValue(const char* a, const char* b) {
    if (!_stricmp(a, b)) return true;
    char *ea, *eb;
    double x = std::strtod(a, &ea), y = std::strtod(b, &eb);
    return *a && *b && !*ea && !*eb && x == y;
}

void InitRows() {
    g_rows.clear();
    g_rows.resize(gen::kRowCount);
    for (int i = 0; i < gen::kRowCount; ++i) {
        Row& r = g_rows[i];
        const gen::Row& g = gen::kRows[i];
        r.g = &g;
        r.ref = std::string(g.section) + "." + g.key;
        if (g.kind == gen::kSwitch) {
            r.choices = {{"On", "1"}, {"Off", "0"}};
        } else if (g.kind == gen::kChoice) {
            const char* p = g.choices;
            while (*p) {
                const char* sep = std::strchr(p, '\x1f');
                const char* end = sep ? std::strchr(sep, '\x1e') : nullptr;
                if (!sep || !end) break;
                r.choices.push_back({std::string(p, sep), std::string(sep + 1, end)});
                p = end + 1;
            }
        } else {
            if (g.optional) r.choices.push_back({"Default", ""});
            const int n = static_cast<int>((g.mx - g.mn) / g.step + 0.5) + 1;
            const char* suf = UnitSuffix(g.unit);
            for (int k = 0; k < n; ++k) {
                double v = g.mn + k * g.step;
                if (v > g.mx) v = g.mx;
                const std::string t = Fmt(v, g.decimals);
                r.choices.push_back({t + suf, t});
            }
        }
        if (r.choices.empty()) r.choices.push_back({"?", ""});
    }
}
Row* FindRow(const char* ref) {
    for (Row& r : g_rows)
        if (!_stricmp(r.ref.c_str(), ref)) return &r;
    return nullptr;
}
// The value a setting has on the page right now: the unsaved choice, else the file's value, else (not a row) the file / built-in default.
std::string CurrentValue(const char* ref) {
    if (Row* r = FindRow(ref)) return r->changed ? r->pending : r->saved;
    const char* dot = std::strchr(ref, '.');
    return dot ? GetSetting(std::string(ref, dot).c_str(), dot + 1) : "";
}
std::string DefaultValue(const char* ref) {
    if (Row* r = FindRow(ref)) return r->g->def;
    const char* dot = std::strchr(ref, '.');
    if (!dot) return "";
    ds2::settings::Doc def = ds2::settings::DefaultDoc();
    std::string v;
    return ds2::settings::GetValue(def, std::string(ref, dot).c_str(), dot + 1, v) ? ds2::settings::Trim(v) : "";
}
// The rule conditions of the generated table (the overlay's "no effect when" rules), on the values the page holds now.
bool Eval(int c) {
    const gen::Cond& k = gen::kConds[c];
    if (k.op == 0 || k.op == 1) {
        for (int i = 0; i < k.count; ++i) {
            const bool v = Eval(gen::kKids[k.first + i]);
            if (k.op == 0 && !v) return false;
            if (k.op == 1 && v) return true;
        }
        return k.op == 0;
    }
    const std::string cur = CurrentValue(k.ref);
    switch (k.op) {
    case 2: case 3: {
        bool in = false;
        for (const char* p = k.vals; *p || p == k.vals;) {
            const char* e = std::strchr(p, '\x1f');
            const std::string one = e ? std::string(p, e) : std::string(p);
            if (SameValue(cur.c_str(), one.c_str())) in = true;
            if (!e) break;
            p = e + 1;
        }
        return k.op == 2 ? in : !in;
    }
    case 4: case 5: {
        char* end;
        const double v = std::strtod(cur.c_str(), &end);
        if (cur.empty() || *end) return false;
        return k.op == 4 ? v <= k.num : v > k.num;
    }
    case 6: return cur.find(k.vals) != std::string::npos;
    case 7: return !SameValue(cur.c_str(), DefaultValue(k.ref).c_str());
    }
    return false;
}
const char* GreyReason(int row) {   // why a row has no effect with the page's current values (null = it has)
    for (int i = 0; i < gen::kGreyCount; ++i)
        if (gen::kGrey[i].row == row && Eval(gen::kGrey[i].cond)) return gen::kGrey[i].text;
    return nullptr;
}
// The rows of a category. A row with a shown_when condition in the overlay (Bestiary: only while its Enabled switch is on) is on the page only
// while the condition holds on the values the page holds now, so the list - and with it the paging and the "Settings n-m / total" count -
// follows the player's choice at once. all = every row of the category (Restore defaults writes the hidden ones too).
std::vector<int> CatRows(int cat, bool all = false) {
    std::vector<int> v;
    for (int i = 0; i < gen::kRowCount; ++i)
        if (gen::kRows[i].cat == cat && (all || gen::kRows[i].show == gen::kNoCond || Eval(gen::kRows[i].show))) v.push_back(i);
    return v;
}

// ---- language ------------------------------------------------------------------------------------------------------------------
// The page's texts are English in the source. The game's own language is read from what the game shows: the stock Game page's on/off
// buttons hold the language pack's "On" / "Off" words. Polish ("Wl." / "Wyl." with the Polish l-stroke) selects the Polish table; anything
// else (English, Russian, Czech ... no table yet) keeps English, which every font of the game can draw (plain ASCII). Strings are the
// game's single-byte text: Polish letters are written as Windows-1250 bytes, the code page of a Polish language pack (the pack's own
// strings are bytes of that page).
enum class Lang { En, Pl };
Lang g_lang = Lang::En;
struct Tr { const char* en; const char* pl; };
const Tr kTr[] = {
    {"Frame Cap", "Limit klatek"},
    {"HUD Scale", "Skala interfejsu"},
    {"Ambient Occlusion", "Okluzja otoczenia"},
    {"Fog Distance", "Zasi\xEA" "g mg\xB3y"},
    {"Keep View", "Zachowaj widok"},
    {"Stash Pages", "Strony schowka"},   // the pack's own words: "Storage Vault" = "Schowek", "Page" = "Strona", Inventory = "Ekwipunek"
    {"Inventory Pages", "Strony ekwipunku"},
    {"Monitor", "Monitor"},
    {"None", "Brak"},
    {"Auto", "Auto"},
    {"Game", "Gra"},
    {"On", "W\xB3."},
    {"Off", "Wy\xB3."},
    {"1 (off)", "1 (wy\xB3.)"},
    {"Category", "Kategoria"},
    {"Page", "Strona"},
    {"Settings", "Ustawienia"},
    {"No effect now: ", "Bez efektu teraz: "},
    {"Applies at once.", "Dzia\xB3" "a od razu."},
    {"Saved. Restart the game to apply it.", "Zapisano. Uruchom gr\xEA ponownie."},
    {"Applies at the next game start.", "Dzia\xB3" "a po ponownym uruchomieniu gry."},
    {"More", "Wi\xEA" "cej"},
    {"Open log", "Dziennik"},
    {"Open game folder", "Folder gry"},
    {"Restore defaults", "Przywr\xF3\xE6 domy\x9Clne"},
    {"Restore", "Przywr\xF3\xE6"},
    {"Cancel", "Anuluj"},
    {"Default", "Domy\x9Clne"},
    {"Default: ", "Domy\x9Clnie: "},
    {"Now: ", "Teraz: "},
    {" (unsaved)", " (niezapisane)"},
    {"Put every setting of this category back to its default? It is saved at once; the Cancel button of this window does not undo it.", "Przywr\xF3\xE6 domy\x9Clne warto\x9C" "ci wszystkich ustawie\xF1 tej kategorii? Zapis nast\xEApuje od razu; przycisk Anuluj tego okna go nie cofnie."},
    {"Window", "Okno"},
    {"Menus", "Menu"},
    {"Interface", "Interfejs"},
    {"Image quality", "Jako\x9C\xE6 obrazu"},
    {"RTX Remix", "RTX Remix"},
    {"Camera", "Kamera"},
    {"Photo mode", "Tryb zdj\xEA\xE6"},
    {"Performance", "Wydajno\x9C\xE6"},
    {"Saves and items", "Zapisy gry"},
    {"Game fixes", "Poprawki gry"},
    {"Translations", "T\xB3umaczenia"},
    {"Multiplayer", "Gra wieloosobowa"},
    {"Network", "Sie\xE6"},
    {"Broken World", "Broken World"},
    {"Mods", "Mody"},
    {"Log", "Dziennik"},
    {"Plugins", "Wtyczki"},
    {"Window mode", "Tryb okna"},
    {"Frame rate limit", "Limit klatek"},
    {"3D resolution", "Rozdzielczo\x9C\xE6 3D"},
    {"Interface size", "Rozmiar interfejsu"},
    {"Anti-aliasing", "Antyaliasing"},
    {"Contact shadows", "Cienie kontaktowe"},
    {"Sharpening", "Ostro\x9C\xE6"},
    {"Field of view", "Pole widzenia"},
    {"Zoom out further", "Dalsze oddalenie"},
    {"Push the fog back", "Zasi\xEAg mg\xB3y"},
    {"Load the world further out", "\xA3" "aduj \x9Cwiat dalej"},
    {"Keep view after a load", "Zachowaj widok po wczytaniu"},
    {"Storage Vault pages", "Strony schowka"},
    {"Hero inventory pages", "Strony ekwipunku"},
    {"Fewer graphics crashes", "Mniej awarii grafiki"},
    {"Load mods", "\xA3" "aduj mody"},
    {"Multiplayer menu button", "Przycisk gry wieloosobowej"},
    {"Start Broken World", "Uruchom Broken World"},
    {"Texture sharpness at a slant", "Ostro\x9C\xE6 tekstur pod k\xB9tem"},
    {"Photo mode zoom limit", "Limit zbli\xBF" "enia trybu zdj\xEA\xE6"},
    {"Menu enlargement", "Powi\xEAkszenie menu"},
    {"Survive alt-tab and overlays", "Odporno\x9C\xE6 na alt-tab"},
    {"Restart needed for the changes above", "Zmiany wymagaj\xB9 restartu gry"},
};
const char* T(const char* en) {
    if (g_lang == Lang::En) return en;
    for (const Tr& t : kTr)
        if (!std::strcmp(t.en, en)) return t.pl;
    return en;
}
void DetectLanguage(void* shell) {
    g_lang = Lang::En;
    // Test override (DS2_REVIVALUI_LANG=pl): the Steam v2.3 Logic keeps the stock labels English even with a Polish pack, so a page that
    // follows the stock labels never shows Polish there; the override makes the Polish table testable.
    char forced[8] = {};
    if (GetEnvironmentVariableA("DS2_REVIVALUI_LANG", forced, sizeof(forced)) && !std::strcmp(forced, "pl")) {
        g_lang = Lang::Pl;
        ds2::log().Write("revivalui: language: Polish (forced by DS2_REVIVALUI_LANG, test only)");
        return;
    }
    void* iface = g_findIface(shell, "options_game");
    if (!iface || !g_getUIText) { ds2::log().Write("revivalui: language: no stock Game page to read; English"); return; }
    // Polish only when the game's own page is Polish all the way: the pack's on/off word (Polish l-stroke) AND a stock LABEL that is not
    // the English one, so a page never mixes two languages.
    bool polishWord = false;
    for (void* w : Windows(iface)) {
        const char* n = WinName(w);
        size_t a = std::strlen(n);
        if (a < 5 || std::strcmp(n + a - 5, "_text")) continue;
        void* t = g_getUIText(w);
        if (!t) continue;
        const std::string s = GetText(t);
        if (s == "W\xB3." || s == "Wy\xB3.") { polishWord = true; break; }
    }
    std::string label;
    if (void* lw = g_find(shell, "text_filtering", "options_video"))
        if (void* t = g_getUIText(lw)) label = GetText(t);
    const bool labelTranslated = !label.empty() && label != "Texture Filtering";
    if (polishWord && labelTranslated) {
        g_lang = Lang::Pl;
        ds2::log().Write("revivalui: language: Polish (pack on/off word, stock label '%s')", label.c_str());
        return;
    }
    ds2::log().Write("revivalui: language: English (Polish on/off word %s, stock label '%s' is %s)", polishWord ? "found" : "not found", label.c_str(), labelTranslated ? "translated" : "English");
}
// A slider made from a clone of the stock one: the clone is not linked to its three buttons (the stock interface does that after it has
// loaded: the words at +1AC left arrow, +1B0 right arrow, +1B4 thumb are zero in a clone, found by comparing a stock slider's memory with a
// clone's). Without the links the slider never lays its thumb out, so the thumb stays as wide as the track. Linking them and calling
// SetValue (it ends in the layout routine) gives the stock picture. The step (+1C0, 10 in the gamma slider) is set to one position.
bool LinkSlider(void* iface, Slot& s) {
    s.sl = ChildOf(iface, s.slider, "_slider_left");
    s.sr = ChildOf(iface, s.slider, "_slider_right");
    s.st = ChildOf(iface, s.slider, "_button_scroll");
    if (!s.sl || !s.sr || !s.st) return false;
    BYTE* w = static_cast<BYTE*>(s.slider);
    *reinterpret_cast<void**>(w + 0x1AC) = s.sl;
    *reinterpret_cast<void**>(w + 0x1B0) = s.sr;
    *reinterpret_cast<void**>(w + 0x1B4) = s.st;
    *reinterpret_cast<int*>(w + 0x1C0) = 1;
    return true;
}

void SetVis(void* w, bool on) { if (w) g_setVisible(w, on); }
void SetTextColor(void* w, unsigned c) {
    static auto f = Export<void(__thiscall*)(void*, unsigned)>("?SetColor@UIText@@QAEXI@Z");
    if (w && f) f(w, c);
}
void HideTip(bool force = false) {
    if (!g_tipUp && !force) return;
    g_tipUp = false;
    if (g_hideIface && g_strCtor && Shell()) { GStr n(kTipIface); g_hideIface(Shell(), n.p()); }
    if (g_fpsUnderTip) {   // the Frame rate box comes back where the tooltip was
        g_fpsUnderTip = false;
        if (g_fpsOnPage) { SetVis(g_fpsFrame, true); SetVis(g_fpsEdit, true); }
    }
}
unsigned Dim(unsigned c) { return (c & 0xFF000000u) | (((c >> 16 & 0xFF) * 45 / 100) << 16) | (((c >> 8 & 0xFF) * 45 / 100) << 8) | ((c & 0xFF) * 45 / 100); }

// The position of a number on its slider (the nearest one); a value between two positions is kept as it is until the slider moves.
void NearestPosition(Row& r, const std::string& text) {
    const gen::Row& g = *r.g;
    char* end;
    const double v = std::strtod(text.c_str(), &end);
    int best = g.optional ? 1 : 0;
    double bestD = 1e300;
    for (size_t i = g.optional ? 1 : 0; i < r.choices.size(); ++i) {
        if (SameValue(r.choices[i].value.c_str(), text.c_str())) { r.cur = static_cast<int>(i); r.offGrid = false; return; }   // "refresh-4" and the like: by text first
        char* e2;
        const double pv = std::strtod(r.choices[i].value.c_str(), &e2);
        if (*e2) continue;   // a named position (not a number): never the nearest one
        const double d = std::fabs(pv - v);
        if (d < bestD) { bestD = d; best = static_cast<int>(i); }
    }
    r.cur = best;
    r.offGrid = bestD > 1e-6;
}
// The Frame rate row's "Custom" button (the last of its list, value "custom", which is never written to the file).
constexpr const char* kCustomValue = "custom";
bool IsFpsRef(const Row& r) { return r.ref == "Display.MaxFps"; }
bool IsFpsCustom(const Row& r) { return IsFpsRef(r) && r.cur >= 0 && r.cur < static_cast<int>(r.choices.size()) && r.choices[r.cur].value == kCustomValue; }
bool AllDigits(const std::string& t) {
    if (t.empty()) return false;
    for (char c : t) if (c < '0' || c > '9') return false;
    return true;
}
// The value the row has on the page now: the unsaved choice, else the file's value, else the template default.
std::string EffectiveValue(const Row& r) { return r.changed ? r.pending : (r.saved.empty() ? std::string(r.g->def) : r.saved); }
// What the Custom row's number box holds for a value: a plain positive number as it is; a named value (0, refresh, refresh-2) or anything
// else leaves the box empty (the row then keeps that value until a number is typed).
std::string CustomBoxFor(const std::string& value) { return AllDigits(value) && std::strtol(value.c_str(), nullptr, 10) > 0 && value.size() <= 4 ? value : std::string(); }
// The value of a row as the tooltip says it: a Custom frame rate is its number ("116 fps") or, when it has no number box text, the raw value.
std::string ShownNow(const Row& r) {
    if (r.offGrid) return r.saved;
    if (r.typedMode) { const std::string v = EffectiveValue(r); return AllDigits(v) ? v + " fps" : v; }
    return r.choices[r.cur].text;
}
void LoadRowValue(Row& r) {
    const gen::Row& g = *r.g;
    r.saved = GetSetting(g.section, g.key);
    r.pending.clear();
    r.changed = false;
    r.offGrid = false;
    r.typedMode = false;
    r.customText.clear();
    if (g.kind == gen::kNumber) {
        if (r.saved.empty()) {
            if (g.optional) r.cur = 0;
            else NearestPosition(r, g.def);
        } else {
            NearestPosition(r, r.saved);
        }
        return;
    }
    const std::string want = r.saved.empty() ? std::string(g.def) : r.saved;
    r.cur = -1;
    for (size_t i = 0; i < r.choices.size(); ++i)
        if (!(IsFpsRef(r) && r.choices[i].value == kCustomValue) && SameValue(r.choices[i].value.c_str(), want.c_str())) { r.cur = static_cast<int>(i); break; }
    if (r.cur < 0) {
        if (IsFpsRef(r)) {   // a frame rate the list has no button for (116, 75, refresh-2): the Custom button, with the number in the box when it is one
            r.cur = static_cast<int>(r.choices.size()) - 1;
            r.typedMode = true;
            r.customText = CustomBoxFor(want);
            ds2::log().Write("revivalui: [%s] %s=%s is not on the list: shown as Custom%s", g.section, g.key, want.c_str(), r.customText.empty() ? " (box empty, the value is kept)" : "");
        } else if (g.custom) {   // a value typed by hand that the list has no button for: it becomes a button (the file is only written when a button is pressed)
            r.choices.push_back({want, want});
            r.cur = static_cast<int>(r.choices.size()) - 1;
        } else {
            ds2::log().Write("revivalui: [%s] %s=%s is not one of the page's choices; showing the default", g.section, g.key, want.c_str());
            r.cur = 0;
            for (size_t i = 0; i < r.choices.size(); ++i)
                if (SameValue(r.choices[i].value.c_str(), g.def)) { r.cur = static_cast<int>(i); break; }
        }
    }
}

// Four lines of at most kHelpChars characters, cut at spaces; a text that does not fit ends with "...".
constexpr size_t kHelpChars = 60;
// narrowThird: the third line of every group of three is shorter (the More button sits beside the fourth line, right under it).
constexpr size_t kHelpCharsThird = 42;
std::vector<std::string> Wrap(const std::string& text, size_t maxLines, bool narrowThird = false, size_t limit = kHelpChars) {
    std::vector<std::string> out;
    std::string line, word;
    auto flush = [&]() { if (!line.empty()) out.push_back(line); line.clear(); };
    for (size_t i = 0; i <= text.size(); ++i) {
        if (i == text.size() || text[i] == ' ') {
            if (!word.empty()) {
                const size_t lim = narrowThird && out.size() % 3 == 2 ? kHelpCharsThird : limit;
                if (!line.empty() && line.size() + 1 + word.size() > lim) flush();
                line += (line.empty() ? "" : " ") + word;
                word.clear();
            }
        } else {
            word += text[i];
        }
    }
    flush();
    if (maxLines && out.size() > maxLines) {
        out.resize(maxLines);
        std::string& last = out.back();
        if (last.size() > limit - 3) last.resize(last.rfind(' ') == std::string::npos ? limit - 3 : last.rfind(' '));
        last += "...";
    }
    return out;
}
// The default of a row as the page's own control shows it ("On", "Default" for an optional number, "1.50 ..."): the choice whose value is the
// template default, else the nearest slider position, else the raw text.
int DefaultIndex(int row) {   // the choice / slider position that is the template default (-1: none)
    const Row& r = g_rows[row];
    const gen::Row& g = *r.g;
    for (size_t i = 0; i < r.choices.size(); ++i)
        if (SameValue(r.choices[i].value.c_str(), g.def)) return static_cast<int>(i);
    if (g.kind == gen::kNumber) {
        char* end;
        const double v = std::strtod(g.def, &end);
        if (*g.def && !*end) {
            double bestD = 1e300;
            int best = -1;
            for (size_t i = g.optional ? 1 : 0; i < r.choices.size(); ++i) {
                const double d = std::fabs(std::strtod(r.choices[i].value.c_str(), nullptr) - v);
                if (d < bestD) { bestD = d; best = static_cast<int>(i); }
            }
            return best;
        }
    }
    return -1;
}
std::string DefaultShown(int row) {
    const int i = DefaultIndex(row);
    if (i >= 0) return g_rows[row].choices[i].text;
    return *g_rows[row].g->def ? std::string(g_rows[row].g->def) : std::string("Default");
}
void UpdateHelp() {
    if (!g_built) return;
    int hr = -1;
    for (const Slot& s : g_slots)
        if (s.row >= 0 && (s.row == g_helpRow)) hr = s.row;
    if (IsStripHelp(g_helpRow)) hr = g_helpRow;
    else if (hr < 0) hr = g_slots[0].row;
    std::string text, cls;
    if (IsStripHelp(hr)) {
        text = T(hr == kHelpCat ? kCatHelp : kPageHelp);
    } else if (hr >= 0) {
        const gen::Row& g = gen::kRows[hr];
        if (const char* why = GreyReason(hr)) text = std::string(T("No effect now: ")) + why + " ";
        text += std::string(T("Default: ")) + T(DefaultShown(hr).c_str()) + ". ";   // after "No effect now", before the explanation: the pages (More) carry the length
        text += g.help;
        cls = g_restartRows.count(g_rows[hr].ref) ? T("Saved. Restart the game to apply it.")
            : g.cls == gen::kLive ? T("Applies at once.") : T("Applies at the next game start.");
    }
    if (hr != g_helpShownRow) { g_helpShownRow = hr; g_helpPage = 0; }
    std::vector<std::string> lines = Wrap(text, 0);
    if (lines.size() > 3) lines = Wrap(text, 0, true);   // paged: the third line of a page stops short of the More button
    const int pages = std::max(1, (static_cast<int>(lines.size()) + 2) / 3);
    if (g_helpPage >= pages) g_helpPage = 0;
    for (int i = 0; i < 3; ++i) {
        const size_t k = static_cast<size_t>(g_helpPage) * 3 + i;
        SetText(g_help[i], k < lines.size() ? lines[k] : "");
    }
    SetVis(g_more, pages > 1);
    if (pages > 1) {
        char mb[48];
        std::snprintf(mb, sizeof(mb), "%s (%d/%d)", T("More"), g_helpPage + 1, pages);
        SetText(g_moreText, mb);
    }
    SetText(g_help[3], cls);
}

// ---- the Frame rate limit text box ------------------------------------------------------------------------------------------------
using EditGet_t = void(__thiscall*)(const void* edit, void* gpbstring);
using EditSet_t = void(__thiscall*)(void* edit, const void* gpbstring);
EditGet_t g_editGet;
EditSet_t g_editSet;
int FpsRowIndex() {
    static int idx = -2;
    if (idx == -2) { idx = -1; for (size_t i = 0; i < g_rows.size(); ++i) if (g_rows[i].ref == "Display.MaxFps") idx = static_cast<int>(i); }
    return idx;
}
std::string FpsBoxText() {
    if (!g_fpsEdit || !g_editGet) return "";
    GStr g("");
    g_editGet(g_fpsEdit, g.b);
    const char* c = *reinterpret_cast<const char* const*>(g.b);
    return c && !IsBadReadPtr(c, 1) ? std::string(c, strnlen(c, 16)) : "";
}
void SetFpsBoxText(const std::string& t) {
    if (!g_fpsEdit || !g_editSet) return;
    GStr g(t.c_str());
    g_editSet(g_fpsEdit, g.p());
    g_fpsShown = t;
}
// The Frame rate row is a button row like the others; its last button, "Custom", shrinks to the left part of the button column and the number
// box takes the right part, so nothing reaches past the column's right edge (s.bx + s.bw, where the other rows' buttons end). The box shows
// the row's customText; the button's own text stays "Custom".
void PlaceFpsBox(Slot& s, const Row& r, bool grey) {
    const int btnW = s.bw * 11 / 20;          // 55% of the column: "Custom" fits with room to spare
    const int gap = std::max(2, s.bw / 30);   // between the button and the box
    const int boxL = s.bx + btnW + gap, boxR = s.bx + s.bw;
    g_setRect(s.btn, s.bx, s.bx + btnW, s.by, s.by + s.bh, false);
    s.bShrunk = true;
    // the frame is as tall as the button; the edit box sits inside it (the stock gold dialog's proportions: more room on the left than the right)
    g_fpsL = boxL; g_fpsR = boxR; g_fpsT = s.by; g_fpsB = s.by + s.bh;
    g_setRect(g_fpsFrame, g_fpsL, g_fpsR, g_fpsT, g_fpsB, false);
    g_setRect(g_fpsEdit, boxL + 4, boxR - 3, s.by + 2, s.by + s.bh - 2, false);
    SetFpsBoxText(r.customText);
    static auto setAllow = Export<void(__thiscall*)(void*, bool)>("?SetAllowInput@UIEditBox@@QAEX_N@Z");
    g_fpsGrey = grey;
    if (setAllow) setAllow(g_fpsEdit, !grey);
    SetVis(g_fpsFrame, true);
    SetVis(g_fpsEdit, true);
    g_fpsOnPage = true;
}
void RefreshPage();
// The typed text becomes the row's value: digits only, clamped to 0..2000, shown clamped. Only while the row is on its Custom button
// (a text left over in the hidden box is never taken).
void FpsCommit() {
    const int ri = FpsRowIndex();
    if (!g_fpsEdit || ri < 0) return;
    const std::string typed = FpsBoxText();
    if (typed == g_fpsShown) return;
    g_fpsShown = typed;   // before RefreshPage puts the shown value back (it would find the box dirty again otherwise)
    Row& r = g_rows[ri];
    if (!r.typedMode) return;
    if (!typed.empty() && !GreyReason(ri)) {
        long n = 0;
        for (char c : typed) if (c >= '0' && c <= '9' && n < 100000) n = n * 10 + (c - '0');
        const long c = std::min(n, static_cast<long>(kFpsMax));
        const std::string text = std::to_string(c);
        r.customText = text;
        r.pending = text;
        r.changed = !SameValue(r.pending.c_str(), (r.saved.empty() ? std::string(r.g->def) : r.saved).c_str());
        g_helpRow = ri;
        ds2::log().Write("revivalui: %s typed '%s' -> %s%s%s", r.ref.c_str(), typed.c_str(), text.c_str(), n != c ? " (clamped)" : "", r.changed ? "" : " (as saved)");
    } else {
        ds2::log().Write("revivalui: %s typed '%s': %s", r.ref.c_str(), typed.c_str(), typed.empty() ? "empty, the value stays" : "greyed, ignored");
    }
    RefreshPage();
}

void ShowSlot(Slot& s) {
    if (s.row < 0) {
        for (void* w : {s.label, s.btn, s.slider, s.valText, s.sl, s.sr, s.st}) SetVis(w, false);
        if (s.bShrunk) { g_setRect(s.btn, s.bx, s.bx + s.bw, s.by, s.by + s.bh, false); s.bShrunk = false; }
        return;
    }
    Row& r = g_rows[s.row];
    const gen::Row& g = *r.g;
    const bool num = g.kind == gen::kNumber;
    const char* grey = GreyReason(s.row);
    SetVis(s.label, true);
    SetText(s.label, T(g.label));
    SetTextColor(s.label, grey ? Dim(g_labelColor) : g_labelColor);
    SetVis(s.btn, !num);
    for (void* w : {s.slider, s.valText, s.sl, s.sr, s.st}) SetVis(w, num);
    const std::string shown = r.offGrid ? (r.changed ? r.pending : r.saved) : r.choices[r.cur].text;
    if (num) {
        static auto setRange = Export<void(__thiscall*)(void*, int, int)>("?SetRange@UISlider@@QAEXHH@Z");
        static auto setValue = Export<void(__thiscall*)(void*, int, bool)>("?SetValue@UISlider@@QAEXH_N@Z");
        if (setRange && setValue) {
            // SetRange clamps the old position to the new range and notifies synchronously, while this slot already holds the new row:
            // that notify is the page's own doing (found with real mouse clicks: switching category wrote a MinPitch the player never set).
            g_settingSlider = true;
            setRange(s.slider, static_cast<int>(r.choices.size()) - 1, 0);
            setValue(s.slider, r.cur, false);   // no notification: this is the page setting the slider, not the player
            g_settingSlider = false;
        }
        SetText(s.valText, T(shown.c_str()));
        SetTextColor(s.valText, grey ? Dim(g_labelColor) : g_labelColor);
    } else {
        const bool box = g_fpsEdit && r.typedMode && IsFpsRef(r);   // the Frame rate row on its Custom button: the number box goes beside it
        if (box) PlaceFpsBox(s, r, grey != nullptr);
        else if (s.bShrunk) { g_setRect(s.btn, s.bx, s.bx + s.bw, s.by, s.by + s.bh, false); s.bShrunk = false; }
        SetText(s.btnText, T(shown.c_str()));
        SetTextColor(s.btnText, grey ? Dim(g_btnColor) : g_btnColor);   // greyed rows stay focusable (the help says why); a press changes nothing
    }
}
// The rows of the chosen category and page into the slots; the selector, the page strip and the help follow.
void ShowConfirm();
void RefreshPage() {
    if (!g_built) return;
    HideTip();
    FpsCommit();   // text typed in the Frame rate box is taken before the rows are laid out again
    SetVis(g_fpsFrame, false);
    SetVis(g_fpsEdit, false);   // ShowSlot shows them again on the slot that holds the Frame rate row
    g_fpsOnPage = false;
    if (g_confirm) { ShowConfirm(); return; }
    for (void* w : {g_catLabel, g_catPrev, g_catBtn, g_catNext}) SetVis(w, true);
    SetText(g_actText[0], T("Open log"));
    SetText(g_actText[1], T("Open game folder"));
    SetText(g_actText[2], T("Restore defaults"));
    SetVis(g_act[2], true);
    const std::vector<int> rows = CatRows(g_cat);
    const int n = static_cast<int>(rows.size()), pages = n ? (n + kSlots - 1) / kSlots : 1;
    if (g_page >= pages) g_page = pages - 1;
    if (g_page < 0) g_page = 0;
    for (int i = 0; i < kSlots; ++i) {
        const int idx = g_page * kSlots + i;
        g_slots[i].row = idx < n ? rows[idx] : -1;
        ShowSlot(g_slots[i]);
    }
    if (!g_fpsOnPage) g_fpsFocus = g_fpsClear = g_fpsBlur = false;   // no box on screen (another row, page or category, or the row left Custom): nothing holds the keyboard
    SetText(g_catBtnText, T(gen::kCategories[g_cat]));
    char buf[64];
    const int a = g_page * kSlots + 1, b = std::min(n, (g_page + 1) * kSlots);
    std::snprintf(buf, sizeof(buf), "%s %d-%d / %d", T("Settings"), a, b, n);
    SetText(g_pageLabel, buf);
    std::snprintf(buf, sizeof(buf), "%s %d / %d", T("Page"), g_page + 1, pages);
    SetText(g_pageBtnText, buf);
    g_pageCount = pages;
    for (void* w : {g_pageLabel, g_pagePrev, g_pageBtn, g_pageNext}) SetVis(w, pages > 1);
    UpdateHelp();
}
// Restore defaults asks first, in the page itself: the rows and strips give way to the question (the help lines) and two buttons, the first
// two of the action row ("Restore" / "Cancel"). Cancel changes nothing.
void ShowConfirm() {
    for (Slot& s : g_slots) { s.row = -1; ShowSlot(s); }
    for (void* w : {g_catLabel, g_catPrev, g_catBtn, g_catNext, g_pageLabel, g_pagePrev, g_pageBtn, g_pageNext, g_more, g_act[2]}) SetVis(w, false);
    const std::vector<std::string> lines = Wrap(std::string(T("Put every setting of this category back to its default? It is saved at once; the Cancel button of this window does not undo it.")), 3);
    for (int i = 0; i < 3; ++i) SetText(g_help[i], i < static_cast<int>(lines.size()) ? lines[i] : "");
    SetText(g_help[3], std::string(T("Category")) + ": " + T(gen::kCategories[g_cat]));
    SetText(g_actText[0], T("Restore"));
    SetText(g_actText[1], T("Cancel"));
}
void LoadAll() {
    for (Row& r : g_rows) LoadRowValue(r);
    g_loaded = true;
    g_confirm = false;
    g_cat = g_page = 0;   // every opening of the dialog starts at the first category
    g_helpRow = -1;
    RefreshPage();
}

constexpr const char* kVideo = "ui:interfaces:backend:options_video:options_video:";
// A template can be cloned twice: the children of a slider are named after the template (slider_gamma_slider_left, then
// slider_gamma_slider_gamma_slider_left) and a third clone gets no children at all. Six slider rows use three stock sliders, twice each.
constexpr const char* kSliderTpl[3] = {"ui:interfaces:backend:options_video:options_video:slider_gamma",
                                       "ui:interfaces:backend:options_audio:options_audio:slider_mastervolume",
                                       "ui:interfaces:backend:options_audio:options_audio:slider_musicvolume"};
// The page's windows are made once: a second build (the world makes its own "options") finds them by name and only lays them out again.
void* Clone(void* shell, const char* tpl, const char* name, const char* iface = "options_revival") {
    if (void* w = g_find(shell, name, iface)) return w;
    std::string t = std::strncmp(tpl, "ui:", 3) ? std::string(kVideo) + tpl : std::string(tpl);
    void* w = g_create(shell, iface, t.c_str(), name);
    if (!w) ds2::log().Write("revivalui: clone of %s failed", tpl);
    return w;
}

constexpr int kHelpPitch = 12;   // units between the help lines (the page's bottom: the room for the top margin comes from here)
int g_builtBx = INT_MIN, g_builtBy = INT_MIN;   // the stock panel's top-left when the page was built (FollowStockPanel)
void BuildPage(void* shell) {
    DetectLanguage(shell);
    if (!g_findIface(shell, "options_revival")) {
        GStr name("options_revival");
        g_addBlank(shell, name.p());
    }
    void* iface = g_findIface(shell, "options_revival");
    if (!iface) { g_failed = true; ds2::log().Write("FAIL revivalui: the blank interface was not made"); return; }
    // Geometry from the stock Video page (800x600 layout in the front end, 1024x768 in Broken World, shifted in the world): the panel's
    // top-left, and the label and button rectangles of the stock rows.
    void* sbg = g_find(shell, "options_bg", "options_video");
    void* slab = g_find(shell, "text_filtering", "options_video");
    void* sbtn = g_find(shell, "button_texture_filtering", "options_video");
    if (!sbg || !slab || !sbtn) { g_failed = true; ds2::log().Write("FAIL revivalui: the stock Video page was not found"); return; }
    const int bx = g_getPosX(sbg), by = g_getPosY(sbg);
    const float sc = g_getH(sbg) > 0 ? g_getH(sbg) / 294.0f : 1.0f;
    void* ssl = g_find(shell, "slider_gamma", "options_video");   // the stock slider (null = the numbers below are the 800x600 ones)
    const int lx = g_getPosX(slab), lw = g_getW(slab), lh = g_getH(slab), cx = g_getPosX(sbtn), cw = g_getW(sbtn), ch = g_getH(sbtn);
    ds2::log().Write("revivalui: stock geometry panel (%d,%d) scale %.2f label x %d w %d h %d, button x %d w %d h %d", bx, by, sc, lx, lw, lh, cx, cw, ch);
    {
        static auto getJ = Export<int(__thiscall*)(void*)>("?GetJustification@UIText@@QBE?AW4JUSTIFICATION@@XZ");
        static auto getC = Export<unsigned(__thiscall*)(void*)>("?GetColor@UIText@@QBEIXZ");
        if (getJ) ds2::log().Write("revivalui: stock label justification %d", getJ(slab));
        if (getC) { if (void* bt = ChildOf(g_findIface(shell, "options_video"), sbtn, "_text")) g_btnColor = getC(bt); g_labelColor = getC(slab); ds2::log().Write("revivalui: stock label color %08X", g_labelColor); }
    }
    auto P = [&](int units) { return static_cast<int>(units * sc); };
    if (void* b = Clone(shell, "options_bg", "rev_bg")) g_setRect(b, bx, bx + g_getW(sbg), by, by + g_getH(sbg), false);
    char nm[32];
    // A strip: a label in the label column and [<] [text] [>] in the button column. The two narrow buttons step, the wide one steps forward.
    auto strip = [&](const char* tag, int y, void*& label, void*& prev, void*& mid, void*& midText, void*& next) -> bool {
        const int aw = P(26), gap = P(3);
        std::snprintf(nm, sizeof(nm), "rev_%s_label", tag);
        label = Clone(shell, "text_filtering", nm);
        std::snprintf(nm, sizeof(nm), "rev_%s_prev", tag);
        prev = Clone(shell, "button_texture_filtering", nm);
        std::snprintf(nm, sizeof(nm), "rev_%s_mid", tag);
        mid = Clone(shell, "button_texture_filtering", nm);
        std::snprintf(nm, sizeof(nm), "rev_%s_next", tag);
        next = Clone(shell, "button_texture_filtering", nm);
        if (!label || !prev || !mid || !next) return false;
        g_setRect(label, lx, std::min(lx + lw, cx - 2 * gap - aw), y + (ch - lh) / 2, y + (ch - lh) / 2 + lh, false);
        g_setRect(prev, cx - gap - aw, cx - gap, y, y + ch, false);
        g_setRect(mid, cx, cx + cw, y, y + ch, false);
        g_setRect(next, cx + cw + gap, cx + cw + gap + aw, y, y + ch, false);
        midText = ChildOf(iface, mid, "_text");
        SetText(ChildOf(iface, prev, "_text"), "<");
        SetText(ChildOf(iface, next, "_text"), ">");
        return midText != nullptr;
    };
    // The page's top: the stock panel's dark area starts about a unit below options_bg's top edge (its border art), and the stock pages put their
    // first control 9 units under that edge. The category strip used to start 4 units under it, so at HudScale 2 its buttons were 8 pixels
    // from the border and in the 1:1 menus 4 (owner 2026-12-10, Broken World: "bleeds outside, off the top, and it's too close to the top";
    // the first row below was tight as well). The room comes from the bottom (strip gaps and help line pitch), never from the rows.
    int y = by + P(9);
    if (!strip("cat", y, g_catLabel, g_catPrev, g_catBtn, g_catBtnText, g_catNext)) { g_failed = true; ds2::log().Write("FAIL revivalui: the category strip was not made"); return; }
    SetText(g_catLabel, T("Category"));
    y += P(30);   // the strip's height (24) and a clear gap before the first row
    const int pitch = P(23);
    for (int i = 0; i < kSlots; ++i) {
        Slot& s = g_slots[i];
        std::snprintf(nm, sizeof(nm), "rev_label_%d", i);
        s.label = Clone(shell, "text_filtering", nm);
        std::snprintf(nm, sizeof(nm), "rev_btn_%d", i);
        s.btn = Clone(shell, "button_texture_filtering", nm);
        std::snprintf(nm, sizeof(nm), "rev_sld_%d", i);
        s.slider = Clone(shell, kSliderTpl[i / 2], nm);
        std::snprintf(nm, sizeof(nm), "rev_val_%d", i);
        s.valText = Clone(shell, "text_filtering", nm);
        if (!s.label || !s.btn || !s.slider || !s.valText) { g_failed = true; ds2::log().Write("FAIL revivalui: slot %d was not made", i); return; }
        g_setRect(s.label, lx, lx + lw, y + (ch - lh) / 2, y + (ch - lh) / 2 + lh, false);
        g_setRect(s.btn, cx, cx + cw, y, y + ch - 1, false);
        s.btnText = ChildOf(iface, s.btn, "_text");
        s.bx = cx; s.by = y; s.bw = cw; s.bh = ch - 1;   // the full button (the Frame rate row's button shrinks on its Custom button)
        s.bShrunk = false;
        // A slider like the stock Video page's (arrow, track with thumb, arrow), shortened so the value text fits to its right.
        const int arrow = ssl ? g_getPosX(ssl) - cx : 32, trackW = ssl ? g_getW(ssl) * 5 / 8 : 52, th = ssl ? g_getH(ssl) : 16;
        const int ty = y + (ch - th) / 2;
        g_setRect(s.slider, cx + arrow, cx + arrow + trackW, ty, ty + th, false);
        if (!LinkSlider(iface, s) || !s.btnText) {
            g_failed = true;
            ds2::log().Write("FAIL revivalui: slot %d has no buttons (slider %p left %p right %p thumb %p, button text %p)", i, s.slider, s.sl, s.sr, s.st, s.btnText);
            {
                const std::vector<void*> all = Windows(iface);
                ds2::log().Write("revivalui: interface holds %zu windows (count field %u)", all.size(), Rd<unsigned>(iface, 0x30));
                for (void* w : all)
                    ds2::log().Write("revivalui:   '%s' %p parent %p", WinName(w), w, Rd<void*>(w, 0x84));
            }
            DumpTree(iface, s.slider, "slider");
            DumpTree(iface, s.btn, "button");
            return;
        }
        const int tl = cx + 2 * arrow + trackW + P(6);
        g_setRect(s.valText, tl, tl + P(60), y + (ch - lh) / 2, y + (ch - lh) / 2 + lh, false);
        y += pitch;
    }
    {   // the Frame rate limit text box: the stock gold-amount edit box (digits only) in a stock inner frame; both optional (no box = the list alone, its Custom button is skipped)
        constexpr const char* kGold = "ui:interfaces:backend:gold_transfer:gold_transfer:";
        g_fpsFrame = Clone(shell, (std::string(kGold) + "gold_tbox").c_str(), "rev_fps_frame");
        g_fpsEdit = Clone(shell, (std::string(kGold) + "edit_gold").c_str(), "rev_fps_edit");
        if (g_fpsEdit && g_editGet && g_editSet) {
            static auto setMax = Export<void(__thiscall*)(void*, int)>("?SetMaxStringSize@UIEditBox@@QAEXH@Z");
            static auto setPerm = Export<void(__thiscall*)(void*, bool)>("?SetPermanentFocus@UIEditBox@@QAEX_N@Z");
            if (setMax) setMax(g_fpsEdit, 4);
            if (setPerm) setPerm(g_fpsEdit, false);
            SetVis(g_fpsEdit, false);
            SetVis(g_fpsFrame, false);
            ds2::log().Write("revivalui: Frame rate text box made (edit %p frame %p)", g_fpsEdit, g_fpsFrame);
        } else {
            ds2::log().Write("revivalui: Frame rate text box not made (clone %p, accessors %p %p): the list stays alone, Custom is skipped", g_fpsEdit, static_cast<void*>(g_editGet), static_cast<void*>(g_editSet));
            if (g_fpsEdit) SetVis(g_fpsEdit, false);
            g_fpsEdit = nullptr;
            if (g_fpsFrame) SetVis(g_fpsFrame, false);
        }
    }
    if (!strip("page", y, g_pageLabel, g_pagePrev, g_pageBtn, g_pageBtnText, g_pageNext)) { g_failed = true; ds2::log().Write("FAIL revivalui: the page strip was not made"); return; }
    y += P(24);
    {   // the action row: Open log, Open game folder, Restore defaults (widths follow the words)
        const int w[3] = {P(76), P(126), P(126)}, span = cx + cw - lx, gap = (span - w[0] - w[1] - w[2]) / 2;
        int x = lx;
        for (int i = 0; i < 3; ++i) {
            std::snprintf(nm, sizeof(nm), "rev_act_%d", i);
            g_act[i] = Clone(shell, "button_texture_filtering", nm);
            g_actText[i] = g_act[i] ? ChildOf(iface, g_act[i], "_text") : nullptr;
            if (!g_act[i] || !g_actText[i]) { g_failed = true; ds2::log().Write("FAIL revivalui: action button %d was not made", i); return; }
            g_setRect(g_act[i], x, x + w[i], y, y + ch - 2, false);
            x += w[i] + gap;
        }
        y += P(23);
        g_exclusive = !_stricmp(GetSetting("Display", "Mode").c_str(), "off") || !_stricmp(GetSetting("Display", "Mode").c_str(), "fullscreen");
    }
    // The help: four lines (three of the ini's comment, one saying when the change applies) across the page, left-aligned.
    static auto setJ = Export<void(__thiscall*)(void*, int)>("?SetJustification@UIText@@QAEXW4JUSTIFICATION@@@Z");
    int just = 0;
    {
        char e[16] = {};
        if (GetEnvironmentVariableA("DS2_REVIVALUI_JUST", e, sizeof(e))) just = std::atoi(e);   // test only: which enum value is "left"
    }
    for (int i = 0; i < 4; ++i) {
        std::snprintf(nm, sizeof(nm), "rev_help_%d", i);
        g_help[i] = Clone(shell, "text_filtering", nm);
        if (!g_help[i]) { g_failed = true; ds2::log().Write("FAIL revivalui: the help line %d was not made", i); return; }
        g_setRect(g_help[i], lx, i >= 2 ? cx + cw - P(104) : cx + cw, y, y + lh, false);   // lines 2 and 3 stop before the More button
        if (setJ) setJ(g_help[i], just);
        y += P(kHelpPitch);
    }
    g_more = Clone(shell, "button_texture_filtering", "rev_more");
    g_moreText = g_more ? ChildOf(iface, g_more, "_text") : nullptr;
    if (!g_more || !g_moreText) { g_failed = true; ds2::log().Write("FAIL revivalui: the More button was not made"); return; }
    g_setRect(g_more, cx + cw - P(100), cx + cw, y - P(kHelpPitch) + P(5), y - P(kHelpPitch) + P(19), false);   // beside the fourth line; nothing else is in its columns
    SetVis(g_more, false);
    // The tooltip: the page's own dark panel (a clone of the stock frame) and text lines like the help lines; made last so it draws on top.
    g_charW = (cx + cw - lx) / 60.0f * 1.12f;
    g_lineH = P(13); g_lblH = lh; g_pad = P(6);
    if (!g_findIface(shell, kTipIface)) { GStr n(kTipIface); g_addBlank(shell, n.p()); }
    // The dark fill: the Steam game's Options has a plain centre piece (background_05); Broken World's differently built dialog has
    // "background" (a plain panel that stretches to any rectangle). Not window_0 there: that is the dialog's whole frame (a 636x548
    // frame art with fixed-size edge pieces), and a rectangle smaller than its corners draws a slab of frame outside the tooltip
    // (Finoderi 2026-12-09, BW main menu, the category selector's 2-line tooltip). window_0 stays only as the last resort.
    for (const char* piece : {"background_05", "background", "window_0"}) {
        if (g_tipFill) break;
        const std::string t = std::string("ui:interfaces:backend:options:options:") + piece;
        g_tipFill = g_find(shell, "rev_tip_fill", kTipIface);
        if (!g_tipFill && g_find(shell, piece, "options")) g_tipFill = g_create(shell, kTipIface, t.c_str(), "rev_tip_fill");
        if (g_tipFill) ds2::log().Write("revivalui: tooltip fill cloned from %s", piece);
    }
    g_tipBg = Clone(shell, "options_bg", "rev_tip_bg", kTipIface);
    for (int i = 0; i < kTipLines; ++i) {
        std::snprintf(nm, sizeof(nm), "rev_tip_%d", i);
        g_tip[i] = Clone(shell, "text_filtering", nm, kTipIface);
        if (g_tip[i] && setJ) setJ(g_tip[i], just);
    }
    HideTip(true);
    ds2::log().Write("revivalui: page built, %d rows in %d categories", gen::kRowCount, gen::kCategoryCount);
    g_built = true;
    g_builtBx = bx;
    g_builtBy = by;
}

void ShowPage(void* shell, bool on) {
    HideTip();
    if (on == g_pageUp) return;
    g_fpsFocus = g_fpsClear = g_fpsBlur = false;
    GStr name("options_revival");
    if (on) {
        for (const char* p : {"options_video", "options_audio", "options_input", "options_game", "options_bindings", "options_item_filters"}) {
            GStr s(p);
            g_hideIface(shell, s.p());
        }
        g_showOnTop(shell, name.p());
    } else {
        g_hideIface(shell, name.p());
    }
    g_pageUp = on;
    ds2::log().Write("revivalui: page %s", on ? "shown" : "hidden");
}

Slot* SlotOf(void* w) {
    for (Slot& s : g_slots)
        if (w && s.row >= 0 && (s.btn == w || s.slider == w)) return &s;
    return nullptr;
}

// Asks every loaded Revival plugin (every module of the process that exports DS2ApplyLiveSetting; the first non-zero answer wins).
// 1 = applied now, -1 = the plugin owns the key but a restart is needed, 0 = no plugin took it. Rows that did not get a 1 are
// remembered in g_restartRows: the help line of such a row says that a restart is needed, whatever the row's class says.
// The engine fills its resource views from its own access-violation handler (the unhandled-exception filter), so a guard here must not take
// an access violation: it is passed on (a live apply that rebuilds the device runs d3dx code that faults on purpose, section 8 of the audit).
int PassAv(DWORD code) { return code == EXCEPTION_ACCESS_VIOLATION ? EXCEPTION_CONTINUE_SEARCH : EXCEPTION_EXECUTE_HANDLER; }
int CallLive(Live_t fn, const char* section, const char* key, const char* value) {   // (no objects here: __try)
    __try { return fn(section, key, value); } __except (PassAv(GetExceptionCode())) { return -2; }
}
__declspec(noinline) int AskPlugins(const char* section, const char* key, const char* value) {
    int answer = 0;
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPMODULE | TH32CS_SNAPMODULE32, GetCurrentProcessId());
    if (snap == INVALID_HANDLE_VALUE) return 0;
    MODULEENTRY32 me = {};
    me.dwSize = sizeof(me);
    for (BOOL ok = Module32First(snap, &me); ok && !answer; ok = Module32Next(snap, &me)) {
        Live_t fn = reinterpret_cast<Live_t>(GetProcAddress(me.hModule, "DS2ApplyLiveSetting"));
        if (!fn) continue;
        answer = CallLive(fn, section, key, value);
        if (answer == -2) { ds2::log().Write("FAIL revivalui: %s raised an exception in DS2ApplyLiveSetting", me.szModule); answer = -1; }
        if (answer) ds2::log().Write("revivalui: live [%s] %s=%s -> %d (%s)", section, key, value, answer, me.szModule);
    }
    CloseHandle(snap);
    if (!answer) ds2::log().Write("revivalui: live [%s] %s=%s -> no plugin took it", section, key, value);
    const std::string ref = std::string(section) + "." + key;
    if (answer == 1) g_restartRows.erase(ref); else g_restartRows.insert(ref);
    return answer;
}

void Apply() {
    HideTip();
    FpsCommit();   // OK pressed while the Frame rate box still holds typed text
    std::vector<std::pair<std::pair<std::string, std::string>, std::string>> ch;
    for (Row& r : g_rows)
        if (r.changed) ch.push_back({{r.g->section, r.g->key}, r.pending});
    g_loaded = false;   // the dialog is closing: the next opening reads the file again
    if (ch.empty()) { ds2::log().Write("revivalui: OK, nothing changed on the Revival page"); return; }
    if (!PutSettings(ch)) return;
    for (Row& r : g_rows) {
        if (!r.changed) continue;
        if (r.g->cls == gen::kLive) {
            const int res = AskPlugins(r.g->section, r.g->key, r.pending.c_str());
            if (res != 1) ds2::log().Write("revivalui: [%s] %s=%s saved; a restart is needed for it", r.g->section, r.g->key, r.pending.c_str());
        } else {
            g_restartRows.insert(r.ref);
            ds2::log().Write("revivalui: [%s] %s=%s saved; takes effect at the next game start", r.g->section, r.g->key, r.pending.c_str());
        }
        r.saved = r.pending;
        r.pending.clear();
        r.changed = false;
    }
}
void Discard() {
    HideTip();   // Cancel, or the dialog closed any other way: our page's unsaved choices are dropped; the file is not touched
    bool any = false;
    for (Row& r : g_rows)
        if (r.changed) { any = true; r.changed = false; r.pending.clear(); }
    if (any) ds2::log().Write("revivalui: unsaved choices on the Revival page dropped");
    g_loaded = false;
}

int PageCount() {
    const int n = static_cast<int>(CatRows(g_cat).size());
    return n ? (n + kSlots - 1) / kSlots : 1;
}

// ---- the action buttons -----------------------------------------------------------------------------------------------------------
bool g_noActivate;   // test only (DS2_REVIVALUI_NOACTIVATE): open windows minimised without taking the focus
// Exclusive fullscreen would hide the window we open: the game is minimised first. Borderless and window mode: just open.
void LeaveExclusive() {
    if (g_exclusive && g_wnd) { ds2::log().Write("revivalui: exclusive fullscreen: game minimised before opening a window"); ShowWindow(g_wnd, SW_MINIMIZE); }
}
std::string LogPath() {
    char env[2 * MAX_PATH] = {};
    if (GetEnvironmentVariableA("DS2REVIVAL_LOG", env, sizeof(env))) {
        const char* bar = std::strchr(env, '|');
        if (bar && GetFileAttributesA(bar + 1) != INVALID_FILE_ATTRIBUTES) return bar + 1;
    }
    std::string dir = g_plugin.ini;
    dir = dir.substr(0, dir.rfind('\\') == std::string::npos ? 0 : dir.rfind('\\'));
    for (const char* rel : {"\\scripts\\logs\\DS2Revival.log", "\\scripts\\logs\\DS2Revival.bw.log", "\\Broken World\\scripts\\logs\\DS2Revival.bw.log"})
        if (GetFileAttributesA((dir + rel).c_str()) != INVALID_FILE_ATTRIBUTES) return dir + rel;
    return "";
}
HANDLE Open(const std::string& what, bool folder) {   // returns the started process (test cleanup by exact PID) or null
    SHELLEXECUTEINFOA e = {};
    e.cbSize = sizeof(e);
    e.fMask = SEE_MASK_NOCLOSEPROCESS | SEE_MASK_FLAG_NO_UI;
    e.lpVerb = folder ? "explore" : "open";
    e.lpFile = what.c_str();
    e.nShow = g_noActivate ? 7 /*SW_SHOWMINNOACTIVATE*/ : SW_SHOWNORMAL;
    if (!ShellExecuteExA(&e) && !folder) {   // no program for .log: the plain editor
        e.lpVerb = nullptr; e.lpFile = "notepad.exe"; e.lpParameters = what.c_str();
        if (!ShellExecuteExA(&e)) { ds2::log().Write("revivalui: could not open %s (error %lu)", what.c_str(), GetLastError()); return nullptr; }
    }
    if (e.hProcess) ds2::log().Write("revivalui: opened %s (process %lu)", what.c_str(), GetProcessId(e.hProcess));
    else ds2::log().Write("revivalui: opened %s", what.c_str());
    return e.hProcess;
}
void DoRestore() {
    std::vector<std::pair<std::pair<std::string, std::string>, std::string>> ch;
    std::vector<int> idx = CatRows(g_cat, true);
    for (int i : idx) {
        Row& r = g_rows[i];
        r.changed = false; r.pending.clear();
        if (!r.saved.empty() && !SameValue(r.saved.c_str(), r.g->def)) ch.push_back({{r.g->section, r.g->key}, r.g->def});
    }
    if (!ch.empty() && !PutSettings(ch)) return;
    for (const auto& c : ch)
        if (Row* r = FindRow((c.first.first + "." + c.first.second).c_str())) {
            if (r->g->cls == gen::kLive) AskPlugins(c.first.first.c_str(), c.first.second.c_str(), c.second.c_str());
            else g_restartRows.insert(r->ref);
        }
    for (int i : idx) LoadRowValue(g_rows[i]);
    ds2::log().Write("revivalui: restored the defaults of category %s: %zu settings written", gen::kCategories[g_cat], ch.size());
}
void OnAction(int i, void* shell) {
    (void)shell;
    if (g_confirm) {
        if (i == 0) DoRestore(); else ds2::log().Write("revivalui: restore defaults cancelled; nothing changed");
        g_confirm = false;
        RefreshPage();
        return;
    }
    if (i == 0) {
        const std::string log = LogPath();
        LeaveExclusive();
        Open(log.empty() ? std::string(g_plugin.ini).substr(0, std::string(g_plugin.ini).rfind('\\')) : log, log.empty());
    } else if (i == 1) {
        LeaveExclusive();
        Open(std::string(g_plugin.ini).substr(0, std::string(g_plugin.ini).rfind('\\')), true);
    } else {
        g_confirm = true;
        ds2::log().Write("revivalui: restore defaults of %s: asking", gen::kCategories[g_cat]);
        RefreshPage();
    }
}

// The row holds r.cur now (a press, a slider move, a reset): that is the player's choice: unsaved state, restart note, greying and help follow.
void CommitChoice(Row& r) {
    r.offGrid = false;
    if (IsFpsCustom(r)) {   // the Frame rate row's Custom button: the row keeps the value it had until a number is typed; the box starts from it
        const std::string prior = EffectiveValue(r);
        if (!r.typedMode) r.customText = CustomBoxFor(prior);   // 60 stays 60; No limit / Monitor rate (named values) start an empty box
        r.typedMode = true;
        r.pending = prior;
    } else {
        r.typedMode = false;
        r.pending = r.choices[r.cur].value;
    }
    const std::string was = r.saved.empty() && r.g->kind != gen::kNumber ? std::string(r.g->def) : r.saved;
    r.changed = !SameValue(r.pending.c_str(), was.c_str());
    ds2::log().Write("revivalui: %s -> %s%s", r.ref.c_str(), r.pending.c_str(), r.changed ? "" : " (as saved)");
    RefreshPage();   // the rows that depend on this one grey or un-grey, the help follows
}
// A double-click on a slider (track or thumb) puts the setting back to its default. Seen by the message hook, done at the next frame
// (after the click's own move of the slider, so the end result is the default).
int g_dblSlot = -1, g_dblArmed = -1;
DWORD g_dblAt;   // when the second click was released; the reset waits kDblSettleMs so the click's own slider move (it can arrive a frame later) is over
constexpr DWORD kDblSettleMs = 300;
void ResetSliderToDefault(int slot) {
    Slot& s = g_slots[slot];
    if (s.row < 0 || GreyReason(s.row)) return;
    Row& r = g_rows[s.row];
    const int d = DefaultIndex(s.row);
    if (d < 0) return;
    g_helpRow = s.row;
    r.cur = d;
    ds2::log().Write("revivalui: [%s] %s reset to default by double-click", r.g->section, r.g->key);
    CommitChoice(r);
}

// A notify from a window of ours. True = taken (the stock handler must not run).
bool OnNotify(const char* notify, void* window, void* shell) {
    if (!window) return false;
    if (window == g_tab) {
        ds2::log().Write("revivalui: Revival tab pressed (%s)", notify);
        if (!g_built) BuildPage(shell);
        if (!g_built) {   // could not make the page: take the tab away; the clone's own message ("show_options_game") shows the Game page
            if (g_tab) g_setVisible(g_tab, false);
            return false;
        }
        if (!g_loaded) LoadAll();
        ShowPage(shell, true);
        return true;
    }
    if (!g_built) return false;
    if (g_fpsEdit && window == g_fpsEdit) { g_fpsEnterAt = GetTickCount(); g_fpsFocus = false; FpsCommit(); RefreshPage(); return true; }   // Enter in the Frame rate box (the template's own notify): take it, the gold dialog's handler must not run
    for (int i = 0; i < 3; ++i)
        if (window == g_act[i]) { OnAction(i, shell); return true; }
    if (window == g_more) { ++g_helpPage; UpdateHelp(); ds2::log().Write("revivalui: help page %d", g_helpPage + 1); return true; }
    if (window == g_catPrev || window == g_catNext || window == g_catBtn) {
        g_cat = (g_cat + (window == g_catPrev ? gen::kCategoryCount - 1 : 1)) % gen::kCategoryCount;
        g_page = 0;
        g_helpRow = kHelpCat;   // the mouse is on the selector: its line stays
        ds2::log().Write("revivalui: category %s", gen::kCategories[g_cat]);
        RefreshPage();
        return true;
    }
    if (window == g_pagePrev || window == g_pageNext || window == g_pageBtn) {
        const int pages = PageCount();
        g_page = (g_page + (window == g_pagePrev ? pages - 1 : 1)) % pages;
        g_helpRow = kHelpPage;   // the mouse (or the pad) is on the strip: its line stays
        ds2::log().Write("revivalui: page %d of %d", g_page + 1, pages);
        RefreshPage();
        return true;
    }
    if (Slot* s = SlotOf(window)) {
        if (g_settingSlider) return true;   // the page's own SetRange / SetValue, not the player
        Row& r = g_rows[s->row];
        g_helpRow = s->row;
        if (GreyReason(s->row)) {   // no effect with the other choices: the press is taken, nothing changes, the help says why
            ds2::log().Write("revivalui: %s is greyed; press ignored", r.ref.c_str());
            ShowSlot(*s);
            UpdateHelp();
            return true;
        }
        if (window == s->slider) {   // the slider moved (mouse drag, click, arrows, pad): read where it is now
            static auto getValue = Export<ThisInt_t>("?GetValue@UISlider@@QAEHXZ");
            int v = getValue ? getValue(s->slider) : r.cur;
            if (v < 0) v = 0;
            if (v >= static_cast<int>(r.choices.size())) v = static_cast<int>(r.choices.size()) - 1;
            if (v == r.cur) { UpdateHelp(); return true; }
            r.cur = v;
        } else {
            r.cur = (r.cur + 1) % static_cast<int>(r.choices.size());
            if (!g_fpsEdit && IsFpsCustom(r)) r.cur = 0;   // no number box could be made: the Custom button would do nothing, so it is skipped
        }
        CommitChoice(r);
        return true;
    }
    return false;
}

// ---- the UI event dispatcher ---------------------------------------------------------------------------------------------------------
// SendNotify (exported) ends in "call getter; mov edx,[eax]; ... call [edx+0x28]": the getter is `mov eax,[global]; ret`, so the
// dispatcher object is the global's value; slot 10 (offset 0x28) is Notify(gpstring const&, UIWindow*).
void* FindDispatcher() {
    const BYTE* f = Export<const BYTE*>("?SendNotify@UIShell@@AAEXPBD00@Z");
    if (!f) return nullptr;
    bool slotCall = false;
    const BYTE* getter = nullptr;
    for (int i = 0; i < 0x60; ++i) {
        if (!getter && f[i] == 0xE8) {
            const BYTE* t = f + i + 5 + *reinterpret_cast<const LONG*>(f + i + 1);
            if (t[0] == 0xA1 && t[5] == 0xC3) getter = t;
        }
        if (f[i] == 0xFF && f[i + 1] == 0x52 && f[i + 2] == 0x28) slotCall = true;
    }
    if (!getter || !slotCall) return nullptr;
    return **reinterpret_cast<void***>(const_cast<BYTE*>(getter) + 1);
}
void __fastcall HookedNotify(void* self, void*, const char** notify, void* window);
ds2::VtableHook g_notifyHook(10, reinterpret_cast<void*>(HookedNotify));
// The message sink (the same object, slot 4: OnWindowMessage(message, window)). The arrows of a slider cloned from a stock one post
// "button pressed" (message 9) and nothing else: the stock slider template gives them no "step the parent" message of their own (the
// stock page's arrows are served by that page's own code, which a clone does not have). So a press of one of our slider arrows steps
// the slider here by one position, through SetValue with notification, the same path as a track click (message 0x57 and the
// slider's change notify, which OnNotify already reads). Found with the message log below (DS2_REVIVALUI_TEST): a click on an arrow
// gave messages 11, 3, 4, 9, 11, 12 from the arrow, none to the slider.
void __fastcall HookedMsg(void* self, void*, const unsigned* m, void* window);
ds2::VtableHook g_msgHook(4, reinterpret_cast<void*>(HookedMsg));
bool g_logMsgs;
void __fastcall HookedMsg(void* self, void*, const unsigned* m, void* window) {
    if (m && window && !g_failed && g_built) {
        if (g_logMsgs) {
            const char* n = WinName(window);
            if (std::strstr(n, "rev_") || std::strstr(n, "slider") || std::strstr(n, "button_ok")) ds2::log().Write("revivalui: msg %u from '%s' (%p)", m[0], n, window);
        }
        if (m[0] == 3 && g_fpsEdit) {   // a press: on the Frame rate box it takes the keyboard (the old text goes, so a number can be typed at once); anywhere else it ends the typing
            // One press reaches every window under the pointer (the box, its frame, the panel, the dialog): the box lost the keyboard only
            // when a press came that did not include the box (Tick compares the two times).
            if (window == g_fpsEdit || window == g_fpsFrame) {
                g_fpsBoxAt = GetTickCount();
                if (!g_fpsFocus) { g_fpsFocus = true; g_fpsClear = true; }
            } else {
                g_fpsOtherAt = GetTickCount();
            }
        }
        if (m[0] == 3 && g_tipUp) { HideTip(); g_tipClick = true; }
        if (m[0] == 4 && g_dblArmed >= 0) { g_dblSlot = g_dblArmed; g_dblArmed = -1; g_dblAt = GetTickCount(); }
        if (m[0] == 3) {   // a press: two on the same slider's track or thumb within the system's double-click time = reset to default
            static int lastSlot = -1;
            static DWORD lastAt;
            int hit = -1;
            for (int i = 0; i < kSlots; ++i)
                if (g_slots[i].row >= 0 && g_slots[i].slider && (window == g_slots[i].slider || window == g_slots[i].st) && gen::kRows[g_slots[i].row].kind == gen::kNumber) hit = i;
            const DWORD now = GetTickCount();
            if (hit >= 0 && hit == lastSlot && now - lastAt <= GetDoubleClickTime()) { g_dblArmed = hit; lastSlot = -1; }   // done when the button is released: the click's own move of the slider comes with the release
            else { lastSlot = hit; lastAt = now; }
        }
        if (m[0] == 9) {
            for (Slot& s : g_slots) {
                if (s.row < 0 || !s.slider || (window != s.sl && window != s.sr)) continue;
                static auto getValue = Export<ThisInt_t>("?GetValue@UISlider@@QAEHXZ");
                static auto setValue = Export<void(__thiscall*)(void*, int, bool)>("?SetValue@UISlider@@QAEXH_N@Z");
                if (getValue && setValue && !GreyReason(s.row)) {
                    const int v = getValue(s.slider) + (window == s.sr ? 1 : -1);
                    if (v >= 0 && v < static_cast<int>(g_rows[s.row].choices.size())) setValue(s.slider, v, true);
                }
                break;
            }
        }
    }
    g_msgHook.Original<void(__thiscall*)(void*, const unsigned*, void*)>(self)(self, m, window);
}
// Enter / Escape pressed in the Frame rate box also reach the dialog's own OK / Cancel (their onenter / onescape): with the keyboard in
// the box they only finish the typing (Enter applies the number, Escape drops it). A mouse press elsewhere within a second is a real click.
bool FpsKeyFinish(const char* n) {
    const bool ok = !std::strcmp(n, "set_options"), cancel = !std::strcmp(n, "cancel_options");
    if (!(ok || cancel) || !g_fpsEdit || !g_pageUp || !g_built) return false;
    if (!(g_fpsFocus || GetTickCount() - g_fpsEnterAt < 300) || GetTickCount() - g_fpsOtherAt <= 1000) return false;
    g_fpsFocus = false;
    if (cancel) g_fpsShown = FpsBoxText();   // the typed text is dropped: the row's own value goes back into the box
    else FpsCommit();
    ds2::log().Write("revivalui: %s in the Frame rate box: typing %s, the dialog stays", ok ? "Enter" : "Escape", ok ? "applied" : "dropped");
    RefreshPage();
    return true;
}
void __fastcall HookedNotify(void* self, void*, const char** notify, void* window) {
    const char* n = notify && *notify ? *notify : "";
    if (!g_failed && g_tab) {
        if (std::strncmp(n, "modal_", 6) && std::strncmp(n, "dialog_box_", 11)) ds2::log().Detail("revivalui: notify '%s' from '%s' (%p)", n, WinName(window), window);
        __try {
            if (OnNotify(n, window, Shell())) return;
            if (FpsKeyFinish(n)) return;
            if (!std::strncmp(n, "show_options_", 13) && g_pageUp) ShowPage(Shell(), false);   // another stock tab: the stock handler shows its page
            if (!std::strcmp(n, "set_options")) { Apply(); ShowPage(Shell(), false); }
            if (!std::strcmp(n, "cancel_options")) { Discard(); ShowPage(Shell(), false); }
        } __except (PassAv(GetExceptionCode())) {
            g_failed = true;
            ds2::log().Write("FAIL revivalui: exception %08lX while handling '%s'; the page is off for this run", GetExceptionCode(), n);
        }
    }
    g_notifyHook.Original<Notify_t>(self)(self, notify, window);
}

// ---- the tabs ------------------------------------------------------------------------------------------------------------------
// Five tabs have to fit where the stock four are (the frame's inner edge): all five share the stock tabs' span, so the stock tabs get
// narrower by a fifth. A tab's label window is a child with its own rectangle; it keeps its place inside the tab (the stock proportions,
// read from the first stock tab before anything is moved). Everything is derived from the live windows, so it follows the front end,
// the world's shifted layout, Broken World's 1024x768 layout and any HUD scale.
bool LayoutTabs(void* shell, void* opt) {
    static const char* const stock[4] = {"video", "audio", "input", "game"};
    void* tab[5];
    void* txt[5];
    char nm[40];
    for (int i = 0; i < 4; ++i) {
        std::snprintf(nm, sizeof(nm), "tab_%s", stock[i]);
        tab[i] = g_find(shell, nm, "options");
        std::snprintf(nm, sizeof(nm), "tab_%s_text", stock[i]);
        txt[i] = g_find(shell, nm, "options");
        if (!tab[i] || !txt[i]) return false;
    }
    tab[4] = g_tab;
    txt[4] = ChildOf(opt, g_tab, "_text");
    if (!txt[4]) return false;
    const int x0 = g_getPosX(tab[0]), x1 = g_getPosX(tab[3]) + g_getW(tab[3]), w0 = g_getW(tab[0]);
    if (w0 <= 0 || x1 <= x0) return false;
    // the label's offsets inside its tab, as fractions of the tab's width (taken from the stock "Video" tab)
    const float fl = static_cast<float>(g_getPosX(txt[0]) - g_getPosX(tab[0])) / w0;
    const float fr = static_cast<float>(g_getPosX(txt[0]) + g_getW(txt[0]) - g_getPosX(tab[0])) / w0;
    const int span = x1 - x0;
    for (int i = 0; i < 4; ++i) {
        const std::string t = GetText(txt[i]);
        ds2::log().Write("revivalui: stock tab text %d = '%s' (first bytes %02X %02X)", i, t.c_str(), t.size() > 0 ? static_cast<unsigned char>(t[0]) : 0, t.size() > 1 ? static_cast<unsigned char>(t[1]) : 0);
    }
    ds2::log().Write("revivalui: tabs span x %d..%d (stock width %d), label offsets %.2f..%.2f", x0, x1, w0, fl, fr);
    for (int i = 0; i < 5; ++i) {
        const int L = x0 + span * i / 5, R = x0 + span * (i + 1) / 5, w = R - L;
        const int ref = i < 4 ? i : 3;   // the new tab's own rectangle is the template's (front-end) one: take the height from the stock "Game" tab
        const int ty = g_getPosY(tab[ref]), th = g_getH(tab[ref]);
        const int cy = g_getPosY(txt[ref]), ch = g_getH(txt[ref]);
        g_setRect(tab[i], L, R, ty, ty + th, false);
        g_setRect(txt[i], L + static_cast<int>(w * fl), L + static_cast<int>(w * fr), cy, cy + ch, false);
    }
    return true;
}

// ---- test hook ------------------------------------------------------------------------------------------------------------------
// Only when the environment variable DS2_REVIVALUI_TEST is set (tests, never in a player's game): a file "revivalui_test.cmd" next to the
// settings file is read once per frame and deleted; "options" does what the Options button does (notify "options"), "page" presses the
// Revival tab. It lets a test open the page where the harness's virtual mouse cannot hit the buttons (a world rendered larger than the window).
bool g_testHook;
void* FindDispatcher();
const void* MsgStr(bool ok) { static GStr* a = new GStr("set_options"); static GStr* b = new GStr("cancel_options"); return ok ? a->p() : b->p(); }
const void* OptionsStr() { static GStr* g = new GStr("options"); return g->p(); }
void* OptionsSender(void* shell) {   // the front end's handler wants the button that sent the message: the main menu's "options" button, found by name
    for (const char* in : {"main_menu", "frontend", "front_end", "main", "in_game_menu"}) {
        void* ifc = g_findIface(shell, in);
        if (!ifc) continue;
        for (void* w : Windows(ifc)) {
            const char* n = WinName(w);
            if (std::strstr(n, "options") && !std::strstr(n, "text")) { ds2::log().Write("revivalui: test: sender '%s' in '%s'", n, in); return w; }
        }
    }
    return nullptr;
}
void LogRects(void* shell) {   // test only: where the page's controls are (interface coordinates, centres), for the mouse test
    auto one = [&](const char* name, void* w) {
        if (w) ds2::log().Write("revivalui: rect %s %d %d (%dx%d)", name, g_getPosX(w) + g_getW(w) / 2, g_getPosY(w) + g_getH(w) / 2, g_getW(w), g_getH(w));
    };
    one("cat_prev", g_catPrev); one("cat_mid", g_catBtn); one("cat_next", g_catNext);
    one("page_prev", g_pagePrev); one("page_next", g_pageNext); one("more", g_more);
    for (int i = 0; i < 3; ++i) { char n[16]; std::snprintf(n, sizeof(n), "act%d", i); one(n, g_act[i]); }
    for (int i = 0; i < kSlots; ++i) {
        char n[24];
        std::snprintf(n, sizeof(n), "slot%d_btn", i); one(n, g_slots[i].btn);
        std::snprintf(n, sizeof(n), "slot%d_left", i); one(n, g_slots[i].sl);
        std::snprintf(n, sizeof(n), "slot%d_right", i); one(n, g_slots[i].sr);
        std::snprintf(n, sizeof(n), "slot%d_thumb", i); one(n, g_slots[i].st);
    }
    one("fps_edit", g_fpsEdit); one("fps_frame", g_fpsFrame);
    one("ok", g_find(shell, "button_ok", "options")); one("cancel", g_find(shell, "button_cancel", "options")); one("tab_revival", g_tab);
}
void BumpSlider(const Slot& s) {   // test only: a slider moves one position first, as the pad's Right does
    if (s.row < 0 || gen::kRows[s.row].kind != gen::kNumber || GreyReason(s.row)) return;
    static auto setValue = Export<void(__thiscall*)(void*, int, bool)>("?SetValue@UISlider@@QAEXH_N@Z");
    if (setValue) setValue(s.slider, (g_rows[s.row].cur + 1) % static_cast<int>(g_rows[s.row].choices.size()), false);
}
void ShowTip(int row, int fakeX, int fakeY);
void DumpWindows(void* shell) {
        for (const char* in : {"options", "options_video", "options_game"})
            for (void* w : Windows(g_findIface(shell, in)))
                ds2::log().Write("revivalui: dump %s '%s' %p parent %p (%d,%d) %dx%d order %d", in, WinName(w), w, Rd<void*>(w, 0x84), g_getPosX(w), g_getPosY(w), g_getW(w), g_getH(w), Export<ThisInt_t>("?GetDrawOrder@UIWindow@@QBEHXZ")(w));
}
__declspec(noinline) void PressRevivalTab(void* shell) {   // (own function: __try cannot share one with objects that need unwinding)
    __try { OnNotify("show_options_game", g_tab, shell); } __except (EXCEPTION_EXECUTE_HANDLER) { g_failed = true; }
}
void TestCommands(void* shell) {
    char path[MAX_PATH];
    std::snprintf(path, sizeof(path), "%s", g_plugin.ini);
    char* slash = std::strrchr(path, '\\');
    if (!slash) return;
    strcpy_s(slash + 1, 24, "revivalui_test.cmd");
    FILE* f = nullptr;
    fopen_s(&f, path, "rb");
    if (!f) return;
    char cmd[96] = {};
    std::fread(cmd, 1, sizeof(cmd) - 1, f);
    std::fclose(f);
    std::remove(path);
    ds2::log().Write("revivalui: test command '%.8s'", cmd);
    if (!std::strncmp(cmd, "options", 7)) {
        void* d = FindDispatcher();
        const char** s = reinterpret_cast<const char**>(const_cast<void*>(OptionsStr()));
        void* from = OptionsSender(shell);
        if (d) (*reinterpret_cast<Notify_t**>(d))[10](d, s, from ? from : g_find(shell, "tab_video", "options"));
    } else if (!std::strncmp(cmd, "row", 3) && cmd[3] >= '0' && cmd[3] <= '5' && g_built) {   // press slot N (0-based) of the page shown
        const Slot& s = g_slots[cmd[3] - '0'];
        BumpSlider(s);
        OnNotify("", s.slider && s.row >= 0 && gen::kRows[s.row].kind == gen::kNumber ? s.slider : s.btn, shell);
    } else if (!std::strncmp(cmd, "cat", 3) && g_built) {   // next category
        OnNotify("", g_catNext, shell);
    } else if (!std::strncmp(cmd, "act", 3) && cmd[3] >= '0' && cmd[3] <= '2' && g_built) {   // press action button N
        OnNotify("", g_act[cmd[3] - '0'], shell);
    } else if (!std::strncmp(cmd, "live ", 5)) {   // test only: "live Section Key Value" asks the plugins as OK would (no row, no ini)
        char sec[40] = {}, key[40] = {}, val[40] = {};
        if (sscanf_s(cmd + 5, "%39s %39s %39s", sec, 40, key, 40, val, 40) == 3) AskPlugins(sec, key, val);
    } else if (!std::strncmp(cmd, "fpsfocus", 8) && g_fpsEdit && g_built) {   // test only: the box takes the keyboard as a click on it does (the front end's mouse is not reachable by the harness)
        static auto give = Export<void(__thiscall*)(void*)>("?GiveFocus@UIEditBox@@QAEXXZ");
        if (give) give(g_fpsEdit);
        g_fpsFocus = true;
        g_fpsClear = true;
    } else if (!std::strncmp(cmd, "dump", 4)) {
        DumpWindows(shell);
    } else if (!std::strncmp(cmd, "tipat", 5) && g_built) {   // tooltip of the first slot's row as if the mouse were at X Y
        int x = 0, y = 0;
        sscanf_s(cmd + 5, "%d %d", &x, &y);
        HideTip();
        ShowTip(g_slots[0].row, x, y);
    } else if (!std::strncmp(cmd, "tipcat", 6) && g_built) {   // tooltip of the category selector / page strip ("tipcat c X Y" or "tipcat p X Y") as if the mouse were at X Y
        int x = 0, y = 0;
        char which[4] = {};
        sscanf_s(cmd + 6, "%3s %d %d", which, 4, &x, &y);
        HideTip();
        ShowTip(which[0] == 'p' ? kHelpPage : kHelpCat, x, y);
    } else if (!std::strncmp(cmd, "rects", 5) && g_built) {
        LogRects(shell);
    } else if (!std::strncmp(cmd, "more", 4) && g_built) {
        OnNotify("", g_more, shell);
    } else if (!std::strncmp(cmd, "next", 4) && g_built) {   // next page
        OnNotify("", g_pageNext, shell);
    } else if (!std::strncmp(cmd, "show", 4)) {   // show the Options interface itself (the front end's Options button did not answer the harness)
        g_showOnTop(shell, OptionsStr());
    } else if (!std::strncmp(cmd, "ok", 2) || !std::strncmp(cmd, "cancel", 6)) {   // what the OK / Cancel buttons send
        void* d = FindDispatcher();
        const void* m = cmd[0] == 'o' ? MsgStr(true) : MsgStr(false);
        if (d) (*reinterpret_cast<Notify_t**>(d))[10](d, reinterpret_cast<const char**>(const_cast<void*>(m)), g_find(shell, cmd[0] == 'o' ? "button_ok" : "button_cancel", "options"));
    } else if (!std::strncmp(cmd, "page", 4) && g_tab && !g_failed) {
        PressRevivalTab(shell);
    }
}

// ---- the mouse over a row ---------------------------------------------------------------------------------------------------------
// Which row the mouse is over: any part of it (label, button, slider track / thumb / arrows, value text). The engine keeps a rollover flag
// per window (UIWindow::GetRollover); windows that are hidden are never "rolled over".
bool Over(void* w) {
    static auto f = Export<GetBool_t>("?FUBI_RENAME_GetRollover@UIWindow@@QAE_NXZ");
    return w && f && f(w);
}
int HoveredRow() {
    for (const Slot& s : g_slots) {
        if (s.row < 0) continue;
        for (void* w : {s.label, s.btn, s.slider, s.valText, s.sl, s.sr, s.st})
            if (Over(w)) return s.row;
    }
    return -1;
}
int HoveredStrip() {   // the category selector or the page strip (label, arrows, button): its help line, else -1
    for (void* w : {g_catLabel, g_catPrev, g_catBtn, g_catBtnText, g_catNext})
        if (Over(w)) return kHelpCat;
    if (g_pageCount > 1)   // hidden on a one-page category: a stale rollover there must not show its line
        for (void* w : {g_pageLabel, g_pagePrev, g_pageBtn, g_pageBtnText, g_pageNext})
            if (Over(w)) return kHelpPage;
    return -1;
}

void ShowTip(int row, int fakeX, int fakeY) {   // fake*: test only, a pretend mouse position (the edge tests)
    if (!g_tipBg || !g_tipFill || !g_tip[0] || (row < 0 && !IsStripHelp(row))) return;
    const bool cat = IsStripHelp(row);
    const Row* rp = cat ? nullptr : &g_rows[row];
    std::vector<std::string> L;
    if (cat) {
        for (const std::string& l : Wrap(T(row == kHelpCat ? kCatHelp : kPageHelp), 5, false, kTipChars)) L.push_back(l);
    } else {
    const Row& r = *rp;
    const gen::Row& g = *r.g;
    L.push_back(T(g.label));
    L.push_back(std::string("[") + g.section + "] " + g.key);
    L.push_back(std::string(T("Default: ")) + T(DefaultShown(row).c_str()));
    L.push_back(std::string(T("Now: ")) + T(ShownNow(r).c_str()) + (r.changed ? T(" (unsaved)") : ""));
    L.push_back(g.cls == gen::kLive ? T("Applies at once.") : T("Applies at the next game start."));
    if (const char* why = GreyReason(row))
        for (const std::string& l : Wrap(std::string(T("No effect now: ")) + why, 3, false, kTipChars)) L.push_back(l);
    for (const std::string& l : Wrap(g.help, 5, false, kTipChars)) L.push_back(l);
    }
    if (L.size() > static_cast<size_t>(kTipLines)) L.resize(kTipLines);
    size_t longest = 0;
    for (const std::string& l : L) longest = std::max(longest, l.size());
    static auto mx = Export<ThisInt_t>("?GetMouseX@UIShell@@QBEHXZ"), my = Export<ThisInt_t>("?GetMouseY@UIShell@@QBEHXZ");
    static auto sw = Export<ThisInt_t>("?GetScreenWidth@UIShell@@QBEHXZ"), sh = Export<ThisInt_t>("?GetScreenHeight@UIShell@@QBEHXZ");
    void* shell = Shell();
    if (!mx || !my || !sw || !sh || !shell) return;
    const int W = static_cast<int>(std::max<size_t>(longest, 16) * g_charW) + 2 * g_pad, H = static_cast<int>(L.size()) * g_lineH + 2 * g_pad + g_pad / 2;   // the font sits slightly high in its line: a little more room below
    const int m_x = fakeX >= 0 ? fakeX : mx(shell), m_y = fakeY >= 0 ? fakeY : my(shell), SW = sw(shell), SH = sh(shell), off = g_pad * 2;
    // next to the mouse (right and below, so it never covers the pointer or the row), flipped to the other side near an edge, then clamped
    int x = m_x + off, y = m_y + off;
    if (x + W > SW) x = m_x - off - W;
    if (y + H > SH) y = m_y - off - H;
    x = std::max(0, std::min(x, SW - W));
    y = std::max(0, std::min(y, SH - H));
    // The Frame rate box shows through the tooltip although the tooltip's interface is on top (Finoderi 2026-12-07: its "116" over the
    // Window mode tooltip; why the edit box draws later is not known). It is hidden while a tooltip covers it, unless it is being typed in.
    if (g_fpsOnPage && !g_fpsFocus && x < g_fpsR && g_fpsL < x + W && y < g_fpsB && g_fpsT < y + H) {
        SetVis(g_fpsFrame, false);
        SetVis(g_fpsEdit, false);
        g_fpsUnderTip = true;
    }
    g_setRect(g_tipFill, x, x + W, y, y + H, false);
    g_setRect(g_tipBg, x, x + W, y, y + H, false);
    SetVis(g_tipFill, true);
    SetVis(g_tipBg, true);
    for (int i = 0; i < kTipLines; ++i) {
        if (i < static_cast<int>(L.size())) {
            g_setRect(g_tip[i], x + g_pad, x + W - g_pad, y + g_pad + i * g_lineH, y + g_pad + i * g_lineH + g_lineH, false);
            SetText(g_tip[i], L[i]);
            SetVis(g_tip[i], true);
        } else {
            SetVis(g_tip[i], false);
        }
    }
    { GStr n(kTipIface); g_showOnTop(shell, n.p()); }
    g_tipUp = true;
    ds2::log().Write("revivalui: tooltip for %s at (%d,%d) size %dx%d, mouse (%d,%d) screen %dx%d", cat ? (row == kHelpCat ? "the category selector" : "the page strip") : rp->ref.c_str(), x, y, W, H, m_x, m_y, SW, SH);
}

// ---- per frame -----------------------------------------------------------------------------------------------------------------
GStr* g_optionsName;
// A live change of the 3D resolution (DS2Widescreen) lays the interface out again, and the stock Options windows move with it; the page's
// clones were placed once, from the stock Video page's panel at that time. Each window of the page (and the tooltip) is shifted by how far
// the panel moved. Panel size (scale) changes are not followed: the page is then rebuilt when the dialog is made again.
void FollowStockPanel(void* shell) {
    if (!g_built || g_builtBx == INT_MIN) return;
    void* sbg = g_find(shell, "options_bg", "options_video");
    if (!sbg) return;
    const int dx = g_getPosX(sbg) - g_builtBx, dy = g_getPosY(sbg) - g_builtBy;
    if (!dx && !dy) return;
    for (const char* in : {"options_revival", kTipIface})
        for (void* w : Windows(g_findIface(shell, in))) {
            const int x = g_getPosX(w), y = g_getPosY(w);
            g_setRect(w, x + dx, x + dx + g_getW(w), y + dy, y + dy + g_getH(w), false);
        }
    for (Slot& s : g_slots) { s.bx += dx; s.by += dy; }   // the buttons' full rectangles (the Frame rate button shrinks from them)
    g_fpsL += dx; g_fpsR += dx; g_fpsT += dy; g_fpsB += dy;
    ds2::log().Write("revivalui: the interface moved by %d,%d (a resolution change): the page follows", dx, dy);
    g_builtBx += dx;
    g_builtBy += dy;
}

// The Frame rate box may hold the keyboard (the edit box's "allow input") only while the page shows it. Held anywhere else, the world
// ignores every key while the mouse still works (Finoderi 2026-12-07, v1.6.0-beta3, Broken World: the page opened in the main menu, then
// a save loaded: no keyboard in the world; beta2, without the box, was fine). The page's interface and its windows outlive the dialog
// (they are kept for the next build), so the box is looked up by name each frame rather than through a pointer that may be stale.
void KeepFpsKeyboardOnPage(void* shell) {
    static auto getAllow = Export<GetBool_t>("?GetAllowInput@UIEditBox@@QBE_NXZ");
    static auto setAllow = Export<void(__thiscall*)(void*, bool)>("?SetAllowInput@UIEditBox@@QAEX_N@Z");
    if (!getAllow || !setAllow || !g_find) return;
    if (g_pageUp && g_built && g_fpsOnPage && !g_failed) return;   // the page's own handling (Tick below) keeps it ready to type
    void* box = g_find(shell, "rev_fps_edit", "options_revival");
    if (!box || !getAllow(box)) return;
    setAllow(box, false);
    static int n;
    if (n < 20) { ++n; ds2::log().Write("revivalui: the Frame rate box held the keyboard while %s; released", g_pageUp ? "the page did not show it" : "the page was down"); }
}

void Tick() {
    void* shell = Shell();
    if (!shell) return;
    KeepFpsKeyboardOnPage(shell);
    if (g_testHook) TestCommands(shell);
    if (g_failed) {   // something broke: take our tab away (if it is still the one in the dialog) so the Options menu is the game's own
        static bool taken;
        if (g_tab && !taken) {
            taken = true;
            if (g_find(shell, "tab_revival", "options") == g_tab) g_setVisible(g_tab, false);
            if (g_pageUp) ShowPage(shell, false);
        }
        return;
    }
    if (!g_optionsName) g_optionsName = new GStr("options");
    static bool hooked;
    if (!hooked) {
        hooked = true;
        void* d = FindDispatcher();
        ds2::log().Write("revivalui: UI event dispatcher %p", d);
        if (d) g_notifyHook.Install(d);
        if (d) g_msgHook.Install(d);
        g_logMsgs = g_testHook;
    }
    void* opt = g_findIface(shell, "options");
    if (!opt) {   // no Options dialog at all (the world dropped it): nothing of ours is up any more
        if (g_pageUp || g_loaded) { Discard(); g_pageUp = false; g_built = false; }
        return;
    }
    // The front end and the world each build their own "options" interface (the world's is new): a tab or page of the old one is gone.
    if (g_tab && g_find(shell, "tab_revival", "options") != g_tab) {
        ds2::log().Write("revivalui: the options interface was rebuilt; making the tab again");
        Discard();
        g_tab = nullptr; g_built = false; g_pageUp = false;
    }
    if (g_built && !g_findIface(shell, "options_revival")) { g_built = false; g_pageUp = false; }
    FollowStockPanel(shell);
    if (!g_tab) {
        InitRows();
        if (g_find(shell, "tab_revival", "options")) { g_failed = true; ds2::log().Write("FAIL revivalui: a Revival tab exists that this plugin did not make; off for this run"); return; }
        g_tab = g_create(shell, "options", "ui:interfaces:backend:options:options:tab_game", "tab_revival");
        if (!g_tab) { g_failed = true; ds2::log().Write("FAIL revivalui: the tab clone failed"); return; }
        SetText(ChildOf(opt, g_tab, "_text"), "Revival");
        if (!LayoutTabs(shell, opt)) {
            g_setVisible(g_tab, false);
            g_failed = true;
            ds2::log().Write("FAIL revivalui: the stock tabs were not found; no Revival tab");
            return;
        }
    }
    // A tab is a radio button: when the dialog is opened again the game shows its own page, but the Revival tab can still be checked from
    // the last time (then two tabs read as checked and the controller's LB / RB step from the wrong one). Uncheck it while our page is down.
    {
        static GetBool_t getCheck = Export<GetBool_t>("?GetCheck@UITab@@QAE_NXZ");
        static SetBool_t setCheck = Export<SetBool_t>("?SetCheck@UITab@@QAEX_N@Z");
        if (getCheck && setCheck && !g_pageUp && g_tab && getCheck(g_tab)) {
            setCheck(g_tab, false);
            ds2::log().Write("revivalui: the Revival tab was still checked while its page is down; unchecked");
        }
    }
    // The help line follows the pad's focus (DS2Controller exports the focused window); without the controller it follows the last press.
    if (g_pageUp && g_built) {
        static void* last;
        HMODULE cm = GetModuleHandleA("DS2Controller.asi");
        auto focused = cm ? reinterpret_cast<void*(__cdecl*)()>(GetProcAddress(cm, "DS2Pad_FocusedWindow")) : nullptr;
        void* f = focused ? focused() : nullptr;
        if (f != last) {
            last = f;
            for (const Slot& s : g_slots)
                if (f && s.row >= 0 && (f == s.btn || f == s.slider || f == s.sl || f == s.sr || f == s.st) && g_helpRow != s.row) { g_helpRow = s.row; UpdateHelp(); }
            const int strip = !f ? -1 : (f == g_catPrev || f == g_catBtn || f == g_catNext) ? kHelpCat : (f == g_pagePrev || f == g_pageBtn || f == g_pageNext) ? kHelpPage : -1;
            if (strip != -1 && g_helpRow != strip) { g_helpRow = strip; UpdateHelp(); }
        }
    }
    if (g_fpsEdit && g_pageUp && g_built) {
        if (g_fpsFocus && g_fpsOtherAt && g_fpsOtherAt - g_fpsBoxAt < 0x80000000u && g_fpsOtherAt - g_fpsBoxAt > 150) g_fpsBlur = true;   // a later press elsewhere
        {   // the template's Enter handling switches the box's input off after the select message; the page wants it ready for the next click
            static auto setAllow = Export<void(__thiscall*)(void*, bool)>("?SetAllowInput@UIEditBox@@QAEX_N@Z");
            static auto getAllow = Export<GetBool_t>("?GetAllowInput@UIEditBox@@QBE_NXZ");
            if (setAllow && getAllow && g_fpsOnPage && !g_fpsGrey && !getAllow(g_fpsEdit)) setAllow(g_fpsEdit, true);
        }
        if (g_fpsClear) { g_fpsClear = false; SetFpsBoxText(""); }
        if (g_fpsBlur) { g_fpsBlur = false; g_fpsFocus = false; FpsCommit(); RefreshPage(); ds2::log().Write("revivalui: Frame rate box lost the keyboard"); }
    }
    if (g_testHook && g_fpsEdit && g_pageUp) {   // test only: which bytes of the edit box change with the focus
        static BYTE last[0x40];
        BYTE now[0x40];
        std::memcpy(now, static_cast<BYTE*>(g_fpsEdit) + 0x170, sizeof(now));
        if (std::memcmp(now, last, sizeof(now))) {
            std::string d;
            char b[8];
            for (int i = 0; i < 0x40; ++i) if (now[i] != last[i]) { std::snprintf(b, sizeof(b), "%X:%02X ", 0x170 + i, now[i]); d += b; }
            ds2::log().Write("revivalui: test: edit box bytes now %s", d.c_str());
            std::memcpy(last, now, sizeof(now));
        }
    }
    if (g_dblSlot >= 0 && g_pageUp && g_built && GetTickCount() - g_dblAt >= kDblSettleMs) { const int sl = g_dblSlot; g_dblSlot = -1; ResetSliderToDefault(sl); }
    // The bottom help follows the mouse too: the row under it at once (no row under it: the help keeps the last one). Whichever moved last
    // (mouse or pad) wins, because each only acts when its own state changes. The tooltip appears after kTipDelayMs on one row.
    if (g_pageUp && g_built) {
        static int lastHover = -1;
        static DWORD since;
        static bool tipDone;   // the tooltip was shown or dismissed for this stay on the row: it does not come back until the mouse has left
        static bool wasDown;
        int hr = HoveredRow();
        if (hr < 0) hr = HoveredStrip();
        if (hr != lastHover) {
            lastHover = hr;
            since = GetTickCount();
            tipDone = false;
            HideTip();
            if ((hr >= 0 || IsStripHelp(hr)) && hr != g_helpRow) { g_helpRow = hr; UpdateHelp(); ds2::log().Write("revivalui: hover %s", hr == kHelpCat ? "the category selector" : hr == kHelpPage ? "the page strip" : g_rows[hr].ref.c_str()); }
        }
        static auto down = Export<GetBool_t>("?GetLButtonDown@UIShell@@QBE_NXZ");
        const bool d = down && down(shell);
        if ((d && !wasDown) || g_tipClick) { HideTip(); tipDone = true; }
        g_tipClick = false;
        wasDown = d;
        if ((hr >= 0 || IsStripHelp(hr)) && !tipDone && !g_tipUp && GetTickCount() - since >= kTipDelayMs) { tipDone = true; ShowTip(hr, -1, -1); }
    } else {
        HideTip();
    }
    // The dialog was closed some way other than OK or Cancel (Escape, the world closing it): our page's unsaved choices go.
    if (!g_ifaceVisible(shell, g_optionsName->p()) && (g_pageUp || g_loaded)) { Discard(); ShowPage(shell, false); }
}

LRESULT CALLBACK WndProc(HWND h, UINT m, WPARAM w, LPARAM l);
WNDPROC g_prevProc;
constexpr UINT kWm = WM_APP + 0x1E3;
bool g_posted, g_menu;

LRESULT CALLBACK WndProc(HWND h, UINT m, WPARAM w, LPARAM l) {
    if (m == kWm) {
        g_posted = false;
        __try { Tick(); } __except (PassAv(GetExceptionCode())) { g_failed = true; ds2::log().Write("FAIL revivalui: exception %08lX in Tick; off for this run", GetExceptionCode()); }
        if (g_menu) revmenu::OnFrame();   // the main-menu button and menu (menu.cpp), independent of the Options page's state
        return 0;
    }
    return CallWindowProcA(g_prevProc, h, m, w, l);
}

void OnFrame(IDirect3DDevice9* dev) {
    if (!g_wnd) {
        D3DDEVICE_CREATION_PARAMETERS cp = {};
        if (dev && SUCCEEDED(dev->GetCreationParameters(&cp)) && cp.hFocusWindow && IsWindow(cp.hFocusWindow)) {
            g_prevProc = reinterpret_cast<WNDPROC>(SetWindowLongPtrA(cp.hFocusWindow, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(WndProc)));
            if (g_prevProc) g_wnd = cp.hFocusWindow;
        }
    }
    if (g_wnd && !g_posted) { g_posted = true; PostMessageA(g_wnd, kWm, 0, 0); }
}

}  // namespace

BOOL WINAPI DllMain(HMODULE self, DWORD reason, LPVOID) {
    if (reason != DLL_PROCESS_ATTACH) return TRUE;
    DisableThreadLibraryCalls(self);
    if (!ds2::StartPlugin(self, "DS2RevivalUI", g_plugin)) return TRUE;
    ds2::Ini ini(g_plugin.ini);
    if (!ini.Bool("RevivalUI", "Enabled", true)) {
        ds2::log().Write("revivalui: off ([RevivalUI] Enabled=0 in %s); the Options menu stays the game's own", g_plugin.ini);
        return TRUE;
    }
    g_noActivate = GetEnvironmentVariableA("DS2_REVIVALUI_NOACTIVATE", nullptr, 0) > 0;
    g_testHook = GetEnvironmentVariableA("DS2_REVIVALUI_TEST", nullptr, 0) > 0;
    g_shellSingleton = Export<Singleton_t>("?FUBI_GetClassSingleton@UIShell@@CAPAV1@XZ");
    g_find = Export<Find_t>("?FindUIWindow@UIShell@@QAEPAVUIWindow@@PBD0@Z");
    g_create = Export<Create_t>("?CreateUIWindow@UIShell@@QAEPAVUIWindow@@PBD00@Z");
    g_findIface = Export<FindIface_t>("?FindInterface@UIShell@@QAEPAUGUInterface@@PBD@Z");
    g_setRect = Export<SetRect_t>("?FUBI_RENAME_SetRect@UIWindow@@QAEXHHHH_N@Z");
    g_setVisible = Export<SetVisible_t>("?FUBI_RENAME_SetVisible@UIWindow@@QAEX_N@Z");
    g_setText = Export<SetText_t>("?SetText@UIText@@AAEXABV?$gpbstring@D@@_N@Z");
    g_editGet = Export<EditGet_t>("?GetText@UIEditBox@@ABEXAAV?$gpbstring@D@@@Z");
    g_editSet = Export<EditSet_t>("?SetText@UIEditBox@@AAEXABV?$gpbstring@D@@@Z");
    g_getUIText = Export<GetUIText_t>("?GetUIText@UIText@@SAPAV1@PAVUIWindow@@@Z");
    g_getText = Export<GetText_t>("?GetText@UIText@@ABEXAAV?$gpbstring@D@@@Z");
    g_addBlank = Export<IfaceStr_t>("?AddBlankInterface@UIShell@@QAEXABV?$gpbstring@D@@@Z");
    g_showOnTop = Export<IfaceStr_t>("?ShowInterfaceOnTop@UIShell@@QAEXABV?$gpbstring@D@@@Z");
    g_hideIface = Export<IfaceStr_t>("?HideInterface@UIShell@@QAEXABV?$gpbstring@D@@@Z");
    g_ifaceVisible = Export<IfaceBool_t>("?IsInterfaceVisible@UIShell@@QAE_NABV?$gpbstring@D@@@Z");
    g_getPosX = Export<ThisInt_t>("?GetPositionX@UIWindow@@QBEHXZ");
    g_getPosY = Export<ThisInt_t>("?GetPositionY@UIWindow@@QBEHXZ");
    g_getW = Export<ThisInt_t>("?GetWidth@UIWindow@@QBEHXZ");
    g_getH = Export<ThisInt_t>("?GetHeight@UIWindow@@QBEHXZ");
    const DWORD getString = reinterpret_cast<DWORD>(Export<void*>("?FUBI_RENAME_GetString@Config@@QBE?AV?$gpbstring@D@@PBD0@Z"));
    const DWORD ctor = getString ? CallTarget(getString + 12) : 0, dtor = getString ? CallTarget(getString + 38) : 0;
    if (!g_shellSingleton || !g_find || !g_create || !g_findIface || !g_setRect || !g_setVisible || !g_setText || !g_addBlank || !g_showOnTop ||
        !g_hideIface || !g_ifaceVisible || !ctor || !dtor ||
        std::memcmp(reinterpret_cast<void*>(ctor), kStrCtorHead, sizeof(kStrCtorHead)) != 0 ||
        std::memcmp(reinterpret_cast<void*>(dtor), kStrDtorHead, sizeof(kStrDtorHead)) != 0) {
        ds2::log().Write("SKIP revivalui: an engine export or the string helpers were not found");
        return TRUE;
    }
    g_strCtor = reinterpret_cast<StrCtor_t>(ctor);
    g_strDtor = reinterpret_cast<StrDtor_t>(dtor);
    const ds2::d3dhub::Api* hub = ds2::d3dhub::Connect("DS2RevivalUI");
    if (!hub) { ds2::log().Write("SKIP revivalui: no usable d3d hub"); return TRUE; }
    ds2::d3dhub::Callbacks cb;
    cb.name = "DS2RevivalUI";
    cb.priority = 950;
    cb.Frame = OnFrame;
    hub->Register(&cb);
    g_menu = revmenu::Init(&g_plugin);
    return TRUE;
}
