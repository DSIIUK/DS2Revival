#include "storage.h"
#include "rows.h"
#include "presets.h"
#include "modrows.h"
#include "hdpack.h"
#include "numpos.h"
#include "language.h"
#include <algorithm>
#include <cmath>
#include <climits>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <map>

namespace options {
std::vector<Row> g_rows;
const char* UnitSuffix(const char* unit) {
    static const struct { const char* word; const char* suffix; } map[] = {{"seconds", " s"}, {"metres", " m"}, {"degrees", " deg"}, {"MB", " MB"}, {"pixels", " px"}};
    for (const auto& m : map)
        if (!std::strncmp(unit, m.word, std::strlen(m.word))) return m.suffix;
    return "";
}
std::string Fmt(double v, int dec) { return numpos::Format(v, dec); }
bool SameValue(const char* a, const char* b) {
    if (!_stricmp(a, b)) return true;
    numpos::FpuGuard guard;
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
        } else if (g.kind == gen::kChoice || g.kind == gen::kAction) {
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
            const char* suf = UnitSuffix(g.unit);
            // The slider's positions: round numbers, always the minimum, the maximum and the default (numpos.h); any other value is typed.
            for (double v : numpos::Positions(g)) {
                const std::string t = numpos::Format(v, g.decimals);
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
bool IsHeroCat(int cat) { return !std::strcmp(gen::kCategories[cat], "Hero editor"); }
bool IsBetaCat(int cat) { return cat == gen::kBetaPage; }
bool IsFeedback(int row) { return !std::strcmp(g_rows[row].g->section, "Do") && !std::strcmp(g_rows[row].g->key, "Feedback"); }   // (g_rows: the mods come after the table's rows)
void LogBeta() {
    std::string on;
    for (const gen::Row& g : gen::kRows) {
        if (!g.beta) continue;
        std::string v = ds2::settings::Trim(GetSetting(g.section, g.key));
        if (v.empty()) v = g.def;
        if (v != "0" && (v != g.def || (g.kind == gen::kSwitch && !std::strcmp(g.def, "1")))) on += std::string(on.empty() ? "" : ", ") + g.key + "=" + v;   // 6 members or 2 buffs are the game's own rule
    }
    ds2::log().Write("beta features on: %s", on.empty() ? "none" : on.c_str());
}
bool CatShown(int cat) { return !IsHeroCat(cat) || CurrentValue("RevivalUI.DeveloperTools") == "1"; }
const char* GreyReason(int row) {   // why a row has no effect with the page's current values (null = it has)
    if (g_rows[row].mod >= 0) return ModGrey(row);
    if (gen::kRows[row].kind == gen::kAction) return ActionGrey(row);
    if (const char* why = HdPackGrey(g_rows[row].ref)) return why;
    if (const char* why = HdPanelsGrey(g_rows[row].ref, CurrentValue("Display.HdFeatures"), CurrentValue("Display.HdMenuPanels"))) return why;
    for (int i = 0; i < gen::kGreyCount; ++i)
        if (gen::kGrey[i].row == row && Eval(gen::kGrey[i].cond)) return gen::kGrey[i].text;
    return nullptr;
}
bool InThisGame(int row) {
    static const bool bw = ds2::ExeKind() == ds2::Exe::BrokenWorld;
    return !bw || std::find(std::begin(gen::kBaseGameOnly), std::end(gen::kBaseGameOnly), row) == std::end(gen::kBaseGameOnly);
}
// The rows of a category. A row with a shown_when condition in the overlay (Bestiary: only while its Enabled switch is on) is on the page only
// while the condition holds on the values the page holds now, so the list - and with it the paging and the "Settings n-m / total" count -
// follows the player's choice at once. all = every row of the category (Restore defaults writes the hidden ones too).
// The category "Beta features" holds the marked rows of all the others.
// A button that belongs to a setting (its `when`) stands right under it. The category Mods begins with the mods themselves (they are no settings: not in `all`).
std::vector<int> CatRows(int cat, bool all) {
    std::vector<int> v;
    if (IsModCat(cat) && !all) v = ModRows();
    if (!CatShown(cat)) return v;
    if (IsBetaCat(cat) && !all)
        for (int i = 0; i < gen::kRowCount; ++i)
            if (gen::kRows[i].cat == cat) v.push_back(i);   // the feedback button first
    for (int i = 0; i < gen::kRowCount; ++i) {
        const gen::Row& g = gen::kRows[i];
        if ((g.cat != cat && !(IsBetaCat(cat) && g.beta)) || (g.cat == cat && IsBetaCat(cat)) || !InThisGame(i) || !(all || g.show == gen::kNoCond || Eval(g.show))) continue;
        auto at = v.end();
        if (g.kind == gen::kAction && *g.when)
            for (auto it = v.begin(); it != v.end(); ++it)
                if (g_rows[*it].ref == g.when) { at = it + 1; break; }
        v.insert(at, i);
    }
    return v;
}

// The position of a number on its slider (the nearest one); a value between two positions is kept as it is until the slider moves.
void NearestPosition(Row& r, const std::string& text) {   // (declared in rows.h)
    const gen::Row& g = *r.g;
    numpos::FpuGuard guard;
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
// The number box beside a slider: the value without its unit; the word "Default" for an optional row that has no value of its own.
std::string NumberBoxText(const Row& r) {
    if (r.offGrid) return r.changed ? r.pending : r.saved;
    const std::string& v = r.choices[r.cur].value;
    return v.empty() ? std::string("Default") : v;
}
const char* UnitWord(const char* unit) {
    const char* suf = UnitSuffix(unit);
    return *suf == ' ' ? suf + 1 : suf;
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
std::string SavedValue(const Row& r) { return r.saved.empty() ? std::string(r.g->def) : r.saved; }
bool TriedOut(const Row& r) { return r.g->cls == gen::kLive && r.g->kind != gen::kAction && !r.g->atOk; }
// What the Custom row's number box holds for a value: a plain positive number as it is; a named value (0, refresh, refresh-2) or anything
// else leaves the box empty (the row then keeps that value until a number is typed).
std::string CustomBoxFor(const std::string& value) { return AllDigits(value) && std::strtol(value.c_str(), nullptr, 10) > 0 && value.size() <= 4 ? value : std::string(); }
// The value of a row as the tooltip says it: a Custom frame rate is its number ("116 fps") or, when it has no number box text, the raw value.
std::string ShownNow(const Row& r) {
    if (r.offGrid) return r.saved;
    if (r.typedMode) { const std::string v = EffectiveValue(r); return AllDigits(v) ? v + " fps" : v; }
    const std::string& text = r.choices[r.cur].text;
    const std::string game = WithGameValue(r, text);
    return game == text ? text : std::string(T(text.c_str())) + " (" + game + ")";   // "Default (1)"
}
void LoadRowValue(Row& r) {
    const gen::Row& g = *r.g;
    if (g.kind == gen::kAction || r.mod >= 0) return;
    r.saved = GetSetting(g.section, g.key);
    r.shown = SavedValue(r);
    r.tried = false;
    r.neededRestart = NeedsRestart(r.ref);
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

bool StageValue(Row& r, const std::string& value) {
    const gen::Row& g = *r.g;
    if (g.kind == gen::kAction) return false;
    int found = -1;
    for (size_t i = 0; i < r.choices.size() && found < 0; ++i)
        if (!(IsFpsRef(r) && r.choices[i].value == kCustomValue) && SameValue(r.choices[i].value.c_str(), value.c_str())) found = static_cast<int>(i);
    bool typed = false;
    if (found < 0 && g.kind == gen::kNumber) {
        char* end;
        const double v = std::strtod(value.c_str(), &end);
        if (value.empty() || *end || v < g.mn || v > g.mx) return false;
    } else if (found < 0 && IsFpsRef(r) && !CustomBoxFor(value).empty()) {
        found = static_cast<int>(r.choices.size()) - 1;
        typed = true;
    } else if (found < 0) {
        if (!g.custom || value.empty() || value.size() > 40) return false;
        r.choices.push_back({value, value});
        found = static_cast<int>(r.choices.size()) - 1;
    }
    r.offGrid = false;
    if (found >= 0) r.cur = found;
    else NearestPosition(r, value);
    r.typedMode = typed;
    r.customText = typed ? CustomBoxFor(value) : std::string();
    r.pending = value;
    r.changed = !SameValue(value.c_str(), (r.saved.empty() && g.kind != gen::kNumber ? std::string(g.def) : r.saved).c_str());
    if (!r.changed) r.pending.clear();
    return true;
}

// narrowThird: the third line of every group of three is shorter (the More button sits beside the fourth line, right under it).
constexpr size_t kHelpCharsThird = 42;
std::vector<std::string> Wrap(const std::string& text, size_t maxLines, bool narrowThird, size_t limit) {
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
std::string WithGameValue(const Row& r, const std::string& text) {
    if (text != "Default" || !*r.g->game) return text;
    return r.g->game[0] >= '0' && r.g->game[0] <= '9' ? r.g->game + std::string(UnitSuffix(r.g->unit)) : std::string(T(r.g->game));
}
std::string DefaultShown(int row) {
    const int i = DefaultIndex(row);
    if (i >= 0) return WithGameValue(g_rows[row], g_rows[row].choices[i].text);
    return *g_rows[row].g->def ? std::string(g_rows[row].g->def) : std::string("Default");
}

}  // namespace options
