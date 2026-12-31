#include "presets.h"
#include "herowindow.h"
#include "language.h"
#include "leave.h"
#include "rows.h"
#include "storage.h"
#include <cstdio>
#include <cstring>
#include <set>
#include <vector>

namespace options {
namespace {

int g_replace = -1;   // the save row that asked "Replace?" and waits for the second press
int g_done = -1;      // the save row that was just written
int g_full = -1;      // the preset that found all own presets taken and waits for the second press
int g_undone = -1;    // the preset that was just undone
std::set<int> g_made; // own presets written by Rescue() since the page was opened

// The way back from a preset (or from several, pressed one after the other): the player's own settings before the first of them.
struct Back {
    int row = -1;                       // the button that says "Undo"
    std::vector<std::string> before;    // the value of every setting
    int file = 0;                       // the own preset that holds them (0 = none)
};
Back g_back;

const gen::Preset* Ready(int row) {
    for (const gen::Preset& p : gen::kPresets)
        if (!std::strcmp(p.key, g_rows[row].g->key)) return &p;
    return nullptr;
}
// "Load2" -> 2, "Save2" -> 2 with save = true, a ready-made preset -> 0.
int Own(int row, bool* save) {
    const char* key = g_rows[row].g->key;
    *save = !std::strncmp(key, "Save", 4);
    return (*save || !std::strncmp(key, "Load", 4)) && key[4] >= '1' && key[4] <= '9' && !key[5] ? key[4] - '0' : 0;
}
std::string Folder() {
    std::string dir = g_ini;
    const size_t slash = dir.rfind('\\');
    return (slash == std::string::npos ? std::string(".") : dir.substr(0, slash)) + "\\DS2Revival presets";
}
std::string File(int n) { return Folder() + "\\My preset " + std::to_string(n) + ".ini"; }
bool Exists(const std::string& path) { return GetFileAttributesA(path.c_str()) != INVALID_FILE_ATTRIBUTES; }

// A setting that belongs to this PC and network, or to the person in front of it, not to a preset someone may pass on: no preset takes a player out of the
// MMO, and none puts one in.
bool Personal(const Row& r) { return r.ref == "Network.SingleLanAddress" || r.ref == "RevivalUI.DeveloperTools" || r.ref == "Multiplayer.Mmo"; }

bool Save(int n) {
    CreateDirectoryA(Folder().c_str(), nullptr);
    std::string text = "; DS2 Revival preset. Load it in the game: Options > Revival > Presets.\r\n";
    // The table is in the order of the page's categories: each section is written where its first setting stands, with all of its settings.
    for (int i = 0; i < gen::kSettingCount; ++i) {
        bool first = true;
        for (int k = 0; k < i && first; ++k) first = std::strcmp(gen::kRows[k].section, gen::kRows[i].section) != 0;
        if (!first) continue;
        text += std::string("\r\n[") + gen::kRows[i].section + "]\r\n";
        for (int k = i; k < gen::kSettingCount; ++k)
            if (!std::strcmp(gen::kRows[k].section, gen::kRows[i].section) && !Personal(g_rows[k]))
                text += std::string(gen::kRows[k].key) + "=" + EffectiveValue(g_rows[k]) + "\r\n";
    }
    const std::string path = File(n), temp = path + ".tmp";
    FILE* f = nullptr;
    if (fopen_s(&f, temp.c_str(), "wb") || !f) { ds2::log().Write("revivalui: preset %s could not be written", path.c_str()); return false; }
    const bool ok = std::fwrite(text.data(), 1, text.size(), f) == text.size();
    const bool closed = std::fclose(f) == 0;
    if (!ok || !closed || !MoveFileExA(temp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING)) {
        DeleteFileA(temp.c_str());
        ds2::log().Write("revivalui: preset %s could not be written", path.c_str());
        return false;
    }
    ds2::log().Write("revivalui: preset saved: %s", path.c_str());
    return true;
}

// True when an own preset holds exactly the page's present values.
bool SameAsFile(int n) {
    std::string bytes, value;
    ds2::settings::Doc doc;
    if (!ds2::settings::ReadAll(File(n).c_str(), bytes) || !ds2::settings::Parse(bytes, doc)) return false;
    for (int i = 0; i < gen::kSettingCount; ++i) {
        if (Personal(g_rows[i])) continue;
        if (!ds2::settings::GetValue(doc, gen::kRows[i].section, gen::kRows[i].key, value) || !SameValue(ds2::settings::Trim(value).c_str(), EffectiveValue(g_rows[i]).c_str())) return false;
    }
    return true;
}
// Before a preset replaces them: the present settings go into the first own preset that is free. Returns its number (0 = all are taken); one that
// holds just these settings already is as good.
int Rescue() {
    for (int n = 1; n <= gen::kOwnPresets; ++n)
        if (Exists(File(n)) && SameAsFile(n)) return n;
    for (int n = 1; n <= gen::kOwnPresets; ++n)
        if (!Exists(File(n)) && Save(n)) {
            g_made.insert(n);
            return n;
        }
    return 0;
}
void DropMade(int n) {
    if (!g_made.erase(n)) return;
    DeleteFileA(File(n).c_str());
    ds2::log().Write("revivalui: preset %d, made for the settings before a preset, is not needed any more: removed", n);
}
void Undo() {
    for (int i = 0; i < gen::kSettingCount && i < static_cast<int>(g_back.before.size()); ++i) {
        Row& r = g_rows[i];
        if (SameValue(EffectiveValue(r).c_str(), g_back.before[i].c_str())) continue;
        if (SameValue(SavedValue(r).c_str(), g_back.before[i].c_str())) {   // as in the file (which may hold a value the page has no button for)
            const std::string shown = r.shown;
            const bool tried = r.tried, needed = r.neededRestart;
            LoadRowValue(r);
            r.shown = shown;
            r.tried = tried;
            r.neededRestart = needed;
        } else {
            StageValue(r, g_back.before[i]);
        }
    }
    ds2::log().Write("revivalui: preset undone: the settings before it are back");
    DropMade(g_back.file);
    g_undone = g_back.row;
    g_back = Back();
}

bool AllHd(const Row& r, const std::string& value) { return r.ref == "Display.HdFeatures" && value == "on"; }

bool Load(int n) {
    std::string bytes, value;
    ds2::settings::Doc doc;
    if (!ds2::settings::ReadAll(File(n).c_str(), bytes) || !ds2::settings::Parse(bytes, doc)) {
        ds2::log().Write("revivalui: preset %s could not be read", File(n).c_str());
        return false;
    }
    int taken = 0, refused = 0;
    bool hd = false;
    for (int i = 0; i < gen::kSettingCount; ++i) {
        if (Personal(g_rows[i]) || !ds2::settings::GetValue(doc, gen::kRows[i].section, gen::kRows[i].key, value)) continue;
        const std::string v = ds2::settings::Trim(value);
        if (StageValue(g_rows[i], v)) { ++taken; hd = hd || AllHd(g_rows[i], v); }
        else { ++refused; ds2::log().Write("revivalui: preset value ignored: %s=%s", g_rows[i].ref.c_str(), value.c_str()); }
    }
    ds2::log().Write("revivalui: preset %d loaded: %d settings, %d ignored", n, taken, refused);
    return hd;
}

const char* Wanted(const gen::Preset& p, int row) {   // the value the preset gives a setting (null = it leaves it alone)
    for (int i = p.first; i < p.first + p.count; ++i)
        if (gen::kPresetValues[i].row == row) return gen::kPresetValues[i].value;
    return p.defaults && !Personal(g_rows[row]) ? g_rows[row].g->def : nullptr;
}
bool InUse(const gen::Preset& p) {
    for (int i = 0; i < gen::kSettingCount; ++i)
        if (const char* v = Wanted(p, i))
            if (!SameValue(EffectiveValue(g_rows[i]).c_str(), v)) return false;
    return true;
}

}  // namespace

const char* ActionGrey(int row) {
    if (IsLeave(row)) return LeaveGrey(row);
    if (IsHeroButton(row)) return HeroGrey();
    if (IsFeedback(row)) return nullptr;
    bool save;
    const int n = Own(row, &save);
    return n && !save && !Exists(File(n)) ? T("Nothing is saved here yet.") : nullptr;
}

std::string ActionText(int row) {
    if (IsLeave(row)) return LeaveText(row);
    if (IsHeroButton(row)) return T("Open");
    if (IsFeedback(row)) return T("Open page");
    bool save;
    const int n = Own(row, &save);
    if (row == g_back.row) return T("Undo");
    if (row == g_full) return T("Use it anyway?");
    if (n && save) return T(g_done == row ? "Saved" : g_replace == row ? "Replace?" : "Save");
    if (n) return T(Exists(File(n)) ? "Load" : "Empty");
    const gen::Preset* p = Ready(row);
    return T(p && InUse(*p) ? "In use" : "Use");
}

std::string ActionLead(int row) {
    char line[200];
    if (row == g_full) return std::string(T("Your own presets are all taken, so the settings you have now would not be saved. Save them over one of the three first, or press again to go on without.")) + " ";
    if (row != g_back.row) return "";
    if (!g_back.file) return std::string(T("Press Undo to go back to your own settings. That works until you close this menu.")) + " ";
    std::snprintf(line, sizeof(line), T("Your own settings are safe: they are saved as My preset %d. Press Undo to go back now, or load that preset later."), g_back.file);
    return std::string(line) + " ";
}

std::string ActionNote(int row) {
    if (IsLeave(row)) return LeaveNote(row);
    if (IsHeroButton(row) || IsFeedback(row)) return "";
    if (g_full == row) return T("Press again to use it.");
    if (g_undone == row) return T("Undone: your own settings are back.");
    if (g_replace == row) return T("Press again to replace the saved preset.");
    if (g_done == row) return T("Saved.");
    int changes = 0, restart = 0;
    for (const Row& r : g_rows)
        if (r.changed && r.mod < 0) { ++changes; if (r.g->cls == gen::kRestart) ++restart; }
    if (!changes) return "";
    char line[96];
    if (!restart) return T("Applied. OK keeps it, Cancel puts it back.");
    std::snprintf(line, sizeof(line), T("Applied, %d of %d after a restart. OK keeps it."), restart, changes);
    return line;
}

void DisarmSave() { g_replace = g_done = g_full = g_undone = -1; }
void SettingChosen() { g_back = Back(); }
void PresetsKept() {
    g_made.clear();
    g_back = Back();
}
void PresetsDropped() {
    while (!g_made.empty()) DropMade(*g_made.begin());
    g_back = Back();
}

bool PressAction(int row) {
    bool save;
    const int n = Own(row, &save);
    const bool confirmed = g_replace == row, goOn = g_full == row;
    DisarmSave();
    if (row == g_back.row) { Undo(); return false; }
    if (n && save) {
        if (Exists(File(n)) && !confirmed) { g_replace = row; return false; }
        if (Save(n)) {
            g_done = row;
            g_made.erase(n);   // the player's own now
        }
        return false;
    }
    const gen::Preset* p = n ? nullptr : Ready(row);
    if (n ? SameAsFile(n) : !p || InUse(*p)) return false;   // nothing would change
    if (g_back.row < 0) {
        Back b;
        b.file = Rescue();
        if (!b.file && !goOn) {
            g_full = row;
            ds2::log().Write("revivalui: preset: all own presets are taken: asking");
            return false;
        }
        for (int i = 0; i < gen::kSettingCount; ++i) b.before.push_back(EffectiveValue(g_rows[i]));
        g_back = b;
    }
    g_back.row = row;
    if (n) return Load(n);
    int set = 0;
    bool hd = false;
    for (int i = 0; i < gen::kSettingCount; ++i)
        if (const char* v = Wanted(*p, i))
            if (StageValue(g_rows[i], v)) { ++set; hd = hd || AllHd(g_rows[i], v); }
    ds2::log().Write("revivalui: preset %s: %d settings filled in", p->key, set);
    return hd;
}

}  // namespace options
