// DS2Fixes: Kalrathia rebellion, "two Morden stay green" (R11, docs/roadmap/bug-fixes.md).
//
// Players report (rarely, and a reload clears it) that after the lord's talk starts the rebellion (a3_p_town_rebellion / clear_morden)
// two of the counted Morden in Kalrathia (a3_01_01_town) stay neutral (green) and invincible, so the kill counter
// a3_p_town_rebellion:morden_kill_count never reaches 29 and the quest cannot be finished. It was not reproduced in the unmodified
// game (R11).
//
// How the game turns the Morden hostile (all measured in game, Steam v2.3):
//  - The lord's talk flick fires trigger 0x208004AF, which sends we_req_activate to the encounter objects (cmd_run_flick, e.g. 0x2080045F)
//    and straight to changer 0x208004F8. An encounter object runs its flick (act3_town_active_*.flick, "activate bad_guy_changer") and the
//    flick activates the pair's changer: a cmd_change_property object (0x208004F9 ...) that sets alignment evil, invincible off, may attack and
//    may be attacked on for its two Morden (cmd_change_property.skrit, ChangeProperties$), and remembers "activated" in its scid bits (3).
//    A message to an object that is not loaded is held and delivered when it loads, so a pair flips when the party comes near its nodes.
//  - The kill count comes from a component of the Morden's template ([act3_town_rebellion_counter] _launch_event = we_killed, e.g.
//    morden_viir_melee.gas:853) that makes the engine launch the flick act3_town_rebellion_counter (IncrementQuestCounter).
//  - The death of a Morden that is far from the hero is handled late: the kill by hero damage leaves it dead but with may-attack still on
//    and the counter unchanged, and the count (and the may-attack off) arrive when the hero comes near its node (measured: kills far away raised
//    the counter by 0 until the hero was teleported near, then by 2 to 3 at once; sending we_killed to such a corpse counts it at once, which
//    would count it twice later). So a counter that stands still after kills is not a lost kill. Nothing here sets alignment or other fields:
//    a stuck Morden is switched by asking the game's own changer, which is the game's path and leaves nothing to count by hand.
//
// Safeguard (host only; nothing happens while the task is not active or when everything is as designed):
//  - Once the counter is 23 or more (at most 6 Morden left; before that the encounters that the party has not approached are left to the
//    game), a placed counted Morden (templates ending _town_act3, scids from the map data) that is loaded, alive, still neutral and within
//    40 units of the hero for 20 s in a row is "stuck": its changer (table kPlaced / kChanger) gets we_req_deactivate (only when its scid
//    bits say it was activated) and then we_req_activate, the same message the game's flick sends, addressed by scid so that it is also
//    held for a changer that is not loaded. At most 3 pulses per Morden, 20 s apart. The neutral Morden that are not counted
//    (morden_a3_town_guard_special, the two hidden escorts, morden_lord_extra) have other templates and are not in the table.
//  - A counter already above 29 (old saves: the counter flick completes only at exactly 29), or - for 15 s in a row - no counted Morden alive
//    while the counter is below 29, completes the task the way the counter flick does: the counter is set to 28 and the game's own counter
//    flick is launched, so it counts the 29th, completes clear_morden, activates report_to_tehruth, runs the cleanup trigger and starts
//    Tehruth's emitter. "Alive" counts every Morden that is loaded and alive plus every placed one that is not loaded and whose scid is not
//    retired. Known limit: the placed Morden 0x2080044C, 0x2080044D, 0x20800452 and 0x20800453 stand in nodes that are often unloaded, and
//    while they are not retired this no-alive test never fires (it waits for them); the pulse and the counter-above-29 test do not depend on it.
//
// [Fixes] FixRebellionMorden = 1 (default) | 0 = off.
#include "../common/plugin.h"
#include <cstring>

namespace {

// The same signature as the LevelUpRevive hook: Victory::Update, called every frame by the world update (both games).
constexpr char kVictoryUpdate[] = "55 8B EC 83 EC 4C 57 8B F9 80 7F 04 00 0F 85 ?? ?? ?? ?? E8 ?? ?? ?? ?? 84 C0 0F 85 ?? ?? ?? ?? 8A 4F 06 84 C9";
// The same, when LevelUpRevive (installed first) already replaced the first nine bytes by a jump and four nops.
constexpr char kVictoryUpdateDetoured[] = "E9 ?? ?? ?? ?? 90 90 90 90 80 7F 04 00 0F 85 ?? ?? ?? ?? E8 ?? ?? ?? ?? 84 C0 0F 85 ?? ?? ?? ?? 8A 4F 06 84 C9";
constexpr BYTE kVictoryUpdatePrologue[] = {0x55, 0x8B, 0xEC, 0x83, 0xEC, 0x4C, 0x57, 0x8B, 0xF9};

constexpr char kTask[] = "clear_morden";
constexpr char kCounter[] = "a3_p_town_rebellion:morden_kill_count";
constexpr char kCounterFlick[] = "act3_town_rebellion_counter";
constexpr int kTarget = 29;                 // the counter flick completes at this count
constexpr int kStateActive = 2;             // eQuestState (0 none, 2 active, 4 complete: tools/rq.py)
constexpr int kAlignNeutral = 1;            // eActorAlignment (0 good, 1 neutral, 2 evil)
constexpr DWORD kTickMs = 1000, kGraceMs = 8000, kNoneAliveMs = 15000, kRetryMs = 6000;
constexpr int kMaxAttempts = 3;
constexpr int kPulseFromCounter = kTarget - 6;     // before that the game's own encounters decide
constexpr float kNearHero = 40.0f;                 // a stuck Morden is one the party stands next to ...
constexpr DWORD kStuckMs = 20000, kPulseRetryMs = 20000;   // ... and that stays neutral this long
constexpr int kMaxPulses = 3;

// The 23 placed counted Morden of a3_01_01_town (objects/actor.gas, template ..._town_act3) and the cmd_change_property object that switches each
// (objects/command.gas; 0 = none that this fix uses: 0x2080044A is switched by 0x208008E3, whose states were not checked).
struct Placed { DWORD scid, changer; };
constexpr Placed kPlaced[] = {
    {0x20800410, 0x208004DA}, {0x20800411, 0x208004DA}, {0x20800418, 0x208004DA}, {0x20800425, 0x208004DA}, {0x20800442, 0x208004DA},
    {0x20800445, 0x208004DA}, {0x20800446, 0x208004F8}, {0x20800447, 0x208004FA}, {0x20800448, 0x208004F9}, {0x20800449, 0x208004F9},
    {0x2080044A, 0},          {0x2080044B, 0x208004F8}, {0x2080044C, 0x20800500}, {0x2080044D, 0x20800500}, {0x2080044E, 0x208004FF},
    {0x2080044F, 0x208004FF}, {0x20800450, 0x208004FD}, {0x20800451, 0x208004FD}, {0x20800452, 0x208004FE}, {0x20800453, 0x208004FE},
    {0x20800456, 0x208004FC}, {0x20800457, 0x208004FC}, {0x20800458, 0x208004FA}};
constexpr int kPlacedCount = sizeof(kPlaced) / sizeof(kPlaced[0]);

template <class T>
T ExeExport(const char* name) { return reinterpret_cast<T>(GetProcAddress(GetModuleHandleA(nullptr), name)); }

using VictoryUpdate_t = void(__fastcall*)(void* victory);
using Singleton_t = void*(__cdecl*)();
using ThisPtr_t = void*(__thiscall*)(void*);
using ThisInt_t = int(__thiscall*)(void*);
using ThisInt1Str_t = int(__thiscall*)(void*, const char*);
using GetGoScid_t = void*(__thiscall*)(void*);
using IsRetired_t = bool(__thiscall*)(void*, const void*);
using ScidBits_t = DWORD(__thiscall*)(void*, const void*);
using SetInt_t = void*(__thiscall*)(void*, const char*, int);
using OccupantsInSphere_t = bool(__thiscall*)(void*, const void*, float, void*);
using Distance_t = float(__thiscall*)(void*, const void*, const void*);
using CollGet_t = void*(__thiscall*)(const void*, int);
using Launch_t = void(__cdecl*)(const char*, const void*, const void*);
using SendToScid_t = void(__cdecl*)(int, const void*, const void*);
using EventFromString_t = int(__cdecl*)(const char*);

VictoryUpdate_t g_orig;
bool(__cdecl* g_serverLocal)();
bool(__cdecl* g_isAlive)(int);
Singleton_t g_questMgr, g_journal, g_server, g_goDb, g_aiQuery;
ThisInt1Str_t g_worldTask, g_localTask, g_journalGet;
SetInt_t g_journalSet;
ThisPtr_t g_screenHero, g_placement, g_position, g_getActor, g_goid, g_tempColl2;
ThisPtr_t g_templateName;   // returns const char*
ThisInt_t g_lifeState, g_alignment, g_collSize;
GetGoScid_t g_goOfScid;
IsRetired_t g_scidRetired;
ScidBits_t g_scidBits;
OccupantsInSphere_t g_occupants;
Distance_t g_distance;
CollGet_t g_collGet;
Launch_t g_launch;
SendToScid_t g_sendToScid;
int g_evActivate = -1, g_evDeactivate = -1;
EventFromString_t g_fromString;   // the event table exists only once the engine runs: looked up at the first pulse

struct State {
    DWORD lastTick = 0, activeSince = 0, noneAliveSince = 0, lastAttempt = 0, lastDiag = 0;
    int attempts = 0;
    DWORD neutralSince[kPlacedCount] = {};   // 0 = not (known to be) neutral, loaded and near the hero
    int pulses[kPlacedCount] = {};
    long pulsed = 0;
};
State g;

bool EndsWith(const char* s, const char* suffix) {
    size_t n = std::strlen(s), m = std::strlen(suffix);
    return n >= m && std::memcmp(s + n - m, suffix, m) == 0;
}

bool IsCountedMorden(const char* tpl) { return tpl && (EndsWith(tpl, "_town_act3") || EndsWith(tpl, "_town_act3_gen")); }

// What one scan found.
struct Scan {
    int loadedAlive = 0;     // loaded, alive, counted
    int unloadedAlive = 0;   // placed, not loaded, scid not retired
    bool neutral = false;    // the Go last visited is alive and neutral
};

// Look at one loaded Go; true when it is a counted Morden (alive or not).
bool Visit(void* go, Scan& scan) {
    scan.neutral = false;
    if (!go) return false;
    const char* tpl = reinterpret_cast<const char*>(g_templateName(go));
    if (!IsCountedMorden(tpl)) return false;
    if (!g_isAlive(g_lifeState(go))) return true;
    ++scan.loadedAlive;
    void* actor = g_getActor(go);
    scan.neutral = actor && g_alignment(actor) == kAlignNeutral;
    return true;
}

// The engine fills the pages of its lazily loaded resource views (a reserved range, committed on first access) from its own exception
// handler further up the stack, so an access violation in such a range must pass (same rule as the Storage Vault code's filter).
int g_lastBad;   // address of the last access violation we swallowed
int Filter(EXCEPTION_POINTERS* e) {
    const EXCEPTION_RECORD* r = e->ExceptionRecord;
    if (r->ExceptionCode == EXCEPTION_ACCESS_VIOLATION && r->NumberParameters >= 2) {
        MEMORY_BASIC_INFORMATION mbi = {};
        if (VirtualQuery(reinterpret_cast<const void*>(r->ExceptionInformation[1]), &mbi, sizeof(mbi)) &&
            (mbi.State == MEM_RESERVE || (mbi.State == MEM_COMMIT && (mbi.Protect & PAGE_NOACCESS))))
            return EXCEPTION_CONTINUE_SEARCH;
        g_lastBad = static_cast<int>(r->ExceptionInformation[1]);
    }
    return EXCEPTION_EXECUTE_HANDLER;
}

// One object, guarded on its own: a Go that is being torn down must not hide the others.
int g_badObjects;
bool VisitGuarded(void* go, Scan& scan) {
    __try {
        return Visit(go, scan);
    } __except (Filter(GetExceptionInformation())) {
        ++g_badObjects;
        scan.neutral = false;
        return false;
    }
}

// Is this placed Morden neutral, loaded and near the hero at this scan? (Updates its timer.) Guarded like the visits.
void NoteNeutral(int i, void* go, void* hero, bool neutral, bool gate, DWORD now) {
    __try {
        bool isNear = false;
        if (neutral && gate && kPlaced[i].changer) {
            void* pl = g_placement(go);
            void* hpl = g_placement(hero);
            void* pos = pl ? g_position(pl) : nullptr;
            void* hpos = hpl ? g_position(hpl) : nullptr;
            isNear = pos && hpos && g_distance(g_aiQuery(), pos, hpos) <= kNearHero;
        }
        if (!isNear) g.neutralSince[i] = 0;
        else if (!g.neutralSince[i]) g.neutralSince[i] = now;
    } __except (Filter(GetExceptionInformation())) {
        g.neutralSince[i] = 0;
        ++g_badObjects;
    }
}

// The scan reads engine memory of objects that can vanish between calls: guard it (no C++ objects with destructors in here).
int g_stage;
unsigned g_excCode;
bool ScanAll(void* hero, bool gate, DWORD now, Scan* out) {
    __try {
        g_stage = 0;
        void* seen[160];
        int nseen = 0;
        auto remember = [&](void* go) {
            for (int i = 0; i < nseen; ++i)
                if (seen[i] == go) return false;
            if (nseen < 160) seen[nseen++] = go;
            return true;
        };
        // 1. the placed ones by scid: loaded or not
        void* db = g_goDb();
        g_stage = 1;
        for (int i = 0; i < kPlacedCount; ++i) {
            void* scid = reinterpret_cast<void*>(static_cast<uintptr_t>(kPlaced[i].scid));
            void* go = g_goOfScid(scid);
            g_stage = 2;
            if (go) {
                if (remember(go)) {
                    VisitGuarded(go, *out);
                    NoteNeutral(i, go, hero, out->neutral, gate, now);
                }
            } else {
                g.neutralSince[i] = 0;
                if (db && !g_scidRetired(db, scid)) ++out->unloadedAlive;
            }
        }
        // 2. everything standing near the hero: the generated ones (and any placed one that the scids missed)
        g_stage = 3;
        void* q = g_aiQuery();
        void* coll = q ? g_tempColl2(q) : nullptr;
        void* pl = hero ? g_placement(hero) : nullptr;
        void* pos = pl ? g_position(pl) : nullptr;
        g_stage = 4;
        if (coll && pos && g_occupants(q, pos, 300.0f, coll)) {
            g_stage = 5;
            int n = g_collSize(coll);
            for (int i = 0; i < n && i < 512; ++i) {
                void* go = g_collGet(coll, i);
                if (go && remember(go)) VisitGuarded(go, *out);
            }
        }
        return true;
    } __except (g_excCode = GetExceptionCode(), Filter(GetExceptionInformation())) {
        return false;
    }
}

bool TaskActive() {
    void* qm = g_questMgr();
    if (!qm) return false;
    return g_worldTask(qm, kTask) == kStateActive || g_localTask(qm, kTask) == kStateActive;
}

// The counter flick counts the 29th Morden itself: put the counter at 28 and run it once.
void CompleteLikeTheFlick(void* hero, int counter, const char* why) {
    DWORD now = GetTickCount();
    if (g.attempts >= kMaxAttempts || (g.lastAttempt && now - g.lastAttempt < kRetryMs)) return;
    void* journal = g_journal();
    const void* heroGoid = g_goid(hero);
    if (!journal || !heroGoid) return;
    ++g.attempts;
    g.lastAttempt = now;
    g_journalSet(journal, kCounter, kTarget - 1);
    int now28 = g_journalGet(journal, kCounter);
    ds2::log().Write("FixRebellionMorden: %s (counter was %d): counter set to %d (reads %d), launching %s (attempt %d)", why, counter, kTarget - 1,
                     now28, kCounterFlick, g.attempts);
    g_launch(kCounterFlick, heroGoid, heroGoid);
}

// Pulse the changers of the Morden that have been neutral next to the hero for long enough.
void PulseStuck(void* hero, DWORD now) {
    const void* heroGoid = g_goid(hero);
    void* db = g_goDb();
    if (!heroGoid || !db) return;
    if (g_evActivate < 0) { g_evActivate = g_fromString("we_req_activate"); g_evDeactivate = g_fromString("we_req_deactivate"); }
    for (int i = 0; i < kPlacedCount; ++i) {
        if (!g.neutralSince[i] || now - g.neutralSince[i] < kStuckMs || g.pulses[i] >= kMaxPulses) continue;
        const DWORD changer = kPlaced[i].changer;
        const void* scid = reinterpret_cast<const void*>(static_cast<uintptr_t>(changer));
        DWORD bits = g_scidBits(db, scid);
        if (bits & 2) g_sendToScid(g_evDeactivate, heroGoid, scid);   // it believes it already switched: start from "off"
        g_sendToScid(g_evActivate, heroGoid, scid);
        ++g.pulsed;
        ds2::log().Write("FixRebellionMorden: Morden %08lX was alive, loaded and neutral next to the hero for %lu s: changer %08lX (bits %lX) %s (#%ld, try %d)",
                         static_cast<unsigned long>(kPlaced[i].scid), (now - g.neutralSince[i]) / 1000, static_cast<unsigned long>(changer),
                         static_cast<unsigned long>(bits), (bits & 2) ? "deactivated and activated again" : "activated", g.pulsed, g.pulses[i] + 1);
        for (int j = 0; j < kPlacedCount; ++j)
            if (kPlaced[j].changer == changer) { g.neutralSince[j] = now - kStuckMs + kPulseRetryMs; ++g.pulses[j]; }
    }
}

void Tick() {
    DWORD now = GetTickCount();
    if (now - g.lastTick < kTickMs) return;
    g.lastTick = now;
    if (!g_serverLocal()) return;   // clients never act: the host owns the world state
    if (!TaskActive()) {
        g.activeSince = g.noneAliveSince = g.lastAttempt = 0;
        g.attempts = 0;
        std::memset(g.neutralSince, 0, sizeof(g.neutralSince));
        std::memset(g.pulses, 0, sizeof(g.pulses));
        return;
    }
    if (!g.activeSince) g.activeSince = now;
    if (now - g.activeSince < kGraceMs) return;   // let the rebellion's own changers run first
    void* server = g_server();
    void* hero = server ? g_screenHero(server) : nullptr;
    if (!hero) return;

    void* journal = g_journal();
    int counter = journal ? g_journalGet(journal, kCounter) : 0;
    Scan scan;
    if (!ScanAll(hero, counter >= kPulseFromCounter, now, &scan)) {
        if (now - g.lastDiag >= 10000) { g.lastDiag = now; ds2::log().Write("FixRebellionMorden: the scan hit an unreadable object (stage %d, code %08X, %d bad objects), skipped", g_stage, g_excCode, g_badObjects); }
        return;
    }
    if (now - g.lastDiag >= 10000) {
        g.lastDiag = now;
        ds2::log().Detail("FixRebellionMorden: task active %lu s, counter %d, %d alive loaded, %d placed not loaded and not retired, %d unreadable objects (last fault address %08X)", (now - g.activeSince) / 1000,
                          counter, scan.loadedAlive, scan.unloadedAlive, g_badObjects, g_lastBad);
    }

    PulseStuck(hero, now);
    if (counter > kTarget) {
        CompleteLikeTheFlick(hero, counter, "counter already above 29");
        return;
    }
    if (counter < kTarget && scan.loadedAlive == 0 && scan.unloadedAlive == 0) {
        if (!g.noneAliveSince) g.noneAliveSince = now;
        if (now - g.noneAliveSince >= kNoneAliveMs) CompleteLikeTheFlick(hero, counter, "no counted Morden is alive");
    } else {
        g.noneAliveSince = 0;
    }
}

void __fastcall HookVictoryUpdate(void* victory) {
    Tick();
    g_orig(victory);
}

}  // namespace

void InstallRebellionMorden(const ds2::Ini& ini) {
    if (!ini.Bool("Fixes", "FixRebellionMorden", true)) return;
    DWORD update = ds2::FindUnique(kVictoryUpdate);
    if (!update) update = ds2::FindUnique(kVictoryUpdateDetoured);
    if (!update) {
        ds2::log().Write("SKIP FixRebellionMorden: Victory::Update not found (different exe build?)");
        return;
    }
    g_serverLocal = ExeExport<bool(__cdecl*)()>("?IsServerLocal@@YA_NXZ");
    g_isAlive = ExeExport<bool(__cdecl*)(int)>("?IsAlive@@YA_NW4eLifeState@@@Z");
    g_questMgr = ExeExport<Singleton_t>("?FUBI_GetClassSingleton@QuestManager@@CAPAV1@XZ");
    g_journal = ExeExport<Singleton_t>("?FUBI_GetClassSingleton@WorldJournal@@CAPAV1@XZ");
    g_server = ExeExport<Singleton_t>("?FUBI_GetClassSingleton@Server@@CAPAV1@XZ");
    g_goDb = ExeExport<Singleton_t>("?FUBI_GetClassSingleton@GoDb@@CAPAV1@XZ");
    g_aiQuery = ExeExport<Singleton_t>("?FUBI_GetClassSingleton@AIQuery@@CAPAV1@XZ");
    g_worldTask = ExeExport<ThisInt1Str_t>("?GetWorldTaskState@QuestManager@@QBE?AW4eQuestState@@PBD@Z");
    g_localTask = ExeExport<ThisInt1Str_t>("?GetLocalTaskState@QuestManager@@QBE?AW4eQuestState@@PBD@Z");
    g_journalGet = ExeExport<ThisInt1Str_t>("?GetInt@WorldJournal@@QBEHPBD@Z");
    g_journalSet = ExeExport<SetInt_t>("?RSSetInt@WorldJournal@@QAEPAUCookie__@FuBi@@PBDH@Z");
    g_screenHero = ExeExport<ThisPtr_t>("?GetScreenHero@Server@@QAEPAVGo@@XZ");
    g_placement = ExeExport<ThisPtr_t>("?GetPlacement@Go@@QAEPAVGoPlacement@@XZ");
    g_position = ExeExport<ThisPtr_t>("?GetPosition@GoPlacement@@QBEABUSiegePos@@XZ");
    g_getActor = ExeExport<ThisPtr_t>("?GetActor@Go@@QAEPAVGoActor@@XZ");
    g_goid = ExeExport<ThisPtr_t>("?GetGoid@Go@@QBEPBUGoid_@@XZ");
    g_templateName = ExeExport<ThisPtr_t>("?GetTemplateName@Go@@QBEPBDXZ");
    g_tempColl2 = ExeExport<ThisPtr_t>("?GetTempGopColl2@AIQuery@@QAEAAUGopColl@@XZ");
    g_lifeState = ExeExport<ThisInt_t>("?GetLifeState@Go@@QBE?AW4eLifeState@@XZ");
    g_alignment = ExeExport<ThisInt_t>("?GetAlignment@GoActor@@QBE?AW4eActorAlignment@@XZ");
    g_collSize = ExeExport<ThisInt_t>("?Size@GopColl@@ABEHXZ");
    g_collGet = ExeExport<CollGet_t>("?Get@GopColl@@ABEPAVGo@@H@Z");
    g_goOfScid = ExeExport<GetGoScid_t>("?GetGo@Scid_@@ABEPAVGo@@XZ");
    g_scidRetired = ExeExport<IsRetired_t>("?IsScidRetired@GoDb@@QBE_NPBUScid_@@@Z");
    g_scidBits = ExeExport<ScidBits_t>("?GetScidBits@GoDb@@QBEKPBUScid_@@@Z");
    g_occupants = ExeExport<OccupantsInSphere_t>("?GetOccupantsInSphere@AIQuery@@QAE_NABUSiegePos@@MAAUGopColl@@@Z");
    g_distance = ExeExport<Distance_t>("?GetDistance@AIQuery@@QAEMABUSiegePos@@0@Z");
    g_launch = ExeExport<Launch_t>("?RSCreateAndLaunchSequence@Flick@@YAXPBDPBUGoid_@@1@Z");
    g_sendToScid = ExeExport<SendToScid_t>("?SSendWorldMessage@@YAXW4eWorldEvent@@PBUGoid_@@PBUScid_@@@Z");
    g_fromString = ExeExport<EventFromString_t>("?FromString@@YA?AW4eWorldEvent@@PBD@Z");
    if (!g_serverLocal || !g_isAlive || !g_questMgr || !g_journal || !g_server || !g_goDb || !g_aiQuery || !g_worldTask || !g_localTask ||
        !g_journalGet || !g_journalSet || !g_screenHero || !g_placement || !g_position || !g_getActor || !g_goid || !g_templateName ||
        !g_tempColl2 || !g_lifeState || !g_alignment || !g_collSize || !g_collGet || !g_goOfScid || !g_scidRetired || !g_scidBits ||
        !g_occupants || !g_distance || !g_launch || !g_sendToScid || !g_fromString) {
        ds2::log().Write("SKIP FixRebellionMorden: an engine export is missing");
        return;
    }
    // Installed after LevelUpRevive, which detours the same function: chain behind its jump if it is there.
    g_orig = static_cast<VictoryUpdate_t>(ds2::DetourOrChain(update, kVictoryUpdatePrologue, sizeof(kVictoryUpdatePrologue),
                                                              reinterpret_cast<void*>(HookVictoryUpdate), "FixRebellionMorden (Victory::Update)"));
    if (g_orig) ds2::log().Detail("FixRebellionMorden: Victory::Update %08lX", update);
}

// Switched on again while the game runs: the timers and counts of before the pause would fire at once.
void ResetRebellionMorden() { g = {}; }
