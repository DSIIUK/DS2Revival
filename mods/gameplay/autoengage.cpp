// [Fixes] AutoEngage, DrinkHealthBelow and DrinkManaBelow: the character you control fights and drinks by itself (off by default).
//
// The game's own Auto-Attack option only repeats an attack that the player started: when the enemy is dead, the character stands still
// until the next click, while its companions pick their own targets. Players have used script mods for this ("Auto Engage", and a
// version that also drinks potions). Those replace the hero's behaviour scripts and character templates, so they collide with every
// other mod that changes the same files, and every player of a multiplayer game needs them. Here no game file is involved: a few times
// a second this code looks at the character the player controls, and when that one stands idle with an enemy close by, it gives the
// game's own attack order, the one the companions' AI gives (GoMind::RSAttack, origin "reflex"). An order the player gives always wins,
// because the character then is not idle any more.
//
// The companions: in Rampage and Defend their AI finds its own work. In Mirror they do what the player orders, and an attack that starts by
// itself is no order of the player: they get the same enemy here, as the game does it for a click on an enemy (command_attack$ in
// world/global/ui/commands.skrit, which sends the whole party in Mirror and only the selected character in every other mode).
//
// The RS... calls are requests to the machine that runs the game: they work the same for the host and for a player who joined, and
// nobody else needs the plugin. A joiner's PC does not know the jobs of its own party (they run on the host), so "idle" is read from the
// animation there.
//
// Everything is reached through functions that both executables export under the same names (Steam v2.30 and Broken World 2.3).
#include "../common/plugin.h"
#include "../common/d3dhub.h"
#include <algorithm>
#include <cstring>
#include <vector>

bool AutocastFirst(void* who, void* mind, void* coll);   // autocast.cpp

// Walking with the keyboard and the camera behind the hero are another plugin's (DS2Widescreen, [Movement]): while the player walks nothing is attacked, and the enemy the player has selected
// comes before the others.
int Movement(const char* what) {   // (autocast.cpp asks, too)
    using Ask = int(*)();
    static HMODULE const plugin = GetModuleHandleA("DS2Widescreen.asi");
    Ask const ask = plugin ? reinterpret_cast<Ask>(GetProcAddress(plugin, what)) : nullptr;
    return ask ? ask() : 0;
}

namespace {

using Go = void*;
using Goid = const void*;
using Single = void*(__cdecl*)();
using Obj0 = void*(__thiscall*)(const void*);
using Bool0 = bool(__thiscall*)(const void*);
using Float0 = float(__thiscall*)(const void*);
using Int0 = int(__thiscall*)(const void*);

constexpr int kFront = 2, kReflex = 2;                 // eQPlace QP_FRONT, eActionOrigin AO_REFLEX
constexpr int kAllItems = 13;                          // eInventoryLocation IL_ALL
constexpr int kMirror = 3;                             // eStandingOrders SO_Mirror
constexpr int kInGame = 29, kMpInGame = 42, kMpInGameJip = 43;   // eWorldState
constexpr float kMelee = 10.f, kRanged = 14.f;         // metres; the script mods used the same (the companions' AI: 8 and 6)
constexpr DWORD kThink = 100, kSettle = 300;           // ms between two looks; how long the character must have been idle before a new fight
constexpr DWORD kClick = 700;                          // ms after a mouse click in which the character is left to the player
constexpr DWORD kSip = 3000;                           // ms between two potions of a kind (a potion works over a moment)

struct Engine {
    Single server, world, app, goDb, query, bits, dialogue;
    Int0 worldState, lifeState, chore, partyOrders;
    Obj0 screenHero, mind, aspect, party, inventory, magic, tempColl, aspectPtr, weapon, spell, parent, children;
    Goid(__thiscall* focus)(const void*);
    Goid(__thiscall* goal)(const void*);
    Goid(__thiscall* goid)(const void*);
    Go(__thiscall* goOf)(Goid);
    Bool0 paused, busy, mayInterrupt, allowed, talking, armed, visible, mine, isMelee, isPotion, isHealth, isMana, isRejuvenation;
    Float0 sight, lifeRatio, manaRatio;
    bool(__cdecl* serverLocal)();
    bool(__cdecl* conscious)(int);
    const char*(__cdecl* choreName)(int);
    void(__thiscall* clear)(void*);
    bool(__thiscall* enemies)(const void*, float, void*);
    bool(__thiscall* mayAttack)(const void*, Go, bool);
    bool(__thiscall* los)(const void*, Go);
    float(__thiscall* distance)(const void*, Go, Go);
    bool(__thiscall* attack)(void*, Goid, int, int);
    void(__thiscall* drinkLife)(void*, int);
    void(__thiscall* drinkMana)(void*, int);
    bool(__thiscall* items)(const void*, int, void*);
    bool(__thiscall* bit)(const void*, Goid, const char*, bool);
} g;

struct { void* slot; const char* name; } const kExports[] = {
    {&g.server, "?FUBI_GetClassSingleton@Server@@CAPAV1@XZ"},
    {&g.world, "?FUBI_GetClassSingleton@WorldState@@CAPAV1@XZ"},
    {&g.app, "?FUBI_GetClassSingleton@AppModule@@CAPAV1@XZ"},
    {&g.goDb, "?FUBI_GetClassSingleton@GoDb@@CAPAV1@XZ"},
    {&g.query, "?FUBI_GetClassSingleton@AIQuery@@CAPAV1@XZ"},
    {&g.dialogue, "?FUBI_GetClassSingleton@UIDialogueHandler@@CAPAV1@XZ"},
    {&g.bits, "?FUBI_GetClassSingleton@GoBits@@SAPAV1@XZ"},
    {&g.worldState, "?GetCurrentState@WorldState@@QBE?AW4eWorldState@@XZ"},
    {&g.allowed, "?GetMayAttack@GoMind@@QBE_NXZ"},
    {&g.lifeState, "?GetLifeState@Go@@QBE?AW4eLifeState@@XZ"},
    {&g.chore, "?GetCurrentChore@Aspect@nema@@QBE?AW4eAnimChore@@XZ"},
    {&g.screenHero, "?GetScreenHero@Server@@QAEPAVGo@@XZ"},
    {&g.mind, "?GetMind@Go@@QAEPAVGoMind@@XZ"},
    {&g.aspect, "?GetAspect@Go@@QAEPAVGoAspect@@XZ"},
    {&g.party, "?GetParty@Go@@QAEPAVGoParty@@XZ"},
    {&g.inventory, "?GetInventory@Go@@QAEPAVGoInventory@@XZ"},
    {&g.magic, "?GetMagic@Go@@QAEPAVGoMagic@@XZ"},
    {&g.tempColl, "?GetTempGopCollC@GoParty@@QAEAAUGopColl@@XZ"},
    {&g.aspectPtr, "?GetAspectPtr@GoAspect@@QBEPAVAspect@nema@@XZ"},
    {&g.weapon, "?GetSelectedWeapon@GoInventory@@QBEPAVGo@@XZ"},
    {&g.spell, "?GetSelectedSpell@GoInventory@@QBEPAVGo@@XZ"},
    {&g.parent, "?GetParent@Go@@QBEPAV1@XZ"},
    {&g.children, "?GetChildren@Go@@QBEABUGopColl@@XZ"},
    {&g.partyOrders, "?GetStandingOrders@GoParty@@QBE?AW4eStandingOrders@@XZ"},
    {&g.goal, "?GetFrontActionGoalObject@GoMind@@QAEPBUGoid_@@XZ"},
    {&g.focus, "?GetFocusGo@GoDb@@QBEPBUGoid_@@XZ"},
    {&g.goid, "?GetGoid@Go@@QBEPBUGoid_@@XZ"},
    {&g.goOf, "?GetGo@Goid_@@ABEPAVGo@@XZ"},
    {&g.paused, "?IsUserPaused@AppModule@@QAE_NXZ"},
    {&g.busy, "?AmBusy@GoMind@@QBE_NXZ"},
    {&g.mayInterrupt, "?MayAIInterrupt@GoMind@@QBE_NXZ"},
    {&g.talking, "?IsConversationActive@UIDialogueHandler@@QAE_NXZ"},
    {&g.armed, "?HasSelectedOffensiveWeaponOrSpell@GoInventory@@QBE_NXZ"},
    {&g.visible, "?GetIsVisible@GoAspect@@QBE_NXZ"},
    {&g.mine, "?IsScreenPartyMember@Go@@QBE_NXZ"},
    {&g.isMelee, "?IsMeleeWeapon@Go@@QBE_NXZ"},
    {&g.isPotion, "?IsPotion@Go@@QBE_NXZ"},
    {&g.isHealth, "?IsHealthPotion@GoMagic@@QBE_NXZ"},
    {&g.isMana, "?IsManaPotion@GoMagic@@QBE_NXZ"},
    {&g.isRejuvenation, "?IsRejuvenationPotion@GoMagic@@QBE_NXZ"},
    {&g.sight, "?GetSightRange@GoMind@@QBEMXZ"},
    {&g.lifeRatio, "?GetLifeRatio@GoAspect@@QBEMXZ"},
    {&g.manaRatio, "?GetManaRatio@GoAspect@@QBEMXZ"},
    {&g.serverLocal, "?IsServerLocal@@YA_NXZ"},
    {&g.conscious, "?IsConscious@@YA_NW4eLifeState@@@Z"},
    {&g.choreName, "?ToString@@YAPBDW4eAnimChore@@@Z"},
    {&g.clear, "?Clear@GopColl@@AAEXXZ"},
    {&g.enemies, "?GetEnemiesInSphere@GoMind@@QBE_NMAAUGopColl@@@Z"},
    {&g.mayAttack, "?MayAttackTarget@GoMind@@QBE_NPBVGo@@_N@Z"},
    {&g.los, "?IsLosClear@GoMind@@QBE_NPAVGo@@@Z"},
    {&g.distance, "?Get2DDistance@AIQuery@@QAEMPBVGo@@0@Z"},
    {&g.attack, "?RSAttack@GoMind@@QAE_NPBUGoid_@@W4eQPlace@@W4eActionOrigin@@@Z"},
    {&g.drinkLife, "?RSDrinkLifeHealingPotion@GoMind@@QAEXW4eActionOrigin@@@Z"},
    {&g.drinkMana, "?RSDrinkManaHealingPotion@GoMind@@QAEXW4eActionOrigin@@@Z"},
    {&g.bit, "?GetGoBitBool@GoBits@@QBE_NPBUGoid_@@PBD_N@Z"},
    {&g.items, "?ListItems@GoInventory@@QBE_NW4eInventoryLocation@@AAUGopColl@@@Z"},
};

bool g_engage = false, g_hub = false;
int g_life = 0, g_mana = 0;                            // percent; 0 = off
DWORD g_lastThink = 0, g_lastClick = 0, g_idleSince = 0, g_lastLife = 0, g_lastMana = 0;
LONG g_orders = 0, g_drinks = 0;

// The enemy of the last order. A target that gives nothing to do (out of reach behind a gap, no mana for the chosen spell) is left alone
// for a while after three orders that ended at once, so the character does not run back and forth.
struct { Goid target; DWORD ordered; int useless; bool acted; } g_fight = {};   // acted: the character did something after that order
struct Skipped { Goid target; DWORD until; };
std::vector<Skipped> g_skip;

// The companions in Mirror: who got which enemy when, and until when somebody who can do nothing with it is left alone.
struct Mate { Goid who, target; DWORD ordered, idleSince, until; int useless; };
std::vector<Mate> g_mates;

std::vector<Go> Contents(void* coll) {
    Go* const first = coll ? static_cast<Go**>(coll)[0] : nullptr;
    Go* const last = coll ? static_cast<Go**>(coll)[1] : nullptr;
    if (!first || last < first || last - first > 1024) return {};
    return std::vector<Go>(first, last);
}

const char* Chore(Go who) {                            // the animation, by name
    void* const body = g.aspectPtr(g.aspect(who));
    const char* const name = body ? g.choreName(g.chore(body)) : nullptr;
    return name ? name : "";
}

bool Standing(Go who) {                                // the animation of somebody with nothing to do
    const char* const name = Chore(who);
    return !_stricmp(name, "chore_default") || !_stricmp(name, "chore_fidget");
}

bool Skip(Goid target, DWORD now) {
    g_skip.erase(std::remove_if(g_skip.begin(), g_skip.end(), [&](const Skipped& s) { return static_cast<LONG>(now - s.until) >= 0; }), g_skip.end());
    return std::any_of(g_skip.begin(), g_skip.end(), [&](const Skipped& s) { return s.target == target; });
}

bool HasPotion(Go who, void* coll, bool mana) {
    void* const inventory = g.inventory(who);
    if (!inventory) return false;
    g.clear(coll);
    g.items(inventory, kAllItems, coll);
    for (Go item : Contents(coll)) {
        if (!item || !g.isPotion(item)) continue;
        void* const magic = g.magic(item);
        if (magic && ((mana ? g.isMana : g.isHealth)(magic) || g.isRejuvenation(magic))) return true;
    }
    return false;
}

void Drink(Go who, void* mind, void* coll, DWORD now) {
    void* const body = g.aspect(who);
    if (g_life && now - g_lastLife >= kSip && g.lifeRatio(body) * 100 < g_life && HasPotion(who, coll, false)) {
        g_lastLife = now;
        g.drinkLife(mind, kReflex);
        ++g_drinks;
    }
    if (g_mana && now - g_lastMana >= kSip && g.manaRatio(body) * 100 < g_mana && HasPotion(who, coll, true)) {
        g_lastMana = now;
        g.drinkMana(mind, kReflex);
        ++g_drinks;
    }
}

// The game's own Auto-Attack option (Options > Game): with it an attack goes on until the enemy is dead, without it an order is one blow.
bool AutoAttack(Go hero) {
    void* const bits = g.bits();
    return bits && g.bit(bits, g.goid(hero), "attr:autoattack", false);
}

void Engage(Go hero, Go who, void* mind, void* coll, DWORD now) {
    if (Movement("DS2MovementSteering")) { g_idleSince = 0; g_fight = {}; return; }
    const bool host = g.serverLocal();
    const bool idle = host ? !g.busy(mind) && g.mayInterrupt(mind) : Standing(who);
    if (!idle) { g_idleSince = 0; g_fight.acted = true; return; }
    if (!g_idleSince) g_idleSince = now ? now : 1;   // (0 = not idle; "now | 1" could lie in the future, and the pause below was skipped)
    // (Not the character's combat orders: the game's own party code sets the selected character to "hold" and the others to "limited", so that
    // one waits for the player. Where the story forbids fighting, it takes the right to attack away.)
    if (now - g_lastClick < kClick || !g.allowed(mind)) return;
    void* const inventory = g.inventory(who);
    if (inventory && !g.armed(inventory)) return;      // a healing spell is chosen: that one is for friends

    // The fight goes on: the same enemy again as soon as the character is free. A joiner's game does not know what the character is told to
    // do, only what it looks like: with Auto-Attack the pause between two blows looks like standing still, and a second order for the same
    // enemy would start the blow again; and an order needs a moment to reach the host.
    Go last = g_fight.target ? g.goOf(g_fight.target) : nullptr;
    if (last && (!(g.conscious(g.lifeState(last)) && g.mayAttack(mind, last, true)) || Skip(g_fight.target, now))) last = nullptr;
    if (!last && now - g_idleSince < kSettle && !(g_fight.target && now - g_fight.ordered < 10000)) return;
    if (last && !host && (g_fight.acted ? now - g_idleSince < (AutoAttack(hero) ? 2000u : 100u) : now - g_fight.ordered < 1000)) return;

    // From the ground around the character, not from its senses: those are off for a character that the player controls. A radius beyond
    // the sight range makes the engine ask the world.
    Go const weapon = inventory ? g.weapon(inventory) : nullptr;
    const float reach = (weapon ? !g.isMelee(weapon) : inventory && g.spell(inventory)) ? kRanged : kMelee;
    g.clear(coll);
    g.enemies(mind, (std::max)(reach, g.sight(mind)) + 1.f, coll);
    void* const query = g.query();
    const int selected = Movement("DS2MovementTarget");
    Go const chosen = selected ? g.goOf(reinterpret_cast<Goid>(selected)) : nullptr;
    std::vector<std::pair<float, Go>> foes;
    for (Go e : Contents(coll)) {
        if (!e || !g.aspect(e) || !g.visible(g.aspect(e)) || !g.conscious(g.lifeState(e)) || !g.mayAttack(mind, e, true)) continue;
        const float d = g.distance(query, who, e);
        if (e == chosen && d <= reach + 4) { foes.push_back({-2.f, e}); continue; }
        if (e == last && d <= reach + 4) { foes.push_back({-1.f, e}); continue; }     // finish what was started, also when it steps back
        if (d <= reach && !Skip(g.goid(e), now)) foes.push_back({d, e});
    }
    std::sort(foes.begin(), foes.end());
    if (!foes.empty() && AutocastFirst(who, mind, coll)) { g_idleSince = 0; g_fight.acted = true; return; }   // a spell of the automatic places goes first
    for (const auto& [d, e] : foes) {
        if (!g.los(mind, e)) continue;
        const Goid target = g.goid(e);
        if (target == g_fight.target && (host ? now - g_fight.ordered < 400 : !g_fight.acted)) {
            if (++g_fight.useless >= 3) { g_skip.push_back({target, now + 5000}); g_fight = {}; continue; }
        } else if (target != g_fight.target || now - g_fight.ordered > 1000) {
            g_fight.useless = 0;
        }
        if (!g.attack(mind, target, kFront, kReflex)) { g_skip.push_back({target, now + 1000}); continue; }   // (every place around it is taken)
        g_fight.target = target;
        g_fight.ordered = now;
        g_fight.acted = false;
        g_idleSince = 0;
        ++g_orders;
        return;
    }
    if (foes.empty()) g_fight = {};
}

// Mirror: everybody else in the party who has nothing to do gets the enemy the character is fighting. Only while it does fight: when the player
// leads it away, nobody is sent back.
void Follow(Go hero, Go who, void* mind, void* group, DWORD now) {
    const bool host = g.serverLocal();
    Go const foe = g_fight.target ? g.goOf(g_fight.target) : nullptr;
    if (!foe || !g.conscious(g.lifeState(foe)) || now - g_lastClick < kClick) return;
    // (A joiner's game learns late that the player has led the character away: once the attack was seen, only the attack itself counts, not the last second.)
    const bool fighting = host ? g.goal(mind) == g_fight.target
                               : !_stricmp(Chore(who), "chore_attack") || !_stricmp(Chore(who), "chore_magic") || (!g_fight.acted && now - g_fight.ordered < 1000);
    if (!fighting) return;
    for (Go m : Contents(g.children(group))) {
        void* const its = m && m != who && g.mine(m) && g.aspect(m) ? g.mind(m) : nullptr;
        if (!its || !g.conscious(g.lifeState(m))) continue;
        const Goid id = g.goid(m);
        auto at = std::find_if(g_mates.begin(), g_mates.end(), [&](const Mate& x) { return x.who == id; });
        if (at == g_mates.end()) at = g_mates.insert(g_mates.end(), Mate{id, nullptr, 0, 0, 0, 0});
        if (host ? g.busy(its) || !g.mayInterrupt(its) : !Standing(m)) { at->idleSince = 0; continue; }
        if (!at->idleSince) at->idleSince = now ? now : 1;
        if (at->target != g_fight.target) { at->target = g_fight.target; at->ordered = at->until = 0; at->useless = 0; }
        if (at->until && static_cast<LONG>(now - at->until) < 0) continue;
        // (A joiner's game shows the pause between two blows as standing still, see Engage.)
        if (!host && at->ordered && (now - at->ordered < 1000 || now - at->idleSince < (AutoAttack(hero) ? 2000u : 100u))) continue;
        void* const inventory = g.inventory(m);
        if (!g.allowed(its) || (inventory && g.spell(inventory) && !g.armed(inventory)) || !g.mayAttack(its, foe, true)) continue;
        // An order that ended at once, again and again (no way there, no mana), or none at all (every place around the enemy is taken).
        if (at->ordered && now - at->ordered < 400) { if (++at->useless >= 3) { at->useless = 0; at->until = now + 3000; continue; } }
        else at->useless = 0;
        if (!g.attack(its, g_fight.target, kFront, kReflex)) { at->until = now + 1000; continue; }
        at->ordered = now ? now : 1;
        at->idleSince = 0;
        ++g_orders;
    }
}

void Think(DWORD now) {
    void* const world = g.world();
    const int state = world ? g.worldState(world) : 0;
    if (state != kInGame && state != kMpInGame && state != kMpInGameJip) { g_fight = {}; g_skip.clear(); g_mates.clear(); g_idleSince = 0; return; }
    void* const app = g.app();
    if (app && g.paused(app)) return;
    void* const server = g.server();
    void* const db = g.goDb();
    Go const hero = server ? g.screenHero(server) : nullptr;
    const Goid focus = db ? g.focus(db) : nullptr;
    Go const who = focus ? g.goOf(focus) : nullptr;
    if (!hero || !who || !g.mine(who) || !g.conscious(g.lifeState(who))) return;
    void* const mind = g.mind(who);
    if (!mind || !g.aspect(who)) return;
    // The player reads and answers. (The window knows it on every machine; a hero has no conversation part to ask, the other one has it.)
    void* const dialogue = g.dialogue();
    if (dialogue && g.talking(dialogue)) { g_idleSince = 0; return; }
    // A scratch list of the party itself (the engine exports no way to make one).
    void* const group = g.parent(who);
    void* const party = group ? g.party(group) : nullptr;
    void* const coll = party ? g.tempColl(party) : nullptr;
    if (!coll) return;
    if (g_life || g_mana) Drink(who, mind, coll, now);
    if (g_engage) {
        Engage(hero, who, mind, coll, now);
        if (g.partyOrders(party) == kMirror) Follow(hero, who, mind, group, now);
    }
    g.clear(coll);
}

void OnFrame(IDirect3DDevice9*) {
    if (!g_engage && !g_life && !g_mana) return;
    const DWORD now = GetTickCount();
    if ((GetAsyncKeyState(VK_LBUTTON) | GetAsyncKeyState(VK_RBUTTON)) & 0x8000) {
        DWORD pid = 0;
        GetWindowThreadProcessId(GetForegroundWindow(), &pid);
        if (pid == GetCurrentProcessId()) g_lastClick = now;
    }
    if (now - g_lastThink < kThink && !g_fight.target) return;      // (in a fight every frame, so that no time is lost between two blows)
    g_lastThink = now;
    Think(now);
}

// Everything is found, or nothing is done (the log names what is missing). The frame callback stays registered from the first use on.
bool Ready() {
    static int ready = -1;
    if (ready >= 0) return ready == 1;
    ready = 0;
    const HMODULE exe = GetModuleHandleA(nullptr);
    for (const auto& e : kExports) {
        FARPROC const f = GetProcAddress(exe, e.name);
        if (!f) { ds2::log().Write("AutoEngage: not possible here, %s is missing", e.name); return false; }
        std::memcpy(e.slot, &f, sizeof(f));
    }
    const ds2::d3dhub::Api* const hub = ds2::d3dhub::Connect("DS2Fixes");
    ds2::d3dhub::Callbacks cb;
    cb.name = "DS2Fixes auto-engage";
    cb.priority = ds2::d3dhub::kPrioHud;
    cb.Frame = OnFrame;
    if (!hub || !(hub->Register(&cb) & ds2::d3dhub::kHavePresent)) { ds2::log().Write("AutoEngage: not possible here, no frame hook"); return false; }
    ready = 1;
    return true;
}

int Percent(int v) { return v < 0 ? 0 : v > 90 ? 90 : v; }

void Say() { ds2::log().Write("AutoEngage %d, DrinkHealthBelow %d %%, DrinkManaBelow %d %%", g_engage ? 1 : 0, g_life, g_mana); }

}  // namespace

void InstallAutoEngage(const ds2::Ini& ini) {
    const bool engage = ini.Bool("Fixes", "AutoEngage", false);
    const int life = Percent(ini.Int("Fixes", "DrinkHealthBelow", 0)), mana = Percent(ini.Int("Fixes", "DrinkManaBelow", 0));
    if ((!engage && !life && !mana) || !Ready()) return;
    g_engage = engage; g_life = life; g_mana = mana;
    Say();
}

int ApplyAutoEngage(const char* key, const char* value) {   // 0 = not one of these settings
    const int v = std::atoi(value);
    const bool engage = !_stricmp(key, "AutoEngage"), life = !_stricmp(key, "DrinkHealthBelow"), mana = !_stricmp(key, "DrinkManaBelow");
    if (!engage && !life && !mana) return 0;
    if (v && !Ready()) return -1;
    if (engage) { g_engage = v != 0; g_fight = {}; g_skip.clear(); g_mates.clear(); }
    if (life) g_life = Percent(v);
    if (mana) g_mana = Percent(v);
    Say();
    return 1;
}
