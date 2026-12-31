// Who and what is near the hero: enemies, people to talk to, things to use, items on the ground. For choosing a target with a key, and for the tests (`mv near 12`).
#include "movement.h"
#include <algorithm>

namespace widescreen::movement {
namespace {

using namespace ds2::party;

using Is = bool(__fastcall*)(const void* self, void* edx);
struct List { Go *first, *last, *cap; };   // the engine's GopColl: it fills and grows this one, which is kept for the session
using Occupants = bool(__fastcall*)(void* query, void* edx, const Pos* centre, float radius, List* out);
using About = bool(__fastcall*)(const void* mind, void* edx, Go other);

bool Ask(const char* name, const void* self) {
    if (!self) return false;
    Is const f = Export<Is>(name);
    return f && f(self, nullptr);
}

bool Query(Occupants f, void* query, const Pos* centre, float radius, List* out) {
    __try {
        out->last = out->first;
        return f(query, nullptr, centre, radius, out);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

}  // namespace

bool IsEnemy(Go hero, Go other) {
    static auto const enemy = Export<About>("?IsEnemy@GoMind@@QBE_NPBVGo@@@Z");
    Mind const mind = MindOf(hero);
    return mind && other && enemy && Ask("?HasActor@Go@@QBE_NXZ", other) && Alive(other) && Ask("?GetIsVisible@GoAspect@@QBE_NXZ", AspectOf(other)) && enemy(mind, nullptr, other);
}

std::vector<Thing> Around(Go hero, float radius) {
    static auto const occupants = Export<Occupants>("?GetOccupantsInSphere@AIQuery@@QAE_NABUSiegePos@@MAAUGopColl@@@Z");
    static List found{};
    static bool broken = false;
    std::vector<Thing> r;
    Pos here;
    void* const query = One("?FUBI_GetClassSingleton@AIQuery@@CAPAV1@XZ");
    if (broken || !occupants || !query || !hero || !PosOf(hero, &here)) return r;
    if (!Query(occupants, query, &here, radius, &found)) return r;
    if (!found.first || found.last < found.first || !Readable(found.first, (found.last - found.first) * sizeof(Go))) return r;
    for (Go* p = found.first; p != found.last && r.size() < 200; ++p) {
        Go const go = *p;
        if (!go || go == hero || !Readable(go, 0x90) || Ask("?IsScreenPartyMember@Go@@QBE_NXZ", go)) continue;
        void* const body = AspectOf(go);
        if (!body || !Ask("?GetIsVisible@GoAspect@@QBE_NXZ", body)) continue;
        Thing t;
        t.id = IdOf(go);
        const bool actor = Ask("?HasActor@Go@@QBE_NXZ", go);
        if (IsEnemy(hero, go)) t.kind = Thing::Enemy;
        else if (actor && Alive(go) && Ask("?HasConversation@Go@@QBE_NXZ", go)) t.kind = Thing::Person;
        else if (!actor && Ask("?IsUsable@Go@@QBE_NXZ", go)) t.kind = Thing::Object;
        else if (!actor && Ask("?HasGui@Go@@QBE_NXZ", go)) t.kind = Thing::Item;
        else continue;
        Pos at;
        float x, z;
        if (!t.id || !PosOf(go, &at) || !Between(here, at, &x, &z)) continue;
        t.metres = std::sqrt(x * x + z * z);
        t.yaw = std::atan2(x, z);
        r.push_back(t);
    }
    std::sort(r.begin(), r.end(), [](const Thing& a, const Thing& b) { return a.metres < b.metres; });
    return r;
}

namespace {
// Nothing in the way between the two? GoMind::IsLosClear (0x84ac68, src/go/go_mind_84ac68.cpp). A player who joined gets the same answer as the host (tools/movepair.py
// compares them). It reads the terrain, like the rays in heroes.h: guarded in the same way.
using Sight_t = bool(__fastcall*)(Mind, void*, Go);
bool GuardedSight(Sight_t f, Mind mind, Go go) {
    __try {
        return f(mind, nullptr, go);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        ++ds2::party::g_groundFaults;
        return false;
    }
}
}  // namespace
bool Sees(Go hero, Go other) {
    static auto const clear = Export<Sight_t>("?IsLosClear@GoMind@@QBE_NPAVGo@@@Z");
    Mind const mind = MindOf(hero);
    return !clear || !mind || !other || GuardedSight(clear, mind, other);
}
// Only walls and the ground count here (AIQuery::IsLosClear, 0x839d7b), as for a player who looks at the screen. The test above is the one before a blow: there somebody who stands
// between the two hides the enemy behind, and Tab stayed on the nearest enemy of a group.
namespace {
using View_t = bool(__fastcall*)(void*, void*, Go, Go);
bool GuardedView(View_t f, void* query, Go a, Go b) {
    __try {
        return f(query, nullptr, a, b);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        ++ds2::party::g_groundFaults;
        return false;
    }
}
}  // namespace
bool InView(Go hero, Go other) {
    static auto const clear = Export<View_t>("?IsLosClear@AIQuery@@QBE_NPBVGo@@0@Z");
    void* const query = One("?FUBI_GetClassSingleton@AIQuery@@CAPAV1@XZ");
    return !clear || !query || !hero || !other || GuardedView(clear, query, hero, other);
}

Goid NextEnemy(Go hero, Goid chosen, bool back) {
    static std::vector<Goid> round;   // the ones this run of presses had
    static DWORD last = 0;
    const DWORD now = GetTickCount();
    if (!chosen || now - last > 6000 || round.empty() || round.back() != chosen) round.clear();
    last = now;
    if (back && round.size() > 1) {
        round.pop_back();
        if (Go const go = FromId(round.back()))
            if (Alive(go)) return round.back();
    }
    Pos pos;
    float look = 0;
    const bool seen = hero && PosOf(hero, &pos) && CameraYaw(pos.node(), &look);
    std::vector<Goid> view, rest;
    for (const Thing& t : Around(hero, 25))
        if (t.kind == Thing::Enemy && InView(hero, FromId(t.id))) {
            if (!seen || std::fabs(Wrap(t.yaw - look)) <= 60 * kDeg) view.push_back(t.id);
            else if (rest.empty() || t.metres < 10) rest.push_back(t.id);
        }
    view.insert(view.end(), rest.begin(), rest.end());   // those the camera does not look at come last: the ones close by, or the nearest
    for (int pass = 0; pass < 2; ++pass) {
        for (Goid id : view)
            if (id != chosen && std::find(round.begin(), round.end(), id) == round.end()) return round.push_back(id), id;
        round.clear();               // all had their turn: from the nearest again
    }
    return view.empty() ? nullptr : chosen;
}

std::string Near(Go hero, float radius) {   // goid kind metres degrees-to-the-right-of-the-facing template;
    static auto const name = Export<const char*(__fastcall*)(const void*, void*)>("?GetTemplateName@Go@@QBEPBDXZ");
    static const char* const kKind[] = {"enemy", "person", "object", "item"};
    std::string r;
    Pos pos;
    float face = 0;
    if (!hero || !PosOf(hero, &pos)) return "no hero";
    FaceOf(hero, &face);
    for (const Thing& t : Around(hero, radius)) {
        char b[160];
        Go const go = FromId(t.id);
        const char* const n = name && go ? name(go, nullptr) : "";
        sprintf_s(b, "%08lX %s %.1f %.0f %.80s%s;", reinterpret_cast<unsigned long>(t.id), kKind[t.kind], t.metres, -Right() * Wrap(t.yaw - face) / kDeg, n && Readable(n, 1) ? n : "",
                  t.kind != Thing::Enemy ? "" : !InView(hero, go) ? " hidden" : !Sees(hero, go) ? " behind" : "");
        if (r.size() + std::strlen(b) > 900) break;
        r += b;
    }
    return r.empty() ? "nothing" : r;
}

}  // namespace widescreen::movement
