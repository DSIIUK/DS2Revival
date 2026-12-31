// Walking with the keyboard (and, for the controller plugin, with a stick).
//
// The held keys give a direction; the character gets the game's own move order (GoMind::RSMove, the full path planner) to a point a few metres ahead in that
// direction. Nothing is sent again while the direction stays the same and the end of the path is far enough away, so the character walks as evenly as after a click.
// In the normal view the direction is seen from the camera. With the camera behind the hero (thirdperson.cpp) the hero has a facing of its own, as in World of
// Warcraft: W and S go along it, A and D turn it, and with the right button held it follows the camera and A and D step sideways.
//
// The planner walks round obstacles. That must not take the character somewhere else than where the key points, so shortly after an order the end of the path and then
// the way that was really walked are compared with the wish, and a path that leaves it by more than 45 degrees is replaced by a shorter one, or by standing still.
//
// An order the player gives with the mouse meanwhile (attack, talk, pick up) wins: walking goes on when it is done. The other party members walk along; one that is busy
// (fighting, casting) is left alone as long as it is near.
//
// All angles are atan2(x, z) in the space of the terrain node the character stands on (heroes.h).
#include "movement.h"
#include <algorithm>
#include <cstdio>
#include <deque>
#include <vector>

namespace widescreen::movement {
namespace {

using namespace ds2::party;

constexpr float kAhead = 8.0f;              // metres to the point that is ordered
constexpr float kTurnAgain = 8.0f * kDeg;   // a direction that changed by this much is another one
constexpr float kSteerAgain = 3.0f * kDeg;  // ... and by this much needs a new order
constexpr float kAstray = 45.0f * kDeg;     // a path further off the wish than this is not taken
constexpr float kNear = 4.5f, kFar = 7.0f, kLost = 14.0f;   // metres from the hero: a companion that may stop here / has to catch up / is called away from a fight
struct Try { float turn, scale; };          // what is ordered, in this order, when the one before does not work
constexpr Try kTries[] = {{0, 1.0f}, {0, 0.5f}, {0, 0.25f}, {0, 0.13f}, {4 * kDeg, 0.4f}, {-4 * kDeg, 0.4f}, {8 * kDeg, 0.4f}, {-8 * kDeg, 0.4f}, {15 * kDeg, 0.4f}, {-15 * kDeg, 0.4f}, {30 * kDeg, 0.35f}, {-30 * kDeg, 0.35f}, {45 * kDeg, 0.3f}, {-45 * kDeg, 0.3f}, {65 * kDeg, 0.2f}, {-65 * kDeg, 0.2f}};
constexpr int kSide = 4;                   // from here on beside the wish: first a little, for a corner that only brushes the line ...
constexpr int kAlong = 8;                  // ... and from here on along the obstacle
constexpr int kTryCount = sizeof(kTries) / sizeof(kTries[0]);

struct Dir {   // a direction that survives a change of the node
    float yaw = 0;
    Pos at{};
    bool valid = false;
    void Set(float y, const Pos& p) { yaw = Wrap(y), at = p, valid = true; }
    bool In(const BYTE* node, float* out) const { return valid && YawInNode(yaw, at, node, out); }
    bool Follow(const Pos& p) {   // to where the character is now
        if (!valid) return false;
        if (std::memcmp(at.node(), p.node(), 0x18) != 0 && !YawInNode(yaw, at, p.node(), &yaw)) return valid = false;
        at = p;
        return true;
    }
};

bool g_walkKeys = false, g_ready = false;
float g_turnSpeed = 180.0f * kDeg;
float g_padX = 0, g_padY = 0;
DWORD g_padAt = 0;

Goid g_who = nullptr;             // the character that is steered
DWORD g_steeredAt = 0;            // when it was last
bool g_free = false;              // behind the hero with a stick: it walks where the stick points and the view stays where the player put it, until a key or the mouse turns the hero
DWORD g_last = 0, g_clearAt = 0;
bool g_clear = false;

Dir g_face;                       // the hero's own facing (camera behind the hero)
unsigned g_turns = 0;             // counts its changes
bool g_faceDue = false;           // the body has to be turned to it
DWORD g_faceSince = 0, g_faceSent = 0;
float g_faceSentYaw = 1e9f;

struct Walk {
    bool on = false;              // an order of ours is being walked
    Dir wish;
    Pos target{};
    float metres = 0;
    DWORD ordered = 0, still = 0, deviated = 0;
    DWORD began = 0;              // when the character set off this way (small changes of the direction do not count)
    int index = 0, from = 0;      // the try in use, the first one allowed
    DWORD fromUntil = 0;
    float side = 1;               // which side a slide goes to first
    float slid = 0;               // the side the character slides to along something (+1, -1), 0 = it walks straight on
    Pos slidAt{};                 // where that began
    bool corner = false;          // both sides led nowhere: it stands until the direction changes or the way ahead is free
    bool planSeen = false;
    bool blocked = false;         // nothing goes that way: stand until the wish changes or a moment has passed
    DWORD blockedUntil = 0;
} g_walk;
bool g_yield = false, g_wasBusy = false;
bool g_partyDue = false;
DWORD g_partyAt = 0;

struct Step { DWORD ms; Pos pos; };
std::deque<Step> g_trail;

struct { unsigned orders, stops, slides, refused, astray, dropped, yields, blocked, faces, wrong; } g_n = {};
int g_source = 0;                 // 0 nothing, 1 keys, 3 stick, 5 turning on the spot (the tests read it)
std::string g_job;

// ---- the camera -------------------------------------------------------------------------------------------------------------------
// The direction the camera looks in, on the ground, from the camera controller's own two positions (UICamera +0x10 the pivot, +0x38 the camera).
}  // namespace
bool CameraView(const BYTE* node, float* yaw, float* away) {   // away: metres from the camera to the point it looks at
    static auto const s = Export<Single>("?FUBI_GetClassSingleton@UICamera@@CAPAV1@XZ");
    const BYTE* const u = static_cast<const BYTE*>(s ? s() : nullptr);
    if (!u || !Readable(u, 0x60)) return false;
    Pos t, c;
    std::memcpy(&t, u + 0x10, sizeof(t));
    std::memcpy(&c, u + 0x38, sizeof(c));
    if (!ToNode(&t, node) || !ToNode(&c, node)) return false;
    const float x = t.v[0] - c.v[0], z = t.v[2] - c.v[2];
    if (away) *away = std::sqrt(x * x + z * z + (t.v[1] - c.v[1]) * (t.v[1] - c.v[1]));
    if (x * x + z * z < 0.01f) return false;
    *yaw = std::atan2(x, z);
    return true;
}
bool CameraYaw(const BYTE* node, float* yaw) { return CameraView(node, yaw, nullptr); }
// Which way "right" is: the camera's matrix holds its left, up and forward axes in the columns; +1 when turning right makes the angle smaller.
float Right() {
    static float sense = 0;
    if (sense) return sense;
    static auto const cam = Export<Obj>("?GetCamera@SiegeEngine@siege@@QBEABVSiegeCamera@2@XZ");
    static auto const mat = Export<Obj>("?GetMatrixOrientation@SiegeCamera@siege@@QAEABUmatrix_3x3@@XZ");
    void* const e = One("?FUBI_GetClassSingleton@SiegeEngine@siege@@CAPAV12@XZ");
    void* const c = e && cam ? cam(e, nullptr) : nullptr;
    const float* const m = c && mat ? static_cast<const float*>(mat(c, nullptr)) : nullptr;
    if (!m || !Readable(m, 36)) return 1.0f;
    const float turn = m[8] * m[0] - m[2] * m[6];   // forward (m2, m8) against left (m0, m6)
    if (std::fabs(turn) < 0.1f) return 1.0f;
    return sense = turn > 0 ? 1.0f : -1.0f;
}
namespace {

// ---- the body ---------------------------------------------------------------------------------------------------------------------
// Turn a standing character on the spot. On the machine that runs the game: MCP::Manager::MakeRequest(PL_FACE), what job_face.skrit asks for. A player who joined has no such
// request; a move order goes to the host instead whose goal lies 5 cm beside the character, within its range of 10 cm: the job is done at once and only turns the
// body to the goal's orientation (measured: 0.00 m walked, also with an unmodified host). Origin AO_PARTY, because a client drops an own move order that short.
bool TurnBody(Go hero, const Pos& pos, float yaw) {
    if (ServerLocal()) {
        static auto const request = Export<int(__fastcall*)(void*, void*, Goid, int, const void*)>("?MakeRequest@Manager@MCP@@QAE?AW4eReqRetCode@2@PBUGoid_@@W4eRequest@2@ABUSiegePos@@@Z");
        void* const mcp = One("?FUBI_GetClassSingleton@Manager@MCP@@CAPAV12@XZ");
        const Pos to = Ahead(pos, yaw, 4.0f);
        if (!mcp || !request) return false;
        request(mcp, nullptr, IdOf(hero), 5 /* PL_FACE */, &to);
        return true;
    }
    static auto const make = Export<void*(__cdecl*)(int, int, int, int, const void*)>("?MakeJobReq@@YAAAUJobReq@@W4eJobAbstractType@@W4eJobQ@@W4eQPlace@@W4eActionOrigin@@ABUSiegePos@@@Z");
    static auto const goal = Export<void(__fastcall*)(void*, void*, const Quat*)>("?SetGoalOrientation@JobReq@@QAEXABUQuat@@@Z");
    static auto const give = Export<void(__fastcall*)(void*, void*, const void*)>("?RSDoJob@GoMind@@QAEXABUJobReq@@@Z");
    Mind const mind = MindOf(hero);
    if (!make || !goal || !give || !mind) return false;
    Pos beside = pos;
    beside.v[0] += 0.05f;
    alignas(16) BYTE job[0x80] = {};
    const void* const made = make(0x1e /* JAT_MOVE */, 1 /* JQ_ACTION */, 4 /* QP_BACK */, 3 /* AO_PARTY */, &beside);
    if (!made || !Readable(made, 0x78)) return false;
    std::memcpy(job, made, 0x78);
    const Quat q{0.0f, std::sin(yaw * 0.5f), 0.0f, std::cos(yaw * 0.5f)};
    goal(job, nullptr, &q);
    *reinterpret_cast<float*>(job + 0x70) = 0.10f;   // the range in which the goal counts as reached
    give(mind, nullptr, job);
    return true;
}

void KeepFace(Go hero, const Pos& pos, DWORD now) {   // the body follows the facing while the hero stands
    float body, want;
    if (!g_faceDue || !g_face.In(pos.node(), &want)) return;
    if (Occupied(hero) || now - g_faceSince > 2000) { g_faceDue = false; return; }
    if (FaceOf(hero, &body) && std::fabs(Wrap(body - want)) < 3.0f * kDeg) {
        if (now - g_faceSince > 300) g_faceDue = false;
        return;
    }
    const bool host = ServerLocal();
    const DWORD gap = host ? 15 : 200;
    if (now - g_faceSent < gap) return;
    if (std::fabs(Wrap(want - g_faceSentYaw)) < 2.0f * kDeg && now - g_faceSent < (host ? 400u : 1000u)) return;   // it is turning there already
    SwingCut(hero);
    if (TurnBody(hero, pos, want)) ++g_n.faces;
    g_faceSent = now;
    g_faceSentYaw = want;
}

bool g_log = false;   // `mv log on` (tests): every order to a companion, and the camera's own lines
void Note(const char* what, Go go, const Pos& from, const Pos& to, bool taken) {
    if (g_log) ds2::log().Write("mvparty %s %08lX: %.1f m from the hero, order %.1f m away %s, job %s", what, reinterpret_cast<DWORD>(IdOf(go)), Distance(g_trail.empty() ? from : g_trail.back().pos, from), Distance(from, to), taken ? "taken" : "REFUSED", Job(go));
}

bool Order(const char* what, Go go, const Pos& from, const Pos& to) {
    const bool taken = OrderMove(go, to);
    Note(what, go, from, to, taken);
    return taken;
}

// ---- the party --------------------------------------------------------------------------------------------------------------------
// With the camera behind the hero a companion right behind the hero stands in the picture. The companions then go to places at the hero's sides (metres to the side and behind), each to the
// nearest free one. The second six are for a party of more than six ([Fixes] PartySize) only.
constexpr int kSix = 6, kSpots = 12;
constexpr float kPlaces[kSpots][2] = {{-1.8f, 0.9f}, {1.8f, 0.9f}, {-3.0f, 2.2f}, {3.0f, 2.2f}, {-2.4f, 3.6f}, {2.4f, 3.6f},
                                      {-4.2f, 1.0f}, {4.2f, 1.0f}, {-4.4f, 3.4f}, {4.4f, 3.4f}, {-3.6f, 4.8f}, {3.6f, 4.8f}};
bool BesideHero(Go hero, const Pos& pos, const Pos& to, float yaw, const Pos& p, bool taken[kSpots], int spots, Pos* out) {   // to = where the hero goes (or stands)
    int best = -1;
    float nearest = 1e9f;
    auto place = [&](const Pos& at, int k) { return Ahead(Ahead(at, yaw + kPi * 0.5f, kPlaces[k][0]), yaw + kPi, kPlaces[k][1]); };
    for (int k = 0; k < spots; ++k) {
        const float d = taken[k] ? 1e9f : Distance(place(pos, k), p) + k * 0.4f;
        if (d < nearest) nearest = d, best = k;
    }
    if (best < 0) return false;
    taken[best] = true;
    float there;   // (the hero's way may end in another node)
    if (!YawInNode(yaw, pos, to.node(), &there)) return false;
    yaw = there;
    return Ground(hero, place(to, best), out);
}

void MoveParty(Go hero, const Pos& pos, DWORD now) {
    if (!g_partyDue || now - g_partyAt < (ServerLocal() ? 150u : 250u) || !g_walk.on) return;
    g_partyDue = false;
    g_partyAt = now;
    float yaw;
    if (!g_walk.wish.In(pos.node(), &yaw)) return;
    Go others[kMostMembers];
    const int n = Others(hero, others);
    bool taken[kSpots] = {};
    const int spots = n > kSix ? kSpots : kSix;
    for (int i = 0; i < n; ++i) {
        Pos p, to;
        if (!PosOf(others[i], &p)) continue;
        const float d = Distance(pos, p);
        if (Occupied(others[i]) && d < kLost) continue;   // its fight goes on
        float own;
        if (d < kLost && tp::Behind() && BesideHero(hero, pos, g_walk.target, yaw, p, taken, spots, &to) && Order("walks beside", others[i], p, to)) continue;
        if (d < kFar && YawInNode(yaw, pos, p.node(), &own) && Ground(others[i], Ahead(p, own, g_walk.metres), &to) && Order("same step", others[i], p, to)) continue;   // the same step: the party keeps its shape
        const Pos behind = Ahead(Ahead(pos, yaw, g_walk.metres * 0.5f), yaw + kPi * 0.5f * (i & 1 ? 1.0f : -1.0f), 1.2f + i / 6 * 1.2f);      // or towards the hero
        if (Ground(others[i], behind, &to) && Order("catches up", others[i], p, to)) continue;
        Order("to the hero", others[i], p, pos);
    }
}

void StopParty(Go hero, const Pos& pos) {
    Go others[kMostMembers];
    const int n = Others(hero, others);
    float yaw;
    const bool known = g_walk.wish.In(pos.node(), &yaw), behind = tp::Behind();
    if (behind) g_face.In(pos.node(), &yaw);
    bool taken[kSpots] = {};
    const int spots = n > kSix ? kSpots : kSix;
    for (int i = 0; i < n; ++i) {
        Pos p, to;
        if (!PosOf(others[i], &p) || Occupied(others[i])) continue;
        const bool place = known && behind && BesideHero(hero, pos, pos, yaw, p, taken, spots, &to);
        if (place && Distance(p, to) < 1.0f) { OrderStop(others[i]); continue; }   // (the game takes a move that short and drops it: the walk before it went on)
        if (place && Order("stops beside", others[i], p, to)) continue;
        if (Distance(pos, p) < kNear || !known) { OrderStop(others[i]); continue; }
        const Pos close = Ahead(pos, yaw + kPi + (i - 1) * 50.0f * kDeg, 2.0f + i / 6 * 1.2f);   // one that hangs back comes to the hero first
        if (!Ground(others[i], close, &to) || !Order("comes close", others[i], p, to)) Order("to the hero", others[i], p, pos);
    }
}

// ---- the walk ---------------------------------------------------------------------------------------------------------------------
void Halt(Go hero, const Pos& pos, bool stopHero) {
    if (!g_walk.on) return;
    g_walk.on = false;
    g_partyDue = false;
    if (stopHero && !Occupied(hero)) SwingCut(hero), OrderStop(hero);
    StopParty(hero, pos);
    ++g_n.stops;
}

bool Travelled(DWORD since, const BYTE* node, float* yaw, float* metres) {   // the way the character went from then until now
    const Step* first = nullptr;
    for (const Step& s : g_trail)
        if (static_cast<LONG>(s.ms - since) >= 0) { first = &s; break; }
    if (!first || first == &g_trail.back()) return false;
    Pos a = first->pos, b = g_trail.back().pos;
    if (!ToNode(&a, node) || !ToNode(&b, node)) return false;
    const float x = b.v[0] - a.v[0], z = b.v[2] - a.v[2];
    *metres = std::sqrt(x * x + z * z);
    *yaw = std::atan2(x, z);
    return true;
}

bool PathEnd(Go hero, const Pos& pos, float* yaw, float* metres) {   // where the planned path ends, seen from the character (only where the game runs)
    static auto const f = Export<void(__fastcall*)(void*, void*, void*)>("?GetPositionAtPlanEnd@GoMind@@QAEXAAUSiegePos@@@Z");
    Mind const mind = MindOf(hero);
    if (!f || !mind || !ServerLocal()) return false;
    Pos end;
    std::memset(&end, 0, sizeof(end));
    f(mind, nullptr, &end);
    float x, z;
    if (!std::isfinite(end.v[0]) || !Between(pos, end, &x, &z)) return false;
    *metres = std::sqrt(x * x + z * z);
    *yaw = std::atan2(x, z);
    return true;
}

void NextTry(int from, DWORD now) {
    g_walk.from = from;
    g_walk.fromUntil = now + 1500;
    g_walk.on = false;   // (order again; the character is not stopped in between)
}

// How long the look below takes.
double g_lookMost = 0, g_lookAll = 0;   // milliseconds (tests: `mv route`)
unsigned g_looks = 0;
struct Clock {
    LARGE_INTEGER t0;
    Clock() { QueryPerformanceCounter(&t0); }
    ~Clock() {
        LARGE_INTEGER t, f;
        QueryPerformanceCounter(&t), QueryPerformanceFrequency(&f);
        const double ms = static_cast<double>(t.QuadPart - t0.QuadPart) * 1000.0 / static_cast<double>(f.QuadPart);
        ++g_looks, g_lookAll += ms, g_lookMost = (std::max)(g_lookMost, ms);
    }
};
// Before an order this PC looks: straight ahead as far as the ground goes, else along the obstacle. Without it the planner went round a wall, which led backwards for a moment, and a player
// who joined learns only from the character standing still that the host found no way: most of a second for each try.
// A closed door is no obstacle to this look, only to the host's planner, which then refuses the whole way: two metres straight on come next.
// False = no answer here (then the tries go to the host one after the other).
bool g_hostLooks = true;   // (tests: `mv hostlook 0`)
// While it slides along something it goes on doing so until the way ahead is free for a good piece: else it would turn into the wall again after every step.
bool Look(Go hero, const Pos& pos, float wish, float side, bool sliding, int from, int* index, float* metres, Pos* to) {
    const Clock clock;
    const int flags = GroundFlags(hero);
    bool answered = false;
    *index = -1;
    const auto take = [&](int i, float reach, const Pos& end) {   // true = good enough, no other direction is tried
        if (reach < 0.8f || (*index >= 0 && reach < 1.5f)) return false;
        const bool enough = reach >= (i < kSide ? (sliding ? 2.5f : 0.8f) : 1.5f);   // short: something longer is taken instead, if there is any
        if (*index < 0 || enough) *index = i, *metres = reach, *to = end;
        return enough;
    };
    for (int beside = flags ? 0 : 1; beside < 2; ++beside) {
        for (int i = from; i < kTryCount; ++i) {
            if (i == 1 || i == 3) continue;
            const float yaw = wish + kTries[i].turn * side;
            const float asked = i < kSide ? kAhead * kTries[i].scale : 3.0f;
            const Pos aim = Ahead(pos, yaw, asked);
            Pos end{}, on;
            float reach = asked, good = 0, x = 0, z = 0;
            float towards = yaw;
            if (beside) {
                // Nothing goes on for 0.8 m exactly in one of these directions. The game's own line test goes from ground cell to ground cell and ends a little beside the line: along there, then.
                if (!Line(hero, aim, &end)) continue;
                answered = true;
                reach = Distance(pos, end);
                if (reach < 0.8f || !Between(pos, end, &x, &z)) continue;
                towards = std::atan2(x, z);
            }
            const Pos last = beside ? end : aim;
            const float free = FreeAlong(hero, pos, towards, reach, flags, [&](float m, const Pos& p) { end = p, good = m; });
            if (free > reach - 0.01f) {
                if (beside) end = last;
                else if (Stands(hero, last, flags, &on)) end = on;
                else reach = good;
            } else {
                reach = good;
            }
            if (good > 0) answered = true;
            if (take(i, reach, end)) return true;
        }
        if (*index >= 0) return true;
    }
    return answered;
}

// How far it came in the direction wished for since it began to slide to this side.
float Gained(const Walk& w, const Pos& pos, float wish) {
    float x = 0, z = 0;
    Pos from = w.slidAt;
    if (!ToNode(&from, pos.node()) || !Between(from, pos, &x, &z)) return 1e3f;
    return x * std::sin(wish) + z * std::cos(wish);
}

void Steer(Go hero, const Pos& pos, float wish, DWORD now) {
    Walk& w = g_walk;
    const bool host = ServerLocal();
    if (w.from && static_cast<LONG>(now - w.fromUntil) >= 0) w.from = 0;
    float before = 0;
    const bool same = w.wish.In(pos.node(), &before) && std::fabs(Wrap(wish - before)) < kTurnAgain;
    if (w.blocked) {
        if (same && static_cast<LONG>(now - w.blockedUntil) < 0) return;
        if (same && w.corner) {
            Pos end;
            if (!Line(hero, Ahead(pos, wish, 2.0f), &end) || Distance(pos, end) < 1.2f) { w.blockedUntil = now + 200; return; }
        }
        w.blocked = w.corner = false;
        w.slid = 0;
    }
    if (!same) w.slid = 0;
    if (w.on) {
        // Did the game take the order? The host knows the job; a player who joined sees only whether the character gets anywhere.
        float way = 0, went = 0;
        const bool walking = host ? Moves(Job(hero)) : now - w.ordered < 700 || (Travelled(now - 400, pos.node(), &way, &went) && went > 0.15f);
        if (walking) w.still = 0;
        else if (!w.still) w.still = now ? now : 1;
        if (w.still && now - w.still > 200) {
            ++g_n.dropped;
            if (w.index >= kSide) w.side = -w.side;
            w.still = 0;
            NextTry((std::min)(w.index + 1, kTryCount), now);
        }
    }
    if (w.on && same) {
        float yaw = 0, metres = 0;
        bool astray = false;
        const float limit = kAstray + std::fabs(kTries[w.index].turn);
        if (!w.planSeen && now - w.ordered >= 150) {   // (not readable right after the order)
            w.planSeen = true;
            astray = PathEnd(hero, pos, &yaw, &metres) && metres > 0.25f && std::fabs(Wrap(yaw - wish)) > limit;
        }
        if (!astray && now - w.ordered >= 400 && now - w.deviated >= 300)
            astray = Travelled((std::max)(w.ordered + 100, now - 300), pos.node(), &yaw, &metres) && metres > 0.25f && std::fabs(Wrap(yaw - wish)) > limit;
        if (astray) {
            ++g_n.astray;
            w.deviated = now;
            NextTry(w.index + 1, now);
        }
    } else if (w.on && now - w.began >= 500 && now - w.deviated >= 300) {
        // While the player turns, every order is a new one and the checks above never come round: a way round an obstacle that leads backwards would go on and on.
        float yaw = 0, metres = 0;
        if (Travelled(now - 250, pos.node(), &yaw, &metres) && metres > 0.25f && std::fabs(Wrap(yaw - wish)) > 90.0f * kDeg + std::fabs(kTries[w.index].turn) / 2) {
            ++g_n.astray;
            w.deviated = now;
            NextTry(w.index + 1, now);
        }
    }
    const bool steady = same && std::fabs(Wrap(wish - before)) < kSteerAgain;
    if (w.on && steady && Distance(pos, w.target) > (std::max)(w.metres * 0.35f, 0.6f)) return;   // the running order is still good
    if (w.on && now - w.ordered < (host ? 45u : 90u)) return;                 // turning: not more often than this
    bool look = !host || g_hostLooks;
    for (int i = w.from; i < kTryCount; ++i) {
        float metres = kAhead * kTries[i].scale;
        Pos to;
        int seen = -1;
        look = look && Look(hero, pos, wish, w.side, w.slid != 0, i, &seen, &metres, &to);
        if (look && seen < 0) break;   // no way on this side of anything
        if (look) i = seen;
        else if (to = Ahead(pos, wish + kTries[i].turn * w.side, metres), host && !HostGround(to, &to)) continue;   // (on a joiner without an answer: the host decides)
        const float slides = i < kAlong ? 0.0f : kTries[i].turn * w.side > 0 ? 1.0f : -1.0f;
        if (slides && w.slid == -slides && Gained(w, pos, wish) < 0.7f) { w.corner = true; break; }   // back to where it came from: a corner
        if (slides && w.slid != slides) w.slidAt = pos;
        w.slid = slides;
        SwingCut(hero);
        if (!OrderMove(hero, to)) { ++g_n.refused; continue; }
        if (!w.on || !w.wish.In(pos.node(), &before) || std::fabs(Wrap(wish - before)) > 45.0f * kDeg) w.began = now;
        w.on = true;
        w.wish.Set(wish, pos);
        w.target = to;
        w.metres = metres;
        w.ordered = now;
        w.planSeen = false;
        w.still = 0;
        w.index = i;
        if (slides && slides != w.side) w.side = slides, w.index = i - 1;   // (the tries come in pairs, first the one to `side`)
        ++g_n.orders;
        if (i >= kAlong) ++g_n.slides;
        g_partyDue = true;
        return;
    }
    ++g_n.blocked;   // a wall, water, the edge of the walkable ground
    w.wish.Set(wish, pos);
    w.on = true;     // (so that Halt gives the stop)
    Halt(hero, pos, true);
    w.from = 0;
    w.blocked = true;
    w.blockedUntil = now + 250;
}

void Forget() {
    g_walk = Walk();
    g_yield = g_wasBusy = g_partyDue = g_faceDue = false;
    g_face.valid = false;
    g_trail.clear();
}

// ---- the tests' record of a walk (ds2dev `mv trace ...`) -----------------------------------------------------------------------------
struct Sample { DWORD ms; float fwd, left; bool moving; int source, sent, index; float metres, planF, planL; int keys; float body, cam, wish; double at; };
std::vector<Sample> g_trace;
bool g_tracing = false;
Pos g_tracePos{};
unsigned g_traceOrders = 0;
DWORD g_wrongSince = 0;

// How much of the way walked lies on ground the game calls walkable (tests: `mv ground on`, `mv ground`).
struct Trod { bool on; unsigned frames, off; float metres, offMetres, run, longest; Pos last, from; } g_trod{};
void Tread(Go hero, const Pos& pos) {
    if (!g_trod.on) return;
    const float step = Distance(g_trod.last, pos);
    g_trod.last = pos;
    if (step < 0.001f || step > 2.0f) return;
    ++g_trod.frames;
    g_trod.metres += step;
    if (Walkable(hero, pos)) { g_trod.run = 0; return; }
    ++g_trod.off;
    g_trod.offMetres += step;
    if (g_trod.run == 0) g_trod.from = pos;
    g_trod.run += step;
    if (g_trod.run > g_trod.longest) g_trod.longest = g_trod.run;
}

void Record(Go hero, const Pos& pos, DWORD now) {
    if (!g_tracing || g_trace.size() >= 20000) return;
    float cam = 0, x = 0, z = 0, yaw = 0, metres = 0;
    const bool seen = CameraYaw(pos.node(), &cam);
    Sample s{};
    s.ms = now;
    if (!g_trace.empty()) {
        s.fwd = g_trace.back().fwd;
        s.left = g_trace.back().left;
        Pos a = g_tracePos;
        if (seen && ToNode(&a, pos.node())) {
            x = pos.v[0] - a.v[0], z = pos.v[2] - a.v[2];
            s.fwd += x * std::sin(cam) + z * std::cos(cam);
            const float l = cam + Right() * kPi * 0.5f;
            s.left += x * std::sin(l) + z * std::cos(l);
        }
    }
    g_tracePos = pos;
    s.moving = Moves(Job(hero));
    s.source = g_source;
    s.sent = g_n.orders != g_traceOrders;
    g_traceOrders = g_n.orders;
    s.index = g_walk.on ? g_walk.index : -1;
    s.metres = g_walk.metres;
    if (PathEnd(hero, pos, &yaw, &metres)) {
        s.planF = metres * std::cos(Wrap(yaw - cam));
        s.planL = metres * std::sin(Wrap(yaw - cam)) * Right();
    }
    LARGE_INTEGER t, f;
    QueryPerformanceCounter(&t), QueryPerformanceFrequency(&f);
    s.at = static_cast<double>(t.QuadPart) * 1000.0 / static_cast<double>(f.QuadPart);
    s.cam = cam, s.body = 0, s.wish = 0;
    FaceOf(hero, &s.body);
    g_walk.wish.In(pos.node(), &s.wish);
    s.keys = (Held(0) ? 1 : 0) | (Held(1) ? 2 : 0) | (Held(2) ? 4 : 0) | (Held(3) ? 8 : 0);
    g_trace.push_back(s);
}

void WatchDirection(const Pos& pos, float wish, DWORD now) {   // counts walks that go more than 70 degrees off the direction ordered for 300 ms (there must be none)
    wish = Wrap(wish + kTries[(std::min)(g_walk.index, kTryCount - 1)].turn * g_walk.side);   // (along an obstacle: up to 60 degrees to the side)
    float yaw, metres;
    if (!g_walk.on || now - g_walk.began < (ServerLocal() ? 300u : 700u)) { g_wrongSince = 0; return; }   // (what it did before the key: running to an enemy; a joiner's order takes its time to the host)
    if (!Travelled(now - 200, pos.node(), &yaw, &metres) || metres < 0.3f || std::fabs(Wrap(yaw - wish)) < 70.0f * kDeg) { g_wrongSince = 0; return; }
    if (!g_wrongSince) g_wrongSince = now ? now : 1;   // (0 = not wrong; "now | 1" could lie in the future)
    if (now - g_wrongSince < 300) return;
    g_wrongSince = 0;
    ++g_n.wrong;
    if (g_n.wrong <= 40) ds2::log().Write("movement: walked %.0f degrees off the wish (%.2f m in 200 ms, try %d, %.1f m, ordered %lu ms ago, this way since %lu ms, blocked %d, source %d, job %s) at %.1f,%.1f",
                      std::fabs(Wrap(yaw - wish)) / kDeg, metres, g_walk.index, g_walk.metres, static_cast<unsigned long>(now - g_walk.ordered), static_cast<unsigned long>(now - g_walk.began),
                      g_walk.blocked, g_source, g_job.c_str(), pos.v[0], pos.v[2]);
}

}  // namespace

bool Facing(const BYTE* node, float* yaw) { return tp::Behind() && !g_free && g_face.In(node, yaw); }
unsigned FacingTurns() { return g_turns; }

void Frame() {
    const bool behind = tp::Behind();
    WantKeys(g_ready && (g_walkKeys || behind));
    const DWORD now = GetTickCount();
    const bool pad = g_padAt && now - g_padAt < 300 && g_padX * g_padX + g_padY * g_padY > 0.01f;
    if (!g_ready || (!g_walkKeys && !behind && !pad && !g_walk.on && !g_tracing)) {
        if (g_who) Forget(), g_who = nullptr;
        return;
    }
    if (now == g_last) return;
    const float dt = g_last ? (std::min)(0.1f, static_cast<float>(now - g_last) * 0.001f) : 0.0f;
    g_last = now;
    CheckKeys();

    Go const hero = Hero();
    Pos pos;
    if (!hero || !Alive(hero) || !PosOf(hero, &pos)) { Forget(); return; }
    if (IdOf(hero) != g_who) {   // another character was chosen: it stands where it stands
        Forget();
        g_who = IdOf(hero);
    }
    if (!g_trail.empty() && Distance(pos, g_trail.back().pos) > 6.0f) Forget();   // a teleport, a load
    g_trail.push_back({now, pos});
    while (g_trail.size() > 2 && now - g_trail.front().ms > 1200) g_trail.pop_front();

    const bool both = behind && tp::BothButtons(), look = behind && tp::Looking();
    const bool active = AnyHeld() || pad || both || look || g_walk.on || g_faceDue;
    if (active && now - g_clearAt >= 80) g_clear = WorldHasKeys(), g_clearAt = now;
    if (!active) g_clearAt = 0;

    // what the player wants
    float cam = 0, face = 0, wish = 0;
    const bool seen = CameraYaw(pos.node(), &cam);
    int source = 0;
    if (behind) {
        if (!g_face.Follow(pos)) {   // the first time, after a load or a teleport: as the body stands
            float body;
            g_face.Set(FaceOf(hero, &body) ? body : cam, pos);
            ++g_turns;
        }
        const float old = g_face.yaw;
        const int turn = (Held(3) ? 1 : 0) - (Held(2) ? 1 : 0);
        if (look && seen) g_face.Set(cam, pos);
        else if (turn && active && g_clear) g_face.Set(g_face.yaw - Right() * turn * g_turnSpeed * dt, pos);
        else if (!g_walk.on && now - g_steeredAt > 700 && !AnyHeld() && Moves(Job(hero))) {   // it walks somewhere by a click: the view comes round behind it, without haste
            float body;
            if (FaceOf(hero, &body)) {
                const float step = 120.0f * kDeg * dt, d = Wrap(body - g_face.yaw);
                g_face.Set(g_face.yaw + (std::min)(step, (std::max)(-step, d)), pos);
                g_faceDue = false;
            }
        }
        if (look || turn || both || Held(0) || Held(1)) g_free = false;
        face = g_face.yaw;
        if ((look || turn) && std::fabs(Wrap(face - old)) > 0.0005f) {
            ++g_turns;
            g_faceDue = true;
            g_faceSince = now;
            source = 5;
        }
    } else {
        g_face.valid = false;
    }
    if (active && g_clear) {
        if (pad && seen) {
            wish = cam - Right() * std::atan2(g_padX, g_padY);
            source = 3;
            if (behind) g_free = true, g_face.Set(wish, pos);
        } else {
            const int fwd = (Held(0) || both ? 1 : 0) - (Held(1) ? 1 : 0);
            const int side = behind && !look ? 0 : (Held(3) ? 1 : 0) - (Held(2) ? 1 : 0);
            if ((fwd || side) && (behind || seen)) {
                wish = (behind ? face : cam) - Right() * std::atan2(static_cast<float>(side), static_cast<float>(fwd));
                source = 1;
            }
        }
    }
    g_source = source;
    if (g_tracing || (g_walk.on && now % 8 == 0)) g_job = Job(hero);
    Record(hero, pos, now);
    Tread(hero, pos);

    if (source != 1 && source != 3) {
        tp::NotFighting();
        const bool walked = g_walk.on;
        if (g_yield) g_walk.on = g_yield = false;   // the key is up while the other order runs: that one stays
        Halt(hero, pos, true);
        g_walk.blocked = false;
        g_walk.from = 0;
        g_wasBusy = Occupied(hero);
        if (behind && walked) g_faceDue = true, g_faceSince = now, g_faceSentYaw = 1e9f;   // after stepping back or sideways the hero looks ahead again
        if (behind && g_clear) KeepFace(hero, pos, now);
        return;
    }
    g_faceDue = false;
    g_steeredAt = now;
    const bool busy = Occupied(hero);
    static bool fought = false;
    if (behind && tp::Fights(hero, pos, wish)) {   // the enemy of the automatic attack is within reach and the player walks towards it
        if (g_walk.on && !busy) Halt(hero, pos, true);
        g_walk.on = g_yield = false;
        g_wasBusy = busy;
        fought = true;
        return;
    }
    if (fought) fought = false, g_wasBusy = busy;   // (away from it: this walk ends the fight, also in the middle of a swing)
    if (g_yield) {
        if (busy) return;
        g_yield = false;
        g_walk.on = false;
    } else if (busy && !g_wasBusy && g_walk.on) {   // it began while the key was held: the player clicked something
        g_yield = g_wasBusy = true;
        ++g_n.yields;
        return;
    }
    g_wasBusy = busy;
    Steer(hero, pos, wish, now);
    MoveParty(hero, pos, now);
    WatchDirection(pos, wish, now);
}

void WalkInstall(const ds2::Ini& ini) {
    g_walkKeys = ini.Bool("Movement", "WalkKeys", false);
    g_turnSpeed = static_cast<float>((std::min)(360, (std::max)(60, ini.Int("Movement", "TurnSpeed", 180)))) * kDeg;
    static const char* const kNeeded[] = {"?RSMove@GoMind@@QAE_NABUSiegePos@@W4eQPlace@@W4eActionOrigin@@M@Z", "?RSStop@GoMind@@QAEXW4eActionOrigin@@@Z",
                                          "?ConvertSiegePosToNode@@YAXAAUSiegePos@@ABVdatabase_guid@siege@@@Z", "?HitTestTerrain@@YA_NABUSiegePos@@0AAU1@AAUvector_3@@@Z",
                                          "?GetPosition@GoPlacement@@QBEABUSiegePos@@XZ", "?FUBI_GetClassSingleton@UICamera@@CAPAV1@XZ",
                                          "?GetFrontActionJat@GoMind@@QBE?AW4eJobAbstractType@@XZ", "?GetOrientation@GoPlacement@@QBEABUQuat@@XZ"};
    g_ready = true;
    for (const char* n : kNeeded)
        if (!GetProcAddress(GetModuleHandleA(nullptr), n)) {
            g_ready = false;
            ds2::log().Write("SKIP movement: the game has no %s: no walking with the keyboard", n);
        }
    if (g_walkKeys) ds2::log().Write("movement: walking with the keyboard is on");
}

void WalkHooks() {   // only once something of this is switched on: with the shipped settings the game's own code stays untouched
    static bool done = false;
    if (done || !g_ready) return;
    done = true;
    RouteInstall();
    SwingInstall();
}

int WalkLive(const char* key, const char* value) {
    if (!_stricmp(key, "WalkKeys")) {
        g_walkKeys = std::atoi(value) != 0;
        ds2::log().Write("movement: walking with the keyboard %s", g_walkKeys ? "on" : "off");
        return g_ready ? 1 : -1;
    }
    if (!_stricmp(key, "TurnSpeed")) {
        g_turnSpeed = static_cast<float>((std::min)(360, (std::max)(60, std::atoi(value)))) * kDeg;
        return 1;
    }
    return 0;
}

bool WalkKeysOn() { return g_walkKeys; }
bool Walking() { return g_who && (g_source == 1 || g_source == 3); }
bool Steering() { return g_who && g_steeredAt && (g_source == 1 || g_source == 3 || GetTickCount() - g_steeredAt < 600); }

void SetPad(float x, float y) {
    g_padX = x;
    g_padY = y;
    g_padAt = (std::max)(1ul, GetTickCount());
}

std::string Command(const char* line) {
    char b[1024];
    int n = 0;
    if (!std::strncmp(line, "key ", 4)) {   // key W|S|A|D down|up: as if the key's message had arrived
        const char* const at = std::strchr("WSAD", line[4]);
        if (!line[4] || !at) return "error: W S A D";
        TestKey(static_cast<int>(at - "WSAD"), std::strstr(line, "down") != nullptr);
        return "ok";
    }
    if (!std::strncmp(line, "near", 4)) return Near(Hero(), line[4] ? static_cast<float>(std::atof(line + 4)) : 12.0f);
    if (!std::strncmp(line, "log ", 4)) {
        g_log = !std::strcmp(line + 4, "on");
        tp::Trace(g_log);
        return g_log ? "log on" : "log off";
    }
    if (!std::strcmp(line, "ground on")) return g_trod = Trod{true}, "ok";
    if (!std::strcmp(line, "ground")) {
        sprintf_s(b, "ground metres=%.1f off=%.2f longest=%.2f frames=%u offframes=%u from=%.2f,%.2f,%.2f", g_trod.metres, g_trod.offMetres, g_trod.longest, g_trod.frames, g_trod.off, g_trod.from.v[0], g_trod.from.v[1], g_trod.from.v[2]);
        return b;
    }
    if (!std::strcmp(line, "trace on")) {
        g_trace.clear();
        g_traceOrders = g_n.orders;
        g_tracing = true;
        return "trace on";
    }
    if (!std::strncmp(line, "trace raw", 9)) {   // 45 samples from N on: ms forward left job source sent try metres path-end-forward path-end-left keys
        g_tracing = false;
        const size_t from = static_cast<size_t>(std::atoi(line + 9));
        std::string r = std::to_string(g_trace.size()) + "|";
        for (size_t i = from; i < g_trace.size() && i < from + 45; ++i) {
            const Sample& s = g_trace[i];
            sprintf_s(b, "%lu %.2f %.2f %c %d %d %d %.1f %.2f %.2f %d;", static_cast<unsigned long>(s.ms - g_trace[0].ms), s.fwd, s.left, s.moving ? 'M' : 'o', s.source, s.sent, s.index, s.metres,
                      s.planF, s.planL, s.keys);
            r += b;
        }
        return r;
    }
    if (!std::strncmp(line, "trace body", 10)) {   // 45 samples from N on: ms (fine) body-camera camera ordered-camera, in degrees, forward left in metres, sent, metres
        const size_t from = static_cast<size_t>(std::atoi(line + 10));
        std::string r = std::to_string(g_trace.size()) + "|";
        for (size_t i = from; i < g_trace.size() && i < from + 45; ++i) {
            const Sample& s = g_trace[i];
            sprintf_s(b, "%.1f %.2f %.2f %.2f %.4f %.4f %d %.1f;", s.at - g_trace[0].at, Wrap(s.body - s.cam) / kDeg, s.cam / kDeg, Wrap(s.wish - s.cam) / kDeg, s.fwd, s.left, s.sent, s.metres);
            r += b;
        }
        return r;
    }
    Go const hero = Hero();
    Pos pos;
    const bool have = hero && PosOf(hero, &pos);
    static Dir marked;
    if (!std::strcmp(line, "mark")) {   // remember the camera's direction; `orient` tells how far it turned since (an angle by itself means nothing after a change of the node)
        float cam = 0;
        if (!have || !CameraYaw(pos.node(), &cam)) return "mark: none";
        marked.Set(cam, pos);
        return "ok";
    }
    if (!std::strcmp(line, "orient")) {
        float body = 0, cam = 0, face = 0;
        if (!have || !FaceOf(hero, &body)) return "orient: none";
        float away = 0;
        CameraView(pos.node(), &cam, &away);
        const bool f = Facing(pos.node(), &face);
        float old = cam;
        marked.In(pos.node(), &old);
        sprintf_s(b, "orient turned=%.1f body=%.1f cam=%.1f facing=%.1f(%d) node=%08lX pos=%.2f,%.2f,%.2f job=%s chore=%s up=%.2f dist=%.2f", Wrap(cam - old) / kDeg, body / kDeg, cam / kDeg, face / kDeg, f ? 1 : 0, pos.nodeId(), pos.v[0], pos.v[1],
                  pos.v[2], Job(hero), Chore(hero), tp::PivotHeight(), away);
        return b;
    }
    if (!std::strncmp(line, "face ", 5)) {   // face DEG: turn the facing by that much to the right
        if (!have || !g_face.Follow(pos)) return "face: none";
        g_face.Set(g_face.yaw - Right() * static_cast<float>(std::atof(line + 5)) * kDeg, pos);
        ++g_turns;
        g_faceDue = true;
        g_faceSince = GetTickCount();
        return "ok";
    }
    if (!std::strcmp(line, "swing")) return SwingState();
    if (!std::strcmp(line, "auto")) return tp::AutoState();   // the automatic attack behind the hero: what it waits for
    if (!std::strcmp(line, "route log on") || !std::strcmp(line, "route log off")) return RouteLog(line[11] == 'n');
    if (!std::strncmp(line, "route step ", 11)) return RouteStep(static_cast<float>(std::atof(line + 11))), "ok";
    if (!std::strcmp(line, "route")) {
        unsigned asked = 0, straight = 0;
        RouteCounts(&asked, &straight);
        sprintf_s(b, "route asked=%u straight=%u looks=%u mean=%.3f ms most=%.3f ms", asked, straight, g_looks, g_looks ? g_lookAll / g_looks : 0.0, g_lookMost);
        return b;
    }
    if (!std::strncmp(line, "hostlook ", 9)) {
        g_hostLooks = line[9] == '1';
        return "ok";
    }
    if (!std::strcmp(line, "line")) {   // how far the character could walk straight, every 45 degrees to the right, from the camera's direction on
        float cam = 0;
        if (!have || !CameraYaw(pos.node(), &cam)) return "line: none";
        std::string r = ServerLocal() ? "line host" : "line joiner";
        for (int i = 0; i < 8; ++i) {
            Pos end;
            float x = 0, z = 0;
            const float yaw = cam - Right() * i * 45.0f * kDeg;
            if (!Line(hero, Ahead(pos, yaw, kAhead), &end) || !Between(pos, end, &x, &z)) { r += " | none"; continue; }
            sprintf_s(b, " | %.1f m %.0f off", std::sqrt(x * x + z * z), Wrap(std::atan2(x, z) - yaw) / kDeg);
            r += b;
        }
        return r;
    }
    if (!std::strcmp(line, "fine")) {   // the same eight directions, looked at as FreeAlong does, one letter every 0.15 m (Stands, heroes.h): . free, f, e, w = why not, h = too high a step
        float cam = 0;
        if (!have || !CameraYaw(pos.node(), &cam)) return "fine: none";
        const int flags = GroundFlags(hero);
        std::string r = "fine";
        for (int i = 0; i < 8; ++i) {
            const float yaw = cam - Right() * i * 45.0f * kDeg;
            float height = pos.v[1];
            sprintf_s(b, " | %.1f m ", FreeAlong(hero, pos, yaw, kAhead, flags, [](float, const Pos&) {}));
            r += b;
            for (float m = 0.15f; m < kAhead; m += 0.15f) {
                Pos at = Ahead(pos, yaw, m), on;
                at.v[1] = height;
                char c = '.';
                if (Stands(hero, at, flags, &on, &c) && ToNode(&on, pos.node())) {
                    if (std::fabs(on.v[1] - height) >= 0.45f) c = 'h';
                    height = on.v[1];
                }
                r += c;
            }
        }
        return r;
    }
    if (!std::strcmp(line, "party")) {   // the distance and the job of every other member
        Go others[kMostMembers];
        const int k = have ? Others(hero, others) : 0;
        std::string r = "party " + std::to_string(k);
        for (int i = 0; i < k; ++i) {
            Pos p;
            sprintf_s(b, " | %08lX %.1f m %s %s", reinterpret_cast<DWORD>(IdOf(others[i])), PosOf(others[i], &p) ? Distance(pos, p) : -1.0f, Job(others[i]), Chore(others[i]));
            r += b;
        }
        return r;
    }
    if (!std::strncmp(line, "stick ", 6)) {   // stick X Y: as the controller plugin gives it (for 300 ms)
        float x = 0, y = 0;
        sscanf_s(line + 6, "%f %f", &x, &y);
        SetPad(x, y);
        return "ok";
    }
    const bool clear = WorldHasKeys();
    n = sprintf_s(b, "keys=%d ready=%d behind=%d down=%d%d%d%d source=%d walking=%d yield=%d job=%s orders=%u stops=%u slides=%u refused=%u astray=%u dropped=%u blocked=%u yields=%u faces=%u wrong=%u faults=%u lag=%.2f hero=x%08lX target=x%08X world_clear=%d why={%s}",
                  g_walkKeys, g_ready, tp::Behind(), Held(0), Held(1), Held(2), Held(3), g_source, g_walk.on, g_yield, hero ? Job(hero) : "none", g_n.orders, g_n.stops, g_n.slides, g_n.refused, g_n.astray, g_n.dropped,
                  g_n.blocked, g_n.yields, g_n.faces, g_n.wrong, g_groundFaults, have ? Lag(pos) : -1.0f, hero ? reinterpret_cast<DWORD>(IdOf(hero)) : 0, tp::TargetId(), clear, WhyNot().c_str());
    return std::string(b, n > 0 ? n : 0);
}

}  // namespace widescreen::movement
