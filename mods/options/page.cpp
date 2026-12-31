// DS2RevivalUI.asi - the "Revival" page in the game's own Options menu.
//
// Nothing is shipped as a game file and no game data is copied. While the stock "options" interface is up the plugin
//   1. clones the stock "Game" tab into a fifth tab, "Revival" (UIShell::CreateUIWindow from the tab's own gas address); the clone
//      belongs to the same radio group, so the stock tabs switch it off and it switches them off;
//   2. builds the page in a blank interface "options_revival" from clones of the stock Video page's own widgets (label text, value
//      button, slider with its - / + marks), laid out like the stock pages (labels right-aligned at x 131..401, controls at 421..571);
//   3. hooks the UI event dispatcher's Notify slot: a clone carries the stock widget's notify message (the Revival tab sends
//      "show_options_game"), so the plugin takes every notify that comes from a window it made, and swallows it;
//   4. hands a live-capable value to the plugin that owns it (DS2ApplyLiveSetting export) as soon as it is chosen, so that its effect is seen while the
//      menu is up; Cancel hands the saved one back;
//   5. writes the chosen values into DS2Revival.ini when OK is pressed (settings_file.h: read, change the one line, atomic replace;
//      the player's other values and comments are kept; never created from scratch).
// The dialog opens where it was left (tab, category, page) for as long as the game runs.
// Everything is found through exported names or the code of exported functions, so the same file runs in both exes.
#include "page.h"
#include "storage.h"
#include "rows.h"
#include "presets.h"
#include "hdpack.h"
#include "language.h"
#include "leave.h"
#include "herowindow.h"
#include "modrows.h"
#include "numpos.h"
#include "editbox.h"
#include "search.h"
#include "../common/vtable_hook.h"
#include <algorithm>
#include <cmath>
#include <climits>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <map>
#include <set>
#include <string>
#include <vector>
#include <shellapi.h>
#pragma comment(lib, "shell32.lib")


namespace options {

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

constexpr int kSlots = 6;
struct Slot {
    void *label = nullptr, *btn = nullptr, *btnText = nullptr, *slider = nullptr, *valText = nullptr, *sl = nullptr, *sr = nullptr, *st = nullptr;
    int row = -1;
    int bx = 0, by = 0, bw = 0, bh = 0;   // the button's full rectangle (the Frame rate row's button shrinks to make room for the box)
    bool bShrunk = false;
    // The number box beside a slider (every number row): a frame and an edit box, made for each slot; shown only while the slot holds a number row.
    void *nbFrame = nullptr, *nbEdit = nullptr;
    std::string nbShown;     // the text the page last put into the box; a different text in the box is the player's typing
    bool nbOn = false, nbGrey = false, nbUnderTip = false;   // nbUnderTip: hidden because the tooltip covers it
    int nbL = 0, nbR = 0, nbT = 0, nbB = 0;   // the frame's rectangle
    void *up = nullptr, *down = nullptr;      // a mod's place in the load order: two small buttons beside its On / Off
};
Slot g_slots[kSlots];
int g_nbCommitSlot = -1;            // the box the keyboard just left for another box: its typing is taken at the next frame
void* g_padFocusedWin = nullptr;    // the window the pad focus is on (from DS2Controller, each tick)
int g_nbPadSlot = -1;               // the slot whose box the pad's on-screen keyboard is open on
int g_nbFocus = -1;                 // the slot whose number box holds the keyboard (set by a press on it); a press elsewhere ends it
DWORD g_nbBoxAt, g_nbOtherAt, g_nbEnterAt;   // when a press last reached a number box / any other window
bool g_nbFull;                       // the boxes take any printable character (the template's digit limits were widened); false = digits only
bool g_nbClear, g_nbBlur;           // clear = empty the focused box at the next frame (a number can be typed at once); blur = the typing is taken now
constexpr int kNbChars = 9;         // characters a number box takes (-3.00, 100000, 0.0123)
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
// The search box in the category strip: a frame and an edit box like the number boxes', which holds a grey hint while it is empty, an X while it is not,
// and the line that says that nothing was found. While it holds a word, the rows are the matches of every category (search.h); g_cat and g_page stay.
void *g_findFrame, *g_findEdit, *g_findClear, *g_findNone;
bool g_findHinted;               // the box holds the hint, not typing
int g_findColor = -1;            // the box's own text colour
std::string g_query;            // what the box holds
std::vector<int> g_hits;        // the rows found, best first
int g_findPage;
bool g_findFocus;               // the box holds the keyboard
bool g_findUnderTip, g_findStale;   // hidden under the tooltip; the search was dropped while the page was down, so the rows are old
DWORD g_findBoxAt, g_findOtherAt, g_findEnterAt;   // when a press last reached the box / any other window
int g_findL, g_findR, g_findT, g_findB;
constexpr int kFindChars = 24;
void *g_catLabel, *g_catPrev, *g_catBtn, *g_catBtnText, *g_catNext;
void *g_pageLabel, *g_pagePrev, *g_pageBtn, *g_pageBtnText, *g_pageNext;
void* g_help[4];
void *g_more, *g_moreText;   // the "More (n/m)" button: pages through a help text longer than three lines
int g_helpPage, g_helpShownRow = -2;
void *g_act[3], *g_actText[3];   // Open log / Open game folder / Restore defaults (while confirming: Restore / Cancel)
bool g_confirm, g_exclusive, g_settingSlider;
bool g_notice;                      // the page shows how to install the HD pack (ShowNotice)
constexpr int kNoticeLines = 14;
void* g_noticeText[kNoticeLines];   // text lines over the category strip, the rows and the page strip
void* g_tab;
int g_cat, g_page, g_helpRow = -1;
int g_pageCount = 1;   // pages of the current category (RefreshPage); the page strip is hidden at 1
constexpr int kHelpCat = -2;   // g_helpRow while the mouse is over the category selector (it is no setting, so it has its own line)
const char* const kCatHelp = "Category: the group of settings this page shows. Press the name for the whole list; the arrows go one by one. Presets, the first one, sets many of them at once.";
const char* const kListHelp = "Choose the group of settings you want to see. Esc closes this list.";
constexpr int kHelpPage = -3;   // the same for the page strip (Settings n-m / total, Page n / m and its arrows)
const char* const kPageHelp = "Pages: this category has more settings than fit on one page; use the arrows to see the rest.";
constexpr int kHelpFind = -4;   // ... and for the search box
constexpr int kCentered = 2;    // UIText justification (0 = left, 1 = right)
const char* const kFindHelp = "Search: type a few words to see the matching settings of every category. Esc or the X goes back to where you were. Ctrl+F puts the keyboard here.";
constexpr int kHelpMods = -5;   // ... and for the buttons under the list of mods
constexpr bool IsStripHelp(int r) { return r == kHelpCat || r == kHelpPage || r == kHelpFind || r == kHelpMods; }
bool g_catList;   // the list of all categories is open, in place of the rows
void *g_catItem[gen::kCategoryCount], *g_catItemText[gen::kCategoryCount];
std::string g_lastTab;   // the tab that was up last ("revival", "video", "audio", "input", "game"; empty = none yet)
bool g_dialogUp;         // the dialog was up at the last frame
unsigned g_labelColor = 0xFFFFFFFF, g_btnColor = 0xFFFFFFFF;
bool g_built, g_pageUp, g_loaded;
bool g_testHook;   // DS2_REVIVALUI_TEST is set (tests only)
// The tooltip (shown after the mouse rests on one row for kTipDelayMs): a backdrop and kTipLines text lines, clones of stock widgets.
constexpr unsigned kTipDelayMs = 1000;
constexpr int kTipLines = 12;
constexpr size_t kTipChars = 38;   // characters per tooltip line
constexpr const char* kTipIface = "options_revival_tip";   // the tooltip lives in its own interface, shown on top of the page
void *g_tipFill, *g_tipBg, *g_tip[kTipLines];
bool g_tipUp, g_tipClick;   // g_tipClick: a mouse press was seen by the message hook
float g_charW = 7.0f;   // interface units per character of the page's font (measured from the help lines' width)
int g_lineH = 13, g_lblH = 12, g_pad = 6;

void DetectLanguage(void* shell) {
    SetLanguage(Lang::En);
    // Test override (DS2_REVIVALUI_LANG=pl): the Steam v2.3 Logic keeps the stock labels English even with a Polish pack, so a page that
    // follows the stock labels never shows Polish there; the override makes the Polish table testable.
    char forced[8] = {};
    if (GetEnvironmentVariableA("DS2_REVIVALUI_LANG", forced, sizeof(forced)) && !std::strcmp(forced, "pl")) {
        SetLanguage(Lang::Pl);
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
        SetLanguage(Lang::Pl);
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
void HideTip(bool force = false);
void BoxesUnder() {   // an edit box draws over everything: the boxes of the page are hidden while something else lies there; HideTip(true) brings them back
    if (!g_pageUp || !g_built) return;
    if (g_fpsOnPage && !g_fpsUnderTip) { SetVis(g_fpsFrame, false); SetVis(g_fpsEdit, false); g_fpsUnderTip = true; }
    if (g_findEdit && !g_findUnderTip) { SetVis(g_findFrame, false); SetVis(g_findEdit, false); g_findUnderTip = true; }
    for (Slot& s : g_slots)
        if (s.nbOn && !s.nbUnderTip) { SetVis(s.nbFrame, false); SetVis(s.nbEdit, false); s.nbUnderTip = true; }
}
void HideTip(bool force) {
    if (!g_tipUp && !force) return;
    g_tipUp = false;
    if (g_hideIface && g_strCtor && Shell()) { GStr n(kTipIface); g_hideIface(Shell(), n.p()); }
    if (g_fpsUnderTip) {   // the Frame rate box comes back where the tooltip was
        g_fpsUnderTip = false;
        if (g_fpsOnPage) { SetVis(g_fpsFrame, true); SetVis(g_fpsEdit, true); }
    }
    if (g_findUnderTip) {   // ... and the search box
        g_findUnderTip = false;
        SetVis(g_findFrame, true);
        SetVis(g_findEdit, true);
    }
    for (Slot& s : g_slots)   // the number boxes likewise
        if (s.nbUnderTip) { s.nbUnderTip = false; if (s.nbOn) { SetVis(s.nbFrame, true); SetVis(s.nbEdit, true); } }
}
// New features that are still being tested (tools/beta_features.json): their names end in "(Beta)", on the rows in a colour of their own.
constexpr unsigned kBetaColor = 0xFFFFB040;
const char* const kBetaPageUrl = "https://dsii.uk/beta";
std::string CatName(int cat) { return std::string(T(gen::kCategories[cat])) + (gen::kBetaCategory[cat] ? " (Beta)" : ""); }
std::string LabelOf(const gen::Row& g) { return std::string(T(g.label)) + (g.beta ? " (Beta)" : ""); }

unsigned Dim(unsigned c) { return (c & 0xFF000000u) | (((c >> 16 & 0xFF) * 45 / 100) << 16) | (((c >> 8 & 0xFF) * 45 / 100) << 8) | ((c & 0xFF) * 45 / 100); }

// When a change is seen, for the last help line and the tooltip.
const char* WhenText(const Row& r) {
    if (NoEffectHere(r.ref)) return T("It has no effect on this PC, see the help.");
    if (NeedsRestart(r.ref)) return T(r.changed ? "OK saves it. It applies at the next game start." : "Saved. Restart the game to apply it.");
    if (r.g->cls == gen::kLive) {
        if (*r.g->when) return T(r.g->when);
        if (r.g->atOk) return T("Applies when you press OK.");
        return T(r.changed ? "Applied. OK keeps it, Cancel puts it back." : "Applies at once.");
    }
    return r.g->cls == gen::kStart ? T("Only matters while the game starts.") : T("Applies at the next game start.");
}

bool Searching() { return g_query.find_first_not_of(' ') != std::string::npos; }
const char* StripHelp(int r) {
    static std::string mods;
    if (r != kHelpMods) return r == kHelpCat ? kCatHelp : r == kHelpPage ? kPageHelp : kFindHelp;
    mods = RestartHelp();
    return mods.c_str();
}
bool OnModPage() { return IsModCat(g_cat) && !Searching(); }   // the category Mods, with its own buttons under the rows

void UpdateHelp() {
    if (!g_built) return;
    int hr = -1;
    for (const Slot& s : g_slots)
        if (s.row >= 0 && (s.row == g_helpRow)) hr = s.row;
    if (IsStripHelp(g_helpRow)) hr = g_helpRow;
    else if (hr < 0) hr = g_slots[0].row;
    std::string text, cls;
    if (g_catList) {
        text = T(kListHelp);
        hr = kHelpCat;
    } else if (IsStripHelp(hr)) {
        text = T(StripHelp(hr));
    } else if (hr >= 0) {
        const gen::Row& g = *g_rows[hr].g;
        if (g.beta) text = std::string(T("Beta: new, may go wrong. Tell us: dsii.uk/beta.")) + " ";
        if (Searching() || (g.beta && IsBetaCat(g_cat))) text += std::string(T("Category")) + ": " + T(gen::kCategories[g.cat]) + ". ";   // the matches come from all over the page
        const bool mod = g_rows[hr].mod >= 0;
        if (const char* why = GreyReason(hr)) text += (mod ? std::string() : std::string(T("No effect now: "))) + why + " ";
        if (mod) text += ModHelp(hr);
        else if (g.kind != gen::kAction) text += std::string(T("Default: ")) + T(DefaultShown(hr).c_str()) + ". ";   // after "No effect now", before the explanation: the pages (More) carry the length
        else text += ActionLead(hr);
        if (!mod) text += g.help;
        cls = mod ? ModNote(hr) : g.kind == gen::kAction ? ActionNote(hr) : std::string(WhenText(g_rows[hr]));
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
bool g_editGuard;   // without the guard a text wider than its box crashes the game (editbox.h): no number boxes then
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
    if (setAllow) setAllow(g_fpsEdit, !grey && !g_findFocus);
    SetVis(g_fpsFrame, true);
    SetVis(g_fpsEdit, true);
    g_fpsOnPage = true;
}
void RefreshPage();
// ---- a choice is tried out at once ----
// Every live setting (but those the table keeps for OK) is handed to its plugin a moment after it was chosen, without writing the file: the player sees what
// it does while the menu is up. OK writes the file, Cancel hands the saved values back. The moment: a slider that is still being dragged and a list that is
// being stepped through are not followed step by step.
constexpr DWORD kTryMs = 350;
bool g_untried;       // a choice changed and the plugins have not been asked since
DWORD g_chosenAt;
void Chosen() { g_untried = true; g_chosenAt = GetTickCount(); }
void Give(Row& r, const std::string& value) {
    if (AskPlugins(r.g->section, r.g->key, value.c_str()) > 0) r.tried = true;
    r.shown = value;
}
void TryOut() {
    if (!g_untried) return;
    g_untried = false;
    for (Row& r : g_rows)
        if (TriedOut(r) && !SameValue(r.shown.c_str(), EffectiveValue(r).c_str())) Give(r, EffectiveValue(r));
}
// Back to the saved value, if another one was tried out.
void TakeBack(Row& r) {
    const std::string was = SavedValue(r);
    if (!TriedOut(r) || SameValue(r.shown.c_str(), was.c_str())) return;
    const bool tried = r.tried;
    const int res = AskPlugins(r.g->section, r.g->key, was.c_str());
    r.shown = was;
    if (res <= 0 && !tried) SetNeedsRestart(r.ref, r.neededRestart);   // no plugin ever took the other value: nothing has changed
}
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
        SettingChosen();
        Chosen();
        ds2::log().Write("revivalui: %s typed '%s' -> %s%s%s", r.ref.c_str(), typed.c_str(), text.c_str(), n != c ? " (clamped)" : "", r.changed ? "" : " (as saved)");
    } else {
        ds2::log().Write("revivalui: %s typed '%s': %s", r.ref.c_str(), typed.c_str(), typed.empty() ? "empty, the value stays" : "greyed, ignored");
    }
    RefreshPage();
}

// ---- the number boxes (every number row) ---------------------------------------------------------------------------------------------
// Beside every slider a text box takes an exact value: typed digits (and a point, and a minus where the range has negative numbers), taken when
// Enter is pressed or the player clicks away, dropped with Escape. The value is clamped to the setting's range and rounded to its step
// (numpos.h), the slider moves to the nearest position, and a value between two positions is kept as typed ("off grid", as a file value is).
// Text that is not a number is refused and the box shows the row's value again. Greyed rows take no input.
std::string Trim(const std::string& t) {
    size_t a = t.find_first_not_of(" \t"), b = t.find_last_not_of(" \t");
    return a == std::string::npos ? std::string() : t.substr(a, b - a + 1);
}
std::string NbBoxText(const Slot& s) {
    if (!s.nbEdit || !g_editGet) return "";
    GStr g("");
    g_editGet(s.nbEdit, g.b);
    const char* c = *reinterpret_cast<const char* const*>(g.b);
    return c && !IsBadReadPtr(c, 1) ? std::string(c, strnlen(c, 32)) : "";
}
void SetNbBoxText(Slot& s, const std::string& t) {
    if (!s.nbEdit || !g_editSet) return;
    GStr g(t.c_str());
    g_editSet(s.nbEdit, g.p());
    s.nbShown = t;
}
void NbAllow(Slot& s, bool on) {
    static auto setAllow = Export<void(__thiscall*)(void*, bool)>("?SetAllowInput@UIEditBox@@QAEX_N@Z");
    if (s.nbEdit && setAllow) setAllow(s.nbEdit, on);
}
void NbShow(Slot& s, bool on) {
    SetVis(s.nbFrame, on);
    SetVis(s.nbEdit, on);
    s.nbOn = on;
    if (!on) NbAllow(s, false);   // a hidden box must never hold the keyboard
}
int SlotIndex(const Slot& s) { return static_cast<int>(&s - g_slots); }
// The typed text becomes the row's value. Only while the slot still holds a number row and the row has an effect (greyed rows ignore it).
void NbCommit(Slot& s) {
    if (!s.nbEdit || !s.nbOn) return;
    const std::string typed = Trim(NbBoxText(s));
    if (typed == s.nbShown) return;
    s.nbShown = typed;   // before RefreshPage puts the row's value back (it would find the box dirty again otherwise)
    if (s.row < 0) return;
    Row& r = g_rows[s.row];
    if (r.g->kind != gen::kNumber) return;
    if (GreyReason(s.row)) { ds2::log().Write("revivalui: %s typed '%s': greyed, ignored", r.ref.c_str(), typed.c_str()); RefreshPage(); return; }
    std::string text;
    bool clamped = false;
    if (typed.empty()) { ds2::log().Write("revivalui: %s typed nothing: the value stays", r.ref.c_str()); RefreshPage(); return; }
    if (r.g->optional && !_stricmp(typed.c_str(), "default")) {   // the word puts an optional row back to "no value of its own"
        r.cur = 0; r.offGrid = false; r.pending.clear();
        r.changed = !r.saved.empty();
        g_helpRow = s.row;
        SettingChosen();
        Chosen();
        ds2::log().Write("revivalui: %s typed 'Default' -> Default%s", r.ref.c_str(), r.changed ? "" : " (as saved)");
        RefreshPage();
        return;
    }
    if (!numpos::Parse(*r.g, typed, text, &clamped)) {
        ds2::log().Write("revivalui: %s typed '%s': not a number, ignored (the value stays %s)", r.ref.c_str(), typed.c_str(), NumberBoxText(r).c_str());
        RefreshPage();
        return;
    }
    NearestPosition(r, text);   // the slider moves to the nearest position; offGrid when the value is between two
    r.typedMode = false;
    r.pending = text;
    const std::string was = r.saved.empty() && !r.g->optional ? std::string(r.g->def) : r.saved;
    r.changed = !SameValue(r.pending.c_str(), was.c_str());
    g_helpRow = s.row;
    SettingChosen();
    Chosen();
    ds2::log().Write("revivalui: %s typed '%s' -> %s%s%s%s", r.ref.c_str(), typed.c_str(), text.c_str(), clamped ? " (clamped to the range)" : "", r.offGrid ? " (between slider positions)" : "", r.changed ? "" : " (as saved)");
    RefreshPage();
}
// Every visible number box takes typed characters at once (the engine gives a character to each edit box that allows input), so only the box
// the player clicked counts: its text is the typing, a different text in any other box is put back, and while one box is being typed in the
// others do not allow input at all. With no box clicked all boxes allow input (the pad's focus navigation only offers boxes that do).
void NbCommitFocused() { if (g_nbFocus >= 0) NbCommit(g_slots[g_nbFocus]); }
void NbRevertStray() {
    for (Slot& s : g_slots)
        if (s.nbOn && SlotIndex(s) != g_nbFocus && NbBoxText(s) != s.nbShown) SetNbBoxText(s, s.nbShown);
}
void NbApplyAllow() {
    static auto getAllow = Export<GetBool_t>("?GetAllowInput@UIEditBox@@QBE_NXZ");
    if (!getAllow) return;
    for (Slot& s : g_slots) {
        if (!s.nbEdit) continue;
        const bool want = s.nbOn && !s.nbGrey && !g_findFocus && (g_nbFocus == SlotIndex(s) || (g_nbFocus < 0 && g_padFocusedWin == s.nbEdit));   // allowed only while typed in (or pad-focused): the caret shows on that box alone
        if (getAllow(s.nbEdit) != want) NbAllow(s, want);
    }
}

// The boxes are laid out 48 units wide; the text they hold can be wider in this game's font ("Default" is, 41 of 39 units in both games, and a translation of it
// may be). They grow to the left, over the slider's track, by at most `most` units: the track stays long enough to drag.
void FitNumberBoxes(int most) {
    Slot& a = g_slots[0];
    if (!a.nbEdit) return;
    std::string widest;
    int need = 0;
    auto take = [&](const std::string& t) { const int w = EditTextWidth(a.nbEdit, t.c_str()); if (w > need) { need = w; widest = t; } };
    for (const Row& r : g_rows) {
        if (r.g->kind != gen::kNumber) continue;
        if (r.g->optional) take(T("Default"));
        for (const Choice& c : r.choices) take(c.value);
    }
    const int have = a.nbR - 3 - (a.nbL + 6), extra = std::clamp(need + 3 - have, 0, most);
    ds2::log().Write("revivalui: number boxes: the widest text '%s' needs %d units, the box has %d: %d wider", widest.c_str(), need, have, extra);
    if (extra <= 0) return;
    for (Slot& s : g_slots) {
        if (!s.nbEdit) continue;
        s.nbL -= extra;
        // All positions are read first: a slider takes its arrows along when its own rectangle changes.
        struct Move { void* w; int dl, dr, x, y, cx, cy; } moves[] = {{s.slider, 0, -extra, 0, 0, 0, 0}, {s.sl, 0, 0, 0, 0, 0, 0}, {s.sr, -extra, -extra, 0, 0, 0, 0}, {s.nbFrame, -extra, 0, 0, 0, 0, 0}, {s.nbEdit, -extra, 0, 0, 0, 0, 0}};
        for (Move& m : moves) { m.x = g_getPosX(m.w); m.y = g_getPosY(m.w); m.cx = g_getW(m.w); m.cy = g_getH(m.w); }
        for (const Move& m : moves) g_setRect(m.w, m.x + m.dl, m.x + m.cx + m.dr, m.y, m.y + m.cy, false);
    }
}

void ShowSlot(Slot& s) {
    if (s.row < 0) {
        for (void* w : {s.label, s.btn, s.slider, s.valText, s.sl, s.sr, s.st, s.up, s.down}) SetVis(w, false);
        NbShow(s, false);
        if (s.bShrunk) { g_setRect(s.btn, s.bx, s.bx + s.bw, s.by, s.by + s.bh, false); s.bShrunk = false; }
        return;
    }
    Row& r = g_rows[s.row];
    const gen::Row& g = *r.g;
    const bool num = g.kind == gen::kNumber;
    const char* grey = GreyReason(s.row);
    SetVis(s.label, true);
    const unsigned labelColor = g.beta ? kBetaColor : g_labelColor;
    SetText(s.label, LabelOf(g));
    SetTextColor(s.label, grey ? Dim(labelColor) : labelColor);
    SetVis(s.btn, !num);
    const bool order = r.mod >= 0 && s.up && s.down && !Searching() && CanMoveAny();
    for (int by : {-1, 1}) {
        void* w = by < 0 ? s.up : s.down;
        SetVis(w, order);
        if (order) SetTextColor(ChildOf(g_findIface(Shell(), "options_revival"), w, "_text"), CanMove(s.row, by) ? g_btnColor : Dim(g_btnColor));
    }
    for (void* w : {s.slider, s.valText, s.sl, s.sr, s.st}) SetVis(w, num);
    const bool box = num && s.nbEdit && (g_nbFull || (g.decimals == 0 && g.mn >= 0));   // without the widened limits a box takes digits only: no point, no minus
    NbShow(s, box);
    const std::string shown = g.kind == gen::kAction ? ActionText(s.row) : HdPackGrey(r.ref) ? "Not installed" : r.offGrid ? (r.changed ? r.pending : r.saved) : r.choices[r.cur].text;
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
        if (box) {   // the number box holds the value, the text to its right only the unit
            const std::string boxText = NumberBoxText(r);
            SetNbBoxText(s, boxText == "Default" ? std::string(T("Default")) : boxText);
            s.nbGrey = grey != nullptr;
            SetText(s.valText, r.cur == 0 && g.optional && !r.offGrid ? std::string() : std::string(UnitWord(g.unit)));
        } else {
            SetText(s.valText, T(shown.c_str()));
        }
        SetTextColor(s.valText, grey ? Dim(g_labelColor) : g_labelColor);
    } else {
        const bool fbox = g_fpsEdit && r.typedMode && IsFpsRef(r);   // the Frame rate row on its Custom button: the number box goes beside it
        if (fbox) PlaceFpsBox(s, r, grey != nullptr);
        else if (order) { g_setRect(s.btn, s.bx, s.bx + s.bw / 2, s.by, s.by + s.bh, false); s.bShrunk = true; }
        else if (s.bShrunk) { g_setRect(s.btn, s.bx, s.bx + s.bw, s.by, s.by + s.bh, false); s.bShrunk = false; }
        SetText(s.btnText, T(shown.c_str()));
        SetTextColor(s.btnText, grey ? Dim(g_btnColor) : g_btnColor);   // greyed rows stay focusable (the help says why); a press changes nothing
    }
}
// ---- the search box -----------------------------------------------------------------------------------------------------------------------
// While the box is empty and not typed in it holds the grey hint. (A text window cannot lie over it: the frame and the edit box are drawn over
// every text.)
void FindLook() {
    if (!g_findEdit || !g_editSet) return;
    static auto setColor = Export<void(__thiscall*)(void*, int)>("?SetColor@UIEditBox@@QAEXH@Z");
    const bool hint = !g_findFocus && g_query.empty();
    if (hint || g_findHinted) {
        GStr text(hint ? T("Search settings") : "");
        g_editSet(g_findEdit, text.p());
        g_findHinted = hint;
    }
    if (setColor) setColor(g_findEdit, hint ? static_cast<int>(Dim(static_cast<unsigned>(g_findColor))) : g_findColor);
}
std::string FindBoxText() {
    if (!g_findEdit || !g_editGet) return "";
    GStr g("");
    g_editGet(g_findEdit, g.b);
    const char* c = *reinterpret_cast<const char* const*>(g.b);
    return c && !IsBadReadPtr(c, 1) ? std::string(c, strnlen(c, kFindChars)) : "";
}
void SetAllow(void* edit, bool on) {
    static auto setAllow = Export<void(__thiscall*)(void*, bool)>("?SetAllowInput@UIEditBox@@QAEX_N@Z");
    if (edit && setAllow) setAllow(edit, on);
}
void GiveKeyboard(void* edit) {
    static auto give = Export<void(__thiscall*)(void*)>("?GiveFocus@UIEditBox@@QAEXXZ");
    if (edit && give) give(edit);
}
// Takes the keyboard to the search box or lets it go. Only one box listens at a time: the engine gives a character to every box that allows input.
void FindFocus(bool on) {
    if (!g_findEdit || on == g_findFocus) return;
    if (on) {
        if (g_nbFocus >= 0) { g_nbCommitSlot = g_nbFocus; g_nbFocus = -1; g_nbClear = g_nbBlur = false; }   // taken at the next frame
        if (g_fpsFocus) { g_fpsFocus = g_fpsClear = g_fpsBlur = false; FpsCommit(); }
        for (Slot& s : g_slots) NbAllow(s, false);
        SetAllow(g_fpsEdit, false);
    }
    g_findFocus = on;
    FindLook();
    SetAllow(g_findEdit, on);
    if (on) GiveKeyboard(g_findEdit);
    ds2::log().Write("revivalui: search box %s the keyboard", on ? "has" : "gave up");
}
void FindShow(bool on) {
    if (!on) FindFocus(false);
    SetVis(g_findFrame, on);
    SetVis(g_findEdit, on);
    SetVis(g_findClear, on && !g_query.empty());
}
// The search is over: the box is empty and the page shows its category again (the caller lays it out).
void ClearSearch() {
    if (!g_findEdit) return;
    FindFocus(false);
    if (g_query.empty()) return;
    g_query.clear();
    FindLook();
    g_hits.clear();
    g_findPage = 0;
    g_helpRow = -1;
    ds2::log().Write("revivalui: search ended");
}
void EndSearch() {
    const bool had = !g_query.empty();
    ClearSearch();
    if (had) ds2::log().Write("revivalui: back to category %s, page %d", gen::kCategories[g_cat], g_page + 1);
    RefreshPage();
}
// What the box holds changed.
void Search(const std::string& text) {
    g_query = text;
    g_findPage = 0;
    g_catList = false;
    g_helpRow = -1;
    RefreshPage();
    std::string found;
    for (size_t i = 0; i < g_hits.size() && i < 12; ++i) found += " " + g_rows[g_hits[i]].ref;
    ds2::log().Write("revivalui: search '%s': %zu matches:%s", g_query.c_str(), g_hits.size(), found.c_str());
}
// Typing ends and the matches stay: what was typed since the last frame is taken first (Enter can come in the same frame as the last letter).
void FindDone() {
    if (!g_findFocus) return;
    const std::string text = FindBoxText();
    if (text != g_query) Search(text);
    FindFocus(false);
}
// Ctrl+F, or a press on the box.
bool FocusFind() {
    if (!g_pageUp || !g_built || g_failed || !g_findEdit || g_confirm || g_notice) return false;
    g_findBoxAt = GetTickCount();
    FindFocus(true);
    return true;
}
// Where each page of the matches begins, then their number.
std::vector<int> HitStarts() {
    std::vector<int> starts{0};
    const int n = static_cast<int>(g_hits.size());
    for (int i = kSlots; i < n; i += kSlots) starts.push_back(i);
    starts.push_back(n);
    return starts;
}
// Where each page of a category begins in its rows, then their number. kSlots rows to a page; the "Save as my preset" rows keep together, so
// that the last of them does not stand alone on a page.
std::vector<int> PageStarts(const std::vector<int>& rows) {
    std::vector<int> starts{0};
    const int n = static_cast<int>(rows.size());
    if (OnModPage()) {   // the mods, then the settings of the loader on pages of their own; without a mod the first page says so
        const int mods = static_cast<int>(ModRows().size());
        if (!mods) starts.push_back(0);
        for (int i = 1; i < n; ++i)
            if (i == mods || i - starts.back() == kSlots) starts.push_back(i);
        starts.push_back(n);
        return starts;
    }
    int save = 0;
    while (save < n && !((*g_rows[rows[save]].g).kind == gen::kAction && !std::strncmp((*g_rows[rows[save]].g).key, "Save", 4))) ++save;
    for (int i = 1; i < n; ++i)
        if (i - starts.back() == kSlots || (i == save && n - starts.back() > kSlots)) starts.push_back(i);
    starts.push_back(n);
    return starts;
}
// The rows of the chosen category and page into the slots; the selector, the page strip and the help follow.
void ShowConfirm();
void ShowNotice();
// The list of all categories, in place of the rows and the page strip: three columns, the present one marked.
void ShowCatList() {
    SetVis(g_findNone, false);
    for (Slot& s : g_slots) { s.row = -1; ShowSlot(s); }
    for (void* w : {g_pageLabel, g_pagePrev, g_pageBtn, g_pageNext, g_act[0], g_act[1], g_act[2]}) SetVis(w, false);
    for (int i = 0; i < gen::kCategoryCount; ++i) {
        SetVis(g_catItem[i], CatShown(i));
        if (!CatShown(i)) continue;
        std::string name = CatName(i);
        if (name.size() > 17 && gen::kBetaCategory[i]) name = std::string(T(gen::kCategories[i])) + " Beta";   // without the brackets it fits the button
        SetText(g_catItemText[i], i == g_cat ? "> " + name + " <" : name);
        SetTextColor(g_catItemText[i], i == g_cat ? g_labelColor : g_btnColor);
    }
    UpdateHelp();
}
void RefreshPage() {
    if (!g_built) return;
    HideTip();
    if (!CatShown(g_cat)) g_cat = g_page = 0;
    FpsCommit();   // text typed in the Frame rate box is taken before the rows are laid out again
    NbCommitFocused();   // ... and so is text typed in a number box
    SetVis(g_fpsFrame, false);
    SetVis(g_fpsEdit, false);   // ShowSlot shows them again on the slot that holds the Frame rate row
    g_fpsOnPage = false;
    if (g_confirm || g_notice) g_catList = false;
    if (!g_catList)
        for (void* w : g_catItem) SetVis(w, false);
    FindShow(!g_confirm && !g_notice);
    if (g_confirm || g_notice) SetVis(g_findNone, false);
    if (g_confirm) { ShowConfirm(); return; }
    if (g_notice) { ShowNotice(); return; }
    for (void* w : g_noticeText) SetVis(w, false);
    for (void* w : {g_catLabel, g_catPrev, g_catBtn, g_catNext}) SetVis(w, true);
    const bool searching = Searching();
    SetText(g_catBtnText, (searching ? std::string(T("All categories")) : CatName(g_cat)) + (g_catList ? "  ^" : "  v"));
    if (g_catList) {
        g_nbFocus = -1;
        g_nbClear = g_nbBlur = g_fpsFocus = g_fpsClear = g_fpsBlur = false;
        ShowCatList();
        return;
    }
    SetVis(g_act[0], true);
    SetText(g_actText[0], T("Open log"));
    SetText(g_actText[1], T("Open game folder"));
    SetText(g_actText[2], T("Restore defaults"));
    SetVis(g_act[1], true);
    const bool heroPage = IsHeroCat(g_cat) && !searching;
    SetVis(g_act[2], g_cat != 0 && !searching && !heroPage);   // the presets have no defaults: "Recommended" is that button for the whole page
    const bool modPage = OnModPage();
    if (modPage) {
        SetText(g_actText[0], T("Folder"));
        SetVis(g_act[0], !ModsFolder().empty());
        for (int i : {1, 2}) SetText(g_actText[i], RestartText(i));
    }
    for (int i : {1, 2}) SetTextColor(g_actText[i], modPage && !InMainMenu() ? Dim(g_btnColor) : g_btnColor);
    if (searching) g_hits = SearchRows(g_query);
    const std::vector<int> rows = searching ? g_hits : CatRows(g_cat);
    const std::vector<int> starts = searching ? HitStarts() : PageStarts(rows);
    const int n = static_cast<int>(rows.size()), pages = static_cast<int>(starts.size()) - 1;
    int& page = searching ? g_findPage : g_page;
    if (page >= pages) page = pages - 1;
    if (page < 0) page = 0;
    const bool noMods = modPage && ModRows().empty() && page == 0;
    SetVis(g_findNone, (searching && !n) || noMods);
    SetText(g_findNone, noMods ? NoModsText() : T("Nothing found. Try fewer or shorter words."));
    for (int i = 0; i < kSlots; ++i) {
        const int idx = starts[page] + i;
        g_slots[i].row = idx < starts[page + 1] ? rows[idx] : -1;
        ShowSlot(g_slots[i]);
    }
    if (g_nbFocus >= 0 && !g_slots[g_nbFocus].nbOn) { g_nbFocus = -1; g_nbClear = g_nbBlur = false; }   // the box that held the keyboard left the screen
    NbApplyAllow();
    if (!g_fpsOnPage) g_fpsFocus = g_fpsClear = g_fpsBlur = false;   // no box on screen (another row, page or category, or the row left Custom): nothing holds the keyboard
    char buf[64];
    int a = n ? starts[page] + 1 : 0, b = starts[page + 1], all = n;
    const int mods = static_cast<int>(ModRows().size());
    const bool onMods = modPage && starts[page] < mods;
    if (onMods) all = mods;
    else if (modPage) { a -= mods; b -= mods; all -= mods; }
    if (noMods) std::snprintf(buf, sizeof(buf), "%s", T("No mods"));
    else std::snprintf(buf, sizeof(buf), "%s %d-%d / %d", T(searching ? "Matches" : onMods ? "Mods" : g_cat ? "Settings" : "Presets"), a, b, all);
    SetText(g_pageLabel, buf);
    std::snprintf(buf, sizeof(buf), "%s %d / %d", T("Page"), page + 1, pages);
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
// An HD switch was turned on without the HD pack: what is wrong and how to install it, in place of the rows, with three buttons.
void ShowNotice() {
    for (Slot& s : g_slots) { s.row = -1; ShowSlot(s); }
    for (void* w : {g_catLabel, g_catPrev, g_catBtn, g_catNext, g_pageLabel, g_pagePrev, g_pageBtn, g_pageNext, g_more}) SetVis(w, false);
    std::vector<std::string> lines;
    for (const std::string& p : HdPackHelp()) {
        if (p.empty()) { lines.push_back(p); continue; }
        for (const std::string& l : Wrap(p, 0)) lines.push_back(l);
    }
    for (int i = 0; i < kNoticeLines; ++i) {
        const bool on = i < static_cast<int>(lines.size());
        SetText(g_noticeText[i], on ? lines[i] : "");
        SetVis(g_noticeText[i], on);
    }
    const std::vector<std::string> without = Wrap(T("Without the pack the game keeps its own menus and enlarges its own portraits."), 2);
    for (int i = 0; i < 4; ++i) SetText(g_help[i], i < static_cast<int>(without.size()) ? without[i] : "");
    SetText(g_actText[0], T("Close"));
    SetText(g_actText[1], T("Download page"));
    SetText(g_actText[2], T("Open game folder"));
    SetVis(g_act[1], LastHdPack().found == HdPack::Found::Nothing);   // it is here already, only not in its place
    SetVis(g_act[2], true);
}
// True = the notice is up now.
bool NoticeIfHdMissing(const Row& r, const std::string& value) {
    CheckHdPack();
    if (!AsksForMissingHd(r.ref, value)) return false;
    g_notice = true;
    const HdPack& p = LastHdPack();
    ds2::log().Write("revivalui: %s=%s without the HD pack (panels %s, portraits %s, dragons %s, %s%s): showing how to install it", r.ref.c_str(), value.c_str(), p.panels ? "yes" : "no", p.portraits ? "yes" : "no", p.dragons ? "yes" : "no",
                     p.found == HdPack::Found::Nothing ? "not found elsewhere" : p.found == HdPack::Found::Zip ? "not extracted: " : "wrong folder: ", p.where.c_str());
    return true;
}
void LoadAll() {
    CheckHdPack();
    g_notice = false;
    LoadMods();
    for (Row& r : g_rows) LoadRowValue(r);
    g_loaded = true;
    g_confirm = false;
    ClearSearch();
    g_untried = g_catList = false;   // (the category and its page stay as they were left)
    g_helpRow = OnModPage() ? kHelpMods : -1;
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

// The number boxes' template: the stock gold-amount edit box, like the Frame rate box. (The edit boxes of the multiplayer forms that take a point
// and a minus crash the game when cloned into this page: they rely on a "common template" of their own form, found with a test copy.)
constexpr const char* kNbTemplate = "ui:interfaces:backend:gold_transfer:gold_transfer:edit_gold";
// The search box takes the left of the category strip, where the right-aligned "Category" leaves the label column empty.
template <class Units> void BuildSearch(void* shell, void* iface, int left, int y, int ch, Units P) {
    static auto setMax = Export<void(__thiscall*)(void*, int)>("?SetMaxStringSize@UIEditBox@@QAEXH@Z");
    static auto setPerm = Export<void(__thiscall*)(void*, bool)>("?SetPermanentFocus@UIEditBox@@QAEX_N@Z");
    static auto setJust = Export<void(__thiscall*)(void*, int)>("?SetJustification@UIText@@QAEXW4JUSTIFICATION@@@Z");
    g_findFrame = Clone(shell, "ui:interfaces:backend:gold_transfer:gold_transfer:gold_tbox", "rev_find_frame");
    g_findEdit = Clone(shell, kNbTemplate, "rev_find_edit");
    g_findClear = Clone(shell, "button_texture_filtering", "rev_find_clear");
    if (!g_findFrame || !g_findEdit || !g_findClear) {
        for (void* w : {g_findFrame, g_findEdit, g_findClear}) SetVis(w, false);
        g_findFrame = g_findEdit = g_findClear = nullptr;
        return;
    }
    g_findL = left + P(12); g_findR = left + P(122); g_findT = y; g_findB = y + ch - 1;
    g_setRect(g_findFrame, g_findL, g_findR, g_findT, g_findB, false);
    g_setRect(g_findEdit, g_findL + 6, g_findR - 3, y + 2, y + ch - 3, false);
    g_setRect(g_findClear, g_findR + P(2), g_findR + P(28), y, y + ch, false);
    SetText(ChildOf(iface, g_findClear, "_text"), "X");
    g_setRect(g_catLabel, g_findR + P(8), g_getPosX(g_catLabel) + g_getW(g_catLabel), g_getPosY(g_catLabel), g_getPosY(g_catLabel) + g_getH(g_catLabel), false);
    if (setMax) setMax(g_findEdit, kFindChars);
    if (setPerm) setPerm(g_findEdit, false);
    // The template takes digits only (see the number boxes): every character from the space up, the accented letters of a code page included.
    BYTE* b = static_cast<BYTE*>(g_findEdit);
    unsigned* lo = reinterpret_cast<unsigned*>(b + 0x1A4);
    unsigned* hi = reinterpret_cast<unsigned*>(b + 0x1A8);
    if (!IsBadWritePtr(b + 0x1A4, 8) && *lo == 48 && *hi == 57) { *lo = 0x20; *hi = 0xFF; }
    static auto getColor = Export<ThisInt_t>("?GetColor@UIEditBox@@QBEHXZ");
    static int color = -1;   // (read once: a second build finds the box grey)
    static void* seen;
    if (seen != g_findEdit && getColor) { seen = g_findEdit; color = getColor(g_findEdit); }
    g_findColor = color;
    g_query.clear();
    g_findFocus = false;
    g_findHinted = true;
    FindLook();
    SetAllow(g_findEdit, false);
    ds2::log().Write("revivalui: search box made (limits %u..%u, text colour %08X)", *lo, *hi, g_findColor);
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
    if (g_editGet && g_editSet && g_editGuard) BuildSearch(shell, iface, bx, y, ch, P);
    else ds2::log().Write("revivalui: search box not made (edit box accessors or the scroll guard missing)");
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
        std::snprintf(nm, sizeof(nm), "rev_up_%d", i);
        s.up = Clone(shell, "button_texture_filtering", nm);
        std::snprintf(nm, sizeof(nm), "rev_down_%d", i);
        s.down = Clone(shell, "button_texture_filtering", nm);
        if (s.up && s.down) {
            const int half = cx + cw / 2, gap = P(3), w = (cw - cw / 2 - 2 * gap) / 2;
            g_setRect(s.up, half + gap, half + gap + w, y, y + ch - 1, false);
            g_setRect(s.down, cx + cw - w, cx + cw, y, y + ch - 1, false);
            SetText(ChildOf(iface, s.up, "_text"), "^");
            SetText(ChildOf(iface, s.down, "_text"), "v");
        }
        if (!s.label || !s.btn || !s.slider || !s.valText) { g_failed = true; ds2::log().Write("FAIL revivalui: slot %d was not made", i); return; }
        g_setRect(s.label, lx - P(34), lx + lw, y + (ch - lh) / 2, y + (ch - lh) / 2 + lh, false);   // to the panel's edge: "(Beta)" makes some names longer than the stock column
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
        (void)trackW;
        {   // The number row: [<] track [>] [number box] unit. The stock slider is 116 units wide with a 52-unit track and its value text to the
            // right; this one starts a little left of the button column (the labels end 20 units before it) and runs to the panel's inner edge, so
            // the track is longer (about 70 units: fewer positions per unit of drag) and the box and unit fit beside it.
            const int regionL = cx - P(12), regionR = cx + cw + P(32);
            const int aw = P(22), unitW = P(24), boxW = P(48), g4 = P(4);
            const int trackL = regionL + aw, trackR = regionR - unitW - g4 - boxW - g4 - aw;
            const int bigH = th * 5 / 4, by0 = y + (ch - bigH) / 2;   // a taller slider: bigger handle and arrows (the stock one is 16 units high)
            g_setRect(s.slider, trackL, trackR, by0, by0 + bigH, false);
            g_setRect(s.sl, regionL, trackL, by0, by0 + bigH, false);
            g_setRect(s.sr, trackR, trackR + aw, by0, by0 + bigH, false);
            static auto setJust = Export<void(__thiscall*)(void*, int)>("?SetJustification@UIText@@QAEXW4JUSTIFICATION@@@Z");
            if (setJust) setJust(s.valText, 0);   // the unit sits right after the box (the label template is right-aligned)
            const int boxL = trackR + aw + g4, boxR = boxL + boxW;
            s.nbL = boxL; s.nbR = boxR; s.nbT = y; s.nbB = y + ch - 1;
            g_setRect(s.valText, boxR + g4, regionR, y + (ch - lh) / 2, y + (ch - lh) / 2 + lh, false);
            (void)arrow;
        }
        y += pitch;
    }
    if (g_editGet && g_editSet && g_editGuard) {   // the number boxes: an unrestricted edit box of the stock multiplayer forms in a stock inner frame, one per slot
        static auto setMax = Export<void(__thiscall*)(void*, int)>("?SetMaxStringSize@UIEditBox@@QAEXH@Z");
        static auto setPerm = Export<void(__thiscall*)(void*, bool)>("?SetPermanentFocus@UIEditBox@@QAEX_N@Z");
        int made = 0, widened = 0;
        for (int i = 0; i < kSlots; ++i) {
            Slot& s = g_slots[i];
            std::snprintf(nm, sizeof(nm), "rev_nbf_%d", i);
            s.nbFrame = Clone(shell, "ui:interfaces:backend:gold_transfer:gold_transfer:gold_tbox", nm);
            std::snprintf(nm, sizeof(nm), "rev_nbe_%d", i);
            s.nbEdit = Clone(shell, kNbTemplate, nm);
            if (!s.nbFrame || !s.nbEdit) { SetVis(s.nbFrame, false); SetVis(s.nbEdit, false); s.nbFrame = s.nbEdit = nullptr; continue; }
            g_setRect(s.nbFrame, s.nbL, s.nbR, s.nbT, s.nbB, false);
            g_setRect(s.nbEdit, s.nbL + 6, s.nbR - 3, s.nbT + 2, s.nbB - 2, false);
            if (setMax) setMax(s.nbEdit, kNbChars);
            if (setPerm) setPerm(s.nbEdit, false);
            {   // The gold-amount template takes the characters 48..57 only (digits): its limits (the two dwords at +0x1A4 / +0x1A8 of the edit box,
                // found by reading a clone's memory next to the template's gas) are widened to the printable ASCII range, so a point and a minus can be
                // typed. Only when the two words hold the template's own 48 and 57 (another exe build: nothing is touched and the boxes take digits).
                BYTE* b = static_cast<BYTE*>(s.nbEdit);
                unsigned* lo = reinterpret_cast<unsigned*>(b + 0x1A4);
                unsigned* hi = reinterpret_cast<unsigned*>(b + 0x1A8);
                if (!IsBadWritePtr(b + 0x1A4, 8) && *lo == 48 && *hi == 57) { *lo = 0x20; *hi = 0x7E; ++widened; }
            }
            NbShow(s, false);
            ++made;
        }
        FitNumberBoxes(P(22));   // the track is 70 units long; the stock one has 52
        g_nbFull = made > 0 && widened == made;
        ds2::log().Write("revivalui: number boxes made for %d of %d slots; %s", made, kSlots, g_nbFull ? "every printable character can be typed (point, minus)" : "the box limits were not as expected: digits only");
    } else {
        ds2::log().Write("revivalui: number boxes not made (edit box accessors or the scroll guard missing): the sliders stay alone");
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
    static auto setJ = Export<void(__thiscall*)(void*, int)>("?SetJustification@UIText@@QAEXW4JUSTIFICATION@@@Z");
    // The help: four lines (three of the ini's comment, one saying when the change applies) across the page, left-aligned.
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
    for (int i = 0; i < gen::kCategoryCount; ++i) {   // the list of all categories: three columns over the rows and the page strip
        constexpr int kCols = 3, kLines = (gen::kCategoryCount + kCols - 1) / kCols;
        std::snprintf(nm, sizeof(nm), "rev_item_%d", i);
        g_catItem[i] = Clone(shell, "button_texture_filtering", nm);
        g_catItemText[i] = g_catItem[i] ? ChildOf(iface, g_catItem[i], "_text") : nullptr;
        if (!g_catItem[i] || !g_catItemText[i]) { g_failed = true; ds2::log().Write("FAIL revivalui: the list button %d was not made", i); return; }
        const int gap = P(6), w = (cx + cw - lx - (kCols - 1) * gap) / kCols, x = lx + i / kLines * (w + gap), iy = by + P(9) + P(32) + i % kLines * P(23);
        g_setRect(g_catItem[i], x, x + w, iy, iy + ch - 1, false);
        SetVis(g_catItem[i], false);
    }
    for (int i = 0; i < kNoticeLines; ++i) {   // the HD pack notice: from the category strip down to the action row
        std::snprintf(nm, sizeof(nm), "rev_notice_%d", i);
        g_noticeText[i] = Clone(shell, "text_filtering", nm);
        if (!g_noticeText[i]) { g_failed = true; ds2::log().Write("FAIL revivalui: the notice line %d was not made", i); return; }
        const int ny = by + P(9) + P(13) * i;
        g_setRect(g_noticeText[i], lx, cx + cw, ny, ny + lh, false);
        if (setJ) setJ(g_noticeText[i], just);
        SetVis(g_noticeText[i], false);
    }
    {   // "nothing found", where the first row would be
        g_findNone = Clone(shell, "text_filtering", "rev_find_none");
        if (g_findNone) {
            const int ny = by + P(9) + P(30) + (ch - lh) / 2;
            g_setRect(g_findNone, lx, cx + cw, ny, ny + lh, false);
            if (setJ) setJ(g_findNone, kCentered);
            SetVis(g_findNone, false);
        }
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
    if (!on) {
        g_catList = false;
        if (!g_query.empty()) g_findStale = true;
        ClearSearch();
    }
    if (on == g_pageUp) return;
    g_fpsFocus = g_fpsClear = g_fpsBlur = false;
    g_nbFocus = -1; g_nbClear = g_nbBlur = false;
    GStr name("options_revival");
    if (on) {
        for (const char* p : {"options_video", "options_audio", "options_input", "options_game", "options_bindings", "options_item_filters"}) {
            GStr s(p);
            g_hideIface(shell, s.p());
        }
        g_showOnTop(shell, name.p());
        if (g_findStale) { g_findStale = false; g_pageUp = true; RefreshPage(); }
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
void Apply() {
    HideTip();
    FpsCommit();   // OK pressed while the Frame rate box still holds typed text
    NbCommitFocused();   // ... or a number box
    TryOut();            // ... or a choice of this very moment
    SaveModRows();
    Changes ch;
    for (Row& r : g_rows)
        if (r.changed) ch.push_back({{r.g->section, r.g->key}, r.pending});
    g_loaded = false;   // the dialog is closing: the next opening reads the file again
    DisarmSave();
    PresetsKept();
    if (ch.empty()) { ds2::log().Write("revivalui: OK, nothing changed on the Revival page"); return; }
    if (!PutSettings(ch)) {   // not saved, so not in force either
        for (Row& r : g_rows) TakeBack(r);
        return;
    }
    for (Row& r : g_rows) {
        if (!r.changed) continue;
        if (r.g->cls == gen::kLive) {
            if (!TriedOut(r) || !SameValue(r.shown.c_str(), r.pending.c_str())) Give(r, r.pending);
            if (NeedsRestart(r.ref)) ds2::log().Write("revivalui: [%s] %s=%s saved; a restart is needed for it", r.g->section, r.g->key, r.pending.c_str());
        } else {
            if (r.g->cls == gen::kRestart) MarkRestart(r.ref);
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
    for (Row& r : g_rows) {
        if (g_loaded) TakeBack(r);
        if (r.changed) { any = true; r.changed = false; r.pending.clear(); }
    }
    g_untried = false;
    PresetsDropped();
    if (any) ds2::log().Write("revivalui: unsaved choices on the Revival page dropped");
    g_loaded = false;
}

int PageCount() { return static_cast<int>((Searching() ? HitStarts() : PageStarts(CatRows(g_cat))).size()) - 1; }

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
    std::string dir = g_ini;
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
    Changes ch;
    std::vector<int> idx = CatRows(g_cat, true);
    for (int i : idx) {
        Row& r = g_rows[i];
        r.changed = false; r.pending.clear();
        if (!r.saved.empty() && !SameValue(r.saved.c_str(), r.g->def)) ch.push_back({{r.g->section, r.g->key}, r.g->def});
    }
    if (!ch.empty() && !PutSettings(ch)) return;
    SettingChosen();
    std::set<std::string> written;
    for (const auto& c : ch) written.insert(c.first.first + "." + c.first.second);
    for (int i : idx) {   // the settings written, and those that were tried out and are at their default in the file
        Row& r = g_rows[i];
        const bool wrote = written.count(r.ref) != 0;
        if (r.g->cls == gen::kLive ? wrote || (TriedOut(r) && !SameValue(r.shown.c_str(), r.g->def)) : false) Give(r, r.g->def);
        else if (wrote && r.g->cls == gen::kRestart) MarkRestart(r.ref);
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
    if (g_notice && i == 0) {
        g_notice = false;
        CheckHdPack();   // installed meanwhile? the greyed row knows
        RefreshPage();
        return;
    }
    if (g_notice && i == 1) {
        if (g_noActivate) { ds2::log().Write("revivalui: [test] not opened: %s", kHdPackUrl); return; }
        LeaveExclusive();
        Open(kHdPackUrl, false);
        return;
    }
    if (g_notice) i = 1;   // "Open game folder" is the third button here
    else if (OnModPage()) {
        g_helpRow = kHelpMods;
        if (!i) {
            DisarmRestart();
            CreateDirectoryA(ModsFolder().c_str(), nullptr);
            LeaveExclusive();
            Open(ModsFolder(), true);
        } else if (PressRestart(i)) {
            Apply();
            if (Restart(i)) return;
            LoadAll();
            g_helpRow = kHelpMods;
        }
        RefreshPage();
        return;
    }
    if (i == 0) {
        const std::string log = LogPath();
        LeaveExclusive();
        Open(log.empty() ? std::string(g_ini).substr(0, std::string(g_ini).rfind('\\')) : log, log.empty());
    } else if (i == 1) {
        LeaveExclusive();
        Open(std::string(g_ini).substr(0, std::string(g_ini).rfind('\\')), true);
    } else if (g_cat) {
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
    SettingChosen();
    Chosen();
    NoticeIfHdMissing(r, r.pending);
    RefreshPage();   // the rows that depend on this one grey or un-grey, the help follows
}
// A double-click on a slider (track or thumb) puts the setting back to its default. Seen by the message hook, done at the next frame
// (after the click's own move of the slider, so the end result is the default).
// One press reaches every window under the pointer (the slider's handle, its bar, the page behind them), so messages are gathered into
// presses first: counted one by one, a single press on the handle was a double-click, and every drag of it ended in the default (R73).
struct Press {
    int slot = -1;        // the slider pressed on, -1 = something else
    DWORD at = 0;
    int x = 0, y = 0;     // in interface units
    bool click = false;   // released where it was pressed, not dragged
};
Press g_press, g_pressBefore;
bool g_pressHeld;
int g_dblSlot = -1;
DWORD g_dblAt;   // when the second click was released; the reset waits kDblSettleMs so the click's own slider move (it can arrive a frame later) is over
constexpr DWORD kDblSettleMs = 300;
void MouseAt(int* x, int* y) {
    static auto mx = Export<ThisInt_t>("?GetMouseX@UIShell@@QBEHXZ"), my = Export<ThisInt_t>("?GetMouseY@UIShell@@QBEHXZ");
    void* shell = Shell();
    *x = mx && shell ? mx(shell) : 0;
    *y = my && shell ? my(shell) : 0;
}
bool SamePlace(int x, int y, const Press& p) { return std::abs(x - p.x) <= 4 && std::abs(y - p.y) <= 4; }
void NotePress(int slot) {   // a press message; slot = the slider the window belongs to, or -1
    const DWORD now = GetTickCount();
    if (!g_pressHeld || now - g_press.at > 50) {   // a new press (the messages of one press come together; the time is for a release that was never seen)
        g_pressBefore = g_press;
        g_press = Press();
        g_press.at = now;
        MouseAt(&g_press.x, &g_press.y);
        g_pressHeld = true;
        g_dblSlot = -1;   // a new press before the reset is done: the player goes on, nothing is reset
    }
    if (slot >= 0) g_press.slot = slot;
}
void NoteRelease() {   // two clicks on one slider in the same place within the system's double-click time, neither of them a drag
    if (!g_pressHeld) return;
    g_pressHeld = false;
    int x, y;
    MouseAt(&x, &y);
    g_press.click = SamePlace(x, y, g_press);
    const Press& b = g_pressBefore;
    if (g_press.slot < 0 || !g_press.click || !b.click || b.slot != g_press.slot || g_press.at - b.at > GetDoubleClickTime() || !SamePlace(b.x, b.y, g_press)) return;
    g_dblSlot = g_press.slot;
    g_dblAt = GetTickCount();
    g_press = Press();   // (a third click is the first of the next pair)
}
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
        g_lastTab = "revival";
        ShowPage(shell, true);
        return true;
    }
    if (!g_built) return false;
    if (const Slot* s = SlotOf(window); !s || g_rows[s->row].g->kind != gen::kAction) { DisarmSave(); DisarmLeave(); }
    if (window != g_act[1] && window != g_act[2]) DisarmRestart();
    for (const Slot& s : g_slots)
        if (s.row >= 0 && (window == s.up || window == s.down)) {
            const int row = s.row;
            MoveMod(row, window == s.up ? -1 : 1);
            g_helpRow = row;
            const std::vector<int>& mods = ModRows();
            g_page = static_cast<int>(std::find(mods.begin(), mods.end(), row) - mods.begin()) / kSlots;
            RefreshPage();
            return true;
        }
    if (g_fpsEdit && window == g_fpsEdit) { g_fpsEnterAt = GetTickCount(); g_fpsFocus = false; FpsCommit(); RefreshPage(); return true; }   // Enter in the Frame rate box (the template's own notify): take it, the gold dialog's handler must not run
    for (Slot& s : g_slots)   // Enter in a number box (the template's own notify): take it, the gold dialog's handler must not run
        if (s.nbEdit && window == s.nbEdit) { g_nbEnterAt = GetTickCount(); g_nbFocus = -1; g_nbClear = g_nbBlur = false; NbCommit(s); RefreshPage(); return true; }
    if (g_findEdit && window == g_findEdit) { g_findEnterAt = GetTickCount(); FindDone(); return true; }   // Enter: the matches stay
    if (g_findClear && window == g_findClear) { EndSearch(); return true; }
    for (int i = 0; i < 3; ++i)
        if (window == g_act[i]) { OnAction(i, shell); return true; }
    if (window == g_more) { ++g_helpPage; UpdateHelp(); ds2::log().Write("revivalui: help page %d", g_helpPage + 1); return true; }
    if (window == g_catBtn) {
        ClearSearch();
        g_catList = !g_catList;
        g_helpRow = kHelpCat;
        ds2::log().Write("revivalui: list of categories %s", g_catList ? "opened" : "closed");
        RefreshPage();
        return true;
    }
    int item = -1;
    for (int i = 0; i < gen::kCategoryCount; ++i)
        if (window == g_catItem[i]) item = i;
    if (window == g_catPrev || window == g_catNext || item >= 0) {
        do g_cat = item >= 0 ? item : (g_cat + (window == g_catPrev ? gen::kCategoryCount - 1 : 1)) % gen::kCategoryCount;
        while (item < 0 && !CatShown(g_cat));
        g_catList = false;
        ClearSearch();
        g_page = 0;
        g_helpRow = kHelpCat;   // the mouse is on the selector: its line stays
        ds2::log().Write("revivalui: category %s", gen::kCategories[g_cat]);
        RefreshPage();
        return true;
    }
    if (window == g_pagePrev || window == g_pageNext || window == g_pageBtn) {
        const int pages = PageCount();
        int& page = Searching() ? g_findPage : g_page;
        page = (page + (window == g_pagePrev ? pages - 1 : 1)) % pages;
        g_helpRow = kHelpPage;   // the mouse (or the pad) is on the strip: its line stays
        ds2::log().Write("revivalui: page %d of %d", page + 1, pages);
        RefreshPage();
        return true;
    }
    if (Slot* s = SlotOf(window)) {
        if (g_settingSlider) return true;   // the page's own SetRange / SetValue, not the player
        Row& r = g_rows[s->row];
        g_helpRow = s->row;
        if (HdPackGrey(r.ref) && NoticeIfHdMissing(r, "1")) { RefreshPage(); return true; }   // the menu panels without the pack: the press shows how to install it
        if (GreyReason(s->row)) {   // no effect with the other choices: the press is taken, nothing changes, the help says why
            ds2::log().Write("revivalui: %s is greyed; press ignored", r.ref.c_str());
            ShowSlot(*s);
            UpdateHelp();
            return true;
        }
        if (IsLeave(s->row)) {
            const int row = s->row;
            if (PressLeave(row)) {
                Apply();   // what the page holds is kept, as with OK
                if (Leave(row)) return true;
                LoadAll();
            }
            RefreshPage();
            return true;
        }
        if (IsHeroButton(s->row)) {
            OpenHeroWindow();
            return true;
        }
        if (IsFeedback(s->row)) {
            if (g_noActivate) { ds2::log().Write("revivalui: [test] not opened: %s", kBetaPageUrl); return true; }
            LeaveExclusive();
            Open(kBetaPageUrl, false);
            return true;
        }
        if (r.g->kind == gen::kAction) {
            if (PressAction(s->row))
                if (const Row* hd = FindRow("Display.HdFeatures")) NoticeIfHdMissing(*hd, "on");
            Chosen();
            if (Searching()) {   // a preset ends the search, on the page where its button now says "Undo" or "Saved"
                const int row = s->row;
                ClearSearch();
                g_cat = g_rows[row].g->cat;
                const std::vector<int> rows = CatRows(g_cat), starts = PageStarts(rows);
                for (size_t p = 0; p + 1 < starts.size(); ++p)
                    for (int k = starts[p]; k < starts[p + 1]; ++k)
                        if (rows[k] == row) g_page = static_cast<int>(p);
                g_helpRow = row;
            }
            RefreshPage();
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
        if (m[0] == 3 && g_findEdit && g_pageUp) {   // a press on the search box takes the keyboard there; one anywhere else ends the typing (Tick)
            if (window == g_findEdit || window == g_findFrame) FocusFind();
            else g_findOtherAt = GetTickCount();
        }
        if (m[0] == 3 && g_fpsEdit) {   // a press: on the Frame rate box it takes the keyboard (the old text goes, so a number can be typed at once); anywhere else it ends the typing
            // One press reaches every window under the pointer (the box, its frame, the panel, the dialog): the box lost the keyboard only
            // when a press came that did not include the box (Tick compares the two times).
            if (window == g_fpsEdit || window == g_fpsFrame) {
                g_fpsBoxAt = GetTickCount();
                if (g_findFocus) { FindFocus(false); if (!g_fpsGrey) { SetAllow(g_fpsEdit, true); GiveKeyboard(g_fpsEdit); } }
                if (!g_fpsFocus) { g_fpsFocus = true; g_fpsClear = true; }
            } else {
                g_fpsOtherAt = GetTickCount();
            }
        }
        if (m[0] == 3) {   // a press: on a number box it takes the keyboard (the old text goes, so a number can be typed at once); anywhere else it ends the typing
            int hit = -1;
            for (int i = 0; i < kSlots; ++i)
                if (g_slots[i].nbOn && (window == g_slots[i].nbEdit || window == g_slots[i].nbFrame)) hit = i;
            if (hit >= 0) {
                g_nbBoxAt = GetTickCount();
                FindFocus(false);
                if (g_nbFocus != hit) {
                    if (g_nbFocus >= 0) g_nbCommitSlot = g_nbFocus;
                    g_nbFocus = hit; g_nbClear = true;
                    // the boxes do not allow input until clicked: allow this one and give it the keyboard (as the engine's own click does for an allowing box)
                    static auto give = Export<void(__thiscall*)(void*)>("?GiveFocus@UIEditBox@@QAEXXZ");
                    if (!g_slots[hit].nbGrey) { NbAllow(g_slots[hit], true); if (give) give(g_slots[hit].nbEdit); }
                }
            } else {
                g_nbOtherAt = GetTickCount();
            }
        }
        if (m[0] == 3 && g_tipUp) { HideTip(); g_tipClick = true; }
        if (m[0] == 4) NoteRelease();
        if (m[0] == 3) {
            int hit = -1;
            for (int i = 0; i < kSlots; ++i)
                if (g_slots[i].row >= 0 && g_slots[i].slider && (window == g_slots[i].slider || window == g_slots[i].st) && g_rows[g_slots[i].row].g->kind == gen::kNumber) hit = i;
            NotePress(hit);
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
// ---- the dialog opens on the tab it was left on ----
constexpr const char* kStockTabs[] = {"video", "audio", "input", "game"};
void NoteTab(const char* name) {
    for (const char* t : kStockTabs)
        if (!std::strcmp(t, name)) g_lastTab = t;
}
void ReopenLastTab(void* shell) {
    static auto setCheck = Export<SetBool_t>("?SetCheck@UITab@@QAEX_N@Z");
    static auto getCheck = Export<GetBool_t>("?GetCheck@UITab@@QAE_NXZ");
    if (g_lastTab.empty() || !g_tab || !setCheck || !getCheck) return;
    void* want = g_lastTab == "revival" ? g_tab : g_find(shell, ("tab_" + g_lastTab).c_str(), "options");
    if (!want || getCheck(want)) return;   // the game opened it there by itself
    for (const char* t : kStockTabs)
        if (void* w = g_find(shell, (std::string("tab_") + t).c_str(), "options"))
            if (w != want && getCheck(w)) setCheck(w, false);
    setCheck(want, true);
    ds2::log().Write("revivalui: the dialog opens on the tab it was left on: %s", g_lastTab.c_str());
    if (want == g_tab) {
        if (!g_pageUp) OnNotify("show_options_game", g_tab, shell);
        return;
    }
    void* d = FindDispatcher();
    static std::map<std::string, GStr*> names;
    GStr*& n = names[g_lastTab];
    if (!n) n = new GStr(("show_options_" + g_lastTab).c_str());
    if (d) (*reinterpret_cast<Notify_t**>(d))[10](d, reinterpret_cast<const char**>(const_cast<void*>(n->p())), want);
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
// The same for the number boxes: their template sends no message of its own on Enter, so the dialog's OK (onenter) is the only sign of it.
bool NbKeyFinish(const char* n) {
    const bool ok = !std::strcmp(n, "set_options"), cancel = !std::strcmp(n, "cancel_options");
    if (!(ok || cancel) || !g_pageUp || !g_built) return false;
    const bool justEntered = GetTickCount() - g_nbEnterAt < 300;   // the box's own Enter notify came first: only the dialog's OK is left to swallow
    if (g_nbFocus < 0 && !justEntered) return false;
    if (g_nbFocus >= 0 && GetTickCount() - g_nbOtherAt <= 1000 && g_nbOtherAt - g_nbBoxAt < 0x80000000u && g_nbOtherAt - g_nbBoxAt > 150) return false;   // a real click on OK / Cancel
    if (g_nbFocus >= 0) {
        Slot& s = g_slots[g_nbFocus];
        g_nbFocus = -1; g_nbClear = g_nbBlur = false;
        if (cancel) s.nbShown = NbBoxText(s);   // the typed text is dropped: the row's own value goes back into the box
        else NbCommit(s);
    }
    ds2::log().Write("revivalui: %s in a number box: typing %s, the dialog stays", ok ? "Enter" : "Escape", ok ? "applied" : "dropped");
    RefreshPage();
    return true;
}
bool Over(void* w);
// Enter in the search box only ends the typing; Escape empties a search (and the next one is the dialog's again). A real press on OK / Cancel is theirs.
bool FindKeyFinish(const char* n) {
    const bool ok = !std::strcmp(n, "set_options"), cancel = !std::strcmp(n, "cancel_options");
    if (!(ok || cancel) || !g_findEdit || !g_pageUp || !g_built || g_confirm || g_notice) return false;
    const bool typing = g_findFocus || GetTickCount() - g_findEnterAt < 300;
    if (ok ? !typing : !g_findFocus && g_query.empty()) return false;
    if (Over(g_find(Shell(), ok ? "button_ok" : "button_cancel", "options"))) return false;
    ds2::log().Write("revivalui: %s: search %s, the dialog stays", ok ? "Enter" : "Escape", ok ? "typing done" : "cleared");
    if (ok) FindDone();
    else EndSearch();
    return true;
}
// Escape while the list of categories is open closes the list, not the dialog. (The dialog's Cancel button sends the same message: then the mouse is on it.)
bool ListKeyFinish(const char* n) {
    if (!g_catList || !g_pageUp || !g_built || std::strcmp(n, "cancel_options") || Over(g_find(Shell(), "button_cancel", "options"))) return false;
    g_catList = false;
    ds2::log().Write("revivalui: Escape: list of categories closed, the dialog stays");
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
            if (NbKeyFinish(n)) return;
            if (FindKeyFinish(n)) return;
            if (ListKeyFinish(n)) return;
            if (!std::strncmp(n, "show_options_", 13) && g_dialogUp) NoteTab(n + 13);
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
    for (int i = 0; i < gen::kCategoryCount; ++i) { char n[16]; std::snprintf(n, sizeof(n), "item%d", i); one(n, g_catItem[i]); }
    one("page_prev", g_pagePrev); one("page_next", g_pageNext); one("more", g_more);
    for (int i = 0; i < 3; ++i) { char n[16]; std::snprintf(n, sizeof(n), "act%d", i); one(n, g_act[i]); }
    for (int i = 0; i < kSlots; ++i) {
        char n[24];
        std::snprintf(n, sizeof(n), "slot%d_btn", i); one(n, g_slots[i].btn);
        std::snprintf(n, sizeof(n), "slot%d_up", i); one(n, g_slots[i].up);
        std::snprintf(n, sizeof(n), "slot%d_down", i); one(n, g_slots[i].down);
        std::snprintf(n, sizeof(n), "slot%d_left", i); one(n, g_slots[i].sl);
        std::snprintf(n, sizeof(n), "slot%d_right", i); one(n, g_slots[i].sr);
        std::snprintf(n, sizeof(n), "slot%d_thumb", i); one(n, g_slots[i].st);
    }
    one("fps_edit", g_fpsEdit); one("fps_frame", g_fpsFrame);
    one("find", g_findEdit); one("find_clear", g_findClear); one("cat_label", g_catLabel);
    for (int i = 0; i < kSlots; ++i) {
        char n[24];
        std::snprintf(n, sizeof(n), "slot%d_nbox", i); one(n, g_slots[i].nbEdit);
        std::snprintf(n, sizeof(n), "slot%d_track", i); one(n, g_slots[i].slider);
        std::snprintf(n, sizeof(n), "slot%d_unit", i); one(n, g_slots[i].valText);
    }
    static auto mx = Export<ThisInt_t>("?GetMouseX@UIShell@@QBEHXZ"), my = Export<ThisInt_t>("?GetMouseY@UIShell@@QBEHXZ");
    if (mx && my) ds2::log().Write("revivalui: rect mouse %d %d (0x0)", mx(shell), my(shell));   // (where the harness's pointer is, for its scale)
    one("ok", g_find(shell, "button_ok", "options")); one("cancel", g_find(shell, "button_cancel", "options")); one("tab_revival", g_tab);
}
void BumpSlider(const Slot& s) {   // test only: a slider moves one position first, as the pad's Right does
    if (s.row < 0 || g_rows[s.row].g->kind != gen::kNumber || GreyReason(s.row)) return;
    static auto setValue = Export<void(__thiscall*)(void*, int, bool)>("?SetValue@UISlider@@QAEXH_N@Z");
    if (setValue) setValue(s.slider, (g_rows[s.row].cur + 1) % static_cast<int>(g_rows[s.row].choices.size()), false);
}
void ShowTip(int row, int fakeX, int fakeY);
void DumpWindows(void* shell) {
        for (const char* in : {"options", "options_video", "options_game"})
            for (void* w : Windows(g_findIface(shell, in)))
                ds2::log().Write("revivalui: dump %s '%s' %p parent %p (%d,%d) %dx%d order %d", in, WinName(w), w, Rd<void*>(w, 0x84), g_getPosX(w), g_getPosY(w), g_getW(w), g_getH(w), Export<ThisInt_t>("?GetDrawOrder@UIWindow@@QBEHXZ")(w));
}
void OpenRevivalTab(void* shell) {
    g_lastTab = "revival";
    ReopenLastTab(shell);
    if (!g_pageUp) OnNotify("show_options_game", g_tab, shell);
}
__declspec(noinline) void PressRevivalTab(void* shell) {   // (own function: __try cannot share one with objects that need unwinding)
    __try { OpenRevivalTab(shell); } __except (EXCEPTION_EXECUTE_HANDLER) { g_failed = true; }
}
void PressOptions(void* shell) {   // what the Options button of the menu that is up does
    if (InMainMenu()) { ClickMainMenu("button_options"); return; }
    void* d = FindDispatcher();
    void* from = OptionsSender(shell);
    if (d) (*reinterpret_cast<Notify_t**>(d))[10](d, reinterpret_cast<const char**>(const_cast<void*>(OptionsStr())), from ? from : g_find(shell, "tab_video", "options"));
}
// The first main menu of this run: the mod loader learns that the start went well. When it left the player's mods out because the start before had
// failed, the list of mods opens by itself and says so.
void FirstMainMenu(void* shell) {
    static enum { kStart, kOpen, kTab, kDone } step = kStart;
    static DWORD at;
    if (step == kDone || !InMainMenu()) return;
    if (step == kStart) {
        TellLoaderArrived();
        step = LastStartFailed() && !g_failed ? kOpen : kDone;
        at = GetTickCount();
    } else if (step == kOpen && g_tab && GetTickCount() - at > 1000) {
        PressOptions(shell);
        step = kTab;
    } else if (step == kTab && g_ifaceVisible(shell, OptionsStr())) {
        PressRevivalTab(shell);
        if (g_pageUp) {
            g_cat = 0;
            while (g_cat < gen::kCategoryCount - 1 && !IsModCat(g_cat)) ++g_cat;
            g_page = 0;
            g_helpRow = kHelpMods;
            RefreshPage();
            ds2::log().Write("revivalui: the last start failed: the list of mods is open");
        }
        step = kDone;
    }
}
void TestCommands(void* shell) {
    char path[MAX_PATH];
    std::snprintf(path, sizeof(path), "%s", g_ini);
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
        PressOptions(shell);
    } else if (!std::strncmp(cmd, "row", 3) && cmd[3] >= '0' && cmd[3] <= '5' && g_built) {   // press slot N (0-based) of the page shown
        const Slot& s = g_slots[cmd[3] - '0'];
        BumpSlider(s);
        OnNotify("", s.slider && s.row >= 0 && g_rows[s.row].g->kind == gen::kNumber ? s.slider : s.btn, shell);
    } else if ((!std::strncmp(cmd, "up", 2) || !std::strncmp(cmd, "down", 4)) && g_built) {   // "up N" / "down N": the order buttons of slot N
        const Slot& s = g_slots[std::clamp(std::atoi(cmd + (*cmd == 'u' ? 2 : 4)), 0, kSlots - 1)];
        OnNotify("", *cmd == 'u' ? s.up : s.down, shell);
    } else if (!std::strncmp(cmd, "cat", 3) && g_built) {   // next category; "cat N" = category N (0-based)
        int n = -1;
        if (sscanf_s(cmd + 3, "%d", &n) == 1 && n >= 0 && n < gen::kCategoryCount) { ClearSearch(); g_cat = n; g_page = 0; RefreshPage(); ds2::log().Write("revivalui: category %s", gen::kCategories[g_cat]); }
        else OnNotify("", g_catNext, shell);
    } else if (!std::strncmp(cmd, "hero ", 5)) {   // "hero open", "hero press ID ARG" ... (herowindow.cpp, HeroTest)
        HeroTest(cmd + 5);
    } else if (!std::strncmp(cmd, "list", 4) && g_built) {   // the middle button of the category strip; "list N" = then its item N
        int n = -1;
        OnNotify("", g_catBtn, shell);
        if (sscanf_s(cmd + 4, "%d", &n) == 1 && n >= 0 && n < gen::kCategoryCount) OnNotify("", g_catItem[n], shell);
    } else if (!std::strncmp(cmd, "findx", 5) && g_findClear) {   // the X of the search box
        OnNotify("", g_findClear, shell);
    } else if (!std::strncmp(cmd, "find", 4) && g_built) {   // the search box takes the keyboard as a press or Ctrl+F does
        FocusFind();
    } else if (!std::strncmp(cmd, "ctrlf", 5) && g_wnd) {   // test only: the key press Ctrl+F through the window procedure (Ctrl held for this thread alone)
        BYTE keys[256] = {}, held[256];
        GetKeyboardState(keys);
        std::memcpy(held, keys, sizeof(held));
        held[VK_CONTROL] = 0x80;
        held[VK_MENU] = 0;
        SetKeyboardState(held);
        SendMessageA(g_wnd, WM_KEYDOWN, 'F', 1);
        SetKeyboardState(keys);
    } else if (!std::strncmp(cmd, "tab ", 4)) {   // a stock tab, as a press on it: "tab audio"
        char name[16] = {};
        sscanf_s(cmd + 4, "%15s", name, 16);
        void* d = FindDispatcher();
        void* w = g_find(shell, (std::string("tab_") + name).c_str(), "options");
        GStr n((std::string("show_options_") + name).c_str());
        if (d && w) (*reinterpret_cast<Notify_t**>(d))[10](d, reinterpret_cast<const char**>(const_cast<void*>(n.p())), w);
    } else if (!std::strncmp(cmd, "act", 3) && cmd[3] >= '0' && cmd[3] <= '2' && g_built) {   // press action button N
        OnNotify("", g_act[cmd[3] - '0'], shell);
    } else if (!std::strncmp(cmd, "set ", 4) && g_built) {   // test only: "set Section.Key Value" chooses a value as a typed number does
        char ref[64] = {}, val[40] = {};
        Row* r = sscanf_s(cmd + 4, "%63s %39s", ref, 64, val, 40) == 2 ? FindRow(ref) : nullptr;
        if (!r || !StageValue(*r, val)) { ds2::log().Write("revivalui: set %s %s: no such row or value", ref, val); return; }
        RefreshPage();
    } else if (!std::strncmp(cmd, "live ", 5)) {   // test only: "live Section Key Value" asks the plugins as OK would (no row, no ini)
        char sec[40] = {}, key[40] = {}, val[40] = {};
        if (sscanf_s(cmd + 5, "%39s %39s %39s", sec, 40, key, 40, val, 40) == 3) AskPlugins(sec, key, val);
    } else if (!std::strncmp(cmd, "fpsfocus", 8) && g_fpsEdit && g_built) {   // test only: the box takes the keyboard as a click on it does (the front end's mouse is not reachable by the harness)
        static auto give = Export<void(__thiscall*)(void*)>("?GiveFocus@UIEditBox@@QAEXXZ");
        FindFocus(false);
        SetAllow(g_fpsEdit, true);
        if (give) give(g_fpsEdit);
        g_fpsFocus = true;
        g_fpsClear = true;
        g_fpsBoxAt = GetTickCount();
    } else if (!std::strncmp(cmd, "nbfocus", 7) && cmd[7] >= '0' && cmd[7] <= '5' && g_built) {   // test only: slot N's number box takes the keyboard as a click on it does
        static auto give = Export<void(__thiscall*)(void*)>("?GiveFocus@UIEditBox@@QAEXXZ");
        Slot& s = g_slots[cmd[7] - '0'];
        FindFocus(false);
        if (give && s.nbOn) { give(s.nbEdit); g_nbFocus = SlotIndex(s); g_nbClear = true; g_nbBoxAt = GetTickCount(); }
    } else if (!std::strncmp(cmd, "nbpos", 5)) {   // test only: every number row's slider positions as the game computes them (FPU mode of the game), and whether the default is one
        int bad = 0, rows = 0;
        for (const Row& r : g_rows) {
            if (r.g->kind != gen::kNumber) continue;
            ++rows;
            bool onGrid = false;
            std::string list;
            for (size_t i = r.g->optional ? 1 : 0; i < r.choices.size(); ++i) {
                if (SameValue(r.choices[i].value.c_str(), r.g->def)) onGrid = true;
                if (list.size() < 150) list += r.choices[i].value + " ";
            }
            if (!onGrid && r.g->def[0]) ++bad;
            ds2::log().Write("revivalui: nbpos %s default '%s' %s positions %d: %s", r.ref.c_str(), r.g->def, onGrid ? "ON GRID" : (r.g->def[0] ? "OFF GRID" : "none"), static_cast<int>(r.choices.size()), list.c_str());
        }
        ds2::log().Write("revivalui: nbpos done: %d number rows, %d with the default off the grid", rows, bad);
    } else if (!std::strncmp(cmd, "nbdump", 6) && g_built) {   // test only: the dwords of slot 0's number box (where the template's input limits live)
        const BYTE* b = static_cast<const BYTE*>(g_slots[0].nbEdit);
        std::string t;
        char x[24];
        for (int off = 0x100; off < 0x240; off += 4) { std::snprintf(x, sizeof(x), "%X:%X ", off, *reinterpret_cast<const unsigned*>(b + off)); t += x; }
        ds2::log().Write("revivalui: nbdump %s", t.c_str());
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
        for (void* w : {s.label, s.btn, s.slider, s.valText, s.sl, s.sr, s.st, s.up, s.down, s.nbFrame, s.nbEdit})
            if (Over(w) && (w != s.nbFrame && w != s.nbEdit || s.nbOn)) return s.row;
    }
    return -1;
}
int HoveredStrip() {   // the search box, the category selector, the page strip (label, arrows, button) or the buttons under the mods: its help line, else -1
    if (OnModPage())
        for (void* w : g_act)
            if (Over(w)) return kHelpMods;
    for (void* w : {g_findFrame, g_findEdit, g_findClear})
        if (Over(w)) return kHelpFind;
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
        for (const std::string& l : Wrap(T(StripHelp(row)), 5, false, kTipChars)) L.push_back(l);
    } else {
    const Row& r = *rp;
    const gen::Row& g = *r.g;
    L.push_back(LabelOf(g));
    if (g.beta) L.push_back(T("Beta: new, may go wrong. Tell us: dsii.uk/beta."));
    if (Searching() || (g.beta && IsBetaCat(g_cat))) L.push_back(std::string(T("Category")) + ": " + T(gen::kCategories[g.cat]));
    if (r.mod >= 0) {
        L.push_back(std::string(T("Now: ")) + T(ShownNow(r).c_str()) + (r.changed ? T(" (unsaved)") : ""));
        for (const std::string& l : Wrap(ModNote(row), 2, false, kTipChars)) L.push_back(l);
    } else if (g.kind != gen::kAction) {
        L.push_back(std::string("[") + g.section + "] " + g.key);
        L.push_back(std::string(T("Default: ")) + T(DefaultShown(row).c_str()));
        L.push_back(std::string(T("Now: ")) + T(ShownNow(r).c_str()) + (r.changed ? T(" (unsaved)") : ""));
        L.push_back(WhenText(r));
    }
    if (const char* why = GreyReason(row))
        for (const std::string& l : Wrap((r.mod >= 0 ? std::string() : std::string(T("No effect now: "))) + why, 3, false, kTipChars)) L.push_back(l);
    for (const std::string& l : Wrap(r.mod >= 0 ? ModHelp(row) : (g.kind == gen::kAction ? ActionLead(row) : std::string()) + g.help, 5, false, kTipChars)) L.push_back(l);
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
    for (Slot& s : g_slots)   // an edit box draws over the tooltip too: the number boxes the tooltip covers are hidden while it is up (not the one being typed in)
        if (s.nbOn && SlotIndex(s) != g_nbFocus && x < s.nbR && s.nbL < x + W && y < s.nbB && s.nbT < y + H) {
            SetVis(s.nbFrame, false);
            SetVis(s.nbEdit, false);
            s.nbUnderTip = true;
        }
    if (g_findEdit && !g_findFocus && !g_confirm && !g_notice && x < g_findR && g_findL < x + W && y < g_findB && g_findT < y + H) {   // ... and so is the search box
        for (void* w : {g_findFrame, g_findEdit}) SetVis(w, false);
        g_findUnderTip = true;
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
    ds2::log().Write("revivalui: tooltip for %s at (%d,%d) size %dx%d, mouse (%d,%d) screen %dx%d", cat ? (row == kHelpCat ? "the category selector" : row == kHelpPage ? "the page strip" : "the search box") : rp->ref.c_str(), x, y, W, H, m_x, m_y, SW, SH);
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
    for (Slot& s : g_slots) { s.bx += dx; s.by += dy; s.nbL += dx; s.nbR += dx; s.nbT += dy; s.nbB += dy; }   // the buttons' full rectangles (the Frame rate button shrinks from them)
    g_fpsL += dx; g_fpsR += dx; g_fpsT += dy; g_fpsB += dy;
    g_findL += dx; g_findR += dx; g_findT += dy; g_findB += dy;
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

// ---- the multiplayer provider screen: "GameSpy" -> the community server (opt-in, [Multiplayer] CommunityServerButton) ----------------
// The provider screen (ui/interfaces/frontend/multiplayer_provider, Logic.ds2res and xLogic.ds2res) names its third button "GameSpy" and
// its rollover text says GameSpy; the button leads to the login of the revived server (DS2Multiplayer), not to GameSpy. The words are plain
// text in the screen's file (no string-table key). The button is replaced only when its text is exactly "GameSpy"; the description is then
// replaced with it (it cannot be read back), so a pack that kept the word GameSpy but translated the description gets the English one. Done each time the screen is built (the window pointer changes).
bool g_commLabel;
void CommunityLabels(void* shell) {
    static void* done;
    if (!g_commLabel) return;
    void* t = g_findIface(shell, "multiplayer_provider") ? g_find(shell, "text_gamespy", "multiplayer_provider") : nullptr;
    if (!t) { done = nullptr; return; }
    if (t == done) return;
    done = t;
    if (GetText(t) != "GameSpy") {
        ds2::log().Write("revivalui: provider screen button text is not the stock English one; left alone");
        return;
    }
    SetText(t, "Community Server");
    static auto boxSet = Export<void(__thiscall*)(void*, const void*)>("?SetText@UITextBox@@AAEXABV?$gpbstring@D@@@Z");
    void* d = g_find(shell, "desc_gamespy", "multiplayer_provider");
    if (d && boxSet) {
        GStr g("Log in to the community server and play Dungeon Siege II with other players.\n\nUses parties stored online on the community server.");
        boxSet(d, g.p());
    }
    ds2::log().Write("revivalui: provider screen: the GameSpy button now reads Community Server (description %s)", d && boxSet ? "changed" : "not found");
}

// [Fixes] ConversationPause (opt-in): while an NPC conversation box is open in single player the game is paused with its own user pause,
// and the pause is lifted when the box closes. A pause the player made himself is never touched. Multiplayer never pauses.
bool g_convPause;
bool g_convPausedByUs;
Singleton_t g_appSingleton;
SetBool_t g_userPause;
GetBool_t g_isUserPaused;
bool(__cdecl* g_isSinglePlayer)();

void ConversationPause(void* shell) {
    if ((!g_convPause && !g_convPausedByUs) || !g_appSingleton || !g_userPause || !g_isUserPaused || !g_isSinglePlayer) return;
    static GStr* box = new GStr("dialogue_box");   // the NPC conversation interface
    void* app = g_appSingleton();
    if (!app) return;
    const bool open = g_convPause && g_ifaceVisible(shell, box->p()) && g_isSinglePlayer();
    const bool paused = (g_isUserPaused(app) & 1) != 0;
    if (open && !paused && !g_convPausedByUs) {
        g_userPause(app, true);
        g_convPausedByUs = (g_isUserPaused(app) & 1) != 0;
        ds2::log().Write("revivalui: conversation open: game paused (%s)", g_convPausedByUs ? "yes" : "refused");
    } else if (!open && g_convPausedByUs) {
        if (paused) g_userPause(app, false);
        g_convPausedByUs = false;
        ds2::log().Write("revivalui: conversation closed: game resumed");
    }
}

// The same for the number boxes (one per slot): a box may hold the keyboard only while the page shows it.
void KeepNumberKeyboardOnPage(void* shell) {
    static auto getAllow = Export<GetBool_t>("?GetAllowInput@UIEditBox@@QBE_NXZ");
    static auto setAllow = Export<void(__thiscall*)(void*, bool)>("?SetAllowInput@UIEditBox@@QAEX_N@Z");
    if (!getAllow || !setAllow || !g_find || !g_slots[0].nbEdit) return;
    const bool onPage = g_pageUp && g_built && !g_failed;
    for (int i = 0; i < kSlots; ++i) {
        if (onPage && g_slots[i].nbOn) continue;
        char nm[24];
        std::snprintf(nm, sizeof(nm), "rev_nbe_%d", i);
        void* box = g_find(shell, nm, "options_revival");
        if (!box || !getAllow(box)) continue;
        setAllow(box, false);
        static int n;
        if (n < 20) { ++n; ds2::log().Write("revivalui: number box %d held the keyboard while %s; released", i, g_pageUp ? "the page did not show it" : "the page was down"); }
    }
}

// The search box holds the keyboard only while the page shows it and it was chosen.
void KeepFindKeyboardOnPage(void* shell) {
    static auto getAllow = Export<GetBool_t>("?GetAllowInput@UIEditBox@@QBE_NXZ");
    if (!getAllow || !g_find || !g_findEdit) return;
    if (g_pageUp && g_built && !g_failed && g_findFocus) return;
    void* box = g_find(shell, "rev_find_edit", "options_revival");
    if (box && getAllow(box)) SetAllow(box, false);
}

void Tick() {
    void* shell = Shell();
    if (!shell) return;
    KeepFpsKeyboardOnPage(shell);
    CommunityLabels(shell);
    ConversationPause(shell);
    KeepNumberKeyboardOnPage(shell);
    KeepFindKeyboardOnPage(shell);
    if (g_testHook) TestCommands(shell);
    HeroTick();
    static bool under;
    if (HeroWindowUp()) {   // it lies over the page and has the mouse and the keyboard
        HideTip();
        if (!under) BoxesUnder();
        under = true;
        return;
    }
    if (under) { under = false; HideTip(true); }
    FirstMainMenu(shell);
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
        if (g_pageUp || g_loaded) { Discard(); g_pageUp = false; g_built = false; g_findFocus = false; g_query.clear(); }
        return;
    }
    // The front end and the world each build their own "options" interface (the world's is new): a tab or page of the old one is gone.
    if (g_tab && g_find(shell, "tab_revival", "options") != g_tab) {
        ds2::log().Write("revivalui: the options interface was rebuilt; making the tab again");
        Discard();
        g_tab = nullptr; g_built = false; g_pageUp = false;
        g_findFocus = false; g_query.clear();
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
        g_padFocusedWin = f;
        if (f != last) {
            last = f;
            for (const Slot& s : g_slots)
                if (f && s.row >= 0 && (f == s.btn || f == s.slider || f == s.sl || f == s.sr || f == s.st || f == s.up || f == s.down) && g_helpRow != s.row) { g_helpRow = s.row; UpdateHelp(); }
            const int strip = !f ? -1 : (f == g_findEdit || f == g_findClear) ? kHelpFind : (f == g_catPrev || f == g_catBtn || f == g_catNext) ? kHelpCat : (f == g_pagePrev || f == g_pageBtn || f == g_pageNext) ? kHelpPage : -1;
            if (strip != -1 && g_helpRow != strip) { g_helpRow = strip; UpdateHelp(); }
        }
    }
    if (g_fpsEdit && g_pageUp && g_built) {
        if (g_fpsFocus && g_fpsOtherAt && g_fpsOtherAt - g_fpsBoxAt < 0x80000000u && g_fpsOtherAt - g_fpsBoxAt > 150) g_fpsBlur = true;   // a later press elsewhere
        {   // the template's Enter handling switches the box's input off after the select message; the page wants it ready for the next click
            static auto setAllow = Export<void(__thiscall*)(void*, bool)>("?SetAllowInput@UIEditBox@@QAEX_N@Z");
            static auto getAllow = Export<GetBool_t>("?GetAllowInput@UIEditBox@@QBE_NXZ");
            if (setAllow && getAllow && g_fpsOnPage && !g_fpsGrey && !g_findFocus && g_nbFocus < 0 && !getAllow(g_fpsEdit)) setAllow(g_fpsEdit, true);
        }
        if (g_fpsClear) { g_fpsClear = false; SetFpsBoxText(""); }
        if (g_fpsBlur) { g_fpsBlur = false; g_fpsFocus = false; FpsCommit(); RefreshPage(); ds2::log().Write("revivalui: Frame rate box lost the keyboard"); }
    }
    if (g_pageUp && g_built && g_slots[0].nbEdit) {
        {   // The pad's on-screen keyboard (DS2Controller): the box it types into counts as the clicked box. Start = Enter applies (OnNotify); B or the
            // keyboard's own close key drops what was typed.
            HMODULE cm = GetModuleHandleA("DS2Controller.asi");
            auto kbWin = cm ? reinterpret_cast<void*(__cdecl*)()>(GetProcAddress(cm, "DS2Pad_KeyboardWindow")) : nullptr;
            void* kb = kbWin ? kbWin() : nullptr;
            int kbSlot = -1;
            for (Slot& s : g_slots) if (kb && s.nbOn && s.nbEdit == kb) kbSlot = SlotIndex(s);
            if (kbSlot >= 0 && g_nbPadSlot != kbSlot) {
                if (g_nbFocus >= 0 && g_nbFocus != kbSlot) NbCommit(g_slots[g_nbFocus]);
                FindFocus(false);
                g_nbPadSlot = g_nbFocus = kbSlot; g_nbClear = true; g_nbBoxAt = GetTickCount();
                ds2::log().Write("revivalui: pad keyboard opened on number box %d", kbSlot);
            } else if (kbSlot < 0 && g_nbPadSlot >= 0) {
                const int f = g_nbPadSlot;
                g_nbPadSlot = -1;
                if (g_nbFocus == f) {   // still ours: Enter did not come (the pad closed the keyboard without confirming)
                    g_nbFocus = -1; g_nbClear = g_nbBlur = false;
                    RefreshPage();   // the box shows the row's own value again
                    ds2::log().Write("revivalui: pad keyboard closed without Enter: number box %d typing dropped", f);
                }
            }
        }
        if (g_nbFocus >= 0 && g_nbOtherAt && g_nbOtherAt - g_nbBoxAt < 0x80000000u && g_nbOtherAt - g_nbBoxAt > 150) g_nbBlur = true;   // a later press elsewhere
        if (g_nbCommitSlot >= 0) { Slot& from = g_slots[g_nbCommitSlot]; g_nbCommitSlot = -1; NbCommit(from); }
        if (g_nbClear) { g_nbClear = false; if (g_nbFocus >= 0) SetNbBoxText(g_slots[g_nbFocus], ""); }
        if (g_nbBlur) {
            g_nbBlur = false;
            const int f = g_nbFocus;
            g_nbFocus = -1;
            if (f >= 0) { NbCommit(g_slots[f]); RefreshPage(); ds2::log().Write("revivalui: number box %d lost the keyboard", f); }
        }
        NbRevertStray();
        NbApplyAllow();
    }
    if (g_pageUp && g_built && g_findEdit && !g_confirm && !g_notice) {
        HMODULE cm = GetModuleHandleA("DS2Controller.asi");
        auto kbWin = cm ? reinterpret_cast<void*(__cdecl*)()>(GetProcAddress(cm, "DS2Pad_KeyboardWindow")) : nullptr;
        const bool pad = kbWin && kbWin() == g_findEdit;   // the pad's on-screen keyboard types into it
        static bool wasPad;
        if (pad && !wasPad) FocusFind();
        else if (!pad && wasPad) FindDone();
        wasPad = pad;
        if (g_findFocus && g_findOtherAt && g_findOtherAt - g_findBoxAt < 0x80000000u && g_findOtherAt - g_findBoxAt > 150) FindDone();
        if (g_findFocus) {
            static auto getAllow = Export<GetBool_t>("?GetAllowInput@UIEditBox@@QBE_NXZ");
            if (getAllow && !getAllow(g_findEdit)) SetAllow(g_findEdit, true);   // (the template's Enter handling switches it off)
        }
        if (g_findFocus) {   // (without the keyboard the box holds the hint or the query, and nothing changes it)
            const std::string text = FindBoxText();
            if (text != g_query) Search(text);
        }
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
            if ((hr >= 0 || IsStripHelp(hr)) && hr != g_helpRow) { g_helpRow = hr; UpdateHelp(); ds2::log().Write("revivalui: hover %s", hr == kHelpCat ? "the category selector" : hr == kHelpPage ? "the page strip" : hr == kHelpFind ? "the search box" : hr < 0 ? "the buttons under the mods" : g_rows[hr].ref.c_str()); }
        }
        static auto down = Export<GetBool_t>("?GetLButtonDown@UIShell@@QBE_NXZ");
        const bool d = down && down(shell);
        if ((d && !wasDown) || g_tipClick) { HideTip(); tipDone = true; }
        g_tipClick = false;
        wasDown = d;
        if ((hr >= 0 || IsStripHelp(hr)) && !g_catList && !g_findFocus && !tipDone && !g_tipUp && GetTickCount() - since >= kTipDelayMs) { tipDone = true; ShowTip(hr, -1, -1); }
    } else {
        HideTip();
    }
    if (g_untried && g_pageUp && g_built && GetTickCount() - g_chosenAt >= kTryMs) {
        static auto held = Export<GetBool_t>("?GetLButtonDown@UIShell@@QBE_NXZ");
        if (!held || !held(shell)) { TryOut(); UpdateHelp(); }
    }
    const bool up = g_ifaceVisible(shell, g_optionsName->p());
    if (up && !g_dialogUp) ReopenLastTab(shell);
    g_dialogUp = up;
    // The dialog was closed some way other than OK or Cancel (Escape, the world closing it): our page's unsaved choices go.
    if (!up && (g_pageUp || g_loaded)) { Discard(); ShowPage(shell, false); }
}


}  // namespace

void OnFrame(HWND window) {
    g_wnd = window;
    __try { Tick(); } __except (PassAv(GetExceptionCode())) { g_failed = true; ds2::log().Write("FAIL revivalui: exception %08lX in Tick; off for this run", GetExceptionCode()); }
}

bool SearchKey() {
    __try { return FocusFind(); } __except (PassAv(GetExceptionCode())) { g_failed = true; return false; }
}

bool Asleep() {
    void* shell = Shell();
    if (g_failed || g_testHook) return false;
    const bool asleep = shell && g_tab && !g_pageUp && g_optionsName && !g_ifaceVisible(shell, g_optionsName->p()) && !g_findIface(shell, "main_menu");
    if (asleep) g_dialogUp = false;
    return asleep;
}

// The rows this plugin carries out itself (DS2ApplyLiveSetting in mods/revivalmenu/menu.cpp). The labels of the provider screen are set when that
// screen is built, which is after this; a pause of ours is lifted by the next frame's ConversationPause.
int ApplyOwn(const char* section, const char* key, const char* value) {
    const bool on = std::atoi(value) != 0;
    if (!_stricmp(section, "Multiplayer") && !_stricmp(key, "CommunityServerButton")) { g_commLabel = on; return 1; }
    if (!_stricmp(section, "Fixes") && !_stricmp(key, "ConversationPause")) { g_convPause = on; return 1; }
    if (!_stricmp(section, "RevivalUI") && !_stricmp(key, "DeveloperTools")) return 1;   // the page looks at the choice itself (rows.cpp, CatShown)
    return 0;
}

bool Init(const char* iniPath) {
    g_ini = iniPath;
    { ds2::Ini ini(g_ini); g_commLabel = ini.Bool("Multiplayer", "CommunityServerButton", false); g_convPause = ini.Bool("Fixes", "ConversationPause", false); }
    g_noActivate = GetEnvironmentVariableA("DS2_REVIVALUI_NOACTIVATE", nullptr, 0) > 0;
    g_testHook = GetEnvironmentVariableA("DS2_REVIVALUI_TEST", nullptr, 0) > 0;
    LogBeta();
    g_shellSingleton = Export<Singleton_t>("?FUBI_GetClassSingleton@UIShell@@CAPAV1@XZ");
    g_appSingleton = Export<Singleton_t>("?FUBI_GetClassSingleton@AppModule@@CAPAV1@XZ");
    g_userPause = Export<SetBool_t>("?UserPause@AppModule@@QAEX_N@Z");
    g_isUserPaused = Export<GetBool_t>("?IsUserPaused@AppModule@@QAE_NXZ");
    g_isSinglePlayer = Export<bool(__cdecl*)()>("?IsSinglePlayer@@YA_NXZ");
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
        return false;
    }
    g_strCtor = reinterpret_cast<StrCtor_t>(ctor);
    g_strDtor = reinterpret_cast<StrDtor_t>(dtor);
    g_editGuard = GuardEditBoxScroll();
    return true;
}

}  // namespace options
