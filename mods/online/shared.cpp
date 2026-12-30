// See shared.h. Steam v2.3 addresses; the engine's classes: include/game/go_aspect.h, rules.h, time_of_day.h.
//
// A world event is a monster that every client in the region simulates for itself: it walks and strikes in each world on its own. Only its life is one for all.
// The service owns that number. The copy here has kScale times the life, so that no single hero can bring it down on their own (and collect its loot again and
// again); what it loses between two looks is this player's damage and is reported (EVENT_HIT), and what the service sends back (EVENT, up to four times a second
// in a fight) sets the copy's life. When the service says that it is defeated, the copy dies by the hand of every player who really helped, with the monster's
// whole experience and its loot for each of them; for a mere onlooker it vanishes.
#include "shared.h"
#include "chat.h"
#include "engine.h"
#include "ghost.h"
#include "../common/patch.h"
#include <algorithm>
#include <cmath>
#include <map>

namespace shared {
namespace {

enum Phase : unsigned { Running = 1, Won = 2, Over = 3 };
struct Ev {
    std::string title, model, map, region;
    uint32_t node = 0, life = 0, full = 0;
    float x = 0, y = 0, z = 0;
    unsigned fighters = 0;
    const void* goid = nullptr;
    LONGLONG tried = 0, sent = 0, died = 0, old = 0;
    unsigned signing = 0;                // the connection that spoke of it last
    float last = 0, most = 0;            // the copy's life and its full life at the last look
    double pending = 0;                  // damage that is not reported yet
    double done = 0;                     // this player's damage in all
    bool near_ = false;                  // its being here has been told
    int quarter = 4;                     // of its life, for the lines in the chat
};
std::map<uint32_t, Ev> g_events;
constexpr float kScale = 50;
constexpr double kHelped = 0.01;         // of the full life: less is a mere onlooker

struct Tod { float perMinute, passed; uint32_t hour, minute; };       // TimeOfDay (slot 0xbcb2f4): Update 0x8e84fc adds a minute every perMinute seconds
Tod* Day() { return eng::Slot<Tod*>(0xbcb2f4); }
int g_clock = -1;                        // minutes of the world's day when the service said so
LONGLONG g_clockAt;
float g_ownRate;                         // the game's own seconds per minute, while ours is set

void* GoOf(const void* goid) {
    static auto go = eng::Export<void*(__thiscall*)(const void*)>("?GetGo@Goid_@@ABEPAVGo@@XZ");
    return goid && go ? go(goid) : nullptr;
}
BYTE* AspectOf(void* go) { return go ? eng::At<BYTE*(__thiscall*)(void*)>(0x4125e9)(go) : nullptr; }     // Go::GetAspect
float& Life(BYTE* aspect) { return *reinterpret_cast<float*>(aspect + 0x70); }
float MaxLife(BYTE* aspect) { return *reinterpret_cast<float*>(aspect + 0x6c); }
int LifeState(BYTE* aspect) { return *reinterpret_cast<int*>(aspect + 0x64); }                           // 1 conscious, 2 unconscious, the rest dead or gone
void ChangeLife(const void* by, const void* goid, float d) { eng::At<void(__thiscall*)(void*, const void*, const void*, float)>(0x4086ca)(eng::Slot<void*>(0xbcb280), by, goid, d); }

void Remove(Ev& e) { ghosts::Remove(e.goid); e.goid = nullptr; }
void Report(uint32_t id, Ev& e) {
    if (e.pending < 1) return;
    const uint32_t d = static_cast<uint32_t>((std::min)(e.pending, 1e6));
    world::Send(world::kEventHit, world::Out().U32(id).U32(d));
    e.pending = 0;
    e.sent = eng::Ticks();
    e.done += d;
}
void SetLife(BYTE* aspect, float now, float full) {
    if (full > 0) for (DWORD set : {0x8443ceu, 0x8443bbu}) eng::At<void(__thiscall*)(void*, float)>(set)(aspect, full);      // SSetNaturalMaxLife, SSetMaxLife
    eng::At<void(__thiscall*)(void*, float)>(0x84118e)(aspect, now);                                                         // SetCurrentLife
}
void Follow(Ev& e, BYTE* aspect, bool full) {                       // the copy's share of its life becomes the shared one
    if (full) SetLife(aspect, e.full * kScale, e.full * kScale);
    e.most = MaxLife(aspect);
    SetLife(aspect, (std::max)(1.0f, e.most * e.life / e.full), 0);
    e.last = Life(aspect);
}
// What this player has done since the last look. The engine works out a monster's full life again whenever something about it changes (first in the frame after its birth:
// 15000 became 12000) and cuts its life to that; this is nobody's blow.
void Look(Ev& e, BYTE* aspect) {
    if (MaxLife(aspect) != e.most) { Follow(e, aspect, false); return; }
    const float life = Life(aspect);
    if (life < e.last) e.pending += e.last - life;
    e.last = life;
}
// It falls by this player's hand: the script of the game's rules counts the experience as for a last blow that takes the whole life.
void Fall(Ev& e, BYTE* aspect, void* hero) {
    const void* me = eng::At<const void*(__thiscall*)(void*)>(0x4125bb)(hero);                                              // Go::GetGoid
    void* rules = eng::Slot<void*>(0xbcb280);
    const float full = static_cast<float>(e.full);
    SetLife(aspect, full, full);
    const double xp = eng::At<double(__thiscall*)(void*, const void*, const void*, const void*, double)>(0x816ee0)(rules, e.goid, me, me, full);         // CalculateExperience
    if (xp > 0) eng::At<void(__thiscall*)(void*, const void*, const void*, const void*, double)>(0x816110)(rules, me, e.goid, me, xp);                    // SAwardExperience
    ChangeLife(me, e.goid, -(full + 1));
    ds2::log().Write("shared: %s falls: %.0f of %u damage was ours, %.0f experience, life state %d", e.title.c_str(), e.done, e.full, xp, LifeState(aspect));
}
void Appear(uint32_t id, Ev& e) {
    e.tried = eng::Ticks();
    e.goid = ghosts::Monster(e.model.c_str(), e.node, e.x, e.y, e.z);
    void* go = GoOf(e.goid);
    BYTE* aspect = AspectOf(go);
    if (!aspect) { e.goid = nullptr; return; }
    static auto common = eng::Export<void*(__thiscall*)(void*)>("?GetCommon@Go@@QAEPAVGoCommon@@XZ");
    eng::Str title(e.title.c_str());
    if (void* c = common ? common(go) : nullptr) eng::At<void(__thiscall*)(void*, const void*)>(0x40a42d)(c, title.p());      // SSetScreenName
    e.sent = 0;
    e.died = 0;
    Follow(e, aspect, true);
    ds2::log().Write("shared: %s (event %u) is here as %s goid %p, life %u of %u (%.0f of %.0f)", e.title.c_str(), id, e.model.c_str(), e.goid, e.life, e.full, Life(aspect), MaxLife(aspect));
}

}  // namespace

void Event(world::In& in, const std::string& region) {
    const uint32_t id = in.U32();
    const unsigned phase = in.U8();
    in.S8();
    Ev n;
    n.title = in.S16(); n.model = in.S8(); n.map = in.S8(); n.region = in.S8();
    n.node = in.U32();
    n.x = in.F32(); n.y = in.F32(); n.z = in.F32();
    n.life = in.U32(); n.full = in.U32();
    in.U32();
    n.fighters = in.U16();
    const std::string text = in.S16();
    if (in.bad || !n.full || !std::isfinite(n.x) || !std::isfinite(n.y) || !std::isfinite(n.z)) return;
    const bool known = g_events.count(id) != 0;
    Ev& e = known ? g_events[id] : (g_events[id] = n);
    if (!known && phase == Running) { chat::Show(text, chat::kEvent); ds2::log().Write("shared: event %u: %s in %s, life %u of %u", id, n.title.c_str(), n.region.c_str(), n.life, n.full); }
    e.life = n.life; e.fighters = n.fighters;
    e.signing = world::Signings();
    BYTE* aspect = AspectOf(GoOf(e.goid));
    const bool more = e.full != n.full;
    e.full = n.full;
    if (phase == Running) {
        if (aspect && LifeState(aspect) == 1) { Look(e, aspect); Follow(e, aspect, more); }
        const int q = static_cast<int>(std::ceil(4.0 * e.life / e.full));
        if (q < e.quarter && q > 0 && e.region == region) {
            static const char* const left[] = {"", "a quarter", "half", "three quarters"};
            chat::Show(e.title + ": " + left[q] + " of its life is left" + (e.fighters > 1 ? ", " + std::to_string(e.fighters) + " players are fighting it." : "."), chat::kEvent);
        }
        e.quarter = q;
        return;
    }
    chat::Show(text, chat::kEvent);
    ds2::log().Write("shared: event %u is over (%u): %s", id, phase, text.c_str());
    void* hero = ghosts::Hero();
    if (aspect && hero && phase == Won && e.done >= kHelped * e.full && LifeState(aspect) == 1) Fall(e, aspect, hero);        // the corpse and what it drops belong to the world now
    else if (e.goid) Remove(e);
    g_events.erase(id);
}

void Clock(world::In& in, bool use) {
    const unsigned minutes = in.U16(), perHour = in.U16();
    if (in.bad || !use || perHour < 10) return;
    g_clock = static_cast<int>(minutes % 1440);
    g_clockAt = eng::Ticks();
    Tod* day = Day();
    if (!day) return;
    if (!g_ownRate) g_ownRate = day->perMinute;
    day->perMinute = perHour / 60.0f;
}

void Tick(const std::string& region) {
    Tod* day = Day();
    if (g_clock >= 0 && day && g_ownRate) {                                // the game pauses, the world does not
        const int now = (g_clock + static_cast<int>(eng::SecondsSince(g_clockAt) / day->perMinute)) % 1440, here = static_cast<int>(day->hour * 60 + day->minute);
        const int off = std::abs(now - here);
        if ((std::min)(off, 1440 - off) > 2) eng::At<void(__thiscall*)(void*, uint32_t, uint32_t)>(0x8e8043)(day, now / 60, now % 60);       // RCSetTime
    }
    for (auto it = g_events.begin(); it != g_events.end();) {               // after a new sign-in the service names what runs: what it does not name ended meanwhile
        Ev& e = it->second;
        if (e.signing == world::Signings()) e.old = 0;
        else if (!e.old) e.old = eng::Ticks();
        else if (eng::SecondsSince(e.old) > 5) { if (e.goid) Remove(e); it = g_events.erase(it); continue; }
        ++it;
    }
    for (auto& kv : g_events) {
        Ev& e = kv.second;
        if (e.region != region) { if (e.goid) Remove(e); e.near_ = false; e.pending = 0; continue; }
        if (!e.near_) { e.near_ = true; chat::Show(e.title + " is somewhere here. Its life is one for all players: whoever hurts it helps.", chat::kEvent); }
        BYTE* aspect = AspectOf(GoOf(e.goid));
        if (!aspect) {
            e.goid = nullptr;
            if (!e.tried || eng::SecondsSince(e.tried) > 1) Appear(kv.first, e);      // its ground is not loaded yet: later again
            continue;
        }
        Look(e, aspect);
        if (!e.sent || eng::SecondsSince(e.sent) > 0.4) Report(kv.first, e);
        if (LifeState(aspect) == 1) { e.died = 0; continue; }
        if (!e.died) e.died = eng::Ticks();                                 // it fell here, and the service counts on (its limit for one player's damage): a new one
        else if (eng::SecondsSince(e.died) > 5) Remove(e);
    }
}

void Stop() {
    for (auto& kv : g_events) if (kv.second.goid && eng::WorldState() == eng::kWsSpIngame) Remove(kv.second);
    g_events.clear();
    if (Tod* day = Day()) if (g_ownRate) day->perMinute = g_ownRate;
    g_ownRate = 0;
    g_clock = -1;
}

}  // namespace shared
