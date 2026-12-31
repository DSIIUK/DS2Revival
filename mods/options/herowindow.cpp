#include "herowindow.h"
#include "gamegui.h"
#include "hero.h"
#include "language.h"
#include "leave.h"
#include "rows.h"
#include "../common/plugin.h"
#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>

namespace options {
namespace {

using namespace hero;
using gui::Box;

constexpr int W = 760, H = 540;
constexpr Box kMembers{12, 44, 160, 440}, kPanel{178, 70, W - 190, 414};
constexpr int kX = kPanel.l + 16, kRowH = 41, kRows = 9, kListTop = kPanel.t + 34, kListW = 332, kCopyRows = 6;
constexpr int kGold = kValues, kSearch = kValues + 1;   // what the keyboard can be in, besides the values
constexpr unsigned kQualityColour[] = {0xFFEBEBEB, 0xFFCC66FF, 0xFFFFFF00}, kRareColour = 0xFF00FFFF, kFillNow = 0xFF96703A, kFillNew = 0xFF46823C;
constexpr const char* kQualityText[] = {"Normal", "Unique", "From a set"};

enum Hot { hNone, hClose, hTab, hMember, hLess, hMore, hBar, hBox, hTake, hSearch, hNoSearch, hQuality, hKind, hKindItem, hRow, hRowAdd, hList, hScroll, hMake, hAdd, hDrop,
           hReview, hReset, hUndo, hShut, hYes, hNo, hCopies, hCopy, hStop, hEvery };
enum Tab { tCharacter, tItems, tBack };
enum Ask { aNothing, aApply, aBack, aShut };

gui::Screen g_s("dsr_hero");
Tab g_tab;
bool g_menu;                         // opened in the main menu: only the copies
std::vector<Member> g_members;
Plan g_plan;
int g_who, g_gold;
int g_focus = -1;
std::string g_typed, g_search;
std::vector<int> g_found;            // places in Items()
int g_quality = -1, g_kind = -1, g_top, g_item = -1, g_grab;
bool g_kinds;                        // the list of kinds is open
Make g_make = kPlain;
Ask g_ask;
std::vector<Copy> g_copies;
int g_copyTop, g_copy = -1;
std::string g_say;                   // the line at the bottom, until the next change
bool g_sayBad;
DWORD g_heldAt, g_stepAt, g_blinkAt;

std::string Group(int n) {   // 1,234,567
    std::string s = std::to_string(n);
    for (int i = static_cast<int>(s.size()) - 3; i > (n < 0 ? 1 : 0); i -= 3) s.insert(i, T(","));
    return s;
}
std::string Fill(const char* text, const std::string& a, const std::string& b = "") {   // %1 and %2 in a translated text
    std::string s = T(text);
    for (const auto& [mark, value] : {std::pair<const char*, const std::string&>{"%1", a}, {"%2", b}})
        if (const size_t at = s.find(mark); at != std::string::npos) s.replace(at, 2, value);
    return s;
}
Member& Who() { return g_members[g_who]; }
Change& Of() { return g_plan.of[g_who]; }
int ChangesOf(size_t k) {
    const Change& c = g_plan.of[k];
    int n = static_cast<int>(c.items.size()) + (c.takeBack ? 1 : 0);
    for (int i = 0; i < kValues; ++i) n += c.to[i] != g_members[k].now[i];
    return n;
}
int Changes() {
    int n = g_plan.gold != g_gold;
    for (size_t k = 0; k < g_members.size(); ++k) n += ChangesOf(k);
    return n;
}
void Clean() {   // the hero as they are, and no changes
    g_members = Members();
    g_gold = Gold();
    g_plan = Plan();
    g_plan.gold = g_gold;
    for (const Member& m : g_members) {
        Change c;
        std::copy(std::begin(m.now), std::end(m.now), c.to);
        g_plan.of.push_back(std::move(c));
    }
    if (g_who >= static_cast<int>(g_members.size())) g_who = 0;
}
int FreeThen(int k) {   // the points to spend when the plan is carried out
    const Member& m = g_members[k];
    const Change& c = g_plan.of[k];
    return c.takeBack ? c.to[kLevel] + c.to[kExtra] : m.free + c.to[kLevel] - m.now[kLevel] + c.to[kExtra] - m.now[kExtra];
}
void Say(const std::string& text, bool bad = false) { g_say = text; g_sayBad = bad; }

// ---- values ---------------------------------------------------------------------------------------------------------------------------------
int Least(int v) { return v == kGold ? 0 : Who().least[v]; }
int Most(int v) { return v == kGold ? std::max(MostGold(), g_gold) : Who().most[v]; }
int Now(int v) { return v == kGold ? g_gold : Who().now[v]; }
int To(int v) { return v == kGold ? g_plan.gold : Of().to[v]; }
void Set(int v, int to) {
    to = std::clamp(to, Least(v), Most(v));
    if (to == To(v)) return;
    (v == kGold ? g_plan.gold : Of().to[v]) = to;
    g_say.clear();
    g_s.Redraw();
}
void Commit() {   // what was typed counts when the keyboard goes elsewhere
    if (g_focus >= 0 && g_focus <= kGold && !g_typed.empty()) Set(g_focus, std::atoi(g_typed.substr(0, 9).c_str()));
    g_focus = -1;
    g_typed.clear();
    g_s.Redraw();
}
void Focus(int what) {
    Commit();
    g_focus = what;
    g_blinkAt = GetTickCount();
}

// ---- items ----------------------------------------------------------------------------------------------------------------------------------
void Find() {
    std::vector<std::string> words;
    std::string find = g_search;
    CharLowerA(find.data());
    for (size_t i = 0; i < find.size();) {
        const size_t end = std::min(find.find(' ', i), find.size());
        if (end > i) words.push_back(find.substr(i, end - i));
        i = end + 1;
    }
    g_found.clear();
    const std::vector<Item>& all = Items();
    for (size_t n = 0; n < all.size(); ++n) {
        const Item& i = all[n];
        if ((g_quality >= 0 && i.quality != g_quality) || (g_kind >= 0 && i.kind != g_kind)) continue;
        std::string text;
        if (!words.empty()) {   // the name, the kind or the level
            text = i.find + " " + T(kKindText[i.kind]) + " " + std::to_string(i.level);
            CharLowerA(text.data());
        }
        if (std::all_of(words.begin(), words.end(), [&](const std::string& w) { return text.find(w) != std::string::npos; })) g_found.push_back(static_cast<int>(n));
    }
    if (!words.empty())   // first the items with these words in their name, then those of such a kind or level
        std::stable_partition(g_found.begin(), g_found.end(), [&](int n) { return std::all_of(words.begin(), words.end(), [&](const std::string& w) { return all[n].find.find(w) != std::string::npos; }); });
    g_top = 0;
    if (std::find(g_found.begin(), g_found.end(), g_item) == g_found.end()) g_item = g_found.empty() ? -1 : g_found[0];
    g_s.Redraw();
}
void Scroll(int to) { g_top = std::clamp(to, 0, std::max(0, static_cast<int>(g_found.size()) - kRows)); g_s.Redraw(); }
void ScrollCopies(int to) { g_copyTop = std::clamp(to, 0, std::max(0, static_cast<int>(g_copies.size()) - kCopyRows)); g_s.Redraw(); }
void AddItem(int item) {
    if (Of().items.size() >= 40) return;   // (a pack has 70 places; the game takes 255 things at most)
    Of().items.push_back({item, Items()[item].magic ? g_make : kPlain});
    g_say.clear();
    gui::Sound("s_ui_glb_bttn_accept");
    g_s.Redraw();
}
std::string NameOf(const NewItem& n) {
    const Item& i = Items()[n.item];
    return n.make == kRare ? i.name + " (" + T("rare") + ")" : i.name;
}
unsigned ColourOf(const Item& i, Make make) { return i.magic && make == kRare ? kRareColour : kQualityColour[i.quality]; }
std::string KindOf(const Item& i) { return std::string(T(kKindText[i.kind])) + ", " + Fill("level %1", std::to_string(i.level)); }

// ---- drawing --------------------------------------------------------------------------------------------------------------------------------
std::string Caret() { return (GetTickCount() - g_blinkAt) / 500 % 2 ? "" : "|"; }
void Round(int id, int arg, const char* what, int x, int y, bool enabled) {   // the round + and - of the game's lobby
    const std::string name = std::string("b_gui_el_mp_b_") + what;
    g_s.Picture(name + (!enabled ? "-dis" : g_s.Over(id, arg) ? "-over" : "-up"), {x, y, 16, 16});
    g_s.Hot(id, arg, {x - 3, y - 3, 22, 22}, enabled);
}
void NumberBox(int v, Box at) {
    const bool typing = g_focus == v;
    g_s.Frame("ui_c_textbox-small", at);
    if (typing) g_s.Fill(0x40FFE0A0, {at.l + 3, at.t + 3, at.w - 6, at.h - 6});
    g_s.Text(gui::k12, at.l + at.w / 2, at.t + 3, typing ? (g_typed.empty() ? "" : g_typed) + Caret() : Group(To(v)), typing ? gui::kBright : To(v) != Now(v) ? gui::kNew : gui::kGold, gui::kCentre);
    g_s.Hot(hBox, v, at);
}
void Value(int v, int y) {
    if (!Who().most[v]) return;   // a skill this character does not have
    const Box bar{kX + 140, y + 1, 180, 16};
    g_s.Text(gui::k12, kX, y + 2, T(kValueDefs[v].label), g_s.Over(hBar, v) || g_s.Over(hBox, v) ? gui::kBright : gui::kGold, gui::kLeft, 132);
    g_s.Frame("ui_c_progressbar", bar);
    const int room = bar.w - 6, range = std::max(1, Most(v) - Least(v));
    const auto along = [&](int value) { return static_cast<int>(static_cast<double>(room) * (value - Least(v)) / range + 0.5); };
    g_s.Fill(To(v) == Now(v) ? kFillNow : kFillNew, {bar.l + 3, bar.t + 3, along(To(v)), bar.h - 6});
    if (To(v) != Now(v)) g_s.Fill(gui::kBright, {bar.l + 3 + std::min(along(Now(v)), room - 1), bar.t + 3, 1, bar.h - 6});   // where it was
    g_s.Hot(hBar, v, bar, true, nullptr);
    Round(hLess, v, "remove", bar.l + bar.w + 10, y + 1, To(v) > Least(v));
    NumberBox(v, {bar.l + bar.w + 32, y - 1, 52, 20});
    Round(hMore, v, "add", bar.l + bar.w + 90, y + 1, To(v) < Most(v));
    if (To(v) != Now(v)) g_s.Text(gui::k12, bar.l + bar.w + 116, y + 2, Fill("was %1", Group(Now(v))), gui::kDim, gui::kLeft, 118);
    else if (Who().bonus[v]) g_s.Text(gui::k12, bar.l + bar.w + 116, y + 2, Fill("%1 with bonuses", Group(Now(v) + Who().bonus[v])), gui::kDim, gui::kLeft, 118);
}
void DrawCharacter() {
    const Member& m = Who();
    int y = kPanel.t + 12;
    g_s.Text(gui::k16, kX, y, T("Level and skill points"), gui::kBright);
    Value(kLevel, y += 28);
    Value(kExtra, y += 26);
    y += 26;
    const int then = FreeThen(g_who);
    g_s.Text(gui::k12, kX, y + 2, T("Free to spend"));
    g_s.Text(gui::k12, kX + 140, y + 2, then < 0 ? Fill("%1 too few: more is spent than there is", std::to_string(-then)) : std::to_string(then), then < 0 ? gui::kBad : then != m.free ? gui::kNew : gui::kGold, gui::kLeft, then < 0 ? 400 : 60);
    if (then >= 0) g_s.Button(hTake, 0, {kX + 210, y - 3, 220, 22}, T(Of().takeBack ? "All skill points come back" : "Take back all skill points"), Of().takeBack || m.now[kLevel] + m.now[kExtra] > m.free, Of().takeBack);
    g_s.Text(gui::k16, kX, y += 34, T("Classes"), gui::kBright);
    y += 2;
    for (const int v : {kMelee, kRanged, kCombat, kNature}) Value(v, y += 26);
    g_s.Text(gui::k16, kX, y += 34, T("Attributes"), gui::kBright);
    y += 2;
    for (const int v : {kStrength, kDexterity, kIntelligence}) Value(v, y += 26);
    const char* help = nullptr;
    for (int v = 0; v < kValues; ++v)
        if (g_s.Over(hBar, v) || g_s.Over(hBox, v) || g_s.Over(hLess, v) || g_s.Over(hMore, v)) help = kValueDefs[v].help;
    if (g_s.Over(hTake)) help = "Every skill goes back to nothing and its points are free again. Powers are gone until they are learned again.";
    g_s.Paragraph(gui::k12, {kX, kPanel.t + kPanel.h - 38, kPanel.w - 32, 32}, T(help ? help : "Drag a bar, press + and -, turn the mouse wheel, or click a number to type it."), gui::kDim);
}
void Icon(const Item& i, Box at) {   // as wide and high as its places in the pack
    const double scale = std::min(static_cast<double>(at.w) / i.width, static_cast<double>(at.h) / i.height);
    const int w = std::max(1, static_cast<int>(i.width * scale)), h = std::max(1, static_cast<int>(i.height * scale));
    g_s.Picture(i.icon, {at.l + (at.w - w) / 2, at.t + (at.h - h) / 2, w, h});
}
void ScrollBar(int id, int x, int top, int height, int first, int shown, int all) {
    g_s.Fill(0xFF0F0E0C, {x + 3, top, 8, height});
    if (all <= shown) return;
    const int size = std::max(30, height * shown / all), at = top + (height - size) * first / (all - shown);
    g_s.Hot(id, 0, {x, top, 14, height}, true, nullptr);
    g_s.Frame(g_s.Held(id) ? "ui_c_button_mp_scroll-handle-down" : g_s.Over(id) ? "ui_c_button_mp_scroll-handle-over" : "ui_c_button_mp_scroll-handle-up", {x, at, 14, size});
}
void DrawItems() {
    const int x = kPanel.l + 10, y = kPanel.t + 8;
    const std::vector<Item>& all = Items();
    std::string label[5];   // the qualities and the kind; the search box gets what they leave
    int width[5], end = kPanel.l + kPanel.w - 10, room = end - x - 6;
    for (int q = 0; q < 5; ++q) {
        label[q] = T(q == 0 ? "All" : q == 4 ? g_kind < 0 ? "Any kind" : kKindText[g_kind] : q - 1 == kSet ? "Set" : kQualityText[q - 1]);
        width[q] = std::max(q == 4 ? 74 : 64, g_s.Width(gui::k12, label[q]) + 22);
        room -= width[q] + 2;
    }
    const Box box{x, y, std::clamp(room, 110, 196), 20};
    const bool typing = g_focus == kSearch;
    g_s.Frame("ui_c_textbox-small", box);
    if (typing) g_s.Fill(0x30FFE0A0, {box.l + 3, box.t + 3, box.w - 6, box.h - 6});
    g_s.Hot(hSearch, 0, box);
    if (g_search.empty() && !typing) g_s.Text(gui::k12, x + 8, y + 3, Fill("Search %1 items", Group(static_cast<int>(all.size()))), gui::kDim, gui::kLeft, box.w - 12);
    else g_s.Text(gui::k12, x + 8, y + 3, g_search + (typing ? Caret() : ""), gui::kBright, gui::kLeft, box.w - 30);
    if (!g_search.empty()) {
        g_s.Text(gui::k12, x + box.w - 12, y + 3, "x", g_s.Over(hNoSearch) ? gui::kBright : gui::kDim, gui::kCentre);
        g_s.Hot(hNoSearch, 0, {x + box.w - 22, y, 22, 20});
    }
    int bx = x + box.w + 8;
    for (int q = 0; q < 4; bx += width[q++] + 2) g_s.Button(hQuality, q - 1, {bx, y - 1, width[q], 22}, label[q], true, g_quality == q - 1);
    g_s.Button(hKind, 0, {bx, y - 1, end - bx, 22}, label[4], true, g_kinds || g_kind >= 0);

    g_s.Hot(hList, 0, {x, kListTop, kListW, kRowH * kRows}, true, nullptr);
    for (int r = 0; r < kRows && g_top + r < static_cast<int>(g_found.size()); ++r) {
        const int n = g_found[g_top + r], top = kListTop + r * kRowH;
        const Item& i = all[n];
        const bool over = g_s.Over(hRow, n) || g_s.Over(hRowAdd, n);
        const int planned = static_cast<int>(std::count_if(Of().items.begin(), Of().items.end(), [&](const NewItem& p) { return p.item == n; }));
        g_s.Frame(n == g_item ? "ui_c_b_gui_el_mp_window_yellow" : "ui_c_b_gui_el_mp_window_grey", {x, top, kListW, kRowH - 1});
        if (over && n != g_item) g_s.Fill(0x18FFE0A0, {x + 2, top + 2, kListW - 4, kRowH - 5});
        Icon(i, {x + 5, top + 3, 36, kRowH - 7});
        g_s.Text(gui::k12, x + 50, top + 5, i.name, ColourOf(i, kPlain), gui::kLeft, kListW - 104);
        g_s.Text(gui::k12, x + 50, top + 21, KindOf(i), gui::kDim, gui::kLeft, kListW - 104);
        if (planned) g_s.Text(gui::k12, x + kListW - 30, top + 13, "+" + std::to_string(planned), gui::kNew, gui::kRight);
        g_s.Hot(hRow, n, {x, top, kListW, kRowH - 1}, true, nullptr);
        Round(hRowAdd, n, "add", x + kListW - 24, top + 12, true);
    }
    if (g_found.empty()) {
        g_s.Text(gui::k12, x + kListW / 2, kListTop + 60, T("Nothing found. Try fewer or shorter words."), gui::kDim, gui::kCentre);
        if (g_quality >= 0 || g_kind >= 0) g_s.Button(hEvery, 0, {x + kListW / 2 - 90, kListTop + 84, 180, 24}, T("Search every kind"));
    }
    ScrollBar(hScroll, x + kListW + 3, kListTop, kRowH * kRows - 1, g_top, kRows, static_cast<int>(g_found.size()));

    const Box side{x + kListW + 22, kListTop, kPanel.l + kPanel.w - 10 - (x + kListW + 22), kRowH * kRows - 1};
    const int mid = side.l + side.w / 2, wide = side.w - 16;
    g_s.Frame("ui_c_textbox", side);
    if (g_item < 0) return;
    const Item& i = all[g_item];
    const Make make = i.magic ? g_make : kPlain;
    Icon(i, {side.l + 20, side.t + 10, side.w - 40, 88});
    int ty = side.t + 104;
    ty += 20 * g_s.Paragraph(gui::k16, {side.l + 8, ty, wide, 40}, i.name, ColourOf(i, make), gui::kCentre) + 2;
    if (i.quality != kNormal) { g_s.Text(gui::k12, mid, ty, T(kQualityText[i.quality]), ColourOf(i, make), gui::kCentre); ty += 15; }
    g_s.Text(gui::k12, mid, ty, T(kKindText[i.kind]), gui::kDim, gui::kCentre, wide);
    g_s.Text(gui::k12, mid, ty += 15, Fill("Level %1", std::to_string(i.level)), gui::kDim, gui::kCentre);
    ty += 18;
    const std::vector<Need> needs = Needs(i, Who(), Of().to);
    const bool any = std::any_of(needs.begin(), needs.end(), [](const Need& n) { return n.ok; });
    for (size_t k = 0; k < needs.size(); ++k, ty += 15)
        g_s.Text(gui::k12, mid, ty, std::string(k ? T("or") : T("Needs")) + " " + needs[k].text, any ? gui::kGold : gui::kBad, gui::kCentre, wide);
    const std::vector<NewItem>& mine = Of().items;
    const int foot = side.t + side.h - 8 - (mine.empty() ? 0 : 20 + 16 * std::min<int>(4, static_cast<int>(mine.size())));
    g_s.Button(hAdd, 0, {side.l + 8, foot - 26, wide, 26}, Fill("Add for %1", Who().name));
    if (i.magic) {
        g_s.Button(hMake, kPlain, {side.l + 8, foot - 52, wide / 2 - 2, 22}, T("Plain"), true, make == kPlain);
        g_s.Button(hMake, kRare, {side.l + 10 + wide / 2, foot - 52, wide / 2 - 2, 22}, T("Rare"), true, make == kRare);
    }
    if (mine.empty()) return;
    g_s.Text(gui::k12, side.l + 8, foot + 4, Fill("New for %1:", Who().name), gui::kDim, gui::kLeft, wide);
    const int shown = std::min<int>(4, static_cast<int>(mine.size())), from = static_cast<int>(mine.size()) - shown;   // the last ones
    for (int k = 0; k < shown; ++k) {
        const int at = from + k, ly = foot + 20 + k * 16;
        g_s.Text(gui::k12, side.l + 8, ly, k == 0 && from ? Fill("... and %1 more", std::to_string(from + 1)) : NameOf(mine[at]), k == 0 && from ? gui::kDim : gui::kNew, gui::kLeft, wide - 20);
        if (k == 0 && from) continue;
        g_s.Text(gui::k12, side.l + side.w - 16, ly, "x", g_s.Over(hDrop, at) ? gui::kBright : gui::kDim, gui::kCentre);
        g_s.Hot(hDrop, at, {side.l + side.w - 26, ly - 1, 20, 16});
    }
}
void DrawKinds() {   // over the list, in two columns
    const int cols = 3, rows = (kKinds + 1 + cols - 1) / cols, w = 168, h = 24;
    const Box box{kPanel.l + kPanel.w - 10 - cols * w - 16, kListTop - 6, cols * w + 16, rows * h + 16};
    g_s.Hot(hKind, 0, {0, 0, W, H}, true, nullptr);   // a press beside it closes it
    g_s.Frame("ui_c_dialog_double_border", box);
    g_s.Hot(hNone, 0, box, false);
    for (int k = -1; k < kKinds; ++k)
        g_s.Button(hKindItem, k, {box.l + 8 + (k + 1) / rows * w + 1, box.t + 8 + (k + 1) % rows * h + 1, w - 2, h - 2}, T(k < 0 ? "Any kind" : kKindText[k]), true, g_kind == k);
}
void DrawBack() {
    const Box p = g_menu ? Box{12, 44, W - 24, 440} : kPanel;
    const int x = p.l + 16, wide = p.w - 32;
    int y = p.t + 12;
    if (!g_menu) {
        g_s.Text(gui::k16, x, y, T("While you play"), gui::kBright);
        g_s.Paragraph(gui::k12, {x, y + 26, wide - 210, 32}, T("Undo takes back the last change you made here, until you leave the game."), gui::kDim);
        g_s.Button(hUndo, 1, {x + wide - 196, y + 26, 196, 24}, T("Undo the last change"), CanUndo());
        y += 70;
    }
    g_s.Text(gui::k16, x, y, T("Go back to a save"), gui::kBright);
    g_s.Paragraph(gui::k12, {x, y + 24, wide, 32}, T("Before every change, your heroes are copied as they were saved last. Going back copies what is there now as well, so nothing gets lost."), gui::kDim);
    y += 62;
    const std::string waiting = Waiting();
    if (!waiting.empty()) {
        g_s.Frame("ui_c_textbox", {x, y, wide, 90});
        g_s.Paragraph(gui::k12, {x + 14, y + 14, wide - 28, 32}, Fill("%1 goes back as soon as you are in the main menu.", waiting), gui::kNew, gui::kLeft);
        g_s.Button(hStop, 0, {x + 14, y + 54, 160, 24}, T("Do not go back"));
        return;
    }
    if (g_copies.empty()) { g_s.Text(gui::k12, x, y + 10, T("There are no copies yet."), gui::kGold); return; }
    const int rows = std::min(kCopyRows, (p.t + p.h - 8 - y) / kRowH), all = static_cast<int>(g_copies.size());
    g_s.Hot(hCopies, 0, {x, y, wide, rows * kRowH}, true, nullptr);
    for (int r = 0; r < rows && g_copyTop + r < all; ++r) {
        const Copy& c = g_copies[g_copyTop + r];
        const int top = y + r * kRowH;
        g_s.Frame("ui_c_b_gui_el_mp_window_grey", {x, top, wide - 18, kRowH - 1});
        g_s.Text(gui::k12, x + 12, top + 5, c.hero, gui::kBright, gui::kLeft, 200);
        g_s.Text(gui::k12, x + 12, top + 21, Fill("Saved %1", c.saved), gui::kDim, gui::kLeft, 260);
        if (c.now) g_s.Text(gui::k12, x + wide - 34, top + 13, T("This is your save now"), gui::kDim, gui::kRight);
        else g_s.Button(hCopy, g_copyTop + r, {x + wide - 164, top + 8, 134, 24}, T("Go back"));
    }
    ScrollBar(hCopies, x + wide - 14, y, rows * kRowH - 1, g_copyTop, rows, all);
}
struct Line { std::string what, how; unsigned colour; };
std::vector<Line> Listed() {   // the plan in words
    std::vector<Line> v;
    if (g_plan.gold != g_gold) v.push_back({T("Gold of the party"), Group(g_gold) + " > " + Group(g_plan.gold), gui::kNew});
    for (size_t k = 0; k < g_members.size(); ++k) {
        const Member& m = g_members[k];
        const Change& c = g_plan.of[k];
        const std::string who = m.name + ": ";
        for (int i = 0; i < kValues; ++i)
            if (c.to[i] != m.now[i]) v.push_back({who + T(kValueDefs[i].label), std::to_string(m.now[i]) + " > " + std::to_string(c.to[i]), gui::kNew});
        if (c.takeBack) v.push_back({who + T("skill points"), T("all come back"), gui::kNew});
        for (const NewItem& n : c.items) v.push_back({who + NameOf(n), Fill("level %1", std::to_string(Items()[n.item].level)), ColourOf(Items()[n.item], n.make)});
    }
    return v;
}
void DrawAsk() {
    g_s.Shield();
    g_s.Fill(0x98000000, {4, 4, W - 8, H - 8});
    std::string title, text, yes, no;
    std::vector<Line> lines;
    if (g_ask == aApply) {
        lines = Listed();
        title = g_members.size() == 1 || ChangesOf(0) == Changes() ? Fill("Change %1?", g_members[0].name) : std::string(T("Change your party?"));
        text = std::string(T("Your last save is copied first. Undo takes these changes back while you play, and \"Go back\" does it after you have saved, too.")) + "\n" +
               T("A changed hero is not on the leaderboards of dsii.uk and earns no new achievements there.");
        yes = T("Change");
        no = T("Not yet");
    } else if (g_ask == aBack) {
        const Copy& c = g_copies[g_copy];
        title = Fill("Take %1 back?", c.hero);
        text = Fill("%1 becomes what was saved on %2.", c.hero, c.saved) + " " + T("What is saved now is copied first, so you can come back to it.") + (g_menu ? "" : std::string("\n") + T("It happens as soon as you are in the main menu."));
        yes = T("Go back");
        no = T("Cancel");
    } else {
        title = T("Close without changing anything?");
        text = T("What you have chosen here is not made yet.");
        yes = T("Close");
        no = T("Keep editing");
    }
    constexpr int kMost = 12;
    const int all = static_cast<int>(lines.size()), shown = std::min(all, kMost), w = 460, h = 170 + shown * 18 + (g_ask == aApply ? 34 : 0);
    const Box b{(W - w) / 2, (H - h) / 2, w, h};
    g_s.Frame("ui_c_dialog_double_border", b);
    g_s.Text(gui::k16, W / 2, b.t + 18, title, gui::kBright, gui::kCentre, w - 40);
    int y = b.t + 50;
    for (int i = 0; i < shown; ++i, y += 18) {
        if (i == kMost - 1 && all > kMost) { g_s.Text(gui::k12, W / 2, y, Fill("... and %1 more", std::to_string(all - i)), gui::kDim, gui::kCentre); continue; }
        const int right = g_s.Text(gui::k12, b.l + w - 28, y, lines[i].how, gui::kNew, gui::kRight);
        g_s.Text(gui::k12, b.l + 28, y, lines[i].what, lines[i].colour == gui::kNew ? gui::kGold : lines[i].colour, gui::kLeft, w - 70 - right);
    }
    g_s.Paragraph(gui::k12, {b.l + 28, y + 8, w - 56, b.t + h - 48 - y - 8}, text, gui::kDim, gui::kCentre);
    g_s.Button(hYes, 0, {W / 2 - 160, b.t + h - 44, 150, 26}, yes);
    g_s.Button(hNo, 0, {W / 2 + 10, b.t + h - 44, 150, 26}, no);
}
void Draw() {
    g_s.Begin(W, H);
    g_s.Fill(0x80000000, {-2000, -2000, 4000 + W, 4000 + H});
    g_s.Frame("ui_c_dialog_double_border", {0, 0, W, H});
    g_s.Picture("b_gui_el_title_01", {W / 2 - 128, -10, 64, 64});
    for (int i = 0; i < 4; ++i) g_s.Picture("b_gui_el_title_02", {W / 2 - 64 + 32 * i, -10, 32, 64});
    g_s.Picture("b_gui_el_title_05", {W / 2 + 64, -10, 64, 64});
    g_s.Text(gui::k16, W / 2, 8, (std::string(T("Hero editor")) + " (Beta)").c_str(), gui::kGold, gui::kCentre);
    g_s.Picture(g_s.Held(hClose) ? "b_gui_el_mp-b-close-down" : g_s.Over(hClose) ? "b_gui_el_mp-b-close-over" : "b_gui_el_mp-b-close-up", {W - 38, 8, 32, 32});
    g_s.Hot(hClose, 0, {W - 38, 8, 32, 32});
    if (!g_menu) {
        g_s.Frame("ui_c_inner_dialog", kMembers);
        for (size_t k = 0; k < g_members.size(); ++k) {
            const Member& m = g_members[k];
            const int size = g_members.size() > 6 ? 30 : 50, y = kMembers.t + 8 + static_cast<int>(k) * size, face = size - 6;
            const int to = g_plan.of[k].to[kLevel];
            const bool on = static_cast<int>(k) == g_who;
            if (on) g_s.Frame("ui_c_b_gui_el_mp_window_yellow", {kMembers.l + 6, y - 1, kMembers.w - 12, size - 2});
            else if (g_s.Over(hMember, static_cast<int>(k))) g_s.Fill(0x18FFE0A0, {kMembers.l + 6, y - 1, kMembers.w - 12, size - 2});
            g_s.Window(Portrait(m), {kMembers.l + 8, y + 1, face, face - 1});
            g_s.Text(gui::k12, kMembers.l + face + 16, y + (size > 40 ? 8 : 1), m.name, on ? gui::kBright : gui::kGold, gui::kLeft, kMembers.w - face - 40);
            g_s.Text(gui::k12, kMembers.l + face + 16, y + (size > 40 ? 24 : 13), Fill("Level %1", std::to_string(m.now[kLevel]) + (to != m.now[kLevel] ? " > " + std::to_string(to) : "")), to != m.now[kLevel] ? gui::kNew : gui::kDim);
            if (const int n = ChangesOf(k)) g_s.Text(gui::k12, kMembers.l + kMembers.w - 14, y + (size > 40 ? 8 : 1), std::to_string(n), gui::kNew, gui::kRight);
            g_s.Hot(hMember, static_cast<int>(k), {kMembers.l + 6, y - 1, kMembers.w - 12, size - 2});
        }
        const int gy = kMembers.t + kMembers.h - 32;
        g_s.Text(gui::k12, kMembers.l + kMembers.w / 2, gy - 18, T("Gold of the party"), gui::kDim, gui::kCentre, kMembers.w - 16);
        Round(hLess, kGold, "remove", kMembers.l + 10, gy + 2, To(kGold) > 0);
        NumberBox(kGold, {kMembers.l + 32, gy, kMembers.w - 64, 20});
        Round(hMore, kGold, "add", kMembers.l + kMembers.w - 26, gy + 2, To(kGold) < Most(kGold));
        g_s.Frame("ui_c_inner_dialog", kPanel);
        const char* const names[] = {"Character", "Items", "Go back"};
        for (int t = 0; t < 3; ++t) {
            const Box at{kPanel.l + 4 + t * 124, 42, 122, 30};
            const bool on = g_tab == t, over = g_s.Over(hTab, t);
            g_s.Frame(on ? "ui_c_tab-large-down" : over ? "ui_c_tab-large-over" : "ui_c_tab-large-up", at);
            g_s.Text(gui::k12, at.l + at.w / 2, at.t + 9, T(names[t]), on ? 0xFFFFE650 : gui::kBright, gui::kCentre, at.w - 12);
            g_s.Hot(hTab, t, at);
        }
    } else {
        g_s.Frame("ui_c_inner_dialog", {12, 44, W - 24, 440});
    }
    if (g_menu || g_tab == tBack) DrawBack();
    else if (g_tab == tItems) DrawItems();
    else DrawCharacter();

    const int n = g_menu ? 0 : Changes(), by = H - 44;
    std::string line = g_say;
    if (line.empty() && n) line = n == 1 ? T("1 change, not made yet") : Fill("%1 changes, not made yet", std::to_string(n));
    if (g_menu) {
        if (line.empty()) line = T("To change a hero, load them in single player first.");
        g_s.Text(gui::k12, 22, by + 6, line, g_sayBad ? gui::kBad : g_say.empty() ? gui::kDim : gui::kNew, gui::kLeft, W - 150);
    } else {
        g_s.Paragraph(gui::k12, {22, by + (g_s.Width(gui::k12, line) > 290 ? -2 : 6), 290, 32}, line, g_say.empty() ? gui::kNew : g_sayBad ? gui::kBad : gui::kNew);
        g_s.Button(hReview, 0, {W - 434, by, 170, 26}, T("Review changes..."), n > 0);
        if (n) g_s.Button(hReset, 0, {W - 258, by, 140, 26}, T("Start over"));
        else g_s.Button(hUndo, 0, {W - 258, by, 140, 26}, T("Undo the last change"), CanUndo());
    }
    g_s.Button(hShut, 0, {W - 112, by, 92, 26}, T("Close"));
    if (g_kinds) DrawKinds();
    if (g_ask) DrawAsk();
    g_s.End();
}

// ---- what is pressed ------------------------------------------------------------------------------------------------------------------------
void Shut() {
    g_s.Close();
    g_ask = aNothing;
    g_focus = -1;
    ds2::log().Write("hero editor: closed");
}
void AskShut() {
    if (!g_menu && Changes()) g_ask = aShut;
    else Shut();
    g_s.Redraw();
}
void Done(const Result& r) {
    std::string text = r.text;
    for (size_t i = 0; i < r.left.size(); ++i) text += (i ? ", " : " ") + r.left[i];
    Say(text, !r.ok || !r.left.empty());
}
void Yes() {
    const Ask what = g_ask;
    g_ask = aNothing;
    if (what == aShut) { Shut(); return; }
    if (what == aBack) {
        const Copy c = g_copies[g_copy];
        Done(hero::GoBack(c));
        g_copies = Copies();
        ScrollCopies(0);
        return;
    }
    const Result r = Apply(g_plan);
    Clean();
    Done(r);
    g_copies = Copies();
    if (r.ok) gui::Sound("s_ui_glb_bttn_accept");
}
void Undone() {
    Done(Undo());
    Clean();
    gui::Sound("s_ui_glb_bttn_cancel");
}
void Step(int id, int v) {   // + and -: by one, faster the longer it is held; the gold by 100, then by 1000
    const DWORD held = GetTickCount() - g_heldAt;
    const int by = v == kGold ? (held > 2500 ? 10000 : held > 900 ? 1000 : 100) : held > 2500 ? 5 : 1;
    Set(v, To(v) + (id == hMore ? by : -by));
}
void DragBar(int v) {
    const int left = kX + 143, room = 174;
    const double at = std::clamp((g_s.MouseX() - left) / static_cast<double>(room), 0.0, 1.0);
    Set(v, Least(v) + static_cast<int>(at * (Most(v) - Least(v)) + 0.5));
}
void DragList() {
    const int height = kRowH * kRows - 1, all = static_cast<int>(g_found.size()), size = std::max(30, height * kRows / std::max(1, all));
    if (all > kRows) Scroll(static_cast<int>(static_cast<double>(g_s.MouseY() - kListTop - g_grab) * (all - kRows) / std::max(1, height - size) + 0.5));
}
void Press(int id, int arg, bool twice) {
    if (id != hBox && id != hSearch && id != hNoSearch) Commit();
    if (g_kinds && id != hKindItem) { g_kinds = false; g_s.Redraw(); return; }
    switch (id) {
        case hClose: case hShut: AskShut(); break;
        case hTab: g_tab = static_cast<Tab>(arg); if (g_tab == tItems && g_found.empty()) Find(); if (g_tab == tBack) { g_copies = Copies(); ScrollCopies(0); } break;
        case hMember: g_who = arg; break;
        case hLess: case hMore: g_heldAt = g_stepAt = GetTickCount(); Step(id, arg); break;
        case hBar: DragBar(arg); break;
        case hBox: Focus(arg); break;
        case hTake: Of().takeBack = !Of().takeBack; g_say.clear(); break;
        case hSearch: Focus(kSearch); break;
        case hNoSearch: g_search.clear(); Find(); Focus(kSearch); break;
        case hQuality: g_quality = arg; Find(); break;
        case hKind: g_kinds = true; break;
        case hEvery: g_quality = g_kind = -1; Find(); break;
        case hKindItem: g_kinds = false; g_kind = arg; Find(); break;
        case hRow: g_item = arg; if (twice) AddItem(arg); break;
        case hRowAdd: g_item = arg; AddItem(arg); break;
        case hScroll: {
            const int height = kRowH * kRows - 1, all = static_cast<int>(g_found.size()), size = std::max(30, height * kRows / std::max(1, all)), at = (height - size) * g_top / std::max(1, all - kRows);
            const int y = g_s.MouseY() - kListTop;
            g_grab = y >= at && y < at + size ? y - at : size / 2;   // beside the handle: it jumps there
            DragList();
            break;
        }
        case hMake: g_make = static_cast<Make>(arg); break;
        case hAdd: if (g_item >= 0) AddItem(g_item); break;
        case hDrop: if (arg < static_cast<int>(Of().items.size())) Of().items.erase(Of().items.begin() + arg); break;
        case hReview: if (Changes()) g_ask = aApply; break;
        case hReset: Clean(); g_say.clear(); break;
        case hUndo: if (Changes()) { Say(T("Make or drop the new changes first."), true); break; } Undone(); break;
        case hYes: Yes(); break;
        case hNo: g_ask = aNothing; break;
        case hCopy: g_copy = arg; g_ask = aBack; break;
        case hStop: StopWaiting(); g_say.clear(); break;
        default: break;
    }
    g_s.Redraw();
}
void Wheel(int id, int arg, int turned) {
    const int by = turned > 0 ? 1 : -1;
    if (g_ask || g_kinds) return;
    if (g_tab == tItems && !g_menu && (id == hList || id == hRow || id == hRowAdd || id == hScroll)) Scroll(g_top - 3 * by);
    else if (id == hCopies || id == hCopy) ScrollCopies(g_copyTop - by);
    else if (id == hBar || id == hBox || id == hLess || id == hMore) Set(arg, To(arg) + by * (arg == kGold ? 1000 : 1));
}
void Key(int vk) {
    if (vk == VK_ESCAPE) {
        if (g_ask) g_ask = aNothing;
        else if (g_kinds) g_kinds = false;
        else if (g_focus >= 0) { g_typed.clear(); Commit(); }
        else AskShut();
    } else if (vk == VK_RETURN) {
        if (g_ask) Yes();
        else Commit();
    } else if (g_ask) {
        return;
    } else if (vk == VK_TAB && g_focus >= 0 && g_focus < kValues) {
        int next = g_focus;
        do next = (next + 1) % kValues; while (!Who().most[next]);
        Focus(next);
    } else if (g_tab == tItems && !g_menu && g_item >= 0 && !g_found.empty() && (vk == VK_UP || vk == VK_DOWN || vk == VK_PRIOR || vk == VK_NEXT)) {
        const int at = static_cast<int>(std::find(g_found.begin(), g_found.end(), g_item) - g_found.begin());
        const int to = std::clamp(at + (vk == VK_UP ? -1 : vk == VK_DOWN ? 1 : vk == VK_PRIOR ? -kRows : kRows), 0, static_cast<int>(g_found.size()) - 1);
        g_item = g_found[to];
        if (to < g_top) Scroll(to);
        if (to >= g_top + kRows) Scroll(to - kRows + 1);
    } else {
        return;
    }
    g_s.Redraw();
}
void Char(int c) {
    if (g_ask) return;
    if (g_focus < 0 && g_tab == tItems && !g_menu && c > ' ') Focus(kSearch);   // typing on the items searches at once
    if (g_focus < 0) return;
    g_blinkAt = GetTickCount();
    if (g_focus == kSearch) {
        if (c == 8) { if (!g_search.empty()) g_search.pop_back(); }
        else if (c >= ' ' && g_search.size() < 40) g_search += static_cast<char>(c);
        else return;
        Find();
    } else {
        if (c == 8) { if (!g_typed.empty()) g_typed.pop_back(); }
        else if (c >= '0' && c <= '9' && g_typed.size() < 9) g_typed += static_cast<char>(c);
        else return;
    }
    g_s.Redraw();
}

}  // namespace

bool IsHeroButton(int row) { return !std::strcmp(g_rows[row].g->section, "Do") && !std::strcmp(g_rows[row].g->key, "HeroEditor"); }
const char* HeroGrey() { return InMainMenu() ? nullptr : Refusal(); }
bool HeroWindowUp() { return g_s.Up(); }

void OpenHeroWindow() {
    if (HeroGrey() || !g_s.Open()) return;
    g_menu = InMainMenu();
    g_ask = aNothing;
    g_kinds = false;
    g_focus = -1;
    g_who = 0;
    g_tab = tCharacter;
    g_say.clear();
    g_members.clear();
    g_plan = Plan();
    if (!g_menu) Clean();
    g_search.clear();
    g_found.clear();
    g_quality = g_kind = g_item = -1;
    g_make = kPlain;
    g_copies = Copies();
    g_copyTop = 0;
    if (g_menu) ds2::log().Write("hero editor: open in the main menu, %zu copies", g_copies.size());
    else ds2::log().Write("hero editor: open for %s, %zu character(s), %d gold, %zu copies", g_members[0].name.c_str(), g_members.size(), g_gold, g_copies.size());
}

bool HeroMessage(UINT m, WPARAM w, LPARAM l) { return g_s.Message(m, w, l); }

void HeroTick() {
    hero::Tick();
    if (!g_s.Up()) return;
    g_s.Tick();
    if (!g_s.Up()) return;
    if (g_menu ? !InMainMenu() : Refusal() != nullptr) { Shut(); return; }
    for (gui::Screen::Event e; g_s.Up() && g_s.Next(e);) {
        using E = gui::Screen::Event;
        if (e.kind == E::kPress || e.kind == E::kDouble) Press(e.id, e.arg, e.kind == E::kDouble);
        else if (e.kind == E::kWheel) Wheel(e.id, e.arg, e.value);
        else if (e.kind == E::kKey) Key(e.value);
        else if (e.kind == E::kChar) Char(e.value);
        else if (e.kind == E::kDrag && e.id == hBar) DragBar(e.arg);
        else if (e.kind == E::kDrag && e.id == hScroll) DragList();
    }
    if (!g_s.Up()) return;
    const DWORD now = GetTickCount();
    for (int v = 0; v <= kGold; ++v)
        for (const int id : {hLess, hMore})
            if (!g_menu && g_s.Held(id, v) && now - g_heldAt > 400 && now - g_stepAt > 50) { g_stepAt = now; Step(id, v); }
    static DWORD blink;
    if (g_focus >= 0 && blink != (now - g_blinkAt) / 500) { blink = (now - g_blinkAt) / 500; g_s.Redraw(); }
    if (g_s.Dirty()) Draw();
}

// "open", "items FIRST LAST", "press ID ARG", "double ID ARG", "type TEXT", "key VK", "places", "state"
void HeroTest(const char* cmd) {
    int a = 0, b = 0;
    if (!std::strncmp(cmd, "open", 4)) OpenHeroWindow();
    else if (sscanf_s(cmd, "items %d %d", &a, &b) == 2) { TestItems(a, b); return; }
    else if (sscanf_s(cmd, "press %d %d", &a, &b) >= 1) Press(a, b, false);
    else if (sscanf_s(cmd, "double %d %d", &a, &b) >= 1) Press(a, b, true);
    else if (!std::strncmp(cmd, "type ", 5)) { for (const char* c = cmd + 5; *c >= ' '; ++c) Char(static_cast<unsigned char>(*c)); }
    else if (sscanf_s(cmd, "key %d", &a) == 1) Key(a);
    else if (!std::strncmp(cmd, "places", 6)) {
        const std::string all = g_s.Places();
        for (size_t i = 0; i < all.size(); i += 800) ds2::log().Write("hero places: %s", all.substr(i, 800).c_str());
    }
    if (!HeroWindowUp()) { ds2::log().Write("hero state: closed"); return; }
    std::string s = "tab " + std::to_string(g_tab) + " ask " + std::to_string(g_ask) + " changes " + std::to_string(g_menu ? 0 : Changes()) + " undo " + std::to_string(CanUndo()) + " copies " + std::to_string(g_copies.size()) + " gold " +
                    std::to_string(g_gold) + " found " + std::to_string(g_found.size());
    if (g_item >= 0) s += " item '" + Items()[g_item].name + "'";
    ds2::log().Write("hero state: %s say '%s' waiting '%s'", s.c_str(), g_say.c_str(), Waiting().c_str());
    for (size_t k = 0; k < g_members.size(); ++k) {
        std::string v;
        for (int i = 0; i < kValues; ++i) v += " " + std::to_string(g_members[k].now[i]) + ">" + std::to_string(g_plan.of[k].to[i]);
        ds2::log().Write("hero state: %s%s free %d>%d", g_members[k].name.c_str(), v.c_str(), g_members[k].free, FreeThen(static_cast<int>(k)));
    }
}

}  // namespace options
