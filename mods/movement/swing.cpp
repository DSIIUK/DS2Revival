// A swing runs its full length, also when the player walks (settings of [Movement]).
//
// The game gives a swing a length: the weapon's reload delay plus the animation, divided by the attack speed (attack_loop_duration$ in job_attack_object_melee.skrit; job_cast.skrit does the
// same for a spell). The blows land in the first half of it. An order in between ends the swing there, and the next attack order starts a new one at once. With the mouse that never paid,
// because the walk to the clicked place takes longer than the rest of the swing. A walking key can be tapped for a single frame: a tap of W at the moment the damage appeared, then a right
// click, gave 4.0 blows a second instead of 2.5, and two enemies clicked in turn behind the hero 5.8.
//
// So an attack order that comes too early waits here until the swing it cut short would have been over, and then goes out. Walking, turning and stepping back are never held up. What the game
// does by itself inside a fight passes unchanged, and so does everything while neither the walking keys, the camera behind the hero nor a stick is in use.
#include "heroes.h"
#include "movement.h"
#include <algorithm>

namespace widescreen::movement {
namespace {

using namespace ds2::party;

using Float = float(__fastcall*)(void*, void*);
using Bool = bool(__fastcall*)(void*, void*);
using Attack_t = bool(__fastcall*)(void* mind, void* edx, Goid target, int place, int origin, bool hold, Goid weapon, int subAnim);
Attack_t g_attack = nullptr;

constexpr int kAttack = 7, kMagic = 8;   // eAnimChore
constexpr int kThrowing = 10;            // eAnimStance
constexpr float kNoBlow = 0.2f;          // seconds into the animation before which no blow falls

struct Swing {
    Goid who = nullptr;
    bool running = false;     // the animation of a swing plays
    bool cut = false;         // one of our orders ended it
    bool counted = false;     // it went on for long enough to be one
    float at = 0;             // seconds into the animation
    float length = 0;         // seconds
    double start = 0;         // ms
    double until = 0;         // when it is over
    double before = 0;        // when the one before it was
    double last = 0;          // when the last one that counted began
    int pieces = 0;           // how many animations in a row without another in between
} g_swing;

struct Waiting {
    bool on = false;
    Goid who = nullptr, target = nullptr, weapon = nullptr;
    int place = 0, origin = 0, sub = 0;
    bool hold = false;
} g_waiting;
unsigned g_held = 0, g_given = 0;
// For the tests: all swings; those that began before the one before them was over with an attack order in between; and the same without one, which are the game's own: the effect "rapid
// attack" that ends or begins in the middle of a swing, and the healing spells of a hurt hero.
unsigned g_swings = 0, g_early = 0, g_own = 0;
double g_ordered = 0;                 // when the last attack order went out
double g_spent = 0;                   // the lengths of all swings, in ms: never more than the time that passed

double Ms() {
    static const double per = [] { LARGE_INTEGER f; QueryPerformanceFrequency(&f); return 1000.0 / static_cast<double>(f.QuadPart); }();
    LARGE_INTEGER t;
    QueryPerformanceCounter(&t);
    return static_cast<double>(t.QuadPart) * per;
}

float Get(const char* name, void* self) {
    Float const f = Export<Float>(name);
    return self && f ? f(self, nullptr) : 0.0f;
}
bool Is(const char* name, void* self) {
    Bool const f = Export<Bool>(name);
    return self && f && f(self, nullptr);
}
void* Part(const char* name, void* self) {
    Obj const f = Export<Obj>(name);
    return self && f ? f(self, nullptr) : nullptr;
}

void* Blender(Go hero, int* chore) {
    static auto const now = Export<Int>("?GetCurrentChore@Aspect@nema@@QBE?AW4eAnimChore@@XZ");
    void* const body = Part("?GetAspectPtr@GoAspect@@QBEPAVAspect@nema@@XZ", AspectOf(hero));
    if (!body || !now) return nullptr;
    *chore = now(body, nullptr);
    return Is("?HasBlender@Aspect@nema@@QBE_NXZ", body) ? Part("?GetBlender@Aspect@nema@@QAEPAVBlender@2@XZ", body) : nullptr;
}

bool Melee(Go hero) { return Is("?IsMeleeWeaponSelected@GoInventory@@QBE_NXZ", Part("?GetInventory@Go@@QAEPAVGoInventory@@XZ", hero)); }

// What a skill adds, as the scripts ask for it: Skills.GetSkillSubValue. A gpbstring<char> is one pointer to the characters, with {length, reserved, references} in front of them.
struct Text { int length, reserved; long refs; char chars[40]; };
float SkillValue(Text& skill, Text& value, Go hero) {
    using Ask_t = float(__fastcall*)(void*, void*, const char* const*, const char* const*, Go);
    using One_t = void*(__cdecl*)();
    static auto const ask = Export<Ask_t>("?GetSkillSubValue@Skills@@QAEMABV?$gpbstring@D@@0PAVGo@@@Z");
    static auto const one = Export<One_t>("?FUBI_GetClassSingleton@Skills@@CAPAV1@XZ");
    void* const skills = ask && one ? one() : nullptr;
    if (!skills) return 0;
    const char* const a = skill.chars;
    const char* const b = value.chars;
    return ask(skills, nullptr, &a, &b, hero);
}

// How long a swing with what the hero holds takes, in seconds: the same sum as in the game's three job scripts (job_attack_object_melee, job_attack_object_ranged, job_cast). The animation
// is no measure: the game stretches or squeezes the one it picked, or puts a pause behind it. Single swings can be much shorter than the rest: the effect "rapid attack" of some weapons in
// Broken World makes the hero five times as fast for 0.75 s.
float Length(Go hero, void* blender, int chore) {
    static auto const base = Export<float(__fastcall*)(void*, void*, int, int)>("?GetBaseDuration@Blender@nema@@QBEMW4eAnimChore@@W4eAnimStance@@@Z");
    static auto const stance = Export<Int>("?GetAnimStance@GoInventory@@QAE?AW4eAnimStance@@XZ");
    static Text alacrity{8, 0, 1 << 20, "alacrity"}, melee{28, 0, 1 << 20, "increased_melee_attack_speed"};
    static Text casting{17, 0, 1 << 20, "quickened_casting"}, magic{28, 0, 1 << 20, "increased_magic_attack_speed"};
    static Text draw{10, 0, 1 << 20, "quick_draw"}, thrown{36, 0, 1 << 20, "increased_ranged_thrown_attack_speed"};
    void* const bag = Part("?GetInventory@Go@@QAEPAVGoInventory@@XZ", hero);
    void* const actor = Part("?GetActor@Go@@QAEPAVGoActor@@XZ", hero);
    void* const body = Part("?GetBody@Go@@QAEPAVGoBody@@XZ", hero);
    if (!base || !stance || !bag || !actor || !body) return 0;
    Go const item = Part("?GetSelectedItem@GoInventory@@QBEPAVGo@@XZ", bag);
    const int pose = stance(bag, nullptr);
    float reload = 0, bonus = 0;
    float shorter = 0, faster = 0;   // percent off the length by a skill; and how much faster the animation is played, with which the swing ends. Most skills do both.
    if (chore == kMagic) {
        bonus = Get("?GetCastReloadBonusPercent@GoActor@@QAEMXZ", actor);
        shorter = faster = SkillValue(casting, magic, hero);
        faster += 100.0f * Get("?GetCastAnimationSpeedBonus@GoBody@@QAEMXZ", body);
        if (item) reload = Get("?GetCastReloadDelay@GoMagic@@QBEMXZ", Part("?GetMagic@Go@@QAEPAVGoMagic@@XZ", item));
    } else {
        if (item && Is("?IsRangedWeapon@Go@@QBE_NXZ", item)) {
            bonus = Get("?GetRangedReloadBonusPercent@GoActor@@QAEMXZ", actor);
            faster = 100.0f * Get("?GetRangedAnimationSpeedBonus@GoBody@@QAEMXZ", body) + (pose == kThrowing ? SkillValue(draw, thrown, hero) : 0);
        } else {
            bonus = Get("?GetMeleeReloadBonusPercent@GoActor@@QAEMXZ", actor);
            shorter = faster = SkillValue(alacrity, melee, hero);
            faster += 100.0f * Get("?GetMeleeAnimationSpeedBonus@GoBody@@QAEMXZ", body);
        }
        reload = Get("?GetReloadDelay@GoAttack@@QBEMXZ", Part("?GetAttack@Go@@QAEPAVGoAttack@@XZ", item ? item : hero));   // (bare hands: the hero's own)
    }
    const float all = (reload * (1.0f + bonus) + base(blender, nullptr, chore, pose)) / (std::max)(0.2f, 1.0f + shorter * 0.01f) / (std::max)(0.2f, 1.0f + faster * 0.01f);
    return std::isfinite(all) ? (std::min)(4.0f, (std::max)(0.0f, all)) : 0.0f;
}

void Watch(Go hero) {
    static auto const time = Export<Float>("?TimeOfCurrentTimeWarp@Blender@nema@@QAEMXZ");
    Swing& s = g_swing;
    if (IdOf(hero) != s.who) s = Swing(), s.who = IdOf(hero);
    int chore = 0;
    void* const b = Blender(hero, &chore);
    if (!b || !time || (chore != kAttack && chore != kMagic)) {
        // At the end of a swing the game often begins the next one and drops it after a tenth of a second. That was none.
        if (s.running && s.at < kNoBlow) s.until = s.before;
        s.running = false;
        return;
    }
    const float at = time(b, nullptr);
    if (!s.running || (at < s.at - 0.05f && s.at >= kNoBlow)) {   // a new one (each starts twice: the passage from the pose before it is an animation of its own)
        s.pieces = s.running ? s.pieces + 1 : 1;
        s.running = true, s.cut = s.counted = false;
        s.before = s.until;
        // After a cut the game enters the animation a little way in, so its time alone puts the start up to 0.1 s too early. No swing begins before the order it comes from.
        s.start = (std::max)(Ms() - (std::min)(at, 0.1f) * 1000.0, g_ordered);
        s.length = 0;
    }
    if (s.length <= 0) {
        s.length = Length(hero, b, chore);
        s.until = s.start + s.length * 1000.0;
    }
    if (!s.counted && at >= kNoBlow) {
        s.counted = true;
        ++g_swings;
        g_spent += s.length * 1000.0;
        if (s.start < s.before - 60.0) {
            const bool asked = g_ordered > s.last + 150.0;
            ++(asked ? g_early : g_own);
            ds2::log().Detail("movement: swing %u began %.0f ms before the last one was over (%s): %.0f ms after that one began, %.0f ms after the last order, length %.2f, piece %d", g_swings,
                              s.before - s.start, asked ? "after an order" : "by itself", s.start - s.last, s.start - g_ordered, s.length, s.pieces);
        }
        s.last = s.start;
    }
    s.at = at;
}

double Left(Go hero) { return g_swing.who == IdOf(hero) ? g_swing.until - Ms() : 0; }

bool Ours() { return WalkKeysOn() || tp::Behind() || Steering(); }

bool __fastcall HookAttack(void* mind, void* edx, Goid target, int place, int origin, bool hold, Goid weapon, int sub) {
    Go const hero = Ours() ? Hero() : nullptr;
    if (hero && target && MindOf(hero) == mind) {
        static auto const goal = Export<Obj>("?GetFrontActionGoalObject@GoMind@@QAEPBUGoid_@@XZ");
        Watch(hero);
        const double left = Left(hero);
        // Another enemy while the swing at this one is still under way, as a click behind the hero can order at any moment.
        const bool other = g_swing.running && tp::Behind() && ServerLocal() && goal && goal(mind, nullptr) != target;
        const bool again = g_swing.running && tp::Behind() && !ServerLocal();   // (a player who joined does not know whom the hero fights: the swing ends first in any case)
        if (left > 15.0 && (g_swing.cut || other || again) && !tp::PowerReady()) {
            Pos a, b;
            Go const foe = FromId(target);
            const bool far_off = Melee(hero) && foe && PosOf(hero, &a) && PosOf(foe, &b) && Distance(a, b) > 3.5f;   // the walk there takes the time
            if (!far_off) {
                if (!g_waiting.on || g_waiting.target != target) ++g_held;
                g_waiting = {true, IdOf(hero), target, weapon, place, origin, sub, hold};
                ds2::log().Detail("movement: an attack order waits %.0f ms for the end of the swing before it", left);
                return true;
            }
        }
        g_waiting.on = false;
        g_ordered = Ms();
    }
    return g_attack(mind, edx, target, place, origin, hold, weapon, sub);
}

}  // namespace

void SwingCut(Go hero) {   // an order of ours goes out: does it end a swing?
    Watch(hero);
    if (g_swing.running) g_swing.cut = true;
}

void SwingDrop() { g_waiting.on = false; }   // the player walks on

void SwingFrame() {
    if (!Ours()) { g_waiting.on = false; return; }
    Go const hero = Hero();
    if (!hero || !Alive(hero)) { g_waiting.on = false; return; }
    Watch(hero);
    Waiting& w = g_waiting;
    if (!w.on || Left(hero) > 0) return;
    w.on = false;
    Go const foe = FromId(w.target);
    if (w.who != IdOf(hero) || !foe || !Alive(foe)) return;
    ++g_given;
    g_ordered = Ms();
    g_attack(MindOf(hero), nullptr, w.target, w.place, w.origin, w.hold, w.weapon, w.sub);
}

bool Swinging() {
    Go const hero = Hero();
    return hero && (g_swing.running || g_waiting.on || Left(hero) > 0);
}

bool SwingOver() {
    Go const hero = Hero();
    return !hero || Left(hero) <= 15.0;
}

std::string SwingState() {
    Go const hero = Hero();
    char b[280];
    sprintf_s(b, "swing running=%d cut=%d at=%.2f length=%.2f left=%.0f waiting=%d held=%u given=%u swings=%u early=%u spent=%.0f own=%u", g_swing.running, g_swing.cut, g_swing.at,
              g_swing.length, hero ? Left(hero) : 0.0, g_waiting.on, g_held, g_given, g_swings, g_early, g_spent, g_own);
    return b;
}

void SwingInstall() {
    // GoMind::RSAttack, the widest of its four forms, which the other three call: every attack order of a mouse, a pad, the game's scripts and the automatic attack.
    static const BYTE kHead[9] = {0x55, 0x8B, 0xEC, 0x81, 0xEC, 0x84, 0x00, 0x00, 0x00};
    const DWORD at = reinterpret_cast<DWORD>(GetProcAddress(GetModuleHandleA(nullptr), "?RSAttack@GoMind@@QAE_NPBUGoid_@@W4eQPlace@@W4eActionOrigin@@_N0H@Z"));
    if (!at) { ds2::log().Write("SKIP movement: no attack order in this game: a swing can be cut short by walking"); return; }
    g_attack = reinterpret_cast<Attack_t>(ds2::DetourOrChain(at, kHead, sizeof(kHead), reinterpret_cast<void*>(HookAttack), "movement: a swing runs its full length"));
}

}  // namespace widescreen::movement
