// [Fixes] SuitableTargets: buffs and curses go only to those they do something for (off by default).
//
// The game never asks that question. A spell that casts by itself takes the first target it may be cast on (GoMind::GetVisibleCastTarget): for a
// buff the caster, then the party by rank; for a curse any visible enemy. And nearly all of these spells work on a group: everybody within 10 metres
// of the target gets the buff, every enemy within 3 metres the curse (world/contentdb/components/spells/spell_mass_enchant.skrit). A character holds
// two buffs and one curse at a time, so a buff for critical hits takes one of the two places of a mage, who cannot make any, for up to 20 minutes,
// and Steal Magic on a wolf keeps the curse away that would have helped.
//
// With this setting
//   - a buff that casts by itself goes to the first one it does something for, and to nobody when there is nobody;
//   - a curse that casts by itself goes to the enemy it hurts most: first those on whom its main effect works, among them the one with the most life.
//     An enemy for whom another automatic curse of the same caster is the better one is left to that;
//   - of the group around the target only those get the spell it does something for. The target itself always gets it, so a click on somebody wins.
// It counts for the party members of every player. Monsters cast as before.
//
// What a spell does is read from its own data (the alterations of its enchantments), so spells of mods count as well, and an effect this code does
// not know is taken as useful. Which effect helps whom follows the game's rules script (world/global/rules/rules.skrit), not the spell's text: life
// steal also works with attack spells, critical hits exist only for weapons, and added ice, fire or lightning damage counts for spells in Dungeon
// Siege II but only for weapons in Broken World.
//
// Everything here runs where the party's AI runs, on the host of a game: there the host's setting counts. AutocastSlots asks the same function for its
// further places, on the PC of each player.
#include "../common/plugin.h"
#include <algorithm>
#include <cstring>
#include <vector>

int LastAutocastPlace();                                          // autocast.cpp

namespace {

using Go = void*;
using Goid = const void*;
using Bool0 = bool(__thiscall*)(const void*);
using Float0 = float(__thiscall*)(const void*);
using Obj0 = void*(__thiscall*)(const void*);
using Target_t = Go(__thiscall*)(const void* mind, Go spell, bool self, bool random);
using Castable_t = bool(__thiscall*)(void* magic, Go target, bool mana);

constexpr int kActionQ = 1;                                       // eJobQ JQ_ACTION
constexpr int kFirstSpell = 2;                                    // eInventoryLocation IL_SPELL_1
constexpr int kFirstAutomatic = 5;                                // places of the book: 1 to 4 are chosen with a key

// What somebody does in a fight, and what an effect needs to do anything.
enum : unsigned {
    kMelee = 1, kRanged = 2, kWeapon = kMelee | kRanged,
    kCombat = 4, kNature = 8, kMagic = kCombat | kNature,
    kPowers = 0x10, kMana = 0x20, kCritical = 0x40,
    kAnybody = 0x100,                                             // works on everybody
    kArmed = 0x200,                                               // works on everybody, but only the weapons of the caster's party gain by it
    kNothing = 0x400,                                             // no effect of its own (alter_generic: the picture and the text of the spell)
    kOnly = 0x800,                                                // with a kind: whoever does not fight that way has no use for the whole spell
    kAll = 0x7F
};

struct Engine {
    Obj0 inventory, magic, actor, attack, mind, parent, party, tempColl, aspect;
    Go(__thiscall* selected)(const void*);
    Go(__thiscall* item)(const void*, int);
    Goid(__thiscall* goid)(const void*);
    Goid(__thiscall* goal)(const void*);
    Goid(__thiscall* modifier)(const void*);
    Go(__thiscall* go)(Goid);                                     // (a Goid_ const* is the id itself)
    const char*(__thiscall* templateName)(const void*);
    void*(__thiscall* frontJob)(const void*, int);
    const void*(__thiscall* children)(const void*);
    Bool0 member, isSpell, isMelee, isRanged, canLevel, isBuff, isDebuff, autocast, oneShot, offensive;
    Float0 life, mana, critMelee, critRanged;
    float(__thiscall* skill)(const void*, const char*);
    const char* const*(__thiscall* power)(const void*, int);
    int(__thiscall* magicClass)(const void*);
    const char*(__cdecl* alteration)(int);
    bool(__thiscall* targets)(const void*, void*, Go, bool, float, unsigned long);
    bool(__thiscall* castable)(void*, Go, bool, bool);
    bool(__thiscall* level)(void*, Go);
    float(__thiscall* cost)(const void*, Go, Go);
} g;

struct { void* slot; const char* name; } const kExports[] = {
    {&g.inventory, "?GetInventory@Go@@QAEPAVGoInventory@@XZ"},
    {&g.magic, "?GetMagic@Go@@QAEPAVGoMagic@@XZ"},
    {&g.actor, "?GetActor@Go@@QAEPAVGoActor@@XZ"},
    {&g.attack, "?GetAttack@Go@@QAEPAVGoAttack@@XZ"},
    {&g.mind, "?GetMind@Go@@QAEPAVGoMind@@XZ"},
    {&g.aspect, "?GetAspect@Go@@QAEPAVGoAspect@@XZ"},
    {&g.parent, "?GetParent@Go@@QBEPAV1@XZ"},
    {&g.party, "?GetParty@Go@@QAEPAVGoParty@@XZ"},
    {&g.tempColl, "?GetTempGopCollB@GoParty@@QAEAAUGopColl@@XZ"},
    {&g.selected, "?GetSelectedItem@GoInventory@@QBEPAVGo@@XZ"},
    {&g.item, "?GetItem@GoInventory@@QBEPAVGo@@W4eInventoryLocation@@@Z"},
    {&g.goid, "?GetGoid@Go@@QBEPBUGoid_@@XZ"},
    {&g.goal, "?GetFrontActionGoalObject@GoMind@@QAEPBUGoid_@@XZ"},
    {&g.modifier, "?GetGoalModifier@Job@@QAEPBUGoid_@@XZ"},
    {&g.go, "?GetGo@Goid_@@ABEPAVGo@@XZ"},
    {&g.templateName, "?GetTemplateName@Go@@QBEPBDXZ"},
    {&g.frontJob, "?GetFrontJob@GoMind@@QBEPAVJob@@W4eJobQ@@@Z"},
    {&g.children, "?GetChildren@Go@@QBEABUGopColl@@XZ"},
    {&g.member, "?IsAnyHumanPartyMember@Go@@QBE_NXZ"},
    {&g.isSpell, "?IsSpell@Go@@QBE_NXZ"},
    {&g.isMelee, "?IsMeleeWeapon@Go@@QBE_NXZ"},
    {&g.isRanged, "?IsRangedWeapon@Go@@QBE_NXZ"},
    {&g.canLevel, "?GetCanLevelUp@GoActor@@QBE_NXZ"},
    {&g.isBuff, "?GetIsBuff@GoMagic@@QBE_NXZ"},
    {&g.isDebuff, "?GetIsDebuff@GoMagic@@QBE_NXZ"},
    {&g.autocast, "?GetCanAutocast@GoMagic@@QBE_NXZ"},
    {&g.oneShot, "?GetIsOneShot@GoMagic@@QBE_NXZ"},
    {&g.offensive, "?IsOffensive@GoMagic@@QAE_NXZ"},
    {&g.life, "?GetCurrentLife@GoAspect@@QBEMXZ"},
    {&g.mana, "?GetCurrentMana@GoAspect@@QBEMXZ"},
    {&g.critMelee, "?GetCriticalChanceMeleeBonusPercent@GoAttack@@QBEMXZ"},
    {&g.critRanged, "?GetCriticalChanceRangedBonusPercent@GoAttack@@QBEMXZ"},
    {&g.skill, "?GetSkillLevel@GoActor@@QBEMPBD@Z"},
    {&g.power, "?GetQuickSlotSkill@GoActor@@QBEABV?$gpbstring@D@@H@Z"},
    {&g.magicClass, "?GetMagicClass@GoMagic@@QBE?AW4eMagicClass@@XZ"},
    {&g.alteration, "?ToString@@YAPBDW4eAlteration@@@Z"},
    {&g.targets, "?GetVisibleCastTargets@GoMind@@QBE_NAAUGopColl@@PAVGo@@_NMK@Z"},
    {&g.castable, "?IsCastableOn@GoMagic@@QAE_NPAVGo@@_N1@Z"},
    {&g.level, "?IsLevelMetToCast@GoMagic@@QAE_NPAVGo@@@Z"},
    {&g.cost, "?EvaluateManaCost@GoMagic@@QBEMPBVGo@@0@Z"},
};

bool g_on = false, g_bw = false;
Target_t g_gameTarget = nullptr;
Castable_t g_gameCastable = nullptr;
std::vector<unsigned> g_needs;                                    // by eAlteration: what the effect needs
LONG g_left = 0;                                                  // times somebody was left out
const bool g_say = GetEnvironmentVariableA("DS2_AUTOCAST_LOG", nullptr, 0) != 0;   // tests: every decision in the log

// The names of the game's list of effects say what they are about; Broken World has more of them than Dungeon Siege II, in another order.
unsigned Needs(const char* name) {
    const auto has = [&](const char* part) { return std::strstr(name, part) != nullptr; };
    if (has("GENERIC") || has("INVALID")) return kNothing;
    // Broken World's weapon enhancements send a part of the experience to the skill of that weapon.
    if (has("EXP_PERCENT")) return has("MELEE") ? kMelee | kOnly : has("RANGED") ? kRanged | kOnly : kNothing;
    if (has("PHYSICAL_RESISTANCE") || has("MELEE_RESISTANCE") || has("RANGED_RESISTANCE") || has("ALTER_ARMOR")) return kArmed;
    if (has("RESISTANCE") || has("BLOCK") || has("DODGE")) return kAnybody;
    if (has("TO_SELF") || has("FREEZE_CHANCE")) return kWeapon;
    if (has("REFLECT") || has("_TO_")) { if (!has("CHANCE_TO_HIT")) return kAnybody; }
    if (has("AIMING_ERROR")) return kRanged;
    if (has("CRITICAL_DAMAGE")) return kCritical;
    if (has("MELEE")) return kMelee;
    if (has("RANGED")) return kRanged;
    if (has("CMAGIC") || has("COMBAT_MAGIC")) return kCombat;
    if (has("NMAGIC") || has("NATURE_MAGIC")) return kNature;
    if (has("CAST_SPEED") || has("CAST_RELOAD")) return kMagic;
    if (has("POWER")) return kPowers;
    if (has("PIERCING") || has("CHANCE_TO_HIT") || (g_bw && has("CUSTOM_DAMAGE"))) return kWeapon;
    if (has("MANA") && !has("SHIELD") && !has("STEAL")) return kMana;
    return kAnybody;
}

struct Effects { unsigned some, all, only; };                     // what its effects need: one of these; what works on everybody; without one of these it is no use

// An entry of the spell's enchantments (Enchantment): the kind of effect at +4, the text of its duration at +0x14. A duration of "0" is an entry
// that only writes a line of the description (Steal Magic has one for fire resistance, which it does not change).
Effects EffectsOf(const void* magic) {
    Effects e = {};
    const char* const storage = *reinterpret_cast<const char* const*>(static_cast<const char*>(magic) + 0x38);
    const char* const* const first = storage ? *reinterpret_cast<const char* const* const*>(storage + 8) : nullptr;
    const char* const* const last = storage ? *reinterpret_cast<const char* const* const*>(storage + 0xC) : nullptr;
    if (!first || last < first || last - first > 256) return e;
    for (const char* const* at = first; at != last; ++at) {
        const int kind = *reinterpret_cast<const int*>(*at + 4);
        const char* const lasts = *reinterpret_cast<const char* const*>(*at + 0x14);
        const unsigned needs = kind >= 0 && kind < static_cast<int>(g_needs.size()) ? g_needs[kind] : kAnybody;
        if (needs == kNothing || (lasts && !std::strcmp(lasts, "0"))) continue;
        if (needs & kOnly) e.only |= needs & kAll;
        (needs & (kAnybody | kArmed) ? e.all : e.some) |= needs & ~kOnly;
    }
    return e;
}

unsigned MagicOf(const void* magic) {                             // eMagicClass MC_COMBAT_MAGIC, MC_NATURE_MAGIC
    const int c = g.magicClass(magic);
    return c == 2 ? kCombat : c == 3 ? kNature : kMagic;
}

// What somebody fights with: what is in the hand now, and for a character that learns also every kind it is good at (half of its best level or more).
unsigned Uses(Go who) {
    void* const inventory = g.inventory(who);
    void* const actor = g.actor(who);
    if (!inventory || !actor) return kAll;
    unsigned uses = 0;
    Go const hand = g.selected(inventory);
    void* const spell = hand && g.isSpell(hand) ? g.magic(hand) : nullptr;
    if (spell) uses |= MagicOf(spell);
    else if (hand) uses |= g.isRanged(hand) ? kRanged : kMelee;
    const bool member = g.member(who);
    for (int k = 0; k < 12; ++k) {
        Go const item = g.item(inventory, kFirstSpell + k);
        void* const magic = item && g.isSpell(item) ? g.magic(item) : nullptr;
        if (!magic) continue;
        uses |= kMana;
        if (!member && g.offensive(magic) && !g.oneShot(magic)) uses |= MagicOf(magic);   // a monster that changes between weapon and spell
    }
    if (spell) uses |= kMana;
    if (g.canLevel(actor)) {
        static const struct { const char* name; unsigned bit; } kSkills[] = {{"melee", kMelee}, {"ranged", kRanged}, {"combat magic", kCombat}, {"nature magic", kNature}};
        float level[4], best = 0.f;
        for (int k = 0; k < 4; ++k) best = (std::max)(best, level[k] = g.skill(actor, kSkills[k].name));
        for (int k = 0; k < 4; ++k) if (best >= 2.f && level[k] * 2 >= best) uses |= kSkills[k].bit;
        for (int k = 0; k < 8 && !(uses & kPowers); ++k) {
            const char* const* const name = g.power(actor, k);    // gpbstring: its first member is the text
            if (name && *name && **name) uses |= kPowers;
        }
    } else {
        uses |= kPowers;                                          // (a pet or a summoned creature: not known here)
    }
    if (!(uses & (kWeapon | kMagic))) uses |= kMelee;             // bare hands, claws
    void* const attack = g.attack(who);
    if (!attack || ((uses & kMelee) && (g.critMelee(attack) > 0.f || g.skill(actor, "critical_strike") > 0.f))
        || ((uses & kRanged) && (g.critRanged(attack) > 0.f || g.skill(actor, "critical_shot") > 0.f))) uses |= kCritical;
    return uses;
}

std::vector<Go> Contents(const void* coll) {
    Go* const first = coll ? static_cast<Go* const*>(coll)[0] : nullptr;
    Go* const last = coll ? static_cast<Go* const*>(coll)[1] : nullptr;
    if (!first || last < first || last - first > 1024) return {};
    return std::vector<Go>(first, last);
}

bool PartyArmed(Go caster) {
    Go const group = g.parent(caster);
    if (!group) return true;
    for (Go const m : Contents(g.children(group))) if (m && g.actor(m) && (Uses(m) & kWeapon)) return true;
    return false;
}

// 2: what the spell is for works on this target; 1: only a part of it that works on everybody; 0: nothing.
// The names of the effects, read when the first one is needed: the game fills its list in its own start-up code, and that runs after the plugins are loaded.
bool Names() {
    static int known = -1;
    if (known >= 0) return known == 1;
    known = 0;
    char upper[96];
    for (int k = 0; k < 400; ++k) {
        const char* const name = g.alteration(k);
        if (!name || !*name) break;
        lstrcpynA(upper, name, sizeof(upper));
        CharUpperA(upper);
        if (k && !std::strncmp(upper, "ALTER_INVALID", 13)) break;
        g_needs.push_back(Needs(upper));
        if (g_say) ds2::log().Write("suitable: effect %d %s needs %x", k, upper, g_needs.back());
    }
    if (g_needs.size() >= 100) known = 1;
    else {
        ds2::log().Write("SuitableTargets: not possible here, the list of effects has %u names", static_cast<unsigned>(g_needs.size()));
        g_on = false;
    }
    return known == 1;
}

int Score(const void* magic, Go caster, Go target) {
    const Effects e = EffectsOf(magic);
    if (!e.some && !e.all) return 2;                              // (nothing we know anything about: as in the original)
    const unsigned uses = Uses(target);
    if (e.only && !(e.only & uses)) return 0;
    if (e.some & uses) return 2;
    // (Less resistance to weapons helps the caster's friends, if one of them has a weapon; more of it helps whoever holds it.)
    const bool all = (e.all & kAnybody) || ((e.all & kArmed) && (!g.isDebuff(magic) || PartyArmed(caster)));
    return all ? e.some ? 1 : 2 : 0;
}

Go CasterOf(const void* magic) {                                  // as GoMagic::IsCastableOn finds it
    Go const spell = static_cast<void* const*>(magic)[1];         // GoComponent: the object it belongs to
    Go who = spell ? g.parent(spell) : nullptr;
    if (who && !g.actor(who)) who = g.parent(who);
    return who;
}

// Another curse that the caster's book casts by itself, and that does more on this enemy.
bool BetterCurse(Go caster, const void* magic, Go target, int score) {
    void* const inventory = g.inventory(caster);
    void* const body = g.aspect(caster);
    if (score >= 2 || !inventory || !body) return false;
    for (int k = kFirstAutomatic; k <= LastAutocastPlace(); ++k) {
        Go const item = g.item(inventory, kFirstSpell + k - 1);
        void* const other = item && g.isSpell(item) ? g.magic(item) : nullptr;
        if (!other || other == magic || !g.isDebuff(other) || !g.autocast(other) || !g.level(other, caster)) continue;
        if (Score(other, caster, target) > score && g.castable(other, target, false, false) && g.mana(body) >= g.cost(other, caster, target)) return true;
    }
    return false;
}

Go __fastcall VisibleTarget(const void* mind, void*, Go spell, bool self, bool random) {
    Go const caster = g_on && Names() ? static_cast<void* const*>(mind)[1] : nullptr;
    void* const magic = caster && spell && g.member(caster) ? g.magic(spell) : nullptr;
    const bool curse = magic && g.isDebuff(magic);
    void* const group = magic && (curse || g.isBuff(magic)) ? g.parent(caster) : nullptr;
    void* const party = group ? g.party(group) : nullptr;
    void* const coll = party ? g.tempColl(party) : nullptr;       // a scratch list of the party itself (the engine exports no way to make one)
    if (!coll) return g_gameTarget(mind, spell, self, random);
    if (!g.targets(mind, coll, spell, self, 0.f, 0)) return nullptr;
    Go best = nullptr;
    int most = 0;
    float life = 0.f;
    for (Go const t : Contents(coll)) {                           // (a copy)
        if (!t) continue;
        const int score = Score(magic, caster, t);
        void* const body = g.aspect(t);
        const float its = curse && body ? g.life(body) : 0.f;
        if (!score || score < most || (score == most && its <= life && best)) continue;
        if (curse && BetterCurse(caster, magic, t, score)) continue;
        best = t; most = score; life = its;
    }
    if (g_say) ds2::log().Write("suitable: spell %08x of %08x: %u possible, takes %08x (%d)", g.goid(spell), g.goid(caster), static_cast<unsigned>(Contents(coll).size()), best ? g.goid(best) : nullptr, most);
    return best;
}

// The group around the target. The scripts of these spells ask with `mana` false for each one in the circle, after the job of the caster has begun;
// a click on a friend asks the same before there is a job, and is never refused here.
bool __fastcall Castable(void* magic, void*, Go target, bool mana) {
    const bool yes = g_gameCastable(magic, target, mana);
    if (!yes || !g_on || mana || !target || !(g.isBuff(magic) || g.isDebuff(magic)) || !Names()) return yes;
    Go const caster = CasterOf(magic);
    void* const mind = caster && g.member(caster) ? g.mind(caster) : nullptr;
    void* const job = mind ? g.frontJob(mind, kActionQ) : nullptr;
    const Goid cast = job ? g.modifier(job) : nullptr;
    Go const own = cast ? g.go(cast) : nullptr;                   // the spell in the book; what asks here is the copy of it that the game casts, with an id of its own
    if (own == static_cast<void* const*>(magic)[1]) return yes;   // the spell in the book itself asks: a click, while the caster is busy with the same spell for somebody else
    if (!own || std::strcmp(g.templateName(own), g.templateName(static_cast<void* const*>(magic)[1]))) return yes;
    if (g.goal(mind) == g.goid(target) || Score(magic, caster, target)) return yes;
    ++g_left;
    if (g_say) ds2::log().Write("suitable: spell %08x of %08x leaves out %08x", cast, g.goid(caster), g.goid(target));
    return false;
}

void* Hook(const char* name, const BYTE* head, size_t len, void* hook, const char* what) {
    const DWORD at = reinterpret_cast<DWORD>(GetProcAddress(GetModuleHandleA(nullptr), name));
    if (!at) { ds2::log().Write("SKIP %s: not found", what); return nullptr; }
    return ds2::Detour(at, head, len, hook, what);
}

// Everything is found, or nothing is done (the log names what is missing).
bool Ready() {
    static int ready = -1;
    if (ready >= 0) return ready == 1;
    ready = 0;
    const HMODULE exe = GetModuleHandleA(nullptr);
    for (const auto& e : kExports) {
        FARPROC const f = GetProcAddress(exe, e.name);
        if (!f) { ds2::log().Write("SuitableTargets: not possible here, %s is missing", e.name); return false; }
        std::memcpy(e.slot, &f, sizeof(f));
    }
    ds2::live::InstallNow([] {
        static const BYTE kTarget[] = {0x55, 0x8B, 0xEC, 0x51, 0xD9, 0xEE};     // push ebp; mov ebp,esp; push ecx; fldz
        static const BYTE kCastable[] = {0x55, 0x8B, 0xEC, 0x6A, 0x00};         // push ebp; mov ebp,esp; push 0
        g_gameTarget = reinterpret_cast<Target_t>(Hook("?GetVisibleCastTarget@GoMind@@QBEPAVGo@@PAV2@_N1@Z", kTarget, sizeof(kTarget), VisibleTarget, "target of an automatic spell"));
        if (g_gameTarget) g_gameCastable = reinterpret_cast<Castable_t>(Hook("?IsCastableOn@GoMagic@@QAE_NPAVGo@@_N@Z", kCastable, sizeof(kCastable), Castable, "group of a spell"));
    });
    if (g_gameTarget && g_gameCastable) ready = 1;
    return ready == 1;
}

void Say() { ds2::log().Write("SuitableTargets %d (somebody was left out %ld times so far)", g_on ? 1 : 0, g_left); }

}  // namespace

void InstallSuitable(const ds2::Ini& ini, ds2::Exe exe) {
    g_bw = exe == ds2::Exe::BrokenWorld;
    if (!ini.Bool("Fixes", "SuitableTargets", false) || !Ready()) return;
    g_on = true;
    Say();
}

// autocast.cpp, where it looks for an enemy by itself: 2 the main effect of the spell works on it, 1 a part of it, 0 leave it.
int SuitableScore(const void* magic, void* caster, void* target) {
    if (!g_on || !(g.isBuff(magic) || g.isDebuff(magic)) || !Names()) return 2;
    const int score = Score(magic, caster, target);
    return score && g.isDebuff(magic) && BetterCurse(caster, magic, target, score) ? 0 : score;
}

int ApplySuitable(const char* key, const char* value) {           // 0 = not this setting
    if (_stricmp(key, "SuitableTargets")) return 0;
    const bool on = std::atoi(value) != 0;
    if (on && !(Ready() && Names())) return -1;                   // (only while the game runs)
    g_on = on;
    Say();
    return 1;
}
