// Lifts. The lever of a lift has six places to stand (its "gather points"): on use every member is sent to a free one, the lever waits until they have arrived, and
// the lift leaves. A member for whom the game finds no free place gets no order and stays behind. For a party of more than six the game is then asked once
// more, with the places between the original ones added; whether one can stand there, and whether somebody does, is decided by the game as before.
// The way there is planned by a second function, which looks for a free one of the six places by itself and, with all six taken, walks to the lever: to the edge
// of the platform. It gets the place the member was given.
#include "../common/plugin.h"
#include "party.h"
#include <algorithm>
#include <cmath>
#include <cstring>
#include <vector>

namespace party {
namespace {

struct Pos { float x, y, z; DWORD pad; DWORD node; DWORD rest[5]; };   // SiegePos: a position within a node of the terrain
static_assert(sizeof(Pos) == 40);
struct Places { Pos *first, *last, *end; };

using FreePlace = bool(__fastcall*)(void* self, void*, DWORD actor, DWORD target, Pos* out);
using PlacesOf = int(__fastcall*)(void* placement, void*, Places* out);
using Add = void(__fastcall*)(Places* list, void*, const Pos* pos);
FreePlace g_freePlace;
PlacesOf g_placesOf;
Add g_add;
void*(__fastcall* g_parent)(void* go, void*);
using Crowded = bool(__fastcall*)(void* plan, void*, const Pos* pos, DWORD actor, int, int, int, int, float width);
Crowded g_crowded;
// Main thread only, like everything that hands out orders. After the game's own round: between the places, then closer and closer to the ones already given out.
enum Round { Own, Between, Close, Closer, Closest, Anywhere } g_round;
constexpr float kApart[] = {.1f, .5f, .5f, .35f, .2f, 0};   // metres
struct Given { DWORD actor, target, at; Pos pos; };
std::vector<Given> g_given;
constexpr DWORD kOneOrder = 3000, kOnTheWay = 60000;   // ms: so long a place counts as taken for the others, and so long its owner may walk there
float Apart(const Pos& a, const Pos& b) { return a.node != b.node ? 1000.f : std::sqrt((a.x - b.x) * (a.x - b.x) + (a.y - b.y) * (a.y - b.y) + (a.z - b.z) * (a.z - b.z)); }

int PartyOf(DWORD actor) {
    void* go = GoOf(actor);
    return go ? MembersOf(g_parent(go, nullptr)) : 0;
}

int __fastcall HookPlaces(void* placement, void*, Places* out) {
    const int n = g_placesOf(placement, nullptr, out);
    if (g_round == Own || n < 2 || n > 16) return n;
    Pos own[16];
    std::memcpy(own, out->first, n * sizeof(Pos));
    for (int i = 0; i < n; ++i)
        for (int k = i + 1; k < n; ++k) {
            const float dx = own[k].x - own[i].x, dy = own[k].y - own[i].y, dz = own[k].z - own[i].z, far2 = dx * dx + dz * dz;
            if (own[i].node != own[k].node || far2 > 16.f || std::fabs(dy) > .5f) continue;   // the places of one platform
            Pos p = own[i];
            p.x += dx / 2, p.y += dy / 2, p.z += dz / 2;
            g_add(out, nullptr, &p);
        }
    return static_cast<int>(out->last - out->first);
}

// The original places are more than a metre apart, twice the width of a character. In between it is half of that: the width of the one who comes is left out.
// (The game looks where the others stand or walk to. Within one order it does not know the latter for everyone yet: two would get the same place and be in
// each other's way at the door. So the places given out in this order count as well.)
bool __fastcall HookCrowded(void* plan, void*, const Pos* pos, DWORD actor, int a, int b, int c, int d, float width) {
    if (g_round <= Between && g_crowded(plan, nullptr, pos, actor, a, b, c, d, g_round == Own ? width : .02f)) return true;
    for (const Given& g : g_given)
        if (g.actor != actor && GetTickCount() - g.at < kOneOrder && Apart(g.pos, *pos) < kApart[g_round]) return true;
    return false;
}

bool __fastcall HookFreePlace(void* self, void*, DWORD actor, DWORD target, Pos* out) {
    bool found = g_freePlace(self, nullptr, actor, target, out);
    if (PartyOf(actor) <= kStock) return found;
    const DWORD now = GetTickCount();
    g_given.erase(std::remove_if(g_given.begin(), g_given.end(), [&](const Given& g) { return g.actor == actor || g.target != target || now - g.at > kOnTheWay; }), g_given.end());
    for (int round = Between; round <= Anywhere && !found; ++round)   // rather close together than left behind
        g_round = static_cast<Round>(round), found = g_freePlace(self, nullptr, actor, target, out);
    g_round = Own;
    if (found) g_given.push_back({actor, target, now, *out});
    return found;
}

// The way to a target with places: only the member's own one is offered, and it is free for its owner.
using Approach = int(__fastcall*)(void* self, void*, DWORD actor, DWORD target, float range, DWORD flags, int kind);
Approach g_approach;
Given g_mine;
const Given* g_walks;   // who is on the way just now: g_mine or nobody
int __fastcall HookApproach(void* self, void*, DWORD actor, DWORD target, float range, DWORD flags, int kind) {
    if (PartyOf(actor) > kStock)
        for (const Given& g : g_given)
            if (g.actor == actor && g.target == target && GetTickCount() - g.at < kOnTheWay) g_mine = g, g_walks = &g_mine;
    const int r = g_approach(self, nullptr, actor, target, range, flags, kind);
    g_walks = nullptr;
    return r;
}
int __fastcall HookWayPlaces(void* placement, void*, Places* out) {
    const int n = g_placesOf(placement, nullptr, out);
    if (!g_walks || n < 1) return n;
    out->first[0] = g_walks->pos, out->last = out->first + 1;
    return 1;
}
bool __fastcall HookWayCrowded(void* plan, void*, const Pos* pos, DWORD actor, int a, int b, int c, int d, float width) {
    return !g_walks && g_crowded(plan, nullptr, pos, actor, a, b, c, d, width);
}

DWORD Target(DWORD call) { return call + 5 + *reinterpret_cast<int*>(call + 1); }

}  // namespace

bool InstallLift() {
    const BYTE head[] = {0x55, 0x8B, 0xEC, 0x81, 0xEC, 0xB8, 0x00, 0x00, 0x00};
    const DWORD at = FindCode("55 8B EC 81 EC B8 00 00 00 A1 ?? ?? ?? ?? 53 57 FF 75 08 8B D9 8D 4D 98 89 45 FC E8");
    const DWORD call = at + 0xB2;
    if (!at || *reinterpret_cast<BYTE*>(call) != 0xE8) return ds2::log().Write("SKIP PartySize: the places at a lift were not found (different exe build?)"), false;
    const DWORD places = Target(call), add = places + 0x8C;
    const DWORD crowded = at + 0x195;
    if (*reinterpret_cast<BYTE*>(add) != 0xE8 || *reinterpret_cast<BYTE*>(crowded) != 0xE8) return ds2::log().Write("SKIP PartySize: the list of places at a lift was not found (different exe build?)"), false;
    g_parent = reinterpret_cast<decltype(g_parent)>(GetProcAddress(GetModuleHandleA(nullptr), "?GetParent@Go@@QBEPAV1@XZ"));
    if (!g_parent) return ds2::log().Write("SKIP PartySize: an export for the lifts is missing"), false;
    g_placesOf = reinterpret_cast<PlacesOf>(places);
    g_crowded = reinterpret_cast<Crowded>(Target(crowded));
    g_add = reinterpret_cast<Add>(Target(add));
    g_freePlace = reinterpret_cast<FreePlace>(ds2::Detour(at, head, sizeof head, reinterpret_cast<void*>(HookFreePlace), "party: a free place at a lift"));
    const BYTE wayHead[] = {0x55, 0x8B, 0xEC, 0x81, 0xEC, 0x40, 0x01, 0x00, 0x00};
    const DWORD way = FindCode("55 8B EC 81 EC 40 01 00 00 A1 ?? ?? ?? ?? 56 57 FF 75 08 8B F1 8D 8D 00 FF FF FF 89 45 FC E8"), wayPlaces = way + 0xF9, wayCrowded = way + 0x266;
    if (!way || Target(wayPlaces) != places || Target(wayCrowded) != Target(crowded)) return ds2::log().Write("SKIP PartySize: the way to a lift was not found (different exe build?)"), false;
    if (!ds2::RedirectCall(wayPlaces, places, reinterpret_cast<DWORD>(HookWayPlaces), "party: the way to a place at a lift") ||
        !ds2::RedirectCall(wayCrowded, Target(crowded), reinterpret_cast<DWORD>(HookWayCrowded), "party: ... which is free for its owner")) return false;
    g_approach = reinterpret_cast<Approach>(ds2::Detour(way, wayHead, sizeof wayHead, reinterpret_cast<void*>(HookApproach), "party: who walks to a place at a lift"));
    return g_approach && g_freePlace && ds2::RedirectCall(call, places, reinterpret_cast<DWORD>(HookPlaces), "party: more places at a lift") &&
           ds2::RedirectCall(crowded, Target(crowded), reinterpret_cast<DWORD>(HookCrowded), "party: the distance at a lift");
}

}  // namespace party
