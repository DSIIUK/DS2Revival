// The straight way, for walking with the keys or the stick.
//
// The game's route search (WorldPathFinder::FindPath, Steam 0x9389df) goes from cell to cell of the walkable ground and then straightens the result as far as the cells it chose allow. It
// never asks whether the straight line is free, so over open ground a route of 8 m comes back with one or two bends: measured 31 degrees to one side for five metres, then 5 to the other.
// After a click nobody notices. With W held each order brings another bend, and the hero wiggles.
//
// The hook here looks at the straight line first, every 0.15 m of it (FreeAlong in heroes.h). When the hero can stand at each of these places as far as the goal, or for at least kWorth
// metres, the route is that line, with a point every half metre. Else the game searches as before. (WorldPathFinder::FindLinePath, which knock-backs and slides use, is no use for a whole
// way: it goes from the middle of one ground cell to the middle of the next, comes round a rock without saying so, and gives up on ways that are free.)
// It acts on nothing but the orders of this feature: they carry a tolerance of kStraight metres (OrderMove), which arrives here as the route's own tolerance, also from a player who
// joined. A click carries 0. A host without DS2 Revival searches as before.
#include "heroes.h"
#include "movement.h"
#include <algorithm>
#include <cstddef>
#include <cstdio>
#include <string>
#include <vector>

namespace widescreen::movement {
namespace {

using namespace ds2::party;

struct Node { Node *next, *prev; Pos pos; };          // std::list<SiegePos> of the game
struct List { void* alloc; Node* head; unsigned size; };
using Find_t = bool(__fastcall*)(void* self, void* edx, void* startNode, Pos* start, void* endNode, Pos* end, int flags, float tolerance, List* route);
using Add_t = void(__fastcall*)(List* list, void* edx, Node* before, const Pos* pos);

Find_t g_find = nullptr;
Add_t g_add = nullptr;
constexpr float kWorth = 0.3f;   // metres: a shorter straight way is left to the game's own search
float g_step = 0.5f;   // metres between two points of the route (harness: `mv route step N`; 0 = only the two ends, below 0 = the game's search)
unsigned g_asked = 0, g_straight = 0;

// The last routes asked for, for the harness (`mv route`): when, how far the straight way came, and the points of the route seen from its start.
struct Ask { DWORD at; float wanted, reached; int straight, points; float x[6], z[6]; float gx, gz; };
Ask g_asks[24];
bool g_logRoutes = false;
void Note(const Pos* start, const Pos* end, float reached, int straight, const List* route) {
    if (!g_logRoutes) return;
    Ask& a = g_asks[g_asked % 24];
    a = Ask{GetTickCount(), Distance(*start, *end), reached, straight, static_cast<int>(route->size)};
    Between(*start, *end, &a.gx, &a.gz);
    int i = 0;
    for (const Node* n = route->head ? route->head->next : nullptr; n && n != route->head && i < 6; n = n->next, ++i) Between(*start, n->pos, &a.x[i], &a.z[i]);
}

bool __fastcall HookFind(void* self, void* edx, void* startNode, Pos* start, void* endNode, Pos* end, int flags, float tolerance, List* route) {
    if (tolerance != kStraight || g_step < 0 || !start || !end || !route || route->size || !route->head) return g_find(self, edx, startNode, start, endNode, end, flags, tolerance, route);
    ++g_asked;
    // Up to what stands in the way. The look before the order (walk.cpp) has seen the same from where the hero was then. The game can end or change a walk only at a point of its route: with
    // nothing but the two ends the hero ran on for up to two metres after the key was let go. Every point is a place the hero can stand on.
    float x = 0, z = 0, free = -1.0f, put = 0, good = 0;
    if (Between(*start, *end, &x, &z)) {
        const float all = std::sqrt(x * x + z * z);
        Pos last{};
        std::vector<Pos> points;
        if (all >= 0.05f) {
            free = FreeAlong(Hero(), *start, std::atan2(x, z), all, flags, [&](float m, const Pos& on) {
                last = on, good = m;
                if (g_step > 0 && m - put >= g_step - 0.1f && all - m > g_step * 0.5f) points.push_back(on), put = m;
            });
            Pos on{};
            const bool there = free > all - 0.01f && Stands(Hero(), *end, flags, &on);
            if (there) last = on;
            free = there ? all : good;
        }
        if (free >= kWorth || free == all) {
            if (!points.empty() && Distance(points.back(), last) < 0.05f) points.pop_back();
            g_add(route, nullptr, route->head, start);
            for (const Pos& p : points) g_add(route, nullptr, route->head, &p);
            g_add(route, nullptr, route->head, &last);
            ++g_straight;
            Note(start, end, free, 1, route);
            return true;
        }
    }
    const bool found = g_find(self, edx, startNode, start, endNode, end, flags, tolerance, route);
    Note(start, end, free, 0, route);
    return found;
}

DWORD Called(DWORD at) { return at + 5 + *reinterpret_cast<const LONG*>(at + 1); }   // the target of a call rel32

}  // namespace

bool RouteInstall() {
    // FindPath: the frame, the tolerance pushed again, the list and the object kept in registers.
    static const BYTE kHead[6] = {0x55, 0x8B, 0xEC, 0x83, 0xEC, 0x0C};
    const DWORD find = ds2::FindUnique("55 8B EC 83 EC 0C D9 45 1C 56 8B 75 20 57 8B F9 57 56 51");
    const bool ground = Export<Between_t>("?FindLinePath@WorldPathFinder@@QAE_NABUSiegePos@@0W4eLogicalNodeFlags@siege@@AAU2@@Z") != nullptr;   // (Stands asks it)
    // The list's own "insert before": mov ecx,[list]; push [pos]; mov eax,[ecx+4]; push eax; call.
    static const BYTE kAdd[8] = {0x55, 0x8B, 0xEC, 0x8B, 0x45, 0x0C, 0x53, 0x8B};
    const DWORD use = ds2::FindUnique("8B 4D 18 FF 75 08 8B 41 04 50 E8");
    const DWORD add = use ? Called(use + 10) : 0;
    if (!find || !ground || !add || std::memcmp(reinterpret_cast<const void*>(add), kAdd, sizeof(kAdd))) {
        ds2::log().Write("SKIP movement: the straight way was not found in this game (%08lX %d %08lX): the game's own search is used", find, ground, add);
        return false;
    }
    g_add = reinterpret_cast<Add_t>(add);
    g_find = reinterpret_cast<Find_t>(ds2::Detour(find, kHead, sizeof(kHead), reinterpret_cast<void*>(HookFind), "movement: the straight way first when walking with the keys"));
    return g_find != nullptr;
}

void RouteStep(float metres) { g_step = metres; }
std::string RouteLog(bool on) {
    std::string out;
    char b[96];
    if (!on || g_logRoutes) {
        for (unsigned k = 23; k + 1 > 0; --k) {
            const Ask& a = g_asks[(g_asked + 24 - k) % 24];
            if (!a.at) continue;
            std::snprintf(b, sizeof(b), "%lu %s wanted %.2f came %.2f goal %.2f,%.2f:", a.at, a.straight ? "straight" : "search", a.wanted, a.reached, a.gx, a.gz);
            out += b;
            for (int i = 0; i < a.points && i < 6; ++i) std::snprintf(b, sizeof(b), " %.2f,%.2f", a.x[i], a.z[i]), out += b;
            out += "; ";
        }
    }
    g_logRoutes = on;
    std::memset(g_asks, 0, sizeof(g_asks));
    return out;
}
void RouteCounts(unsigned* asked, unsigned* straight) { *asked = g_asked, *straight = g_straight; }

}  // namespace widescreen::movement
