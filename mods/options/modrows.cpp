#include "modrows.h"
#include "leave.h"
#include "language.h"
#include "../common/plugin.h"
#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <memory>

namespace options {
namespace {

struct Shared { std::string mod; int files; bool wins; };   // wins: the mod of this row is loaded later
struct Mod {
    std::string number, folder, title, version, author, about, holds, onlyFor;
    bool on = false, active = false, live = false, waits = false, expansion = false;
    int files = 0;
    std::vector<Shared> shares;
    std::string label;
    gen::Row row = {};
};
std::vector<std::unique_ptr<Mod>> g_mods;
std::vector<int> g_order, g_savedOrder;
std::string g_folder, g_leftOut;
bool g_loader, g_loads;
int g_armed;            // the button that asked: 1 or 2
bool g_restartFailed;

HMODULE Loader() { return GetModuleHandleA("DS2ModLoader.asi"); }
Mod& Of(int row) { return *g_mods[g_rows[row].mod]; }

std::vector<std::string> Split(const std::string& s, char at) {
    std::vector<std::string> out;
    size_t from = 0;
    for (size_t i = 0; i <= s.size(); ++i)
        if (i == s.size() || s[i] == at) {
            out.push_back(s.substr(from, i - from));
            from = i + 1;
        }
    return out;
}
std::string Plural(int n, const char* one, const char* many) { return std::to_string(n) + " " + T(n == 1 ? one : many); }

// "pictures, models and sounds"
std::string Holds(const Mod& m) {
    static const struct { char letter; const char* word; } words[] = {{'p', "pictures"}, {'m', "models"}, {'s', "sounds"}, {'w', "maps"}, {'r', "rules of the game"}, {'x', "changes to the game's own files"}, {'o', "other files"}};
    std::vector<std::string> v;
    for (const auto& w : words)
        if (m.holds.find(w.letter) != std::string::npos) v.push_back(T(w.word));
    std::string out;
    for (size_t i = 0; i < v.size(); ++i) out += (i ? i + 1 == v.size() ? std::string(" ") + T("and") + " " : std::string(", ") : std::string()) + v[i];
    return out;
}
bool Has(const Mod& m, char c) { return m.holds.find(c) != std::string::npos; }

std::string Ask() {
    const HMODULE loader = Loader();
    const auto list = loader ? reinterpret_cast<int(__stdcall*)(char*, int)>(GetProcAddress(loader, "DS2ModsList")) : nullptr;
    if (!list) return "";
    std::string text;
    for (int need = 1 << 14, i = 0; i < 3; ++i) {   // (a mod can be put into the folder between two calls)
        text.assign(need, '\0');
        need = list(&text[0], static_cast<int>(text.size()));
        if (need <= static_cast<int>(text.size())) return text.c_str();
    }
    return "";
}

}  // namespace

bool IsModCat(int cat) { return !std::strcmp(gen::kCategories[cat], "Mods"); }

void LoadMods() {
    static const unsigned char cat = [] { int c = 0; while (c < gen::kCategoryCount - 1 && !IsModCat(c)) ++c; return static_cast<unsigned char>(c); }();
    DisarmRestart();
    g_rows.resize(gen::kRowCount);
    g_mods.clear();
    g_order.clear();
    g_folder.clear();
    g_leftOut.clear();
    const std::vector<std::string> lines = Split(Ask(), '\n');
    const std::vector<std::string> head = Split(lines[0], '\t');
    g_loader = head.size() >= 3;
    g_loads = g_loader && head[2] == "1";
    if (!g_loader) return;
    g_folder = head[0];
    g_leftOut = head[1];
    for (size_t i = 1; i < lines.size(); ++i) {
        const std::vector<std::string> f = Split(lines[i], '\t');
        if (f.size() < 15) continue;
        auto m = std::make_unique<Mod>();
        m->number = f[0]; m->folder = f[1];
        m->on = f[2] == "1"; m->active = f[3] == "1"; m->live = f[4] == "1"; m->waits = f[5] == "1"; m->expansion = f[6] == "1";
        m->onlyFor = f[7]; m->holds = f[8]; m->files = std::atoi(f[9].c_str());
        m->title = f[10]; m->version = f[11]; m->author = f[12]; m->about = f[13];
        for (const std::string& s : Split(f[14], ';')) {
            const std::vector<std::string> p = Split(s, '|');
            if (p.size() == 3) m->shares.push_back({p[0], std::atoi(p[1].c_str()), p[2] == "1"});
        }
        constexpr size_t kLabel = 28;   // the label column ends there
        m->label = m->title.empty() ? m->folder : m->title;
        if (m->label.size() > kLabel) m->label = m->label.substr(0, kLabel - 2) + "..";
        gen::Row& g = m->row;
        g.section = "Mods";
        g.key = m->folder.c_str();
        g.label = m->label.c_str();
        g.help = m->about.c_str();
        g.unit = g.choices = g.when = g.game = "";
        g.kind = gen::kSwitch;
        g.cat = cat;
        g.cls = m->live ? gen::kLive : gen::kRestart;
        g.def = "1";
        g.show = gen::kNoCond;
        g.atOk = 1;
        Row r;
        r.g = &g;
        r.mod = static_cast<int>(g_mods.size());
        r.ref = "Mods." + m->folder;
        r.choices = {{"On", "1"}, {"Off", "0"}};
        r.cur = m->on ? 0 : 1;
        r.saved = r.shown = m->on ? "1" : "0";
        g_order.push_back(static_cast<int>(g_rows.size()));
        g_rows.push_back(r);
        g_mods.push_back(std::move(m));
    }
    for (const auto& m : g_mods)   // the help names a mod as the list does
        for (Shared& s : m->shares)
            for (const auto& other : g_mods)
                if (other->folder == s.mod) { s.mod = other->label; break; }
    g_savedOrder = g_order;
    ds2::log().Write("revivalui: %zu mod(s) on the page%s%s", g_mods.size(), g_leftOut.empty() ? "" : ", left out at this start: ", g_leftOut.c_str());
}

const std::vector<int>& ModRows() { return g_order; }

bool CanMove(int row, int by) {   // within its own Mods folder: the main one is always loaded before Broken World's
    const auto at = std::find(g_order.begin(), g_order.end(), row);
    if (at == g_order.end()) return false;
    const int to = static_cast<int>(at - g_order.begin()) + by;
    return to >= 0 && to < static_cast<int>(g_order.size()) && Of(g_order[to]).expansion == Of(row).expansion;
}
bool CanMoveAny() {
    return std::any_of(g_order.begin(), g_order.end(), [](int row) { return CanMove(row, 1); });
}
void MoveMod(int row, int by) {
    if (!CanMove(row, by)) return;
    const auto at = std::find(g_order.begin(), g_order.end(), row);
    std::iter_swap(at, at + by);
    ds2::log().Write("revivalui: mod %s moved %s", Of(row).folder.c_str(), by < 0 ? "up" : "down");
}

const char* ModGrey(int row) {
    const Mod& m = Of(row);
    if (m.onlyFor == "bw") return T("This mod is for Broken World.");
    if (m.onlyFor == "ds2") return T("This mod is for Dungeon Siege II without Broken World.");
    return nullptr;
}

std::string ModHelp(int row) {
    const Mod& m = Of(row);
    std::string text;
    auto add = [&](const std::string& s) { if (!s.empty()) text += (text.empty() ? "" : " ") + s; };
    if (!m.about.empty()) add(m.about + (std::strchr(".!?", m.about.back()) ? "" : "."));
    if (!m.version.empty()) add(std::string(T("Version")) + " " + m.version + ".");
    if (!m.author.empty()) add(std::string(T("By")) + " " + m.author + ".");
    const std::string holds = Holds(m);
    if (!holds.empty()) add(std::string(T("It holds")) + " " + holds + (m.files ? " (" + Plural(m.files, "file", "files") + ")." : "."));
    if (Has(m, 'r')) add(T("Everybody in a multiplayer game needs the same rules, and without it a hero can lose items that came from it."));
    for (size_t i = 0; i < m.shares.size() && i < 2; ++i) {
        const Shared& s = m.shares[i];
        add(Plural(s.files, "file is", "files are") + " " + T("also in") + " " + s.mod + "; " + T(s.wins ? "this mod wins, it is lower in the list." : "that mod wins, it is lower in the list."));
    }
    if (m.expansion) add(T("From Broken World's own Mods folder."));
    if (!m.title.empty()) add(std::string(T("Folder")) + ": " + m.folder + ".");
    return text;
}
std::string ModNote(int row) {
    const Mod& m = Of(row);
    const Row& r = g_rows[row];
    if (ModGrey(row)) return "";
    if (r.changed) return T(m.live ? "OK switches it. Load your hero to see it." : "OK saves it for the next game start.");
    if (g_order != g_savedOrder) return T("OK saves the order for the next start.");
    if (!g_leftOut.empty() && m.on) return T("Left out: this start is without mods.");
    if (m.waits) return T("Saved. Start the game again to apply it.");
    return T(m.live ? "It can be switched while the game runs." : "A change applies at the next game start.");
}

const char* NoModsText() {
    if (!g_loader) return T("The mod loader is switched off (category Plugins).");
    if (!g_loads) return T("Mods are switched off: see \"Load mods\" on the next page.");
    return T("No mods yet. The button below opens the folder for them.");
}

void SaveModRows() {
    const bool moved = g_order != g_savedOrder;
    if (!moved && std::none_of(g_order.begin(), g_order.end(), [](int row) { return g_rows[row].changed; })) return;
    std::string text;
    for (const int row : g_order) text += Of(row).number + " " + g_rows[row].choices[g_rows[row].cur].value + "\n";
    const HMODULE loader = Loader();
    const auto save = loader ? reinterpret_cast<int(__stdcall*)(const char*)>(GetProcAddress(loader, "DS2ModsSave")) : nullptr;
    const int switched = save ? save(text.c_str()) : -1;
    ds2::log().Write("revivalui: mods saved%s: %d switched at once", moved ? " in a new order" : "", switched);
    for (const int row : g_order) {
        Row& r = g_rows[row];
        if (switched >= 0) r.saved = r.shown = r.choices[r.cur].value;
        r.changed = false;
        r.pending.clear();
    }
    g_savedOrder = g_order;
}

const std::string& ModsFolder() { return g_folder; }
bool LastStartFailed() {
    static const bool failed = [] {
        const std::vector<std::string> head = Split(Split(Ask(), '\n')[0], '\t');
        return head.size() >= 3 && head[1] == "failed";
    }();
    return failed;
}
void TellLoaderArrived() {
    if (const HMODULE loader = Loader())
        if (const auto arrived = reinterpret_cast<void(__stdcall*)()>(GetProcAddress(loader, "DS2ModsArrived"))) arrived();
}

void DisarmRestart() { g_armed = 0; g_restartFailed = false; }
bool PressRestart(int which) {
    const bool confirmed = g_armed == which && InMainMenu();
    DisarmRestart();
    if (!confirmed) g_armed = which;
    return confirmed;
}
bool Restart(int which) {
    const bool ok = CloseAndStart(ExeOfThisGame(), which == 2 ? "chosen nomods" : "chosen");
    g_restartFailed = !ok;
    return ok;
}
std::string RestartText(int which) { return T(g_armed == which && InMainMenu() ? "Yes, start" : which == 1 ? "Start again" : "Start without mods"); }
std::string RestartHelp() {
    if (g_restartFailed) return T("It could not be started. The log says why.");
    if (g_armed && !InMainMenu()) return T("Save and leave your game first: this works in the main menu.");
    if (g_armed == 1) return T("Press again: your choices are saved, the game closes and starts again with the mods that are on.");
    if (g_armed == 2) return T("Press again: your choices are saved, the game closes and starts once without your mods. Items that came from a mod can be missing then, so do not save a hero who carries some.");
    if (g_leftOut == "failed") return T("Last time the game did not get to the main menu, so your mods are left out this time. Switch off the one you added last, then press \"Start again\".");
    if (!g_leftOut.empty()) return T("This start is without your mods. \"Start again\" brings them back.");
    return T("Your mods, in load order: where two hold the same file, the lower one wins. Hold Ctrl while the game starts to leave them all out once.");
}

}  // namespace options
