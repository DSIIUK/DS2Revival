#include "bestiary.h"
#include "../modloader/tank.h"
#include "../common/livefeature.h"
#include <algorithm>
#include <map>
#include <set>

namespace bestiary {
using namespace tank;
namespace {

// The included pack Mods\BestiaryFix is switched from DS2Revival.ini [Bestiary] (the Revival page's "Bestiary" category): Enabled=0 skips
// its datapatch.txt, and each key below overrides the "section|NAME|" line of that name in the file (a key the settings file lacks changes
// nothing: the pack's own value stays). FixAll=1 (the default) turns every correction on and the single keys of the corrections are not
// read; FixAll=0 lets each of them decide. A key that is not a correction (BossSpotsOfferNewBosses, an opt-in gameplay change) is not part
// of FixAll: it is always read from its own key. The one place that maps a setting to a section of the pack's recipe.
// def = the setting's default in DS2Revival.ini (tools/test_settings_ini.py reads this table as the default of each read).
// fix = the key is one of the corrections that FixAll covers.
const wchar_t* const kBestiaryPack = L"BestiaryFix";
const struct { const char* key; const char* section; bool def; bool fix; } kBestiaryKeys[] = {
    {"ColossalSangor", "mistake-sangor-off-by-one", true, true},         {"WarlockLeader", "mistake-warlock-leader", true, true},
    {"WoundedTalon", "mistake-talon-wounded", true, true},               {"FrailShardWraith", "mistake-wraith-generator", true, true},
    {"CrossbowmanCaptain", "mistake-captain-placed", true, true},        {"ShortEntriesOneKill", "approved-one-kill-short-entries", true, true},
    {"SandReaperVariants", "approved-sand-reaper-variants", true, true}, {"OpeningEntries", "fix-opening-entries", true, true},
    {"BossSpotsOfferNewBosses", "choice-boss-pool-swap", false, false},
};

// --- switching while the game runs ------------------------------------------------------------------------------------------
// The corrections done by hooks (kill aliases, own entry, opening entries, boss spots) stay hooked and ask for their switch at each
// use. Those that edit the game's own files are made at start-up and keep that state until the next start.
constexpr int kRows = sizeof(kBestiaryKeys) / sizeof(kBestiaryKeys[0]);
bool g_on[kRows];                      // the switches now
bool g_startOn[kRows];                 // as the data files were patched
bool g_editsFiles[kRows];              // the section has file edits
std::map<std::string, int> g_rowOf;    // "alias:VICTIM", "opening:k:ENTRY", "bosspools", "ownentry" -> the row that switches it
std::wstring g_packDir;                // Mods\BestiaryFix, "" = not installed
std::string g_iniPath;
std::vector<std::wstring> g_tanks;
bool g_wanted;                         // datapatch::Prepare met a directive of a section that is on

bool On(const std::string& id) {       // a directive of no bestiary section (another mod's) is always on
    auto it = g_rowOf.find(id);
    return it == g_rowOf.end() || g_on[it->second];
}

void ReadSwitches(const ds2::Ini& ini, bool (&on)[kRows]) {
    const bool enabled = ini.Bool("Bestiary", "Enabled", true), fixAll = ini.Bool("Bestiary", "FixAll", true);
    for (int i = 0; i < kRows; ++i) {
        const auto& k = kBestiaryKeys[i];
        const int v = ini.Int("Bestiary", k.key, -1);
        on[i] = enabled && ((fixAll && k.fix) || (v < 0 ? k.def : v != 0));
    }
}

// --- boss pools ---------------------------------------------------------------------------------------------------------
// region -> the templates of its miniboss combinations (world/maps/<map>/regions/<region>/tuning/tuning_monsters.gas), in file order.
struct Pool {
    std::string region;
    std::vector<std::string> bosses;
};
std::vector<Pool> g_pools;

// the text of a region's tuning_monsters.gas -> its [miniboss] templates
std::vector<std::string> MinibossTemplates(const std::string& t) {
    std::vector<std::string> out;
    size_t at = t.find("[miniboss]");
    while (at != std::string::npos) {
        size_t open = t.find('{', at);
        if (open == std::string::npos) break;
        int depth = 0;
        size_t j = open;
        for (; j < t.size(); ++j) {
            if (t[j] == '{') ++depth;
            else if (t[j] == '}' && --depth == 0) break;
        }
        for (size_t p = t.find("template", open); p != std::string::npos && p < j; p = t.find("template", p + 8)) {
            size_t eq = t.find('=', p);
            size_t end = t.find(';', p);
            if (eq == std::string::npos || end == std::string::npos || eq > end) continue;
            std::string v = t.substr(eq + 1, end - eq - 1);
            static const char kTrim[] = " \t\r\n\"";
            size_t a = v.find_first_not_of(kTrim), b = v.find_last_not_of(kTrim);
            if (a == std::string::npos) continue;
            v = Lower(v.substr(a, b - a + 1));
            if (std::find(out.begin(), out.end(), v) == out.end()) out.push_back(v);
        }
        at = t.find("[miniboss]", j);
    }
    return out;
}

// every ".../regions/<region>/tuning/tuning_monsters.gas" of one tank (region name -> entry)
void CollectTuningFiles(const Tank& t, std::vector<std::pair<std::string, TankEntry>>& out) {
    bool bad = false;
    auto pad4 = [](size_t n) { return (n + 3) & ~static_cast<size_t>(3); };
    auto dir = [&](DWORD rel, DWORD& parent) {
        parent = U32(t.index, rel, bad);
        WORD len = U16(t.index, rel + 16ull, bad);
        if (rel + 18ull + len > t.index.size()) {
            bad = true;
            return std::string();
        }
        return Lower(std::string(t.index.data() + rel + 18, len));
    };
    static const char leaf[] = "tuning_monsters.gas";
    for (DWORD i = 0; i < t.nfiles && !bad; ++i) {
        size_t o = t.fileset + U32(t.index, t.fileset + 4 + 4ull * i, bad);
        WORD len = U16(t.index, o + 28, bad);
        if (bad || o + 30ull + len + 1 > t.index.size()) return;
        if (len != sizeof(leaf) - 1 || _strnicmp(t.index.data() + o + 30, leaf, len) != 0) continue;
        DWORD up = 0, up2 = 0, up3 = 0;
        std::string d1 = dir(U32(t.index, o, bad), up);
        if (bad || d1 != "tuning" || !up) continue;
        std::string region = dir(up, up2);
        std::string d3 = up2 ? dir(up2, up3) : std::string();
        if (bad || d3 != "regions") continue;
        TankEntry e;
        e.size = U32(t.index, o + 4, bad);
        e.offset = U32(t.index, o + 8, bad);
        e.format = U16(t.index, o + 24, bad);
        if (e.format == 1) {
            size_t c = o + pad4(30 + len + 1);
            DWORD chunk = U32(t.index, c + 4, bad);
            size_t n = chunk ? (static_cast<size_t>(e.size) + chunk - 1) / chunk : 0;
            for (size_t k = 0; k < n && !bad; ++k) {
                size_t q = c + 8 + 16 * k;
                e.chunks.push_back({U32(t.index, q, bad), U32(t.index, q + 4, bad), U32(t.index, q + 8, bad), U32(t.index, q + 12, bad)});
            }
        } else if (e.format != 0) {
            continue;
        }
        if (!bad) out.push_back({region, e});
    }
}

bool g_spawnLog = false, g_bossPools = false, g_ownEntry = false;
std::vector<std::string> g_opening;   // entry templates (lower case) of the "opening|" lines of the sections that are on
std::string g_cloneLogFilter;
Aliases g_aliases;

}  // namespace

bool Settings(const ds2::Ini& ini, const std::wstring& name, const std::wstring& modDir, const std::string& label,
              std::vector<datapatch::SectionSwitch>& switches) {
    if (_wcsicmp(name.c_str(), kBestiaryPack)) return true;
    g_packDir = modDir;
    g_iniPath = ini.Path();
    ReadSwitches(ini, g_startOn);
    std::memcpy(g_on, g_startOn, sizeof(g_on));
    if (!ini.Bool("Bestiary", "Enabled", true)) {
        ds2::log().Write("%s: [Bestiary] Enabled=0 - the pack's data patches are not applied", label.c_str());
        return false;
    }
    const bool fixAll = ini.Bool("Bestiary", "FixAll", true);
    ds2::log().Write("%s: [Bestiary] FixAll=%d - %s", label.c_str(), fixAll ? 1 : 0,
                     fixAll ? "every correction is on (their single keys are not read)" : "each correction follows its own key");
    for (const auto& k : kBestiaryKeys) {
        if (fixAll && k.fix) {
            switches.push_back({k.section, true, "FixAll"});
            continue;
        }
        const int v = ini.Int("Bestiary", k.key, -1);   // -1 = the file has no such line: the pack's own value stays
        if (v >= 0) switches.push_back({k.section, v != 0, "DS2Revival.ini"});
    }
    return true;
}

static bool Directive(const std::vector<std::string>& f, Aliases& aliases) {
    if ((f[0] == "alias" || f[0] == "also") && f.size() == 3 && !f[1].empty() && !f[2].empty()) {
        aliases.push_back({Lower(f[1]), Lower(f[2]) + (f[0] == "also" ? "|also" : "")});
    } else if (f[0] == "clonelog" && f.size() == 2) {
        g_cloneLogFilter = f[1];
    } else if (f[0] == "spawnlog" && f.size() == 2) {
        g_spawnLog = atoi(f[1].c_str()) != 0;
    } else if (f[0] == "ownentry" && f.size() == 2) {
        g_ownEntry = atoi(f[1].c_str()) != 0;
    } else if (f[0] == "opening" && f.size() == 2 && !f[1].empty()) {
        if (std::find(g_opening.begin(), g_opening.end(), Lower(f[1])) == g_opening.end()) g_opening.push_back(Lower(f[1]));
    } else if (f[0] == "bosspools" && f.size() == 2) {
        g_bossPools = atoi(f[1].c_str()) != 0;
    } else return false;
    return true;
}

bool ParseDirective(const std::vector<std::string>& f, Aliases& aliases) {
    if (!Directive(f, aliases)) return false;
    g_wanted = true;
    return true;
}

void AddAliases(const Aliases& aliases) {
    for (const auto& a : aliases) {
        bool dup = false;
        for (const auto& b : g_aliases) dup = dup || b.first == a.first;
        if (!dup) g_aliases.push_back(a);
    }
}

void LoadPools(const std::vector<std::wstring>& paths, const std::string& who) {
    if (g_bossPools && g_pools.empty()) {
        std::set<std::string> done;   // regions already read (Broken World's copy wins)
        for (const std::wstring& p : paths) {
            Tank t;
            if (!OpenTank(p, t)) continue;
            std::vector<std::pair<std::string, TankEntry>> found;
            CollectTuningFiles(t, found);
            for (auto& f : found) {
                if (!done.insert(f.first).second) continue;
                std::string tuning;
                if (!ReadEntry(t, f.second, tuning)) continue;
                Pool pool;
                pool.region = f.first;
                pool.bosses = MinibossTemplates(tuning);
                if (!pool.bosses.empty()) g_pools.push_back(pool);
            }
        }
        ds2::log().Write("%s: boss pools of %u regions read", who.c_str(), static_cast<unsigned>(g_pools.size()));
    }
}

// --- kill aliases ----------------------------------------------------------------------------------------------------------
namespace {

// A gpbstring<char> is one pointer to the characters, preceded by {length, reserved, reference count}; a reference count the
// game never brings to zero keeps a static string safe through copies.
struct FakeString {
    int length;
    int reserved;
    long refs;
    char text[96];
};
struct Alias {
    std::string victim;
    FakeString target;
    const char* chars;
    bool also;   // credit the entry in addition to the victim's own, instead of in place of it
};
std::vector<Alias*> g_active;

using KillFn = void(__fastcall*)(void* self, void* edx, const char** name, DWORD team);
KillFn g_teamKill, g_kill;
unsigned g_hits;

const char** Translate(const char** name, const char***  extra) {
    *extra = nullptr;
    if (!name || !*name) return name;
    for (Alias* a : g_active)
        if (!_stricmp(*name, a->victim.c_str()) && On("alias:" + a->victim)) {
            if (a->also) {
                *extra = &a->chars;
                return name;
            }
            ++g_hits;
            if (g_hits <= 8) ds2::log().Write("bestiary alias: a kill of %s counts for %s", a->victim.c_str(), a->chars);
            return &a->chars;
        }
    return name;
}

void SyncOpeningEntries();   // below: the opening-only entries on Veteran and Elite

void __fastcall HookTeamKill(void* self, void* edx, const char** name, DWORD team) {
    SyncOpeningEntries();
    const char** extra;
    const char** use = Translate(name, &extra);
    g_teamKill(self, edx, use, team);
    if (extra) g_teamKill(self, edx, extra, team);
}
void __fastcall HookKill(void* self, void* edx, const char** name, DWORD machine) {
    SyncOpeningEntries();
    const char** extra;
    const char** use = Translate(name, &extra);
    g_kill(self, edx, use, machine);
    if (extra) g_kill(self, edx, extra, machine);
}

KillFn HookExport(const char* decorated, KillFn hook, const char* what) {
    DWORD site = reinterpret_cast<DWORD>(GetProcAddress(GetModuleHandleA(nullptr), decorated));
    if (!site) {
        ds2::log().Write("SKIP %s: export not found", what);
        return nullptr;
    }
    // push ebp; mov ebp,esp; push ecx; push ecx|esi - five whole instructions (the same in the Steam and Broken World exes)
    const BYTE* b = reinterpret_cast<const BYTE*>(site);
    if (b[0] != 0x55 || b[1] != 0x8B || b[2] != 0xEC || b[3] != 0x51 || (b[4] != 0x51 && b[4] != 0x56)) {
        ds2::log().Write("SKIP %s @%08X: unexpected bytes", what, site);
        return nullptr;
    }
    BYTE expect[5];
    std::memcpy(expect, b, 5);
    return reinterpret_cast<KillFn>(ds2::Detour(site, expect, 5, reinterpret_cast<void*>(hook), what));
}

}  // namespace

// --- tuned spawns (the random encounters and boss spots) ----------------------------------------------------------------------
// TuningPlacement's single-spawn function (Steam 0x88003f): __thiscall(this, SpawnRec* rec, int nodeGuid), retn 8. rec[0xb] is the
// template name (what GoCloneReq / GoDb::FindCloneSource are given), rec[0xc] the spot id the monster is tagged with.
namespace {
using SpawnFn = void*(__fastcall*)(void* self, void* edx, void** rec, int node);
SpawnFn g_spawn;
int g_spawnLines;

std::string SpawnName(void* v) {
    auto printable = [](const char* c) { return !IsBadReadPtr(c, 2) && c[0] >= 'a' && c[0] <= 'z'; };
    const char* c = static_cast<const char*>(v);
    if (printable(c)) return c;
    if (!IsBadReadPtr(v, 4)) {
        const char* d = *static_cast<const char* const*>(v);
        if (printable(d)) return d;
    }
    return "?";
}

bool DirectName(void* v) {
    const char* c = static_cast<const char*>(v);
    return !IsBadReadPtr(c, 2) && c[0] >= 'a' && c[0] <= 'z';
}

using SingletonFn = void*(__cdecl*)();
using KillCountFn = int(__fastcall*)(void* qm, void* edx, const char** name);
SingletonFn g_qmSingleton;
KillCountFn g_getKillCount;
bool g_qmTried;
FakeString g_subStr;   // the substitute's name (one spawn at a time, on the main thread)
unsigned g_subCount;

// kills of the entry that `name` counts for, in the played difficulty (what the Bestiary shows); -1 = cannot ask
int KillsOf(const std::string& name) {
    if (!g_qmTried) {
        g_qmTried = true;
        HMODULE exe = GetModuleHandleA(nullptr);
        for (const char* kind : {"S", "C"}) {
            std::string n = std::string("?FUBI_GetClassSingleton@QuestManager@@") + kind + "APAV1@XZ";
            if (FARPROC f = GetProcAddress(exe, n.c_str())) {
                g_qmSingleton = reinterpret_cast<SingletonFn>(f);
                break;
            }
        }
        g_getKillCount = reinterpret_cast<KillCountFn>(GetProcAddress(exe, "?GetKillCount@QuestManager@@QAEHABV?$gpbstring@D@@@Z"));
        if (!g_qmSingleton || !g_getKillCount) ds2::log().Write("boss pools: QuestManager exports not found - no substitution");
    }
    if (!g_qmSingleton || !g_getKillCount || name.size() >= sizeof(FakeString::text)) return -1;
    void* qm = g_qmSingleton();
    if (!qm) return -1;
    FakeString fs;
    fs.length = static_cast<int>(name.size());
    fs.reserved = 0;
    fs.refs = 0x40000000;
    std::memcpy(fs.text, name.c_str(), name.size() + 1);
    const char* chars = fs.text;
    return g_getKillCount(qm, nullptr, &chars);
}

// The boss this spot should offer instead of `cur`, or "" (keep the game's pick). `cur` is a miniboss of some region(s); when the party
// already has a kill of its entry, the next boss in the region's list (after it, wrapping round) with no kill yet - and in every region
// that lists `cur` - is offered. Deterministic: no random numbers, and nothing changes when every boss of the pool is done.
std::string NextBoss(const std::string& cur) {
    std::vector<const Pool*> in;
    for (const Pool& p : g_pools)
        if (std::find(p.bosses.begin(), p.bosses.end(), cur) != p.bosses.end()) in.push_back(&p);
    if (in.empty()) return std::string();
    if (KillsOf(cur) < 1) return std::string();
    const std::vector<std::string>& first = in[0]->bosses;
    size_t at = std::find(first.begin(), first.end(), cur) - first.begin();
    for (size_t k = 1; k < first.size(); ++k) {
        const std::string& c = first[(at + k) % first.size()];
        bool everywhere = true;
        for (const Pool* p : in) everywhere = everywhere && std::find(p->bosses.begin(), p->bosses.end(), c) != p->bosses.end();
        if (everywhere && KillsOf(c) == 0) return c;
    }
    // A boss listed by several regions (the Vaarth bosses are in the Snowbrook caves and the cave dungeon): when the bosses all
    // regions share are done, take the first boss with no kill from any of those regions' lists (listing order).
    for (const Pool* p : in)
        for (const std::string& c : p->bosses)
            if (c != cur && KillsOf(c) == 0) return c;
    return std::string();
}

void* __fastcall HookSpawn(void* self, void* edx, void** rec, int node) {
    if (!rec || IsBadReadPtr(rec, 0x34)) return g_spawn(self, edx, rec, node);
    void* orig = rec[0xb];
    std::string cur = SpawnName(orig), alt;
    if (g_bossPools && On("bosspools") && cur != "?") alt = NextBoss(cur);
    if (g_spawnLog && g_spawnLines++ < 400)
        ds2::log().Write("tuned spawn: %s%s%s spot 0x%08X node 0x%08X%s", cur.c_str(), alt.empty() ? "" : " -> ", alt.c_str(),
                         static_cast<unsigned>(reinterpret_cast<DWORD>(rec[0xc])), static_cast<unsigned>(node), DirectName(orig) ? "" : " (indirect)");
    if (alt.empty() || alt.size() >= sizeof(FakeString::text)) return g_spawn(self, edx, rec, node);
    g_subStr.length = static_cast<int>(alt.size());
    g_subStr.reserved = 0;
    g_subStr.refs = 0x40000000;
    std::memcpy(g_subStr.text, alt.c_str(), alt.size() + 1);
    static const char* cell;
    cell = g_subStr.text;
    rec[0xb] = DirectName(orig) ? static_cast<void*>(g_subStr.text) : static_cast<void*>(&cell);
    if (++g_subCount <= 20) ds2::log().Write("boss pool: %s was already killed - the spot offers %s", cur.c_str(), alt.c_str());
    void* r = g_spawn(self, edx, rec, node);
    rec[0xb] = orig;
    return r;
}

// every clone request by name (GoCloneReq::Init(const char*)): "clonelog|text" logs the names that contain text (a diagnostic)
using InitFn = void(__fastcall*)(void* self, void* edx, const char* name);
InitFn g_cloneInit;
int g_cloneLines;
void __fastcall HookCloneInit(void* self, void* edx, const char* name) {
    if (name && !IsBadReadPtr(name, 2) && g_cloneLines < 300 && strstr(name, g_cloneLogFilter.c_str())) {
        ++g_cloneLines;
        ds2::log().Write("clone: %s", name);
    }
    g_cloneInit(self, edx, name);
}

void InstallSpawnHook() {
    if (!g_cloneLogFilter.empty()) {
        DWORD site = reinterpret_cast<DWORD>(GetProcAddress(GetModuleHandleA(nullptr), "?Init@GoCloneReq@@QAEXPBD@Z"));
        const BYTE* b = reinterpret_cast<const BYTE*>(site);
        if (site && b[0] == 0x55 && b[1] == 0x8B && b[2] == 0xEC && b[3] == 0x56 && b[4] == 0x8B && b[5] == 0xF1) {
            BYTE expect[6];
            std::memcpy(expect, b, 6);
            g_cloneInit = reinterpret_cast<InitFn>(ds2::Detour(site, expect, 6, reinterpret_cast<void*>(&HookCloneInit), "clone log"));
        } else {
            ds2::log().Write("SKIP clone log: GoCloneReq::Init not found or unexpected bytes");
        }
    }
    if (!g_spawnLog && !g_bossPools) return;
    DWORD site = ds2::FindUnique("55 8B EC 83 EC 70 A1 ?? ?? ?? ?? 53 8B 5D 08 83 7B 10 00 89 45 FC 89 4D A8 75");
    if (!site) {
        ds2::log().Write("SKIP tuned spawn hook: function not found");
        return;
    }
    BYTE expect[6];
    std::memcpy(expect, reinterpret_cast<void*>(site), 6);
    g_spawn = reinterpret_cast<SpawnFn>(ds2::Detour(site, expect, 6, reinterpret_cast<void*>(&HookSpawn), "tuned spawn hook"));
}
}  // namespace

// --- the kill map: an entry's own template belongs to the entry ------------------------------------------------------------
// At map load QuestManager builds a map (this+0x38, template name -> Bestiary entry template) from the monster_table: for each entry
// in turn it inserts "entry template -> itself", then "-> entry" for every leaf template below the entry's template, and a
// std::map insert never replaces. An entry whose template is also a leaf below another entry's template (the second Talon entry,
// talon_wounded_bestiary_stats, specializes talon_stats, entry #288) therefore ends up under the other entry when that entry's
// leaves were inserted first, and under itself when its own insert came first. Measured 2026-12-09 (kill map walked in the running
// games): Broken World 4 starts of 4 gave talon_stats, Steam 3 of 4 gave itself and 1 of 4 gave talon_stats - the order the entries
// are visited in is not the file's order and is not the same from start to start (the cause of that order is not established).
// The rule here, applied the moment the game's own insert is refused: when an insert is "T -> T" (an entry's own template) and the
// key is already there under another entry, the key is changed to T. Only the QuestManager's map is touched.
namespace {
using MapInsertFn = void*(__fastcall*)(void* self, void* edx, void** out, void** value);
MapInsertFn g_mapInsert;
std::set<std::string> g_ownFixed;

void* QuestManagerNow() {
    using Single = void*(__cdecl*)();
    static Single single;
    static bool tried;
    if (!tried) {
        tried = true;
        HMODULE exe = GetModuleHandleA(nullptr);
        for (const char* kind : {"S", "C"})
            if (FARPROC f = GetProcAddress(exe, (std::string("?FUBI_GetClassSingleton@QuestManager@@") + kind + "APAV1@XZ").c_str())) {
                single = reinterpret_cast<Single>(f);
                break;
            }
    }
    return single ? single() : nullptr;
}

bool Readable(const void* p, size_t n) { return p && !IsBadReadPtr(p, n); }

void* __fastcall HookMapInsert(void* self, void* edx, void** out, void** value) {
    void* r = g_mapInsert(self, edx, out, value);
    // out = {iterator (the node), inserted}; only a refused insert of "T -> T" matters
    if (!On("ownentry") || !Readable(out, 8) || !Readable(value, 8) || (reinterpret_cast<const BYTE*>(out)[4] & 1)) return r;
    const char* k = static_cast<const char*>(value[0]);
    const char* v = static_cast<const char*>(value[1]);
    void** node = static_cast<void**>(out[0]);
    if (!Readable(k, 4) || !Readable(v, 4) || !Readable(node, 0x18) || _stricmp(k, v)) return r;
    const char* old = static_cast<const char*>(node[4]);
    if (!Readable(old, 4) || !_stricmp(old, v)) return r;
    void* qm = QuestManagerNow();
    if (!qm || static_cast<char*>(self) != static_cast<char*>(qm) + 0x38) return r;
    // share the entry's string the way the game's own copy does (reference count in the word before the characters); the old value
    // string stays referenced (a few bytes kept, never freed under another node)
    LONG* refs = reinterpret_cast<LONG*>(const_cast<char*>(v) - 4);
    if (*refs >= 0xfffe) {
        ds2::log().Write("bestiary kill map: %s stays under %s (its entry string cannot be shared)", k, old);
        return r;
    }
    InterlockedIncrement(refs);
    node[4] = const_cast<char*>(v);
    if (g_ownFixed.insert(Lower(k)).second)
        ds2::log().Write("bestiary kill map: %s was counted for the entry of %s; it counts for its own entry", k, old);
    return r;
}

void InstallOwnEntryFix() {
    static bool done;
    if (!g_ownEntry || done) return;
    done = true;
    // the builder's own-template insert: lea eax,[ebp-2c]; push eax; lea eax,[ebp-40]; push eax; lea ecx,[esi+38]; call <map insert>
    DWORD site = ds2::FindUnique("8D 45 D4 50 8D 45 C0 50 8D 4E 38 E8 ?? ?? ?? ?? 8D 4D D8 E8");
    if (!site) {
        ds2::log().Write("SKIP bestiary kill map fix: the map builder was not found");
        return;
    }
    DWORD fn = site + 16 + *reinterpret_cast<const int*>(site + 12);
    const BYTE* b = reinterpret_cast<const BYTE*>(fn);
    // push ebp; mov ebp,esp; sub esp,8; push ebx; mov ebx,[ebp+0xc]: the start of std::map<gpbstring,gpbstring>::insert
    static const BYTE start[] = {0x55, 0x8B, 0xEC, 0x83, 0xEC, 0x08, 0x53, 0x8B, 0x5D, 0x0C};
    if (IsBadReadPtr(b, sizeof(start)) || std::memcmp(b, start, sizeof(start))) {
        ds2::log().Write("SKIP bestiary kill map fix @%08X: unexpected bytes", fn);
        return;
    }
    BYTE expect[6];
    std::memcpy(expect, b, 6);
    g_mapInsert = reinterpret_cast<MapInsertFn>(ds2::Detour(fn, expect, 6, reinterpret_cast<void*>(&HookMapInsert), "bestiary kill map fix"));
}
}  // namespace

// --- opening-only entries on Veteran and Elite ----------------------------------------------------------------------------------
// A new Veteran or Elite game starts after the opening, and the journal keeps the kill counts per difficulty ("k:<entry template>" in
// the section of the difficulty being played, see QuestManager's kill helper at Steam 0x86d596), so an entry whose monsters stand only
// in the opening (Bracken Defender, Forest Golem, Mystic Protector, Ketril, Infused Ketril) stays empty there. The Bestiary screen asks
// QuestManager::GetKillCount, which reads the played difficulty's count. The rule, run at every GetKillCount and before every kill is
// counted: on "veteran" or "elite", for each "opening|" entry, when the "mercenary" section holds a higher k: than the played section
// the played section's k: is set to it. Counts only ever go up; other keys, other entries and the Mercenary section are never written.
// The journal is the LocalJournal singleton; its layout, read from the exe: this[0] = the played section's map, this[1] = its name,
// this+8 = the map of all sections (head node at this[3]); a node is {left, parent, right, key characters, section map} from +0.
// The Mercenary count is read with the game's own GetInt while this[0] points at the Mercenary section (main thread only, restored
// at once), so the game's own string order is used for the lookup.
namespace {
using JournalSingleFn = void*(__cdecl*)();
using JournalGetFn = int(__fastcall*)(void* self, void* edx, const char* key);
using JournalSetFn = void(__fastcall*)(void* self, void* edx, const char* key, int value, bool allSections);
using GetKillCountFn = int(__fastcall*)(void* qm, void* edx, const char** name);
JournalSingleFn g_jSingle;
JournalGetFn g_jGet;
JournalSetFn g_jSet;
GetKillCountFn g_killCountOrig;
std::vector<std::string> g_openingKeys;   // "k:<entry template>"
std::set<std::string> g_openingLogged;

// the section map of the section called `name`, or null
void* FindSection(void* journal, const char* name) {
    char* const j = static_cast<char*>(journal);
    char* const head = *reinterpret_cast<char**>(j + 0xc);
    if (!Readable(head, 8)) return nullptr;
    std::vector<char*> todo;
    todo.push_back(*reinterpret_cast<char**>(head + 4));   // the root
    for (int steps = 0; !todo.empty() && steps < 64; ++steps) {
        char* n = todo.back();
        todo.pop_back();
        if (n == head || !Readable(n, 0x14)) continue;
        const char* key = *reinterpret_cast<const char**>(n + 0xc);
        if (Readable(key, 2) && !_stricmp(key, name)) return n + 0x10;
        todo.push_back(*reinterpret_cast<char**>(n));
        todo.push_back(*reinterpret_cast<char**>(n + 8));
    }
    return nullptr;
}

void SyncOpeningEntries() {
    if (g_openingKeys.empty() || !g_jSingle || !g_jGet || !g_jSet) return;
    void* const j = g_jSingle();
    if (!Readable(j, 0x10)) return;
    const char* played = *reinterpret_cast<const char* const*>(static_cast<char*>(j) + 4);
    if (!Readable(played, 2) || (_stricmp(played, "veteran") && _stricmp(played, "elite"))) return;
    void* const merc = FindSection(j, "mercenary");
    if (!merc) return;
    void** const slot = static_cast<void**>(j);
    for (const std::string& key : g_openingKeys) {
        if (!On("opening:" + key)) continue;
        void* const keep = *slot;
        *slot = merc;
        const int fromMerc = g_jGet(j, nullptr, key.c_str());
        *slot = keep;
        if (fromMerc <= 0) continue;
        const int now = g_jGet(j, nullptr, key.c_str());
        if (fromMerc <= now) continue;
        g_jSet(j, nullptr, key.c_str(), fromMerc, false);
        char line[200];
        sprintf_s(line, "%s on %s: %d -> %d", key.c_str(), played, now, fromMerc);
        if (g_openingLogged.insert(line).second) ds2::log().Write("bestiary opening entries: %s (the party's Mercenary kills)", line);
    }
}

int __fastcall HookGetKillCount(void* qm, void* edx, const char** name) {
    SyncOpeningEntries();
    return g_killCountOrig(qm, edx, name);
}

void InstallOpeningEntries() {
    static bool done;
    if (g_opening.empty() || done) return;
    done = true;
    HMODULE exe = GetModuleHandleA(nullptr);
    for (const char* kind : {"S", "C"})
        if (FARPROC f = GetProcAddress(exe, (std::string("?FUBI_GetClassSingleton@LocalJournal@@") + kind + "APAV1@XZ").c_str())) {
            g_jSingle = reinterpret_cast<JournalSingleFn>(f);
            break;
        }
    g_jGet = reinterpret_cast<JournalGetFn>(GetProcAddress(exe, "?GetInt@LocalJournal@@QBEHPBD@Z"));
    g_jSet = reinterpret_cast<JournalSetFn>(GetProcAddress(exe, "?SetInt@LocalJournal@@QAEXPBDH_N@Z"));
    const DWORD site = reinterpret_cast<DWORD>(GetProcAddress(exe, "?GetKillCount@QuestManager@@QAEHABV?$gpbstring@D@@@Z"));
    if (!g_jSingle || !g_jGet || !g_jSet || !site) {
        ds2::log().Write("SKIP bestiary opening entries: LocalJournal / GetKillCount exports not found");
        return;
    }
    // push ebp; mov ebp,esp; push esi; push [ebp+8]: the start of QuestManager::GetKillCount (the same in the Steam and Broken World exes)
    static const BYTE start[] = {0x55, 0x8B, 0xEC, 0x56, 0xFF, 0x75, 0x08};
    g_killCountOrig = reinterpret_cast<GetKillCountFn>(
        ds2::DetourOrChain(site, start, sizeof(start), reinterpret_cast<void*>(&HookGetKillCount), "bestiary opening entries (GetKillCount)"));
    if (!g_killCountOrig) return;
    for (const std::string& e : g_opening) g_openingKeys.push_back("k:" + e);
    ds2::log().Write("bestiary opening entries: %u entr%s", static_cast<unsigned>(g_opening.size()), g_opening.size() == 1 ? "y" : "ies");
}
void InstallAll();

// The directives of every section of the pack, also those that are off (datapatch::Prepare hands over only the sections that are on),
// with the switch each one belongs to.
void ReadPack() {
    std::string text;
    if (g_packDir.empty() || !ReadAll(g_packDir + L"\\datapatch.txt", text)) return;
    Aliases aliases;
    int row = -1;
    for (size_t at = 0; at < text.size();) {
        size_t end = text.find('\n', at);
        if (end == std::string::npos) end = text.size();
        std::string line = text.substr(at, end - at);
        at = end + 1;
        while (!line.empty() && (line.back() == '\r' || line.back() == ' ' || line.back() == '\t')) line.pop_back();
        std::vector<std::string> f;
        for (size_t a = 0;;) {
            const size_t b = line.find('|', a);
            f.push_back(line.substr(a, b == std::string::npos ? std::string::npos : b - a));
            if (b == std::string::npos) break;
            a = b + 1;
        }
        if (f[0] == "section" && f.size() == 3) {
            row = -1;
            for (int i = 0; i < kRows; ++i)
                if (!_stricmp(f[1].c_str(), kBestiaryKeys[i].section)) row = i;
        } else if (row >= 0 && f[0] == "file") {
            g_editsFiles[row] = true;
        } else if (row >= 0 && Directive(f, aliases)) {
            if ((f[0] == "alias" || f[0] == "also") && f.size() == 3) g_rowOf["alias:" + Lower(f[1])] = row;
            else if (f[0] == "opening") g_rowOf["opening:k:" + Lower(f[1])] = row;
            else if (f[0] == "bosspools" || f[0] == "ownentry") g_rowOf[f[0]] = row;
        }
    }
    AddAliases(aliases);
}

// (the boss lists are read from the archives only when the switch is first seen on)
void LoadPoolsIfOn() {
    if (g_rowOf.count("bosspools") && On("bosspools")) LoadPools(g_tanks, "bestiary");
}

// Not a setting of its own: the hooks behind the switches, put in at start when one is on, else when the first one is turned on.
ds2::LiveFeature g_hooks("Bestiary", "(hooks)", InstallAll);

}  // namespace

void InstallKillAliases(const std::vector<std::wstring>& tanks) {
    g_tanks = tanks;
    const bool wanted = g_wanted;
    ReadPack();
    LoadPoolsIfOn();
    g_hooks.Start(wanted);
}

int ApplyLive(const char* section, const char* key) {
    if (_stricmp(section, "Bestiary") != 0) return 0;
    const bool enabled = !_stricmp(key, "Enabled"), fixAll = !_stricmp(key, "FixAll");
    int row = -1;
    for (int i = 0; i < kRows; ++i)
        if (!_stricmp(key, kBestiaryKeys[i].key)) row = i;
    if (!enabled && !fixAll && row < 0) return 0;
    if (g_packDir.empty()) return 1;   // the pack is not installed (or the loader is off): the switch has nothing to do
    ReadSwitches(ds2::Ini(g_iniPath.c_str()), g_on);   // the page has written the file already
    LoadPoolsIfOn();
    int result = 1;
    bool hooksNeeded = false;
    for (int i = 0; i < kRows; ++i) {
        for (const auto& d : g_rowOf) hooksNeeded = hooksNeeded || (d.second == i && g_on[i]);
        if ((enabled || (fixAll && kBestiaryKeys[i].fix) || i == row) && g_editsFiles[i] && g_on[i] != g_startOn[i]) result = -1;
    }
    if (hooksNeeded && ds2::LiveFeature::Apply("Bestiary", "(hooks)", "1") < 0) result = -1;
    ds2::log().Write("bestiary: [Bestiary] %s changed live%s", key, result < 0 ? " (the edited game files follow at the next start)" : "");
    return result;
}

namespace {

void InstallAll() {
    InstallSpawnHook();
    InstallOwnEntryFix();
    InstallOpeningEntries();
    static bool killHooks;
    if ((g_aliases.empty() && g_openingKeys.empty()) || killHooks) return;
    killHooks = true;
    for (const auto& a : g_aliases) {
        Alias* al = new Alias();
        std::string to = a.second;
        al->also = to.size() > 5 && to.compare(to.size() - 5, 5, "|also") == 0;
        if (al->also) to.erase(to.size() - 5);
        if (to.size() >= sizeof(FakeString::text)) {
            delete al;
            continue;
        }
        al->victim = a.first;
        al->target.length = static_cast<int>(to.size());
        al->target.reserved = 0;
        al->target.refs = 0x40000000;
        std::memcpy(al->target.text, to.c_str(), to.size() + 1);
        al->chars = al->target.text;
        g_active.push_back(al);
    }
    g_teamKill = HookExport("?SAddToTeamKillCount@QuestManager@@QAEXABV?$gpbstring@D@@K@Z", HookTeamKill, "bestiary kill alias (team kills)");
    g_kill = HookExport("?SAddToKillCount@QuestManager@@QAEXABV?$gpbstring@D@@K@Z", HookKill, "bestiary kill alias (machine kills)");
    if (g_teamKill || g_kill)
        ds2::log().Write("bestiary kill aliases: %u template(s)", static_cast<unsigned>(g_active.size()));
}

}  // namespace

}  // namespace bestiary
