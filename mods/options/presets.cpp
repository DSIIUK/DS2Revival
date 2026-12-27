#include "presets.h"
#include "language.h"
#include "rows.h"
#include "storage.h"
#include <cstdio>
#include <cstring>

namespace options {
namespace {

int g_replace = -1;   // the save row that asked "Replace?" and waits for the second press
int g_done = -1;      // the save row that was just written

const gen::Preset* Ready(int row) {
    for (const gen::Preset& p : gen::kPresets)
        if (!std::strcmp(p.key, gen::kRows[row].key)) return &p;
    return nullptr;
}
// "Load2" -> 2, "Save2" -> 2 with save = true, a ready-made preset -> 0.
int Own(int row, bool* save) {
    const char* key = gen::kRows[row].key;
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

// A setting that belongs to this PC and network, not to a preset someone may pass on.
bool Personal(const Row& r) { return r.ref == "Network.SingleLanAddress"; }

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
    return p.defaults && !Personal(g_rows[row]) ? gen::kRows[row].def : nullptr;
}
bool InUse(const gen::Preset& p) {
    for (int i = 0; i < gen::kSettingCount; ++i)
        if (const char* v = Wanted(p, i))
            if (!SameValue(EffectiveValue(g_rows[i]).c_str(), v)) return false;
    return true;
}

}  // namespace

const char* ActionGrey(int row) {
    bool save;
    const int n = Own(row, &save);
    return n && !save && !Exists(File(n)) ? T("Nothing is saved here yet.") : nullptr;
}

std::string ActionText(int row) {
    bool save;
    const int n = Own(row, &save);
    if (n && save) return T(g_done == row ? "Saved" : g_replace == row ? "Replace?" : "Save");
    if (n) return T(Exists(File(n)) ? "Load" : "Empty");
    const gen::Preset* p = Ready(row);
    return T(p && InUse(*p) ? "In use" : "Use");
}

std::string ActionNote(int row) {
    if (g_replace == row) return T("Press again to replace the saved preset.");
    if (g_done == row) return T("Saved.");
    int changes = 0, restart = 0;
    for (const Row& r : g_rows)
        if (r.changed) { ++changes; if (r.g->cls == gen::kRestart) ++restart; }
    if (!changes) return "";
    char line[96];
    if (restart) std::snprintf(line, sizeof(line), T("OK changes %d settings, %d of them after a restart."), changes, restart);
    else std::snprintf(line, sizeof(line), T("OK changes %d settings."), changes);
    return line;
}

void DisarmSave() { g_replace = g_done = -1; }

bool PressAction(int row) {
    bool save;
    const int n = Own(row, &save);
    const bool confirmed = g_replace == row;
    DisarmSave();
    if (n && save) {
        if (Exists(File(n)) && !confirmed) { g_replace = row; return false; }
        if (Save(n)) g_done = row;
        return false;
    }
    if (n) return Load(n);
    const gen::Preset* p = Ready(row);
    if (!p) return false;
    int set = 0;
    bool hd = false;
    for (int i = 0; i < gen::kSettingCount; ++i)
        if (const char* v = Wanted(*p, i))
            if (StageValue(g_rows[i], v)) { ++set; hd = hd || AllHd(g_rows[i], v); }
    ds2::log().Write("revivalui: preset %s: %d settings filled in", p->key, set);
    return hd;
}

}  // namespace options
