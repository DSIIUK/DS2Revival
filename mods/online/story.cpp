// See story.h.
//
// The game keeps two quest books. The hero's own is in the party file and is what the quest log shows. The world's is in the .ds2world file beside it, and is what everything
// in the world asks: conversations, gates, triggers, the list of teleporters (QuestManager::GetTeleportLocationState, 0x8692b6). In single player both are written together. A character
// that comes from the GameSpy Vault has no .ds2world file: the hero has finished half the campaign, and the world still takes them for a prisoner and offers no teleporter.
//
// Here the world's book gets the hero's entries, once per world (kMark is saved with it, so a world from before this is caught up at the next visit). Only upwards, as the game does
// (QuestManager::SetTaskState, 0x86bd54). What a finished step has changed in the map is not in any book: gates are open, people have moved. The scenes that do it are in the game's
// flicks; kChanges repeats their messages, each when its object is loaded for the first time.
//
// Left out on purpose: notes and counters of a main quest that is still open. They describe things in the old world ("crystal 2 is used", "three statues are down"), and in the new one
// the crystal is unused and the statue stands, so the step can be done again from the start. Most scenes ask for no step at all and simply play again.
#include "story.h"
#include "engine.h"
#include "ghost.h"
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <string>
#include <vector>

namespace story {
namespace {

constexpr char kMark[] = "mmo:caught_up", kOpen[] = "mmo:open:";       // the second with a scid (%08x): this change still has to be made
enum : int { kActive = 2, kViewed = 3, kDone = 4 };                    // eQuestState; the world's book never says "viewed"

enum Message : BYTE { Activate, Deactivate, Trigger, Delete, Effect };
constexpr const char* kMessages[] = {"we_req_activate", "we_req_deactivate", "we_trigger_activate", "we_req_delete", "we_user_effect_start"};

// An object of the map, what the game sends it and how often (a locked door: unlock, open), the entry it goes by and the state that needs; not when `unless` is done.
struct Change { DWORD scid; Message message; BYTE times; const char* key; int state; const char* unless; };
constexpr Change kChanges[] = {                                         // the map ds2_world
    // Act 1: Eirulan
    {0x00100A13, Activate, 2, "ts:get_amber", kActive, nullptr}, {0x00100A14, Activate, 2, "ts:get_amber", kActive, nullptr},              // the cells
    {0x00100C33, Activate, 1, "ts:get_amber", kActive, nullptr}, {0x00100E9E, Activate, 1, "ts:get_amber", kActive, nullptr},
    {0x001005F6, Activate, 2, "qs:a1_p_warden_task", kDone, nullptr},                                                                      // north gate
    {0x00100DF0, Activate, 1, "qs:a1_p_warden_task", kDone, nullptr},                                                                      // Kirani is back
    {0x00101058, Activate, 1, "ts:speak_with_taar", kActive, nullptr}, {0x00100B5D, Activate, 1, "ts:speak_with_taar", kActive, nullptr},  // levers of the bridges
    {0x00100D79, Activate, 1, "ts:speak_with_taar", kActive, nullptr}, {0x00100B5B, Activate, 1, "ts:speak_with_taar", kActive, nullptr},
    {0x00100B72, Activate, 1, "ts:speak_with_taar", kActive, nullptr}, {0x00100D37, Activate, 1, "ts:speak_with_taar", kActive, nullptr},
    {0x00100B74, Activate, 1, "ts:speak_with_taar", kActive, nullptr}, {0x00101011, Activate, 1, "ts:speak_with_taar", kActive, nullptr},
    {0x00100767, Activate, 1, "ts:speak_with_taar", kDone, nullptr},                                                                       // Taar's friend goes home
    {0x001005F7, Activate, 2, "ts:find_colony", kDone, nullptr},                                                                           // front gate; before that its guard opens it
    // Act 1: the way to Petra
    {0x195004FD, Activate, 1, "qs:a1_p_colony", kDone, nullptr},                                                                           // the fallen logs
    {0x08A003DB, Activate, 2, "ts:find_the_survivors", kActive, nullptr},                                                                  // Vix's gate
    {0x065002B4, Activate, 2, "qs:a1_p_shard", kDone, nullptr},                                                                            // the desert outpost
    {0x07B000EF, Activate, 2, "ts:place_runes", kDone, nullptr},
    {0x02500190, Activate, 1, "ts:exit_cave", kDone, nullptr},                                                                             // the druids' barrier
    {0x1060006F, Activate, 2, "ts:place_artifact", kDone, nullptr}, {0x10600071, Activate, 2, "ts:place_artifact", kDone, nullptr}, {0x10600073, Activate, 2, "ts:place_artifact", kDone, nullptr},
    // Act 2: Aman'lu, the bridge Finala works on, the isles
    {0x02701214, Activate, 2, "qs:a2_p_hometown", kDone, nullptr}, {0x02701215, Activate, 2, "qs:a2_p_hometown", kDone, nullptr},          // north gate
    {0x02700425, Activate, 1, "qs:a2_p_mason", kDone, "ts:activate_mechanism"},                                                            // she begins
    {0x02700128, Activate, 1, "ts:activate_mechanism", kDone, nullptr}, {0x027001C2, Activate, 1, "ts:activate_mechanism", kDone, nullptr},  // it is repaired
    {0x02701192, Trigger, 1, "ts:activate_mechanism", kDone, nullptr}, {0x0270031C, Delete, 1, "ts:activate_mechanism", kDone, nullptr}, {0x02700319, Delete, 1, "ts:activate_mechanism", kDone, nullptr},
    {0x120002E2, Activate, 1, "ts:get_beam_crystals", kDone, "ts:activate_mechanism"},
    {0x027011BD, Activate, 2, "qs:a2_p_sacred_isles", kDone, nullptr},                                                                     // south gate
    // Act 2: the cult, the tombs, the castle
    {0x05100325, Activate, 2, "ts:find_the_cult", kDone, nullptr},
    {0x03500156, Activate, 2, "ts:get_object", kDone, nullptr}, {0x035001AE, Activate, 2, "qs:a2_p_cult", kDone, nullptr},
    {0x20500720, Activate, 2, "ts:find_items", kDone, nullptr}, {0x2050045F, Trigger, 1, "ts:find_items", kDone, nullptr},
    {0x167005D7, Activate, 1, "qs:a2_p_princess", kDone, nullptr},
    {0x107004DA, Activate, 2, "qs:a2_p_castle", kDone, nullptr},
    {0x20F000E6, Activate, 2, "ts:go_to_act3", kActive, nullptr},
    // Act 3: Kalrathia
    {0x208000D6, Activate, 2, "qs:a3_p_restore_water", kActive, nullptr}, {0x208000C9, Activate, 2, "qs:a3_p_restore_water", kActive, nullptr},
    {0x208000DC, Activate, 2, "qs:a3_p_morden_chief", kActive, nullptr}, {0x208000DB, Activate, 2, "qs:a3_p_morden_chief", kActive, nullptr},
    {0xFE40011C, Activate, 1, "ts:restore_town_water", kDone, nullptr}, {0xFE4001EC, Activate, 1, "ts:restore_town_water", kDone, nullptr}, {0x208009E1, Activate, 1, "ts:restore_town_water", kDone, nullptr},
    {0x2080040E, Delete, 1, "ts:restore_town_water", kDone, nullptr}, {0xF64001FF, Deactivate, 1, "ts:restore_town_water", kDone, nullptr}, {0x20800C25, Activate, 1, "ts:restore_town_water", kDone, nullptr},
    {0x208004AF, Trigger, 1, "qs:a3_p_town_rebellion", kActive, "ts:clear_morden"}, {0x208004AF, Activate, 1, "qs:a3_p_town_rebellion", kActive, "ts:clear_morden"},
    {0x20800BB7, Activate, 1, "qs:a3_p_town_rebellion", kActive, "ts:clear_morden"},
    {0x208004C2, Trigger, 1, "ts:report_to_tehruth", kDone, nullptr}, {0x06800865, Effect, 1, "ts:report_to_tehruth", kDone, nullptr},     // the teleporter in the ruins
    {0x20800BBF, Activate, 1, "ts:destroy_dark_mages", kDone, nullptr},
    {0x20800603, Activate, 1, "ts:speak_to_advisor", kDone, "ts:kill_advisor"},
    // Act 3: beyond the town
    {0x07000143, Activate, 2, "ts:enter_morden_city", kDone, nullptr}, {0x07000142, Activate, 1, "ts:enter_morden_city", kDone, nullptr},
    {0x07000C06, Activate, 1, "ts:talk_morden_chief", kDone, "ts:kill_morden_chief"},
    {0x20D0041D, Activate, 1, "qs:a3_p_mines", kDone, nullptr},
    {0x172005D7, Activate, 2, "ts:speak_ancestor_trial", kDone, nullptr},
    {0xF630013D, Activate, 1, "ts:speak_to_agallans", kDone, nullptr},
    {0xFE10011C, Activate, 1, "qs:a3_p_zaramoth_ascent", kDone, nullptr},
    // Side quests
    {0x08900166, Activate, 1, "qs:a1_s_blacksmith", kActive, nullptr},
    {0x0470095D, Activate, 1, "ts:spring_sartan", kDone, nullptr},
    {0xFD800394, Activate, 1, "ts:follow_ghost", kDone, nullptr},
    {0x10100269, Activate, 1, "qs:pm_finala_quest", kActive, nullptr},
    {0x1110023C, Activate, 2, "ts:cult1", kDone, nullptr}, {0x03400402, Activate, 2, "ts:cult2", kDone, nullptr},
    {0xFE60011B, Activate, 2, "ts:find_spy", kDone, nullptr},
    {0x20100170, Activate, 2, "qs:pm_vix_quest", kActive, nullptr},
};
// The map ds2x_world, of Broken World's own campaign. The two maps give more than 5,000 numbers twice, so a change belongs to one of them. The cage of Drianjul stays closed: she is not in it.
constexpr Change kChangesX[] = {
    {0x5010007F, Activate, 2, "ts:magetutor_opendoor", kDone, nullptr}, {0x3030006A, Activate, 2, "ts:roguemage3_opendoor", kDone, nullptr},    // the bound doors
    {0x30600045, Activate, 1, "ts:surgeon2_opendoor", kDone, nullptr},
    {0x3070009F, Activate, 2, "ts:surgeon2_speak", kDone, nullptr}, {0x1050002A, Activate, 2, "ts:dryadcity_findleader", kDone, nullptr},
    {0x300000B9, Activate, 2, "qs:x2_p7_dryadcity", kDone, nullptr}, {0x300000BA, Activate, 2, "qs:x2_p7_dryadcity", kDone, nullptr},          // the back gates of the dwarves' town
    {0x5050005B, Activate, 1, "ts:dwarves_drawbridge", kDone, nullptr},
    {0x20800061, Activate, 2, "ts:vaikesh1_findbody", kDone, nullptr}, {0x2090007C, Activate, 2, "ts:vaikesh2_usekey", kDone, nullptr},
};

// Notes about things that are as new in the new world, although their quest is finished or a side quest.
constexpr const char* kAsNew[] = {"a3_p_agallan_trial:", "a3_p_zaramoth_valdis:", "a2_s_servant_haunt:servant_haunt_clue", "a3_s_uber_set:segment_", "a3_s_uber_set:p2_", "a3_s_uber_set:p3_",
                                  "a2_s_arena:arena_second_door"};
// The trial in the waterworks is a machine, and a part of it that counts as done does not move any more (act3_waterworks_part2, _part3): whoever has to walk through needs it.
constexpr char kTrial[] = "ts:trial_part_";
// The castle's commander goes from place to place with the steps of this quest. He is where he began: from the talk with him on, it begins again, unless the way on to the third act is known.
constexpr const char* kCastle[] = {"ts:kill_bad_guys", "ts:goto_commander_2", "ts:kill_the_dragon", "ts:goto_commander_3", "ts:get_shield_piece", "ts:kill_the_dragon_again", "ts:escape_castle", "ts:go_to_act3"};

using Entries = std::map<std::string, std::string>;
struct Node { Node *left, *parent, *right; const char *key, *value; BYTE colour, end; };      // of the game's map from text to text
struct Map { void* alloc; Node* end; DWORD count; };
struct Book { Map* entries; const char* section; };                                           // JournalBase, include/game/local_journal.h: the entries of this difficulty

struct Engine {
    Book *(__cdecl* hero)(), *(__cdecl* world)();
    void(__thiscall* text)(Book*, const char* key, const void* value, bool everyDifficulty);
    bool(__thiscall* erase)(Book*, const char* key);
    void *(__cdecl* objects)();
    const void*(__thiscall* find)(void*, DWORD scid);
    bool(__thiscall* retired)(void*, DWORD scid);
    void*(__thiscall* go)(const void* goid);
    const void*(__thiscall* goid)(void* go);
    int(__cdecl* event)(const char*);
    void(__cdecl* send)(int event, const void* from, DWORD scid);
    void *(__cdecl* map)();
    const char* const*(__thiscall* mapName)(void*);
    bool ok;
    template <class T> void Get(T& f, const char* name) {
        f = eng::Export<T>(name);
        if (!f) { ok = false; ds2::log().Write("mmo: story: export missing: %s", name); }
    }
    Engine() : ok(true) {
        Get(hero, "?FUBI_GetClassSingleton@LocalJournal@@SAPAV1@XZ");
        Get(world, "?FUBI_GetClassSingleton@WorldJournal@@CAPAV1@XZ");
        Get(text, "?SetString@LocalJournal@@QAEXPBDABV?$gpbstring@D@@_N@Z");                  // JournalBase's: the same for both books
        Get(erase, "?RemoveEntry@WorldJournal@@QAE_NPBD@Z");
        Get(objects, "?FUBI_GetClassSingleton@GoDb@@CAPAV1@XZ");
        Get(find, "?FindGoidByScid@GoDb@@QBEPBUGoid_@@PBUScid_@@@Z");
        Get(retired, "?IsScidRetired@GoDb@@QBE_NPBUScid_@@@Z");
        Get(go, "?GetGo@Goid_@@ABEPAVGo@@XZ");
        Get(goid, "?GetGoid@Go@@QBEPBUGoid_@@XZ");
        Get(event, "?FromString@@YA?AW4eWorldEvent@@PBD@Z");
        Get(map, "?FUBI_GetClassSingleton@WorldMap@@CAPAV1@XZ");
        Get(mapName, "?GetMapName@WorldMap@@QBEABV?$gpbstring@D@@XZ");
        Get(send, "?SSendWorldMessage@@YAXW4eWorldEvent@@PBUGoid_@@PBUScid_@@@Z");
    }
};
const Engine& E() { static const Engine e; return e; }

std::string Lower(std::string s) { for (char& c : s) if (c >= 'A' && c <= 'Z') c += 32; return s; }     // the game's keys are the same in any case
bool Starts(const std::string& s, const char* with) { return !s.compare(0, std::strlen(with), with); }
void Read(const Node* n, const Node* end, Entries& out, int depth) {
    if (!n || n == end || n->end || depth > 64) return;
    Read(n->left, end, out, depth + 1);
    if (n->key && n->value) out[Lower(n->key)] = n->value;
    Read(n->right, end, out, depth + 1);
}
Entries All(const Book* b) {
    Entries r;
    if (b && b->entries && b->entries->end) Read(b->entries->end->parent, b->entries->end, r, 0);
    return r;
}
int State(const Entries& e, const std::string& key) { const auto i = e.find(key); return i == e.end() ? 0 : std::atoi(i->second.c_str()); }

bool AsNew(const std::string& key) {
    for (const char* k : kAsNew) if (Starts(key, k)) return true;
    return false;
}
// What the world's book should say for an entry of the hero's; empty: nothing.
std::string For(const std::string& key, const std::string& value, const Entries& hero, bool castleAgain) {
    if (Starts(key, "qs:") || Starts(key, "ts:") || Starts(key, "as:") || Starts(key, "ls:") || Starts(key, "tls:")) {
        if (castleAgain) for (const char* k : kCastle) if (key == k) return std::string();
        const bool again = Starts(key, kTrial) || (castleAgain && key == "ts:goto_commander");
        const int state = std::atoi(value.c_str());
        return state < 1 || state > kDone ? std::string() : std::to_string(state == kViewed || (again && state > kActive) ? static_cast<int>(kActive) : state);
    }
    if (Starts(key, "pm:") || key == "a1_p_quest_for_cure:prisoner_mark_active") return value;    // the mark on the neck: the one note of an open main quest that is about the hero
    const size_t colon = key.find(':');
    if (colon == std::string::npos || key.find(":q_localtaskoffset") != std::string::npos || AsNew(key)) return std::string();
    const std::string quest = key.substr(0, colon);
    const int state = State(hero, "qs:" + quest);
    return state == kDone || (state && quest.find("_p_") == std::string::npos) ? value : std::string();
}

std::vector<Change> g_open;                                            // still to be made in this world
std::vector<int> g_sent;

void CatchUp() {
    g_open.clear(), g_sent.clear();
    Book *const hero = E().ok ? E().hero() : nullptr, *const world = hero ? E().world() : nullptr;
    if (!world) return;
    // The engine asks for the start position in the menus, too, where the hero's book is that of whoever was looked at last. The chosen character's is there once the world loads.
    const int ws = eng::WorldState();
    if (ws != eng::kWsLoadMap && ws != eng::kWsLoadingMap && ws != eng::kWsLoadingSave) return;
    if (hero->section && *hero->section) eng::At<void(__thiscall*)(Book*, const char*)>(0x83261f)(world, hero->section);  // a fresh world gets the difficulty only later
    const Entries mine = All(hero), before = All(world);
    void* const map = E().map();
    const char* const* const name = map ? E().mapName(map) : nullptr;
    const std::string where = name && *name ? Lower(*name) : std::string();
    const Change* const first = where == "ds2_world" ? kChanges : where == "ds2x_world" ? kChangesX : nullptr;
    const std::vector<Change> changes(first, first == kChanges ? std::end(kChanges) : first ? std::end(kChangesX) : nullptr);
    ds2::log().Write("mmo: story: asked in the state %d on '%s': the hero's book has %u entries, the world's %u", ws, where.c_str(), static_cast<unsigned>(mine.size()), static_cast<unsigned>(before.size()));
    if (mine.empty()) return;                                                                 // not there yet, or a new hero, whose world needs nothing
    char key[32];
    if (before.count(kMark)) {
        for (const Change& c : changes) { std::snprintf(key, sizeof(key), "%s%08lx", kOpen, c.scid); if (before.count(key)) g_open.push_back(c), g_sent.push_back(0); }
        ds2::log().Write("mmo: story: this world (%s) knows the character: %u entries, %u changes to come", hero->section, static_cast<unsigned>(before.size()), static_cast<unsigned>(g_open.size()));
        return;
    }
    const auto set = [&](const std::string& k, const std::string& v) { eng::Str s(v.c_str()); E().text(world, k.c_str(), s.p(), false); };
    const int castle = State(mine, "qs:a2_p_castle_part2");
    const bool castleAgain = castle && castle < kDone && State(mine, "ts:goto_commander") == kDone && State(mine, "tls:a3_01_01_town") < kActive;
    unsigned raised = 0;
    for (const auto& i : mine) {
        const std::string v = For(i.first, i.second, mine, castleAgain);
        if (v.empty()) continue;
        const bool state = i.first.find(':') < 4 && !Starts(i.first, "pm:");                     // qs, ts, as, ls, tls
        if (state ? std::atoi(v.c_str()) <= State(before, i.first) : before.count(i.first) != 0) continue;
        set(i.first, v), ++raised;
    }
    const Entries after = All(world);
    for (const Change& c : changes) {
        if (State(before, c.key) >= c.state || State(after, c.key) < c.state || (c.unless && State(after, c.unless) == kDone)) continue;
        std::snprintf(key, sizeof(key), "%s%08lx", kOpen, c.scid);
        set(key, "1"), g_open.push_back(c), g_sent.push_back(0);
    }
    set(kMark, "1");
    ds2::log().Write("mmo: story: this world (%s) did not know what the character has done: %u of its %u entries taken over, %u changes to come%s", hero->section, raised,
                     static_cast<unsigned>(mine.size()), static_cast<unsigned>(g_open.size()), castleAgain ? ", the castle again from the commander on" : "");
}

void Make() {
    void* const hero = E().ok ? ghosts::Hero() : nullptr;
    void* const objects = hero ? E().objects() : nullptr;
    Book* const world = objects ? E().world() : nullptr;
    if (!world) return;
    for (size_t i = 0; i < g_open.size();) {
        const Change c = g_open[i];
        const bool gone = E().retired(objects, c.scid);
        if (!gone && !E().go(E().find(objects, c.scid))) { ++i; continue; }                      // not loaded: nobody would hear the message
        if (!gone) E().send(E().event(kMessages[c.message]), E().goid(hero), c.scid);
        if (!gone && ++g_sent[i] < c.times) { ++i; continue; }                                   // the next one in half a second
        ds2::log().Write("mmo: story: %08lX, as after %s", c.scid, c.key);
        g_open.erase(g_open.begin() + i), g_sent.erase(g_sent.begin() + i);
        bool more = false;                                                                       // a second message to the same object
        for (const Change& o : g_open) more |= o.scid == c.scid;
        char key[32];
        std::snprintf(key, sizeof(key), "%s%08lx", kOpen, c.scid);
        if (!more) E().erase(world, key);
    }
}

}  // namespace

void Enter() { eng::Guarded(CatchUp, "story"); }
void Tick() {
    static LONGLONG last;
    if (g_open.empty() || (last && eng::SecondsSince(last) < 0.5)) return;                       // the regions load long before anybody sees what stands in them
    last = eng::Ticks();
    eng::Guarded(Make, "story");
}

}  // namespace story
