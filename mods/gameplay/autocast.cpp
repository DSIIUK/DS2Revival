// [Fixes] AutocastSlots: more places of the spell book whose spells the party casts by itself (0 = as in the original game).
//
// The game's party script (world/ai/jobs/common/brain_party.skrit) looks at every member every two seconds and tries the spells in the
// autocast places of its book, from top to bottom: places 5 and 6 in Dungeon Siege II, 5 to 8 in Broken World. The places below them are
// a reserve. With this setting 4 or 6 places cast by themselves: 5 to 8, or 5 to 10 (the whole reserve). The game's own places stay with the
// game's script; this code casts from the further ones, with the same tests and the same order (RSCast, origin "reflex"), so nothing is cast
// twice. Script mods are left alone, no game file is involved, and nothing is saved: the spells lie in the places the game has anyway.
//
// Differences from the script, all for the further places only:
//   - healing comes first when somebody has lost a good part of the health, and last for a scratch (in a fight somebody always has one, and
//     the other spells would never have their turn); when a spell in one of the game's own places goes before, the turn is left to it;
//   - a spell that was ordered and did not come about (the host of the game refused it, or a blow broke it off) waits a while;
//   - any other spell leaves enough mana for one healing spell of the automatic places and for the chosen spell (unless the mana is nearly full).
//
// Each player's setting is about the player's own party, as the host and as a player who joined: the RS... calls are requests to the PC that
// runs the game, and nobody else needs the plugin. A joiner's PC knows neither the jobs nor the senses of its party (they are on the host), so
// there "free" is read from the animation and an enemy is looked for on the ground around the character.
//
// With AutoEngage the controlled character is hardly ever idle, so that one asks AutocastFirst() before it gives an attack order.
// The panel that shows the places is in spellbook.cpp. Everything is reached through functions that both executables export under the same names.
#include "../common/plugin.h"
#include "../common/d3dhub.h"
#include <algorithm>
#include <cstring>
#include <vector>

void ShowAutocastPlaces(int count);   // spellbook.cpp
int SuitableScore(const void* magic, void* caster, void* target);   // suitable.cpp
int Movement(const char* what);        // autoengage.cpp: what DS2Widescreen says about walking with the keys

namespace {

using Go = void*;
using Goid = const void*;
using Single = void*(__cdecl*)();
using Obj0 = void*(__thiscall*)(const void*);
using Bool0 = bool(__thiscall*)(const void*);
using Float0 = float(__thiscall*)(const void*);
using Int0 = int(__thiscall*)(const void*);

constexpr int kFront = 2, kReflex = 2, kParty = 3;                // eQPlace QP_FRONT; eActionOrigin AO_REFLEX, AO_PARTY
constexpr int kActionQ = 1, kMove = 30;                           // eJobQ JQ_ACTION; eJobAbstractType JAT_MOVE
constexpr int kInGame = 29, kMpInGame = 42, kMpInGameJip = 43;    // eWorldState
constexpr int kConsciousEnemy = 0x2000, kTerrain = 0x10000000;   // eTargetTypeFlags
constexpr int kFirst = 5, kLast = 10;                             // places of the book that are not chosen with a key
constexpr DWORD kTurn = 2000;                                     // ms between two spells of one character, as in the game's party script
constexpr DWORD kTick = 250;                                      // ms between two looks at the party (not everybody in the same frame)
constexpr DWORD kSettle = 300, kClick = 700;                      // ms: the controlled character stands idle; it is left to the player after a click
constexpr float kHurt = 0.6f;                                     // below this part of the health somebody is healed first
constexpr DWORD kAgain = 6000, kWait = 10000;                     // ms: the same spell on the same target so soon = it did not come about; then it waits
constexpr DWORD kPose = 2500;                                     // ms: a joiner's companion with nothing to do keeps the pose of its last spell; after that long the spell is over
constexpr DWORD kOnItsWay = 1500;                                 // ms until a joiner sees the spell it has asked the host for

struct Engine {
    Single server, world, app, goDb, query, dialogue;
    Int0 worldState, lifeState, chore, frontJat, frontOrigin;
    Obj0 screenHero, mind, aspect, actor, party, inventory, magic, parent, tempColl, aspectPtr, selected, stateName;
    Goid(__thiscall* focus)(const void*);
    Goid(__thiscall* goid)(const void*);
    Go(__thiscall* goOf)(Goid);
    Go(__thiscall* item)(const void*, int);
    void*(__thiscall* frontJob)(const void*, int);
    const void*(__thiscall* children)(const void*);
    Bool0 paused, busy, mayInterrupt, talking, visible, mine, isSpell, hasPet, canCast, skill, autocast, stateCheck, heals;
    Float0 mana, maxMana, lifeRatio, castRange, space;
    bool(__cdecl* serverLocal)();
    bool(__cdecl* conscious)(int);
    const char*(__cdecl* choreName)(int);
    void(__thiscall* clear)(void*);
    bool(__thiscall* around)(const void*, float, void*);
    bool(__thiscall* enemy)(const void*, Go);
    bool(__thiscall* mayAttack)(const void*, Go, bool);
    bool(__thiscall* los)(const void*, Go);
    float(__thiscall* distance)(const void*, Go, Go);
    bool(__thiscall* aims)(const void*, int);
    bool(__thiscall* level)(void*, Go);
    bool(__thiscall* castable)(void*, Go, bool, bool);
    float(__thiscall* cost)(const void*, Go, Go);
    bool(__thiscall* hasState)(const void*, const char*);
    Go(__thiscall* target)(const void*, Go, bool, bool);
    bool(__thiscall* place)(void*, Go, float, float, int, void*);
    bool(__thiscall* cast)(void*, Goid, Goid, int, int);
    bool(__thiscall* castAt)(void*, const void*, Goid, int, int);
    void(__thiscall* finish)(void*, bool);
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
    {&g.frontJat, "?GetFrontActionJat@GoMind@@QBE?AW4eJobAbstractType@@XZ"},
    {&g.frontOrigin, "?GetFrontActionOrigin@GoMind@@QAE?AW4eActionOrigin@@XZ"},
    {&g.screenHero, "?GetScreenHero@Server@@QAEPAVGo@@XZ"},
    {&g.mind, "?GetMind@Go@@QAEPAVGoMind@@XZ"},
    {&g.aspect, "?GetAspect@Go@@QAEPAVGoAspect@@XZ"},
    {&g.actor, "?GetActor@Go@@QAEPAVGoActor@@XZ"},
    {&g.party, "?GetParty@Go@@QAEPAVGoParty@@XZ"},
    {&g.inventory, "?GetInventory@Go@@QAEPAVGoInventory@@XZ"},
    {&g.magic, "?GetMagic@Go@@QAEPAVGoMagic@@XZ"},
    {&g.parent, "?GetParent@Go@@QBEPAV1@XZ"},
    {&g.tempColl, "?GetTempGopCollC@GoParty@@QAEAAUGopColl@@XZ"},
    {&g.aspectPtr, "?GetAspectPtr@GoAspect@@QBEPAVAspect@nema@@XZ"},
    {&g.selected, "?GetSelectedItem@GoInventory@@QBEPAVGo@@XZ"},
    {&g.stateName, "?GetCasterStateName@GoMagic@@QBEABV?$gpbstring@D@@XZ"},
    {&g.focus, "?GetFocusGo@GoDb@@QBEPBUGoid_@@XZ"},
    {&g.goid, "?GetGoid@Go@@QBEPBUGoid_@@XZ"},
    {&g.goOf, "?GetGo@Goid_@@ABEPAVGo@@XZ"},
    {&g.item, "?GetItem@GoInventory@@QBEPAVGo@@W4eInventoryLocation@@@Z"},
    {&g.frontJob, "?GetFrontJob@GoMind@@QBEPAVJob@@W4eJobQ@@@Z"},
    {&g.children, "?GetChildren@Go@@QBEABUGopColl@@XZ"},
    {&g.paused, "?IsUserPaused@AppModule@@QAE_NXZ"},
    {&g.busy, "?AmBusy@GoMind@@QBE_NXZ"},
    {&g.mayInterrupt, "?MayAIInterrupt@GoMind@@QBE_NXZ"},
    {&g.talking, "?IsConversationActive@UIDialogueHandler@@QAE_NXZ"},
    {&g.visible, "?GetIsVisible@GoAspect@@QBE_NXZ"},
    {&g.mine, "?IsScreenPartyMember@Go@@QBE_NXZ"},
    {&g.isSpell, "?IsSpell@Go@@QBE_NXZ"},
    {&g.hasPet, "?HasPet@Go@@QBE_NXZ"},
    {&g.canCast, "?GetCanCast@GoActor@@QAE_NXZ"},
    {&g.skill, "?GetActiveSkillRelease@GoActor@@QBE_NXZ"},
    {&g.autocast, "?GetCanAutocast@GoMagic@@QBE_NXZ"},
    {&g.stateCheck, "?GetRequireStateCheck@GoMagic@@QBE_NXZ"},
    {&g.heals, "?IsLifeGiving@GoMagic@@QAE_NXZ"},
    {&g.mana, "?GetCurrentMana@GoAspect@@QBEMXZ"},
    {&g.maxMana, "?GetMaxMana@GoAspect@@QBEMXZ"},
    {&g.lifeRatio, "?GetLifeRatio@GoAspect@@QBEMXZ"},
    {&g.castRange, "?GetCastRange@GoMagic@@QBEMXZ"},
    {&g.space, "?GetPersonalSpaceRange@GoMind@@QBEMXZ"},
    {&g.serverLocal, "?IsServerLocal@@YA_NXZ"},
    {&g.conscious, "?IsConscious@@YA_NW4eLifeState@@@Z"},
    {&g.choreName, "?ToString@@YAPBDW4eAnimChore@@@Z"},
    {&g.clear, "?Clear@GopColl@@AAEXXZ"},
    {&g.around, "?GetOccupantsInSphere@GoMind@@QBE_NMAAUGopColl@@@Z"},
    {&g.enemy, "?IsEnemy@GoMind@@QBE_NPBVGo@@@Z"},
    {&g.mayAttack, "?MayAttackTarget@GoMind@@QBE_NPBVGo@@_N@Z"},
    {&g.los, "?IsLosClear@GoMind@@QBE_NPAVGo@@@Z"},
    {&g.distance, "?Get2DDistance@AIQuery@@QAEMPBVGo@@0@Z"},
    {&g.aims, "?HasTargetTypeFlags@GoMagic@@QBE_NW4eTargetTypeFlags@@@Z"},
    {&g.level, "?IsLevelMetToCast@GoMagic@@QAE_NPAVGo@@@Z"},
    {&g.castable, "?IsCastableOn@GoMagic@@QAE_NPAVGo@@_N1@Z"},
    {&g.cost, "?EvaluateManaCost@GoMagic@@QBEMPBVGo@@0@Z"},
    {&g.hasState, "?HasGenericState@GoActor@@QBE_NPBD@Z"},
    {&g.target, "?GetVisibleCastTarget@GoMind@@QBEPAVGo@@PAV2@_N1@Z"},
    {&g.place, "?GetPathablePositionAroundSource@AIQuery@@QAE_NPBVGo@@MMHAAUSiegePos@@@Z"},
    {&g.cast, "?RSCast@GoMind@@QAE_NPBUGoid_@@0W4eQPlace@@W4eActionOrigin@@@Z"},
    {&g.castAt, "?RSCastAtPosition@GoMind@@QAE_NABUSiegePos@@PBUGoid_@@W4eQPlace@@W4eActionOrigin@@@Z"},
    {&g.finish, "?SetTraitAutoInterruptable@Job@@QAEX_N@Z"},
};

int g_count = 0;                                                  // automatic places in all; 0 = the original's
bool g_bw = false;
DWORD g_lastTick = 0, g_lastClick = 0, g_freeSince = 0;           // g_freeSince: the controlled character has nothing to do since then
unsigned g_tick = 0;
LONG g_casts = 0;
struct Caster {
    Goid who;
    DWORD tried, cast;                                            // time of the last turn and of the last spell
    Goid spell, target;                                           // that spell
    Goid refused;                                                 // a spell that did not come about, and since when
    DWORD since;
    int left;                                                     // turns left to the game's own script since our last spell
    DWORD magic;                                                  // (a joiner's companion) since when it has been in the pose of a spell
};
std::vector<Caster> g_casters;
const bool g_say = GetEnvironmentVariableA("DS2_AUTOCAST_LOG", nullptr, 0) != 0;   // tests: every spell in the log

int OwnLast() { return g_bw ? 8 : 6; }                            // the last place that the game's own script casts from

struct Spell { int place; Go item; void* magic; bool heals; };

std::vector<Go> Contents(const void* coll) {
    Go* const first = coll ? static_cast<Go* const*>(coll)[0] : nullptr;
    Go* const last = coll ? static_cast<Go* const*>(coll)[1] : nullptr;
    if (!first || last < first || last - first > 1024) return {};
    return std::vector<Go>(first, last);
}

const char* Chore(Go who) {
    void* const body = g.aspectPtr(g.aspect(who));
    const char* const name = body ? g.choreName(g.chore(body)) : nullptr;
    return name ? name : "";
}

Caster& Of(Go who) {
    const Goid id = g.goid(who);
    for (Caster& c : g_casters) if (c.who == id) return c;
    if (g_casters.size() > 32) g_casters.clear();
    g_casters.push_back({id, GetTickCount() - kTurn, GetTickCount() - kTurn});
    return g_casters.back();
}

bool GroundSpell(const Spell& s, Go who) {                        // the script's tests for a spell that is cast at a place (a summon)
    if (!g.level(s.magic, who)) return false;
    const char* const state = *static_cast<const char* const*>(g.stateName(s.magic));   // gpbstring: its first member is the text
    return !(g.stateCheck(s.magic) && state && g.hasState(g.actor(who), state));
}

// Whom the spell would go to. The game's own choice, except for enemies and corpses where that knows nothing: a character's senses are off
// while the player controls it, and on a joiner's PC they are off for everybody.
Go Target(const Spell& s, Go who, void* mind, bool focus, void* coll) {
    if (g.aims(s.magic, kTerrain)) return GroundSpell(s, who) ? who : nullptr;
    if (Go const t = g.target(mind, s.item, true, false)) return t;
    const bool enemies = g.aims(s.magic, kConsciousEnemy);
    if (s.heals || (g.serverLocal() && !focus)) return nullptr;
    g.clear(coll);
    const float range = g.castRange(s.magic);
    g.around(mind, range, coll);
    Go best = nullptr;
    float nearest = range;
    int most = 1;
    for (Go const t : Contents(coll)) {
        void* const body = t ? g.aspect(t) : nullptr;
        if (!body || !g.visible(body) || !g.enemy(mind, t) || (enemies && !g.mayAttack(mind, t, true)) || !g.castable(s.magic, t, true, false)) continue;
        const float d = g.distance(g.query(), who, t);
        const int score = SuitableScore(s.magic, who, t);         // (2 for everybody without SuitableTargets)
        if (d <= range && score >= most && (score > most || d <= nearest) && g.los(mind, t)) { best = t; nearest = d; most = score; }
    }
    return best;
}

bool Cast(const Spell& s, Go who, void* mind, Go target) {
    if (g.aims(s.magic, kTerrain)) {
        float at[16] = {};                                        // SiegePos: 40 bytes
        return g.place(g.query(), who, g.space(mind), 5.f, 3, at) && g.castAt(mind, at, g.goid(s.item), kFront, kReflex);
    }
    return g.cast(mind, g.goid(target), g.goid(s.item), kFront, kReflex);
}

// One turn of one character: at most one spell. `from`: the first place that this code may cast from.
bool Turn(Go who, void* mind, bool focus, int from, void* coll) {
    Caster& me = Of(who);
    const DWORD now = GetTickCount();
    if (now - me.tried < kTurn) return false;
    me.tried = now;
    void* const inventory = g.inventory(who);
    void* const body = g.aspect(who);
    if (!inventory || !body) return false;
    Go const chosen = g.selected(inventory);
    std::vector<Spell> spells;
    float heal = 0.f;                                             // mana for the cheapest healing spell among the automatic places
    for (int k = kFirst; k < kFirst + g_count; ++k) {
        Go const item = g.item(inventory, k + 1);                 // IL_SPELL_1 = 2
        void* const magic = item && item != chosen && g.isSpell(item) ? g.magic(item) : nullptr;
        if (!magic || !g.autocast(magic) || !g.level(magic, who)) continue;
        const Spell s = {k, item, magic, g.heals(magic)};
        spells.push_back(s);
        const float cost = s.heals ? g.cost(magic, who, who) : 0.f;
        if (s.heals && (heal == 0.f || cost < heal)) heal = cost;
    }
    const float mana = g.mana(body), full = g.maxMana(body);
    void* const attack = chosen && g.isSpell(chosen) ? g.magic(chosen) : nullptr;
    const float reserve = heal + (attack ? g.cost(attack, who, who) : 0.f);
    // First the healing that is urgent, then the other spells from top to bottom, then healing for a scratch.
    std::vector<std::pair<const Spell*, bool>> order;             // (true: only for somebody who is badly hurt)
    for (int round = 0; round < 3; ++round) {
        for (const Spell& s : spells) if (round == 2 && !s.heals && s.place < from) order.push_back({&s, false});   // the game's own places go before a scratch
        for (const Spell& s : spells) if (s.heals == (round != 1) && (s.place >= from || !round)) order.push_back({&s, !round});
    }
    for (const auto& [spell, urgent] : order) {
        const Spell& s = *spell;
        const Goid id = g.goid(s.item);
        if (id == me.refused && now - me.since < kWait) continue;
        Go const target = Target(s, who, mind, focus, coll);
        if (!target || (urgent && g.lifeRatio(g.aspect(target)) >= kHurt)) continue;
        const float cost = g.cost(s.magic, who, target);
        if (mana < cost) continue;
        if (s.place < from) {                                     // the game's own script casts it on its next turn, if we do not keep the character busy ...
            if (++me.left <= 3) return false;
            continue;                                             // ... but it has had three now
        }
        if (!s.heals && mana < cost + reserve && mana < full * 0.95f) continue;
        if (!s.heals && id == me.spell && g.goid(target) == me.target && now - me.cast < kAgain) { me.refused = id; me.since = now; continue; }   // (its state would be there)
        if (!Cast(s, who, mind, target)) continue;
        me.cast = now;
        me.spell = id;
        me.left = 0;
        me.target = g.goid(target);
        ++g_casts;
        void* const job = g.serverLocal() && !focus ? g.frontJob(mind, kActionQ) : nullptr;
        if (job) g.finish(job, false);                            // (as the script does: a companion's spell is not broken off by its own AI)
        if (g_say) ds2::log().Write("autocast: place %d, spell %08x of %08x on %08x, mana %.0f of %.0f, cost %.0f, kept %.0f%s", s.place, id, g.goid(who),
                                    me.target, mana, full, cost, s.heals ? 0.f : reserve, focus ? ", controlled" : "");
        return true;
    }
    return false;
}

// Milliseconds since a moment. The stamps are made odd (0 means none), so one can lie a millisecond ahead of `now`: that is 0, not 49 days.
DWORD Since(DWORD now, DWORD then) {
    const LONG d = static_cast<LONG>(now - then);
    return d > 0 ? static_cast<DWORD>(d) : 0;
}

bool Free(Go who, void* mind, bool focus, DWORD now) {
    void* const actor = g.actor(who);
    if (!actor || !g.canCast(actor) || g.skill(actor)) return false;
    bool free;
    if (g.serverLocal()) {
        free = g.mayInterrupt(mind) && (focus ? !g.busy(mind) : !(g.frontJat(mind) == kMove && g.frontOrigin(mind) == kParty));
    } else {
        const char* const does = Chore(who);
        Caster& me = Of(who);
        if (_stricmp(does, "chore_magic")) me.magic = 0;
        else if (!me.magic) me.magic = now | 1;
        const bool over = me.magic && Since(now, me.magic) >= kPose && now - me.cast >= kPose;
        free = !_stricmp(does, "chore_default") || !_stricmp(does, "chore_fidget") || (!focus && (over || !_stricmp(does, "chore_attack")));
    }
    if (!focus) return free;
    // (Walking against a wall, the character has nothing to do for a moment while the player still holds the key.)
    if (!free || Movement("DS2MovementSteering")) { g_freeSince = 0; return false; }
    if (!g_freeSince) g_freeSince = now | 1;
    return Since(now, g_freeSince) >= kSettle && now - g_lastClick >= kClick;
}

// The party of this PC's player, or nothing while the world does not run or somebody talks.
Go World(void*& db) {
    void* const world = g.world();
    const int state = world ? g.worldState(world) : 0;
    if (state != kInGame && state != kMpInGame && state != kMpInGameJip) { g_casters.clear(); g_freeSince = 0; return nullptr; }
    void* const app = g.app();
    if (app && g.paused(app)) return nullptr;
    void* const dialogue = g.dialogue();
    if (dialogue && g.talking(dialogue)) { g_freeSince = 0; return nullptr; }
    void* const server = g.server();
    db = g.goDb();
    Go const hero = server && db ? g.screenHero(server) : nullptr;
    return hero ? g.parent(hero) : nullptr;
}

void OnFrame(IDirect3DDevice9*) {
    if (!g_count) return;
    const DWORD now = GetTickCount();
    if ((GetAsyncKeyState(VK_LBUTTON) | GetAsyncKeyState(VK_RBUTTON)) & 0x8000) {
        DWORD pid = 0;
        GetWindowThreadProcessId(GetForegroundWindow(), &pid);
        if (pid == GetCurrentProcessId()) g_lastClick = now;
    }
    if (now - g_lastTick < kTick) return;
    g_lastTick = now;
    ++g_tick;
    void* db = nullptr;
    Go const group = World(db);
    void* const party = group ? g.party(group) : nullptr;
    void* const coll = party ? g.tempColl(party) : nullptr;       // a scratch list of the party itself (the engine exports no way to make one)
    if (!coll) return;
    const Goid focus = g.focus(db);
    unsigned n = 0;
    for (Go const who : Contents(g.children(group))) {            // (a copy: an order can change the party's list)
        void* const mind = who && g.mine(who) && !g.hasPet(who) && g.conscious(g.lifeState(who)) ? g.mind(who) : nullptr;
        if (!mind) continue;
        const bool controlled = g.goid(who) == focus;
        const bool free = Free(who, mind, controlled, now);
        if (free && (g_tick + n) % 2 == 0) Turn(who, mind, controlled, OwnLast() + 1, coll);
        ++n;
    }
    g.clear(coll);
}

// Everything is found, or nothing is done (the log names what is missing). The frame callback stays registered from the first use on.
bool Ready() {
    static int ready = -1;
    if (ready >= 0) return ready == 1;
    ready = 0;
    const HMODULE exe = GetModuleHandleA(nullptr);
    for (const auto& e : kExports) {
        FARPROC const f = GetProcAddress(exe, e.name);
        if (!f) { ds2::log().Write("AutocastSlots: not possible here, %s is missing", e.name); return false; }
        std::memcpy(e.slot, &f, sizeof(f));
    }
    const ds2::d3dhub::Api* const hub = ds2::d3dhub::Connect("DS2Fixes");
    ds2::d3dhub::Callbacks cb;
    cb.name = "DS2Fixes autocast";
    cb.priority = ds2::d3dhub::kPrioHud;
    cb.Frame = OnFrame;
    if (!hub || !(hub->Register(&cb) & ds2::d3dhub::kHavePresent)) { ds2::log().Write("AutocastSlots: not possible here, no frame hook"); return false; }
    ready = 1;
    return true;
}

int Slots(int v, bool bw) { return v >= 6 ? 6 : v >= 4 && !bw ? 4 : 0; }   // Broken World has four itself

void Set(int count) {
    g_count = count;
    g_casters.clear();
    ShowAutocastPlaces(count);
    ds2::log().Write("AutocastSlots %d (0 = as in the original; %ld spells cast from the further places so far)", count, g_casts);
}

}  // namespace

// The last place of the book that casts by itself (suitable.cpp, protect.cpp).
int LastAutocastPlace() { return g_count ? kFirst + g_count - 1 : OwnLast(); }

// AutoEngage is about to give the controlled character an attack order: true = a spell goes first, no order now. Here the game's own places
// count as well: its script casts for the controlled character only when that one has nothing to do, and with AutoEngage it always has.
bool AutocastFirst(void* who, void* mind, void* coll) {
    if (!g_count) return false;
    void* const actor = g.actor(who);
    if (!actor || !g.canCast(actor) || g.skill(actor)) return false;
    return Turn(who, mind, true, kFirst, coll) || (!g.serverLocal() && GetTickCount() - Of(who).cast < kOnItsWay);
}

void InstallAutocast(const ds2::Ini& ini, ds2::Exe exe) {
    g_bw = exe == ds2::Exe::BrokenWorld;
    const int count = Slots(ini.Int("Fixes", "AutocastSlots", 0), g_bw);
    if (count && Ready()) Set(count);
}

int ApplyAutocast(const char* key, const char* value) {           // 0 = not this setting
    if (_stricmp(key, "AutocastSlots")) return 0;
    const int count = Slots(std::atoi(value), g_bw);
    if (count && !Ready()) return -1;
    if (count || g_count) Set(count);
    return 1;
}
