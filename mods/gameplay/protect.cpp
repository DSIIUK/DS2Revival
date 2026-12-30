// [Fixes] ProtectHealthBelow, ProtectHealer: companions come to help a party member who is in trouble (off by default).
//
// In the game nobody does. In Rampage a companion fights the enemy it is angriest at, in Defend whoever attacks it, and one that is in a fight looks at
// nothing else (world/ai/jobs/common: brain_party.skrit, job_guard.skrit); the healer behind them dies meanwhile. With these settings a companion leaves
// its own fight and attacks the enemies that go for
//   - a party member whose health has fallen below ProtectHealthBelow percent (the character the player controls included), or
//   - with ProtectHealer somebody who heals and does not fight hand to hand, at any health.
// The one with the least health comes first, every attacker gets at most two helpers, and nobody runs further than kFar. An order of the player always
// stands, and Mirror and Wait are orders, too: there nothing happens. Somebody who is in trouble itself, or who has a healing spell in the hand, does not
// go anywhere.
//
// It is the game's own attack order, the one its AI gives (GoMind::RSAttack, origin "reflex"), so when the attacker is dead the companion's own AI goes on.
// The RS... calls are requests to the PC that runs the game: each player's setting is about the player's own party, for a host and for a player who joined,
// and nobody else needs the plugin. Who goes for whom (GoMind::GetEngagedMeEnemies) and the jobs of the party are known only on the host. A joiner's PC sees
// whom an enemy is turned to while it strikes or casts (GoFollower::GetCurrentOrientTarget, part of the movement that every PC gets), and it remembers the
// player's last order to each companion. The host does that, too: when the player orders the enemy that a companion attacks
// already, the game keeps the running job, and that says nothing about the player.
#include "../common/plugin.h"
#include "../common/d3dhub.h"
#include <algorithm>
#include <cstring>
#include <vector>

int LastAutocastPlace();                                          // autocast.cpp

namespace {

using Go = void*;
using Goid = const void*;
using Single = void*(__cdecl*)();
using Obj0 = void*(__thiscall*)(const void*);
using Bool0 = bool(__thiscall*)(const void*);
using Float0 = float(__thiscall*)(const void*);
using Int0 = int(__thiscall*)(const void*);

constexpr int kFront = 2, kReflex = 2;                            // eQPlace QP_FRONT; eActionOrigin AO_REFLEX
constexpr int kUser = 1, kCommand = 4, kFlick = 5;                // eActionOrigin: orders of the player and of the story
constexpr int kActionQ = 1;                                       // eJobQ JQ_ACTION
constexpr int kRampage = 1, kDefend = 2;                          // eStandingOrders
constexpr int kInGame = 29, kMpInGame = 42, kMpInGameJip = 43;    // eWorldState
constexpr int kFirstSpell = 2, kFirstAutomatic = 5;               // eInventoryLocation IL_SPELL_1; places of the book: 1 to 4 are chosen with a key
constexpr float kFar = 20.f;                                      // metres from a helper to the attacker
constexpr size_t kHelpers = 2;                                    // for one attacker
constexpr DWORD kTick = 300;                                      // ms between two looks at the party
constexpr DWORD kAgain = 1500;                                    // ms between two orders for the same helper
constexpr DWORD kStay = 4000;                                     // ms that a helper stays with an attacker who has turned on it, while somebody is on each of the others
constexpr DWORD kGiveUp = 6000;                                   // ms: an attacker that a helper does not get to is left alone by it
constexpr DWORD kStruck = 2500;                                   // ms, on a joiner's PC: an enemy that walks is turned to nobody, so whom it struck at last counts that long
constexpr DWORD kPlayer = 30000, kIdle = 2000;                    // ms, on a joiner's PC: an order of the player that is no attack stands that long, or until the companion has stood still that long

struct Engine {
    Single server, world, app, goDb, query, dialogue;
    Int0 worldState, lifeState, chore, partyOrders, frontOrigin;
    Obj0 screenHero, mind, aspect, party, inventory, magic, parent, tempColl, aspectPtr, selected, follower;
    Goid(__thiscall* focus)(const void*);
    Goid(__thiscall* goid)(const void*);
    Goid(__thiscall* goal)(const void*);
    Goid(__thiscall* engaged)(const void*);
    Goid(__thiscall* turnedTo)(const void*);
    Go(__thiscall* item)(const void*, int);
    Go(__thiscall* go)(Goid);
    const void*(__thiscall* children)(const void*);
    Bool0 paused, mayInterrupt, allowed, talking, armed, visible, mine, isSpell, isMelee, autocast, heals;
    Float0 lifeRatio;
    bool(__cdecl* serverLocal)();
    bool(__cdecl* conscious)(int);
    const char*(__cdecl* choreName)(int);
    void(__thiscall* clear)(void*);
    bool(__thiscall* attackers)(const void*, void*);
    bool(__thiscall* around)(const void*, float, void*);
    bool(__thiscall* enemy)(const void*, Go);
    bool(__thiscall* mayAttack)(const void*, Go, bool);
    bool(__thiscall* level)(void*, Go);
    float(__thiscall* distance)(const void*, Go, Go);
    bool(__thiscall* attack)(void*, Goid, int, int);
} g;

struct { void* slot; const char* name; } const kExports[] = {
    {&g.server, "?FUBI_GetClassSingleton@Server@@CAPAV1@XZ"},
    {&g.world, "?FUBI_GetClassSingleton@WorldState@@CAPAV1@XZ"},
    {&g.app, "?FUBI_GetClassSingleton@AppModule@@CAPAV1@XZ"},
    {&g.goDb, "?FUBI_GetClassSingleton@GoDb@@CAPAV1@XZ"},
    {&g.query, "?FUBI_GetClassSingleton@AIQuery@@CAPAV1@XZ"},
    {&g.dialogue, "?FUBI_GetClassSingleton@UIDialogueHandler@@CAPAV1@XZ"},
    {&g.worldState, "?GetCurrentState@WorldState@@QBE?AW4eWorldState@@XZ"},
    {&g.lifeState, "?GetLifeState@Go@@QBE?AW4eLifeState@@XZ"},
    {&g.chore, "?GetCurrentChore@Aspect@nema@@QBE?AW4eAnimChore@@XZ"},
    {&g.partyOrders, "?GetStandingOrders@GoParty@@QBE?AW4eStandingOrders@@XZ"},
    {&g.frontOrigin, "?GetFrontActionOrigin@GoMind@@QAE?AW4eActionOrigin@@XZ"},
    {&g.screenHero, "?GetScreenHero@Server@@QAEPAVGo@@XZ"},
    {&g.mind, "?GetMind@Go@@QAEPAVGoMind@@XZ"},
    {&g.aspect, "?GetAspect@Go@@QAEPAVGoAspect@@XZ"},
    {&g.party, "?GetParty@Go@@QAEPAVGoParty@@XZ"},
    {&g.inventory, "?GetInventory@Go@@QAEPAVGoInventory@@XZ"},
    {&g.magic, "?GetMagic@Go@@QAEPAVGoMagic@@XZ"},
    {&g.parent, "?GetParent@Go@@QBEPAV1@XZ"},
    {&g.tempColl, "?GetTempGopCollC@GoParty@@QAEAAUGopColl@@XZ"},
    {&g.aspectPtr, "?GetAspectPtr@GoAspect@@QBEPAVAspect@nema@@XZ"},
    {&g.selected, "?GetSelectedItem@GoInventory@@QBEPAVGo@@XZ"},
    {&g.follower, "?GetFollower@Go@@QAEPAVGoFollower@@XZ"},
    {&g.focus, "?GetFocusGo@GoDb@@QBEPBUGoid_@@XZ"},
    {&g.goid, "?GetGoid@Go@@QBEPBUGoid_@@XZ"},
    {&g.goal, "?GetFrontActionGoalObject@GoMind@@QAEPBUGoid_@@XZ"},
    {&g.engaged, "?GetLastEngagedObject@GoMind@@QBEPBUGoid_@@XZ"},
    {&g.turnedTo, "?GetCurrentOrientTarget@GoFollower@@QBEPBUGoid_@@XZ"},
    {&g.go, "?GetGo@Goid_@@ABEPAVGo@@XZ"},
    {&g.item, "?GetItem@GoInventory@@QBEPAVGo@@W4eInventoryLocation@@@Z"},
    {&g.children, "?GetChildren@Go@@QBEABUGopColl@@XZ"},
    {&g.paused, "?IsUserPaused@AppModule@@QAE_NXZ"},
    {&g.mayInterrupt, "?MayAIInterrupt@GoMind@@QBE_NXZ"},
    {&g.allowed, "?GetMayAttack@GoMind@@QBE_NXZ"},
    {&g.talking, "?IsConversationActive@UIDialogueHandler@@QAE_NXZ"},
    {&g.armed, "?HasSelectedOffensiveWeaponOrSpell@GoInventory@@QBE_NXZ"},
    {&g.visible, "?GetIsVisible@GoAspect@@QBE_NXZ"},
    {&g.mine, "?IsScreenPartyMember@Go@@QBE_NXZ"},
    {&g.isSpell, "?IsSpell@Go@@QBE_NXZ"},
    {&g.isMelee, "?IsMeleeWeapon@Go@@QBE_NXZ"},
    {&g.autocast, "?GetCanAutocast@GoMagic@@QBE_NXZ"},
    {&g.heals, "?IsLifeGiving@GoMagic@@QAE_NXZ"},
    {&g.lifeRatio, "?GetLifeRatio@GoAspect@@QBEMXZ"},
    {&g.serverLocal, "?IsServerLocal@@YA_NXZ"},
    {&g.conscious, "?IsConscious@@YA_NW4eLifeState@@@Z"},
    {&g.choreName, "?ToString@@YAPBDW4eAnimChore@@@Z"},
    {&g.clear, "?Clear@GopColl@@AAEXXZ"},
    {&g.attackers, "?GetEngagedMeEnemies@GoMind@@QBE_NAAUGopColl@@@Z"},
    {&g.around, "?GetOccupantsInSphere@GoMind@@QBE_NMAAUGopColl@@@Z"},
    {&g.enemy, "?IsEnemy@GoMind@@QBE_NPBVGo@@@Z"},
    {&g.mayAttack, "?MayAttackTarget@GoMind@@QBE_NPBVGo@@_N@Z"},
    {&g.level, "?IsLevelMetToCast@GoMagic@@QAE_NPAVGo@@@Z"},
    {&g.distance, "?Get2DDistance@AIQuery@@QAEMPBVGo@@0@Z"},
    {&g.attack, "?RSAttack@GoMind@@QAE_NPBUGoid_@@W4eQPlace@@W4eActionOrigin@@@Z"},
};

int g_below = 0;                                                  // percent; 0 = off
bool g_healer = false;
DWORD g_lastTick = 0;
LONG g_orders = 0;
const bool g_say = GetEnvironmentVariableA("DS2_AUTOCAST_LOG", nullptr, 0) != 0;   // tests: every order in the log

struct Helper { Goid who, target; DWORD ordered, first; Goid lost; DWORD until; };   // first: the first order for this target; lost: not to be reached, until then
std::vector<Helper> g_helpers;
struct Order { const void* mind; DWORD at, idle; Goid target; bool there; };   // the player's last order to a companion, its goal, and (joiner) since when that one stands still, and whether it fought with the goal
std::vector<Order> g_player;
struct Strike { Goid enemy, target; DWORD at; };                  // (joiner) whom an enemy struck at last
std::vector<Strike> g_strikes;

struct Member { Go go; Goid id; void* mind; float life; bool heals, focus; std::vector<Go> attackers; };

std::vector<Go> Contents(const void* coll) {
    Go* const first = coll ? static_cast<Go* const*>(coll)[0] : nullptr;
    Go* const last = coll ? static_cast<Go* const*>(coll)[1] : nullptr;
    if (!first || last < first || last - first > 1024) return {};
    return std::vector<Go>(first, last);
}

bool Heals(Go who) {                                              // with the spell in the hand or one that casts by itself; a fighter with a healing spell is a fighter
    void* const inventory = g.inventory(who);
    if (!inventory) return false;
    Go const hand = g.selected(inventory);
    if (hand && g.isMelee(hand)) return false;
    void* const chosen = hand && g.isSpell(hand) ? g.magic(hand) : nullptr;
    if (chosen && g.heals(chosen)) return true;
    for (int k = kFirstAutomatic; k <= LastAutocastPlace(); ++k) {
        Go const item = g.item(inventory, kFirstSpell + k - 1);
        void* const magic = item && g.isSpell(item) ? g.magic(item) : nullptr;
        if (magic && g.autocast(magic) && g.heals(magic) && g.level(magic, who)) return true;
    }
    return false;
}

// Milliseconds since a moment. The stamps are made odd (0 means none), so one can lie a millisecond ahead of `now`: that is 0, not 49 days.
DWORD Since(DWORD now, DWORD then) {
    const LONG d = static_cast<LONG>(now - then);
    return d > 0 ? static_cast<DWORD>(d) : 0;
}

// ---- what the player ordered ----
using DoJob_t = void(__thiscall*)(void* mind, const void* request);
DoJob_t g_doJob = nullptr;

void __fastcall HookDoJob(void* mind, void*, const void* request) {   // GoMind::RSDoJob: every order passes here on the PC that gives it
    const int* const r = static_cast<const int*>(request);            // JobReq: the queue at +4, the origin at +0xC, the goal at +0x1C
    if (r[1] == kActionQ && r[3] != kReflex) {
        const bool player = r[3] == kUser || (r[3] == kCommand && !g.serverLocal());   // (on the host the story gives orders to everybody, and there the job itself says so)
        const auto at = std::find_if(g_player.begin(), g_player.end(), [&](const Order& o) { return o.mind == mind; });
        if (at != g_player.end()) { at->at = player ? GetTickCount() | 1 : 0; at->idle = 0; at->target = reinterpret_cast<Goid>(r[7]); at->there = false; }
        else if (player) {
            if (g_player.size() >= 64) g_player.erase(g_player.begin());
            g_player.push_back({mind, GetTickCount() | 1, 0, reinterpret_cast<Goid>(r[7]), false});
        }
    }
    g_doJob(mind, request);
}

bool WatchOrders() {
    ds2::live::InstallNow([] {
        static const BYTE kHead[] = {0x55, 0x8B, 0xEC, 0x83, 0xEC, 0x20};   // push ebp; mov ebp,esp; sub esp,20h
        const DWORD at = reinterpret_cast<DWORD>(GetProcAddress(GetModuleHandleA(nullptr), "?RSDoJob@GoMind@@QAEXABUJobReq@@@Z"));
        if (at) g_doJob = reinterpret_cast<DoJob_t>(ds2::DetourOrChain(at, kHead, sizeof(kHead), HookDoJob, "orders of the player"));
    });
    return g_doJob != nullptr;
}

bool OrderedByPlayer(Go who, void* mind, DWORD now) {
    const auto at = std::find_if(g_player.begin(), g_player.end(), [&](const Order& o) { return o.mind == mind; });
    if (g.serverLocal()) {
        const int origin = g.frontOrigin(mind);
        if (origin == kUser || origin == kCommand || origin == kFlick) return true;
        if (at == g_player.end() || !at->at || !at->target) return false;
        if (at->target != g.goal(mind)) at->at = 0;               // (done, or it does something else by now)
        return at->at != 0;
    }
    if (at == g_player.end() || !at->at) return false;
    Go const foe = at->target ? g.go(at->target) : nullptr;
    if (foe && g.conscious(g.lifeState(foe)) && at->target == g.engaged(mind)) return at->there = true;
    if (at->there) { at->at = 0; return false; }                  // (it has fought with that one, and does no longer)
    void* const body = g.aspectPtr(g.aspect(who));
    const char* const chore = body ? g.choreName(g.chore(body)) : nullptr;
    const bool still = chore && (!_stricmp(chore, "chore_default") || !_stricmp(chore, "chore_fidget"));
    if (!still) at->idle = 0;
    else if (!at->idle) at->idle = now | 1;
    if (Since(now, at->at) > kPlayer || (at->idle && Since(now, at->idle) > kIdle)) at->at = 0;
    return at->at != 0;
}

bool StrikesAt(Go enemy, Goid who, DWORD now) {                   // (joiner)
    void* const follower = g.follower(enemy);
    const Goid id = g.goid(enemy);
    const auto at = std::find_if(g_strikes.begin(), g_strikes.end(), [&](const Strike& s) { return s.enemy == id; });
    const Goid target = follower ? g.turnedTo(follower) : nullptr;
    if (target == who) {
        if (at != g_strikes.end()) *at = {id, who, now};
        else {
            if (g_strikes.size() >= 64) g_strikes.clear();
            g_strikes.push_back({id, who, now});
        }
        return true;
    }
    return !target && at != g_strikes.end() && at->target == who && now - at->at < kStruck;   // (turned to somebody else: it strikes at that one now)
}

Goid TargetOf(void* mind) { return g.serverLocal() ? g.goal(mind) : g.engaged(mind); }

Helper& Of(Goid who) {
    for (Helper& h : g_helpers) if (h.who == who) return h;
    if (g_helpers.size() > 32) g_helpers.clear();
    g_helpers.push_back({who});
    return g_helpers.back();
}

void Protect(void* group, void* coll, Goid focus, DWORD now) {
    std::vector<Member> party;
    for (Go const who : Contents(g.children(group))) {            // (a copy: an order can change the party's list)
        void* const mind = who && g.mine(who) && g.conscious(g.lifeState(who)) ? g.mind(who) : nullptr;
        void* const body = mind ? g.aspect(who) : nullptr;
        if (!body) continue;
        Member m = {who, g.goid(who), mind, g.lifeRatio(body) * 100.f, g_healer && Heals(who), g.goid(who) == focus, {}};
        g.clear(coll);
        const bool host = g.serverLocal();
        if (host) g.attackers(mind, coll);
        else g.around(mind, kFar, coll);
        for (Go const e : Contents(coll)) {
            void* const its = e ? g.aspect(e) : nullptr;
            if (!its || !g.visible(its) || !g.conscious(g.lifeState(e)) || g.distance(g.query(), who, e) > kFar) continue;
            if (host || (g.enemy(mind, e) && StrikesAt(e, m.id, now))) m.attackers.push_back(e);
        }
        party.push_back(std::move(m));
    }
    g.clear(coll);
    std::vector<const Member*> trouble;
    for (const Member& m : party) if (!m.attackers.empty() && (m.life < g_below || m.heals)) trouble.push_back(&m);
    if (trouble.empty()) return;
    std::sort(trouble.begin(), trouble.end(), [](const Member* a, const Member* b) { return a->life < b->life; });

    // Who can help, and who does already.
    struct Hand { const Member* m; bool stays; Goid at; };        // stays: leaves only for an attacker nobody is on. It is the second one at `at`, or at one it was sent to, who has let go of the friend by now
    std::vector<Hand> free;
    std::vector<Goid> taken;                                      // one entry for each helper of an attacker
    const auto of = [&](Goid target) { return static_cast<size_t>(std::count(taken.begin(), taken.end(), target)); };
    for (const Member& m : party) {
        if (m.focus || m.heals || (!m.attackers.empty() && m.life < g_below)) continue;
        void* const inventory = g.inventory(m.go);
        if (!g.allowed(m.mind) || (inventory && !g.armed(inventory)) || OrderedByPlayer(m.go, m.mind, now)) continue;
        const Goid target = TargetOf(m.mind);
        const bool helps = std::any_of(trouble.begin(), trouble.end(), [&](const Member* w) {
            return std::any_of(w->attackers.begin(), w->attackers.end(), [&](Go e) { return g.goid(e) == target; });
        });
        const size_t before = of(target);
        const bool there = helps && before < kHelpers;
        if (there) taken.push_back(target);
        const Helper& memo = Of(m.id);
        const DWORD since = now - memo.ordered;
        if ((there && !before) || since < kAgain || (g.serverLocal() && !g.mayInterrupt(m.mind))) continue;
        free.push_back({&m, there || (target && target == memo.target && since < kStay), there ? target : nullptr});
    }
    // The one in the worst state first; for each the closest pair of helper and attacker, attackers without a helper before the others.
    for (const Member* const w : trouble) {
        while (!free.empty()) {
            size_t who = free.size();
            Go foe = nullptr;
            float least = 1e9f;
            for (size_t h = 0; h < free.size(); ++h) {
                const Helper& memo = Of(free[h].m->id);
                for (Go const e : w->attackers) {
                    const Goid id = g.goid(e);
                    const size_t helpers = of(id);
                    if (helpers >= (free[h].stays ? 1 : kHelpers) || (memo.lost == id && static_cast<LONG>(now - memo.until) < 0) || !g.mayAttack(free[h].m->mind, e, true)) continue;
                    const float way = g.distance(g.query(), free[h].m->go, e);
                    if (way > kFar || way + 100.f * helpers >= least) continue;
                    who = h; foe = e; least = way + 100.f * helpers;
                }
            }
            if (!foe) break;
            const Member& m = *free[who].m;
            const Goid target = g.goid(foe);
            Helper& memo = Of(m.id);
            if (free[who].at) taken.erase(std::find(taken.begin(), taken.end(), free[who].at));
            free.erase(free.begin() + who);
            if (memo.target != target || now - memo.ordered > kGiveUp) { memo.target = target; memo.first = now; }
            // Ordered again and again and still at something else: it does not get there. The same when every place around the enemy is taken.
            const bool lost = now - memo.first > kGiveUp;
            memo.ordered = now;
            if (lost || !g.attack(m.mind, target, kFront, kReflex)) { memo.lost = target; memo.until = now + kGiveUp; continue; }
            taken.push_back(target);
            ++g_orders;
            if (g_say) ds2::log().Write("protect: %08x (health %.0f %%%s, %u attackers): %08x goes for %08x, %.1f m away", w->id, w->life, w->heals ? ", heals" : "",
                                        static_cast<unsigned>(w->attackers.size()), m.id, target, g.distance(g.query(), m.go, foe));
        }
    }
}

void OnFrame(IDirect3DDevice9*) {
    if (!g_below && !g_healer) return;
    const DWORD now = GetTickCount();
    if (now - g_lastTick < kTick) return;
    g_lastTick = now;
    void* const world = g.world();
    const int state = world ? g.worldState(world) : 0;
    if (state != kInGame && state != kMpInGame && state != kMpInGameJip) { g_helpers.clear(); g_player.clear(); g_strikes.clear(); return; }
    void* const app = g.app();
    void* const dialogue = g.dialogue();
    if ((app && g.paused(app)) || (dialogue && g.talking(dialogue))) return;
    void* const server = g.server();
    void* const db = g.goDb();
    Go const hero = server && db ? g.screenHero(server) : nullptr;
    void* const group = hero ? g.parent(hero) : nullptr;
    void* const party = group ? g.party(group) : nullptr;
    void* const coll = party ? g.tempColl(party) : nullptr;       // a scratch list of the party itself (the engine exports no way to make one)
    if (!coll) return;
    const int orders = g.partyOrders(party);
    if (orders == kRampage || orders == kDefend) Protect(group, coll, g.focus(db), now);
}

// Everything is found, or nothing is done (the log names what is missing). The frame callback stays registered from the first use on.
bool Ready() {
    static int ready = -1;
    if (ready >= 0) return ready == 1;
    ready = 0;
    const HMODULE exe = GetModuleHandleA(nullptr);
    for (const auto& e : kExports) {
        FARPROC const f = GetProcAddress(exe, e.name);
        if (!f) { ds2::log().Write("ProtectHealthBelow, ProtectHealer: not possible here, %s is missing", e.name); return false; }
        std::memcpy(e.slot, &f, sizeof(f));
    }
    const ds2::d3dhub::Api* const hub = ds2::d3dhub::Connect("DS2Fixes");
    ds2::d3dhub::Callbacks cb;
    cb.name = "DS2Fixes protect";
    cb.priority = ds2::d3dhub::kPrioHud;
    cb.Frame = OnFrame;
    if (!hub || !(hub->Register(&cb) & ds2::d3dhub::kHavePresent)) { ds2::log().Write("ProtectHealthBelow, ProtectHealer: not possible here, no frame hook"); return false; }
    if (!WatchOrders()) { ds2::log().Write("ProtectHealthBelow, ProtectHealer: not possible here, the orders of the player cannot be seen"); return false; }
    ready = 1;
    return true;
}

int Percent(int v) { return v < 0 ? 0 : v > 90 ? 90 : v; }

void Say() { ds2::log().Write("ProtectHealthBelow %d %%, ProtectHealer %d (%ld orders so far)", g_below, g_healer ? 1 : 0, g_orders); }

}  // namespace

void InstallProtect(const ds2::Ini& ini) {
    const int below = Percent(ini.Int("Fixes", "ProtectHealthBelow", 0));
    const bool healer = ini.Bool("Fixes", "ProtectHealer", false);
    if ((!below && !healer) || !Ready()) return;
    g_below = below;
    g_healer = healer;
    Say();
}

int ApplyProtect(const char* key, const char* value) {            // 0 = not one of these settings
    const int v = std::atoi(value);
    const bool below = !_stricmp(key, "ProtectHealthBelow"), healer = !_stricmp(key, "ProtectHealer");
    if (!below && !healer) return 0;
    if (v && !Ready()) return -1;
    if (below) g_below = Percent(v);
    if (healer) g_healer = v != 0;
    g_helpers.clear();
    Say();
    return 1;
}
