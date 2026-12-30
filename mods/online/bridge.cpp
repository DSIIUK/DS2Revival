// Lifts and moving bridges in the MMO.
//
// Every player has a world of their own, and with it their own bridges. A place is sent as "this node, here on it"; on a bridge the node itself travels. Seen by
// the others, whose bridge had not moved, such a person stood still at the start and then vanished (Eirulan's rope bridges, found by the owner on 2026-12-29).
//
// Two parts:
//   * the sender turns a place on a bridge into the same place seen from the nearest landing (connect_node of the elevator's component). A landing does not
//     move, so the way across is right in every game, whatever its own bridges do, also for a lift outside a town and for a plugin that does not know the rest;
//   * the watcher's own bridge makes the same trip in a town: the bridge that waits where the person starts gets the message the lever sends, and so does its
//     twin on the other side (the pairs of Eirulan change places). The person then stands on that bridge until it arrives. Both are left alone while somebody
//     of the own party stands on one of them, and outside towns always: lifts there belong to quests.
//
// A bridge at the far landing is loaded but not awake (outside the world frustum of the hero): the game does not deliver WE_REQ_ACTIVATE to it, and its script
// may still wait for WE_ENTERED_WORLD. For that moment the "only in the frustum" flag of the two events is taken off in the table of event traits (0xbe4214,
// 8 bytes per event, flags at +4); the end of the trip (WE_TERRAIN_TRANSITION_DONE) has no such flag, so the script always finishes.
#include "../common/plugin.h"
#include "bridge.h"
#include "engine.h"
#include <algorithm>
#include <cmath>
#include <cstring>
#include <map>
#include <vector>

namespace {

using Goid = const void*;
using Single = void*(__cdecl*)();
Single g_goDb;
int(__thiscall* g_occupants)(void*, const uint32_t*, void*);
void*(__fastcall* g_goOf)(Goid);
Goid(__thiscall* g_goidOf)(void*);
Goid(__thiscall* g_findScid)(void*, uint32_t);
int(__thiscall* g_int)(void*, const char*, const char*, int);
bool(__thiscall* g_has)(void*, const char*);
bool(__thiscall* g_ours)(void*);
bool(__thiscall* g_awake)(void*);
bool(__cdecl* g_inTransition)(const uint32_t*);
int(__cdecl* g_event)(const char*);
void(__cdecl* g_send)(int, Goid, Goid, uint32_t);
bool g_ok = false;
int g_activate = 0, g_entered = 0;

constexpr DWORD kTraits = 0xbe4214;
constexpr uint32_t kOnlyInFrustum = 8;
constexpr float kOnIt = 4.5f;            // a person this near to the middle of a bridge stands on it (the baskets of Eirulan are 4.3 m wide and 7 m long)
constexpr float kOtherSide = 12.f;

uint32_t Swapped(uint32_t v) { return _byteswap_ulong(v); }    // the map files write a node's number the other way round
float Dist(const float* a, const float* b) { const float x = a[0] - b[0], y = a[1] - b[1], z = a[2] - b[2]; return std::sqrt(x * x + y * y + z * z); }
bool Origin(uint32_t node, float* out) { const uint32_t n[2] = {node, 0}; const float zero[3] = {}; return frames::World(n, zero, out); }
bool Moving(uint32_t node) { const uint32_t n[2] = {node, 0}; return g_inTransition(n); }
void* GoOf(Goid id) { return id ? g_goOf(id) : nullptr; }

// What stands on a node. The engine appends to its own kind of vector (first, last, end of room): it gets room enough that it never has to grow it.
std::vector<void*> On(uint32_t node) {
    static Goid room[4096];
    Goid* list[4] = {room, room, room + 4096, nullptr};
    const uint32_t n[2] = {node, 0};
    std::vector<void*> out;
    void* db = g_goDb();
    if (!db) return out;
    g_occupants(db, n, list);
    for (Goid* p = list[0]; p != list[1]; ++p) if (void* go = GoOf(*p)) out.push_back(go);
    return out;
}

// The kinds of lifts whose landings are known by name; the others stay as they are (two of a kind, together 22 of 394 on the map).
struct Kind { const char* name; const char* landing[4]; };
constexpr Kind kKinds[] = {
    {"elevator_2s_1c_2n", {"connect_node_level1", "connect_node_level2"}},
    {"elevator_2s_1c_1n", {"connect_node"}},
    {"elevator_2s_1c_1n_act_deact", {"connect_node"}},
    {"elevator_2s_2c_2n", {"connect_node_level1", "connect_node_level2", "additional_node_level1", "additional_node_level2"}},
    {"elevator_2s_2c_1n", {"connect_node", "additional_node_level1", "additional_node_level2"}},
    {"elevator_msg_controlled", {"connect_node", "additional_node_level1", "additional_node_level2"}},
};

struct Lift { bool is = false; uint32_t node = 0, landing[4] = {}; };
Lift LiftOf(void* go) {
    Lift l;
    for (const Kind& k : kKinds) {
        if (!g_has(go, k.name)) continue;
        l.node = Swapped(g_int(go, k.name, "elevator_node", 0));
        for (int i = 0; i < 4 && k.landing[i]; ++i) l.landing[i] = Swapped(g_int(go, k.name, k.landing[i], 0));
        l.is = l.node != 0 && l.landing[0] != 0;
        return l;
    }
    return l;
}

struct Known { Lift lift; LONGLONG at = 0; };
std::map<uint32_t, Known> g_known;       // nodes the hero stood on
const Lift& LiftAt(uint32_t node) {
    Known& k = g_known[node];
    if (k.lift.is || (k.at && eng::SecondsSince(k.at) < 2)) return k.lift;
    k.at = eng::Ticks();
    for (void* go : On(node)) {
        const Lift l = LiftOf(go);
        if (l.is && l.node == node) { k.lift = l; break; }
    }
    return k.lift;
}

struct Trip {
    bool crossing = false;               // the person crosses, as of the last frame
    bool on = false, started = false;    // on our own bridge; it has started to move
    uint32_t node = 0;
    float at[3] = {}, heading = 0;
    LONGLONG t0 = 0;
};
std::map<uint32_t, Trip> g_trips;

bool OursOn(uint32_t node) {
    for (void* go : On(node)) if (g_ours(go)) return true;
    return false;
}

void Send(int event, Goid from, Goid to, uint32_t data) {
    uint32_t& flags = eng::Slot<uint32_t*>(kTraits)[event * 2 + 1];
    const uint32_t before = flags;
    flags &= ~kOnlyInFrustum;
    g_send(event, from, to, data);
    flags = before;
}

// The message of the lever. A bridge that is not awake may never have been: its script gets the event it waits for first; one that has been awake ignores it.
void Start(void* lift, Goid lever) {
    const Goid to = g_goidOf(lift);
    if (!g_awake(lift)) Send(g_entered, lever, to, 0);
    Send(g_activate, lever, to, static_cast<uint32_t>(reinterpret_cast<uintptr_t>(lever)));
}

// Both ends of its way are placed in this world; else its hero is too far away to see it, and the bridge would leave the loaded part of the map on its way.
bool Whole(const Lift& l) {
    for (uint32_t n : l.landing) if (n && !frames::Placed(n)) return false;
    return true;
}

// A person at `at` of the landing, as a place on our own bridge `node`; the distance from its middle comes back. The two bridges of a pair run side by side and change ends:
// where the person rides on the one, ours may be waiting as the other (Eirulan: baskets of 4.3 by 7 m, their middles 4.7 m apart). The place is then moved over by the
// distance of the two from each other, without the part of it that lies along the ride. The way across is a little slanted, so that is up to 1 m off, but never outside.
float Aboard(uint32_t node, const uint32_t* nodes, int n, const uint32_t* landing, float* at, float& heading) {
    static const float middle[3] = {};
    const uint32_t to[2] = {node, 0};
    if (!frames::Into(to, landing, at, heading)) return 1e9f;
    float best = Dist(at, middle);
    const float own[3] = {at[0], at[1], at[2]};
    for (int i = 0; i < n; ++i) {
        const uint32_t other[2] = {nodes[i], 0};
        float lane[3] = {}, turned = 0;
        if (nodes[i] == node || !frames::Into(to, other, lane, turned)) continue;
        lane[std::fabs(lane[0]) < std::fabs(lane[2]) ? 2 : 0] = 0;
        float moved[3] = {own[0] - lane[0], own[1], own[2] - lane[2]};
        const float d = Dist(moved, middle);
        if (d >= best) continue;
        best = d;
        for (int k : {0, 2}) at[k] = std::clamp(moved[k], k ? -3.2f : -1.8f, k ? 3.2f : 1.8f);
    }
    return best;
}

const char* TakeAlong(Trip& t, const uint32_t* landing, const float* at, float heading) {
    float here[3], origin[3];
    if (!frames::World(landing, at, here)) return "its landing is not loaded";
    bool lever = false;
    for (void* go : On(landing[0])) {
        if (!g_has(go, "on_off_lever")) continue;
        lever = true;
        static const char* const kFields[] = {"on_scid", "on_scid_2", "on_scid_3", "on_scid_4"};
        void* lifts[4] = {};
        uint32_t nodes[4] = {};
        bool whole[4] = {};
        int n = 0, mine = -1;
        for (const char* f : kFields) {
            const uint32_t scid = g_int(go, "on_off_lever", f, 0);
            void* l = scid ? GoOf(g_findScid(g_goDb(), scid)) : nullptr;
            const Lift lift = l ? LiftOf(l) : Lift{};
            if (!lift.is || !Origin(lift.node, origin)) continue;
            lifts[n] = l; whole[n] = Whole(lift); nodes[n++] = lift.node;
        }
        float best = kOnIt;
        for (int i = 0; i < n; ++i) {
            float place[3] = {at[0], at[1], at[2]}, turned = heading;
            const float d = Aboard(nodes[i], nodes, n, landing, place, turned);
            if (d >= best) continue;
            best = d; mine = i;
            std::memcpy(t.at, place, sizeof(t.at));
            t.heading = turned;
        }
        if (mine < 0) continue;
        if (!whole[mine]) return "too far away";
        if (Moving(nodes[mine])) return "ours is on its way already";
        for (int i = 0; i < n; ++i) if (OursOn(nodes[i])) return "somebody of the own party stands on it";
        const Goid from = g_goidOf(go);
        Start(lifts[mine], from);
        for (int i = 0; i < n; ++i)
            if (i != mine && whole[i] && Origin(nodes[i], origin) && Dist(origin, here) > kOtherSide && !Moving(nodes[i])) Start(lifts[i], from);
        t.on = true; t.started = false; t.node = nodes[mine]; t.t0 = eng::Ticks();
        return nullptr;
    }
    return lever ? "ours is on the other side" : "no lever at that landing";
}

template <class T> bool Need(T& slot, const char* name) {
    slot = eng::Export<T>(name);
    if (!slot) ds2::log().Write("bridge: export missing: %s", name);
    return slot != nullptr;
}

}  // namespace

namespace bridge {

bool Install() {
    bool ok = Need(g_goDb, "?FUBI_GetClassSingleton@GoDb@@CAPAV1@XZ");
    ok &= Need(g_occupants, "?GetNodeOccupants@GoDb@@QBEHABVdatabase_guid@siege@@AAUGoidColl@@@Z");
    ok &= Need(g_goOf, "?GetGo@Goid_@@ABEPAVGo@@XZ");
    ok &= Need(g_goidOf, "?GetGoid@Go@@QBEPBUGoid_@@XZ");
    ok &= Need(g_findScid, "?FindGoidByScid@GoDb@@QBEPBUGoid_@@PBUScid_@@@Z");
    ok &= Need(g_int, "?GetComponentInt@Go@@QAEHPBD0H@Z");
    ok &= Need(g_has, "?HasComponent@Go@@QBE_NPBD@Z");
    ok &= Need(g_ours, "?IsScreenPartyMember@Go@@QBE_NXZ");
    ok &= Need(g_awake, "?IsInAnyWorldFrustum@Go@@QBE_NXZ");
    ok &= Need(g_inTransition, "?IsNodeInTransition@@YA_NABVdatabase_guid@siege@@@Z");
    ok &= Need(g_event, "?FromString@@YA?AW4eWorldEvent@@PBD@Z");
    ok &= Need(g_send, "?SSendWorldMessage@@YAXW4eWorldEvent@@PBUGoid_@@1K@Z");
    return g_ok = ok;
}

bool FromLanding(uint32_t* node, float* at, float& heading, bool& moving) {
    moving = false;
    if (!g_ok) return false;
    const Lift& l = LiftAt(node[0]);
    if (!l.is) return false;
    float here[3], origin[3];
    if (!frames::World(node, at, here)) return false;
    static uint32_t last = 0;            // the landing does not change to and fro in the middle
    float best = 1e9f;
    uint32_t to[2] = {};
    for (uint32_t n : l.landing) {
        if (!n || !Origin(n, origin)) continue;
        const float d = Dist(origin, here) - (n == last ? 4.f : 0.f);
        if (d < best) { best = d; to[0] = n; }
    }
    if (!to[0] || !frames::Into(to, node, at, heading)) return false;
    last = to[0];
    moving = Moving(node[0]);
    node[0] = to[0]; node[1] = to[1];
    return true;
}

bool Ride(uint32_t id, bool crossing, bool town, uint32_t* node, float* at, float& heading) {
    if (!g_ok) return crossing;
    auto it = g_trips.find(id);
    if (it == g_trips.end()) {
        if (!crossing) return false;
        it = g_trips.emplace(id, Trip{}).first;
    }
    Trip& t = it->second;
    if (crossing && !t.crossing) {
        if (!g_activate) { g_activate = g_event("we_req_activate"); g_entered = g_event("we_entered_world"); }
        const char* why = town ? TakeAlong(t, node, at, heading) : "not in a town";
        ds2::log().Write("bridge: %u crosses; our own bridge %s%s", id, why ? "stays: " : "goes along", why ? why : "");
    }
    t.crossing = crossing;
    if (t.on) {
        const bool moving = Moving(t.node);
        if (moving) t.started = true;
        if (!moving && (t.started || eng::SecondsSince(t.t0) > 1.5)) t.on = false;
    }
    if (t.on) {
        node[0] = t.node; node[1] = 0;
        std::memcpy(at, t.at, sizeof(t.at));
        heading = t.heading;
        return true;
    }
    if (!crossing) g_trips.erase(it);
    return crossing;
}

void Forget() { g_trips.clear(); g_known.clear(); }

}  // namespace bridge
