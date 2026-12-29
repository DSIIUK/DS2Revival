// [Fixes] ClearLineToShoot: the characters of the player's party do not shoot or cast at an enemy behind a wall, they walk to where the line is clear (off by default).
//
// The game asks its monsters for a clear line before every shot, but not the player's party: a bow is never asked, a spell only for the companions (job_cast.skrit
// and job_attack_object_ranged.skrit in world/ai/jobs/common; the authors left the check out on purpose, because it can be in the way). So a character stands and
// shoots at a wall for as long as the player lets it, and where the shot is not stopped (a corner, a parapet) it hits an enemy that it cannot see. A design decision,
// not a fault: hence a setting, off by default.
//
// Ten times a second this code looks at what the party does. A character that shoots at an enemy, or casts a spell that needs a clear line, is within range and
// does not see it, gets the game's own order to walk to the nearest place with a clear line (AIQuery::FindClearLosSpotForAttack), or towards the enemy if there is none, and
// the order to attack again as soon as the line is clear. Any other order ends that at once. A companion told to hold its ground does not walk, it only stops.
// An attack that has just been ordered is looked at in the same frame: a player who clicks on the enemy again and again starts a new one with every click, and a fast
// weapon would let go of an arrow between two looks.
//
// The jobs run on the PC that runs the game: single player and the host. For a player who joined it does nothing. No game file is involved.
// Everything is reached through functions that both executables export under the same names (Steam v2.30 and Broken World 2.3).
#include "../common/plugin.h"
#include "../common/d3dhub.h"
#include <cstring>
#include <vector>

namespace {

using Go = void*;
using Goid = const void*;
using Single = void*(__cdecl*)();
using Obj0 = void*(__thiscall*)(const void*);
using Bool0 = bool(__thiscall*)(const void*);
using Int0 = int(__thiscall*)(const void*);

constexpr int kFront = 2, kClear = 5;                             // eQPlace
constexpr int kFlick = 5;                                         // eActionOrigin: the story moves the character
constexpr int kHold = 3;                                          // eMovementOrders
constexpr int kRanged = 3, kCast = 7;                             // eJobAbstractType: jat_attack_object_ranged, jat_cast
constexpr int kInGame = 29, kMpInGame = 42, kMpInGameJip = 43;    // eWorldState
constexpr DWORD kLook = 100;                                      // ms between two looks
constexpr DWORD kWalk = 6000;                                     // ms after which a way to a clear line is given up
constexpr DWORD kGiveUp = 3000;                                   // ms in which an enemy that cannot be reached is not shot at
constexpr int kTries = 4;                                         // ways tried for one enemy before that
constexpr float kStep = 1.f, kFar = 14.f, kTurn = 1.5707964f;     // metres and radians for the search for a place

struct Engine {
    Single server, world, app, goDb, query;
    Int0 worldState, lifeState, frontJat, movement;
    Obj0 screenHero, mind, magic, placement, position, parent, modifier;
    Goid(__thiscall* focus)(const void*);
    Goid(__thiscall* goid)(const void*);
    Goid(__thiscall* frontGoal)(const void*);
    Go(__thiscall* goOf)(Goid);
    void*(__thiscall* frontJob)(const void*, int);
    Int0 frontOrigin, jobId;
    const void*(__thiscall* children)(const void*);
    Bool0 paused, mine, needsLine;
    bool(__cdecl* serverLocal)();
    bool(__cdecl* conscious)(int);
    bool(__thiscall* enemy)(const void*, Go);
    bool(__thiscall* mayAttack)(const void*, Go, bool);
    bool(__thiscall* los)(const void*, Go);
    bool(__thiscall* inRange)(const void*, Go);
    bool(__thiscall* attack)(void*, Goid, int, int);
    bool(__thiscall* move)(void*, const void*, int, int);
    void(__thiscall* stop)(void*, int);
    bool(__thiscall* spot)(void*, Go, Go, float, float, float, void*);
    float(__thiscall* distance)(void*, const void*, const void*);
} g;

struct { void* slot; const char* name; } const kExports[] = {
    {&g.server, "?FUBI_GetClassSingleton@Server@@CAPAV1@XZ"},
    {&g.world, "?FUBI_GetClassSingleton@WorldState@@CAPAV1@XZ"},
    {&g.app, "?FUBI_GetClassSingleton@AppModule@@CAPAV1@XZ"},
    {&g.goDb, "?FUBI_GetClassSingleton@GoDb@@CAPAV1@XZ"},
    {&g.query, "?FUBI_GetClassSingleton@AIQuery@@CAPAV1@XZ"},
    {&g.worldState, "?GetCurrentState@WorldState@@QBE?AW4eWorldState@@XZ"},
    {&g.lifeState, "?GetLifeState@Go@@QBE?AW4eLifeState@@XZ"},
    {&g.frontJat, "?GetFrontActionJat@GoMind@@QBE?AW4eJobAbstractType@@XZ"},
    {&g.movement, "?GetMovementOrders@GoMind@@QBE?AW4eMovementOrders@@XZ"},
    {&g.screenHero, "?GetScreenHero@Server@@QAEPAVGo@@XZ"},
    {&g.mind, "?GetMind@Go@@QAEPAVGoMind@@XZ"},
    {&g.magic, "?GetMagic@Go@@QAEPAVGoMagic@@XZ"},
    {&g.placement, "?GetPlacement@Go@@QAEPAVGoPlacement@@XZ"},
    {&g.position, "?GetPosition@GoPlacement@@QBEABUSiegePos@@XZ"},
    {&g.parent, "?GetParent@Go@@QBEPAV1@XZ"},
    {&g.modifier, "?GetGoalModifier@Job@@QAEPBUGoid_@@XZ"},
    {&g.focus, "?GetFocusGo@GoDb@@QBEPBUGoid_@@XZ"},
    {&g.goid, "?GetGoid@Go@@QBEPBUGoid_@@XZ"},
    {&g.frontGoal, "?GetFrontActionGoalObject@GoMind@@QAEPBUGoid_@@XZ"},
    {&g.goOf, "?GetGo@Goid_@@ABEPAVGo@@XZ"},
    {&g.frontJob, "?GetFrontJob@GoMind@@QBEPAVJob@@W4eJobQ@@@Z"},
    {&g.frontOrigin, "?GetFrontActionOrigin@GoMind@@QAE?AW4eActionOrigin@@XZ"},
    {&g.jobId, "?GetId@Job@@QBEKXZ"},
    {&g.children, "?GetChildren@Go@@QBEABUGopColl@@XZ"},
    {&g.paused, "?IsUserPaused@AppModule@@QAE_NXZ"},
    {&g.mine, "?IsScreenPartyMember@Go@@QBE_NXZ"},
    {&g.needsLine, "?GetRequiresLineOfSight@GoMagic@@QBE_NXZ"},
    {&g.serverLocal, "?IsServerLocal@@YA_NXZ"},
    {&g.conscious, "?IsConscious@@YA_NW4eLifeState@@@Z"},
    {&g.enemy, "?IsEnemy@GoMind@@QBE_NPBVGo@@@Z"},
    {&g.mayAttack, "?MayAttackTarget@GoMind@@QBE_NPBVGo@@_N@Z"},
    {&g.los, "?IsLosClear@GoMind@@QBE_NPAVGo@@@Z"},
    {&g.inRange, "?IsInWeaponRange@GoMind@@QBE_NPAVGo@@@Z"},
    {&g.attack, "?RSAttack@GoMind@@QAE_NPBUGoid_@@W4eQPlace@@W4eActionOrigin@@@Z"},
    {&g.move, "?RSMove@GoMind@@QAE_NABUSiegePos@@W4eQPlace@@W4eActionOrigin@@@Z"},
    {&g.stop, "?RSStop@GoMind@@QAEXW4eActionOrigin@@@Z"},
    {&g.spot, "?FindClearLosSpotForAttack@AIQuery@@QAE_NPBVGo@@0MMMAAUSiegePos@@@Z"},
    {&g.distance, "?Get2DDistance@AIQuery@@QAEMABUSiegePos@@0@Z"},
};

struct Member {
    Goid who, target;                                             // target: the enemy this is about
    DWORD since, touched, notBefore;                              // since: start of the way; touched: last time the line was not clear; notBefore: given up until then (0 = not)
    int id, origin, tries, blocked;                               // id: the job of the way that was ordered; blocked: looks in a row without a clear line
    bool walking;
    float to[16];                                                 // where the way leads (SiegePos)
    float near_;                                                  // metres from there that count as arrived
    int seen;                                                     // the job after the last look: another one has just been ordered
};
std::vector<Member> g_members;
bool g_on = false;
DWORD g_last = 0;
LONG g_walks = 0, g_stops = 0;
const bool g_say = GetEnvironmentVariableA("DS2_CLEARLINE_LOG", nullptr, 0) != 0;   // tests: every decision in the log

int FrontId(void* mind) {
    void* const job = g.frontJob(mind, 1);                        // JQ_ACTION
    return job ? g.jobId(job) : 0;
}

void GiveUp(Member& m, void* mind, DWORD now) {
    g.stop(mind, m.origin);
    m.walking = false;
    m.tries = 0;
    m.notBefore = now + kGiveUp;
    ++g_stops;
}

void Walk(Member& m, Go who, void* mind, Go target, DWORD now) {
    float place[16] = {};                                         // SiegePos: x, y, z and the piece of ground, 40 bytes in all (rep movsd of 10 at 0x858d5c)
    const bool found = g.spot(g.query(), who, target, kStep, kFar, kTurn, place) && m.tries < kTries / 2;
    std::memcpy(m.to, found ? place : g.position(g.placement(target)), 40);
    m.near_ = found ? 1.5f : 3.f;                                 // (nobody can stand where the enemy stands)
    const bool ordered = ++m.tries <= kTries && g.move(mind, m.to, kClear, m.origin);
    if (g_say) ds2::log().Write("clear line: way %d for %p: %s, %s", m.tries, m.who, found ? "to a place with a clear line" : "towards the enemy", ordered ? "walks" : "given up");
    if (!ordered) return GiveUp(m, mind, now);
    m.id = FrontId(mind);
    m.walking = true;
    m.since = now;
    ++g_walks;
}

void Look(Member& m, Go who, void* mind, bool focus, bool fresh, DWORD now) {
    const int jat = g.frontJat(mind);
    if (m.walking) {
        Go const target = g.goOf(m.target);
        const bool there = FrontId(mind) != m.id;
        const bool other = there && (jat == kRanged || jat == kCast ? g.frontGoal(mind) != m.target : jat != 0 && g.frontOrigin(mind) == 1);   // somebody ordered something else
        if (!target || !g.conscious(g.lifeState(target)) || !g.mayAttack(mind, target, true) || other) { m = {m.who}; return; }
        const bool again = there && (jat == kRanged || jat == kCast);     // the same enemy once more: the player clicks on it again and again
        if (again || (there && g.distance(g.query(), m.to, g.position(g.placement(who))) > m.near_)) {   // or stopped on the way: by the player, or there is no way
            if (g_say) ds2::log().Write("clear line: %p %s", m.who, again ? "got the same enemy again" : "was stopped on its way");
            m = {m.who, m.target, 0, now, (again ? g.frontOrigin(mind) : m.origin) == 1 ? 0 : now + kGiveUp};
            if (!again) return;
        } else if (g.los(mind, target) && g.inRange(mind, target)) {
            m.walking = false;
            m.blocked = 0;
            const bool taken = g.attack(mind, m.target, kClear, m.origin);
            if (g_say) ds2::log().Write("clear line: %p sees the enemy after %lu ms, attack order %s", m.who, now - m.since, taken ? "taken" : "refused");
            return;
        } else {
            if (there || now - m.since > kWalk) Walk(m, who, mind, target, now);
            return;
        }
    }
    if (jat != kRanged && jat != kCast) { m.blocked = 0; return; }
    const Goid goal = g.frontGoal(mind);
    Go const target = goal ? g.goOf(goal) : nullptr;
    const int origin = g.frontOrigin(mind);
    if (!target || target == who || origin == kFlick || !g.conscious(g.lifeState(target)) || !g.enemy(mind, target)) return;
    if (jat == kCast) {                                           // (a spell that falls from the sky needs no line)
        void* const job = g.frontJob(mind, 1);
        Go const spell = job ? g.goOf(g.modifier(job)) : nullptr;
        void* const magic = spell ? g.magic(spell) : nullptr;
        if (!magic || !g.needsLine(magic)) return;
    }
    if (goal != m.target || now - m.touched > 5000) m = {m.who, goal, 0, now};
    if (!g.inRange(mind, target) || g.los(mind, target)) { m.blocked = 0; return; }   // (out of range: the character is on its way already)
    m.touched = now;
    m.origin = origin;
    if (++m.blocked < 2 && !m.tries && !fresh) return;            // (somebody who runs past a pillar is no reason to walk)
    if ((m.notBefore && static_cast<LONG>(now - m.notBefore) < 0) || (!focus && g.movement(mind) == kHold)) { g.stop(mind, origin); ++g_stops; return; }
    Walk(m, who, mind, target, now);
}

void Think(DWORD now, bool all) {                                 // all: everybody; else only those who have just got something else to do
    void* const world = g.world();
    const int state = world ? g.worldState(world) : 0;
    if ((state != kInGame && state != kMpInGame && state != kMpInGameJip) || !g.serverLocal()) { g_members.clear(); return; }
    void* const app = g.app();
    if (app && g.paused(app)) return;
    void* const server = g.server();
    void* const db = g.goDb();
    Go const hero = server ? g.screenHero(server) : nullptr;
    Go const party = hero ? g.parent(hero) : nullptr;
    if (!party || !db) return;
    Go* const* const list = static_cast<Go* const*>(g.children(party));      // GopColl: first, last
    if (!list || !list[0] || list[1] < list[0] || list[1] - list[0] > 64) return;
    const std::vector<Go> members(list[0], list[1]);                         // (a copy: an order can change the party's list)
    const Goid focus = g.focus(db);
    for (Go const who : members) {
        void* const mind = who && g.mine(who) && g.conscious(g.lifeState(who)) ? g.mind(who) : nullptr;
        if (!mind) continue;
        const Goid id = g.goid(who);
        Member* m = nullptr;
        for (Member& k : g_members) if (k.who == id) m = &k;
        if (!m) {
            if (g_members.size() > 32) g_members.clear();
            g_members.push_back({id});
            m = &g_members.back();
        }
        const bool fresh = FrontId(mind) != m->seen;
        if (!all && !fresh) continue;
        Look(*m, who, mind, id == focus, fresh, now);
        m->seen = FrontId(mind);
    }
}

void OnFrame(IDirect3DDevice9*) {
    if (!g_on) return;
    const DWORD now = GetTickCount();
    const bool all = now - g_last >= kLook;
    if (all) g_last = now;
    Think(now, all);
}

// Everything is found, or nothing is done (the log names what is missing). The frame callback stays registered from the first use on.
bool Ready() {
    static int ready = -1;
    if (ready >= 0) return ready == 1;
    ready = 0;
    const HMODULE exe = GetModuleHandleA(nullptr);
    for (const auto& e : kExports) {
        FARPROC const f = GetProcAddress(exe, e.name);
        if (!f) { ds2::log().Write("ClearLineToShoot: not possible here, %s is missing", e.name); return false; }
        std::memcpy(e.slot, &f, sizeof(f));
    }
    const ds2::d3dhub::Api* const hub = ds2::d3dhub::Connect("DS2Fixes");
    ds2::d3dhub::Callbacks cb;
    cb.name = "DS2Fixes clear line";
    cb.priority = ds2::d3dhub::kPrioHud;
    cb.Frame = OnFrame;
    if (!hub || !(hub->Register(&cb) & ds2::d3dhub::kHavePresent)) { ds2::log().Write("ClearLineToShoot: not possible here, no frame hook"); return false; }
    ready = 1;
    return true;
}

}  // namespace

void InstallClearLine(const ds2::Ini& ini) {
    if (!ini.Bool("Fixes", "ClearLineToShoot", false) || !Ready()) return;
    g_on = true;
    ds2::log().Write("ClearLineToShoot 1");
}

int ApplyClearLine(const char* key, const char* value) {   // 0 = not this setting
    if (_stricmp(key, "ClearLineToShoot")) return 0;
    const bool on = std::atoi(value) != 0;
    if (on && !Ready()) return -1;
    g_on = on;
    g_members.clear();
    ds2::log().Write("ClearLineToShoot %d (so far %ld walks to a clear line, %ld attacks stopped)", on ? 1 : 0, g_walks, g_stops);
    return 1;
}
