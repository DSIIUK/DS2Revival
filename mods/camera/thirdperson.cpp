// The camera behind the hero ([Movement] HeroCamera of DS2Revival.ini), Dungeon Siege II (Steam v2.3) and Broken World.
// Design and evidence: docs/analysis/camera-pipeline.md ("Built: soft third person") and docs/architecture/movement.md.
//
// A key (default Home) switches between the game's top-down camera and a camera close behind the screen-party leader.
// The game's own camera controller (UICamera, singleton) keeps working underneath: it holds the camera and the target as two
// SiegePos (the pivot at +0x10, the camera at +0x38; node-local x y z plus the node guid at +0x10 of each) and every frame applies the player's input
// to them (wheel zoom, middle button / key orbit, pitch), clamped by the SiegeCamera limits (min / max distance +0x1e8 / +0x1e4,
// azimuth limits +0x1dc / +0x1e0). So this file does not read input for the view itself; once per camera update, before the engine builds
// the frustum and projection (camera.cpp's hook), while it is on:
//   1. the target is locked on the screen hero (the game's own target lags: it re-centres only after the leader is
//      "meters_until_retrack" away) plus the game's tracking height;
//   2. the camera is the game's pose seen from that target: yaw, pitch and distance are read from the UICamera state (so the
//      wheel and the orbit act), the pitch and the distance ease to the wanted values in the first 0.7 s, and the yaw swings
//      behind the hero's own facing (mods/movement/walk.cpp: A and D turn it, W and S walk along it);
//   3. the result is kept above the terrain and in front of walls (the PICTURE only: the controller keeps the player's distance);
//   4. the pose is written to the UICamera state (so the game's input continues from it) and to the SiegeCamera.
// Leaving eases the distance and the angle back to those of before, then the game's controller owns the camera again.
// camera.cpp widens the SiegeCamera limits only while the camera is behind the hero and puts the game's values back otherwise.
//
// Nothing here is hooked or looked up before the player switches the feature on (Prepare).
#include "../movement/movement.h"
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <vector>

namespace widescreen::tp {
bool Limits(void* cam, float* minPitch, float* maxPitch, float* minDist);
void Step(void* cam, DWORD camSiegePos, DWORD tgtSiegePos);
void After(void* cam, DWORD camWorld, DWORD tgtWorld);
void Probe(void* cam, const float in[4], const float out[4]);
}  // namespace widescreen::tp

namespace {

constexpr float kPi = 3.14159265f;
constexpr float kDeg = kPi / 180.0f;
constexpr float kEase = 0.7f;   // seconds the pose takes to ease in and out

// ---- settings --------------------------------------------------------------------------------------------
bool g_on = false;       // [Movement] HeroCamera
bool g_wanted = false;   // on, or on its way back to the game's camera: Step works
bool g_trace = false;
int g_key = VK_HOME, g_targetKey = VK_TAB;
float g_distance = 5.0f, g_pitch = 20.0f;               // the settings
float g_goDistance = 5.0f, g_goPitch = 20.0f;           // where the view goes when it is switched on: the settings, then what the player last made of them
constexpr float g_minPitch = 8.0f, g_maxPitch = 80.0f, g_minDistance = 2.0f;   // the camera's limits meanwhile (degrees, metres)
bool g_ground = true;   // the camera stays above the ground
void FadeInit();
bool g_wow = true;                  // HeroCameraMouse=wow (game = the game's own buttons)
constexpr int g_lookPx = 4;                   // a button press turns into orbit / mouse-look after this many pixels
bool g_collide = true;              // use the engine's camera collision test on the pose (the functions are found by their bytes)
constexpr float g_colMargin = 0.5f;           // extra metres in front of the wall (the test itself keeps 0.85)
bool g_lockWanted = false;          // UICamera +0x208 set by us while on (the game's own tilt-away is off)
DWORD g_lockWas = 0;
float g_trCol = 0;
float g_liftNow = 0;
constexpr bool g_pull = true;       // the picture is pulled in front of the first terrain-geometry hit from the pivot toward the camera (HitTestTerrain on the segment)
float g_pullNow = 1e9f;             // the distance the pull allows now (eased: in at once, out at 4 m/s)
float g_trPull = 0;
constexpr float g_pullHold = 0.3f;            // seconds the pulled distance is held after the last hit before it eases out (0 = none)
float g_pullHoldUntil = 0;
// jitter statistics of the picture distance (trace only)
float g_stLast = -1, g_stMax = 0, g_stFlipT = -10, g_stWindowT = 0;
bool g_stPulled = false;
unsigned g_stSteps = 0, g_stTrans = 0, g_stFast = 0, g_stPulledSteps = 0;
bool g_pullBroken = false;
double g_pullUs = 0;
unsigned g_pullCalls = 0, g_pullHits = 0, g_pullLogged = 0;
int g_riseLogged = 0;   // the ground lift applied to the picture now
bool g_resume = false;                // the camera behind the hero is wanted: it comes by itself after a map change, a teleport, a save load
bool g_atOnce = false;                // ... now, not a second after the world is there
DWORD g_interactiveSince = 0;
float g_limIn[4] = {0, 0, 0, 0}, g_limOut[4] = {0, 0, 0, 0};   // SiegeCamera min / max azimuth and min / max distance as the update hook found them / left them (trace)
constexpr float g_wowSwing = 6.0f;  // how fast the view follows the hero's facing (share of the turn per second)
bool g_wowFollow = true;                  // false after a left-button orbit, until the hero walks or turns
unsigned g_wowTurns = 0;                  // movement::FacingTurns when it was last looked at
float g_stickX = 0, g_stickY = 0;           // the right stick of a pad (DS2MovementLook)
DWORD g_stickAt = 0;
constexpr float g_stickTurn = 200.0f * kDeg, g_stickTilt = 90.0f * kDeg;   // a second at full tilt
constexpr float g_clearance = 0.7f;       // metres above the ground

// ---- engine entry points ---------------------------------------------------------------------------------
using Singleton_t = void*(__cdecl*)();
using PtrThis_t = void*(__fastcall*)(void* self, void* edx);
using Convert_t = void(__cdecl*)(void* pos, const void* node);
using HitTest_t = bool(__cdecl*)(const void* start, const void* end, void* hit, void* normal);
using GetCamera_t = void*(__fastcall*)(void* engine, void* edx);
using ThisRet_t = int(__fastcall*)(void* self, void* edx);
using Free_t = int(__cdecl*)(int);
using Dir2D_t = void(__fastcall*)(void* placement, void* edx, float* out);

Singleton_t g_engine, g_uiCamera, g_worldState;
GetCamera_t g_getCamera;
PtrThis_t g_getPlacement, g_getPosition;
Convert_t g_convert;
HitTest_t g_hit;
ThisRet_t g_currentState;
Free_t g_inGameInteractive;
Dir2D_t g_dir2D;

template <class T>
T Export(const char* name) {
    return reinterpret_cast<T>(GetProcAddress(GetModuleHandleA(nullptr), name));
}

bool Readable(const void* p, size_t n) {
    MEMORY_BASIC_INFORMATION mbi;
    if (!p || !VirtualQuery(p, &mbi, sizeof(mbi)) || mbi.State != MEM_COMMIT || (mbi.Protect & (PAGE_NOACCESS | PAGE_GUARD))) return false;
    return static_cast<const BYTE*>(p) + n <= static_cast<const BYTE*>(mbi.BaseAddress) + mbi.RegionSize;
}

bool InteractiveGame() {
    void* ws = g_worldState ? g_worldState() : nullptr;
    return ws && g_currentState && g_inGameInteractive && (g_inGameInteractive(g_currentState(ws, nullptr)) & 0xFF) != 0;
}

// ---- positions -------------------------------------------------------------------------------------------
// A SiegePos is 0x28 bytes: x y z at +0, the node guid at +0x10. Everything below is done in the local space of ONE node (the
// camera's), found by converting copies: a node's local space is a translation and a turn about the vertical axis, so differences
// of positions in it are consistent, and two nodes' axes differ by that turn.
struct SPos {
    float v[3];
    BYTE rest[0x28 - 12];
    BYTE* guid() { return reinterpret_cast<BYTE*>(this) + 0x10; }
};
static_assert(sizeof(SPos) == 0x28, "SiegePos");

// UICamera: the PIVOT (the target, the hero plus the tracking height in modes 5 / 6: update 0x45e222 copies the leader's point into +0x10) is at +0x10;
// the CAMERA is +0x38, which the integrator 0x45d1a1 moves about +0x10 (pitch, yaw, zoom) and writes back. (include/game/ui_camera.h has them the other way.)
constexpr DWORD kUiTgt = 0x10, kUiCam = 0x38;

enum State { Off, In, On, Out };
State g_state = Off;
LARGE_INTEGER g_t0{}, g_last{};   // the state began / the last Step
float g_stateT = 0;
bool g_saved = false;             // the game's view at entering, for the way back: distance, angle, height of the target above the hero
float g_saveDist = 18.0f, g_savePitch = 0.6f, g_saveUp = 1.5f;
SPos g_wroteC, g_wroteT;          // what was written last
bool g_wrote = false;
SPos g_prevH;                     // hero position at the last velocity sample
LARGE_INTEGER g_prevHT{};
bool g_prevHValid = false;
float g_vel[3];                   // hero velocity (node space of the sample), metres per second
float g_holdUntil = 0;            // user is orbiting: no swing before this state time
float g_time = 0;                 // seconds since the plugin's first Step (monotonic)
// trace values
float g_trYaw = 0, g_trPitch = 0, g_trDist = 0, g_trErel = 0, g_trSpeed = 0, g_trLift = 0, g_trHeroHead = 0, g_trFace = 0, g_trNodeYaw = 0;
bool g_trSwing = false, g_trHold = false;
float g_nextTrace = 0;
DWORD g_trNode = 0, g_trHeroNode = 0, g_trUiNode = 0;
int g_logged = 0;

float Wrap(float a) {
    while (a > kPi) a -= 2 * kPi;
    while (a < -kPi) a += 2 * kPi;
    return a;
}

bool GetHero(SPos* out) {
    void* hero = ds2::party::Hero();
    void* pl = hero ? g_getPlacement(hero, nullptr) : nullptr;
    const BYTE* pos = pl ? static_cast<const BYTE*>(g_getPosition(pl, nullptr)) : nullptr;
    if (!pos || !Readable(pos, 0x28)) return false;
    std::memcpy(out, pos, 0x28);
    if (g_trace && g_dir2D) {
        float d[3] = {0, 0, 0};
        g_dir2D(pl, nullptr, d);
        g_trFace = std::atan2(d[0], d[2]) / kDeg;
    }
    return true;
}

// ConvertSiegePosToNode (Steam 0x6bef30) does nothing, silently, when either node is not known to the engine (the guid is then left as it
// was): a result whose guid is not the wanted node's is a failure. database_guid is 0x18 bytes in the SiegePos (+0x10 .. +0x27).
bool g_convFail = false;
int g_convFails = 0;
SPos InNode(const SPos& p, const BYTE* node) {
    SPos c = p;
    g_convert(&c, node);
    if (std::memcmp(c.guid(), node, 0x18) != 0) g_convFail = true;
    return c;
}

float Len3(const float* a) { return std::sqrt(a[0] * a[0] + a[1] * a[1] + a[2] * a[2]); }

// HitTestTerrain on a joiner crashed the game within seconds of the hero starting to walk (three of three runs on the multiplayer loopback; none with the ground lift off or the
// plugin off): the client's node data is not complete. The lift is therefore only used where the server is local (single player, the host), and every call is guarded
// against an access violation (the lift then switches itself off for the session).
bool IsServerLocalNow() {
    static auto fn = Export<bool(__cdecl*)()>("?IsServerLocal@@YA_NXZ");
    return fn && fn();
}

bool SafeHit(const SPos* a, const SPos* b, SPos* hit, float* n) {
    __try {
        return g_hit(a, b, hit, n);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        g_ground = false;
        ds2::log().Write("thirdperson: HitTestTerrain raised an access violation: ground lift switched off for this session");
        return false;
    }
}

bool SafePullHit(const SPos* a, const SPos* b, SPos* hit, float* n) {
    __try {
        return g_hit(a, b, hit, n);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        g_pullBroken = true;
        ds2::log().Write("thirdperson: HitTestTerrain raised an access violation: the geometry pull is off for this session");
        return false;
    }
}

// The terrain height at a point of the node's space: a vertical ray from `up` metres above to 8 below. false = no ground found.
bool GroundY(const SPos& at, float up, const BYTE* node, float* y) {
    SPos a = at, b = at, hit;
    std::memset(&hit, 0, sizeof(hit));
    float n[3] = {0, 0, 0};
    a.v[1] += up;
    b.v[1] -= 8.0f;
    if (!g_hit || !SafeHit(&a, &b, &hit, n)) return false;
    SPos h = InNode(hit, node);
    if (!std::isfinite(h.v[1])) return false;
    *y = h.v[1];
    return true;
}

// ---- the step --------------------------------------------------------------------------------------------
void Begin(State s) {
    g_liftNow = 0;
    g_pullNow = 1e9f;
    if (s == In) g_resume = true;
    if (s == Out) g_resume = false;   // the player switched it off
    if (s == In && g_collide) {   // the game's own collision answer (a tilt up) is off while we ask the engine ourselves
        void* ui0 = g_uiCamera ? g_uiCamera() : nullptr;
        if (ui0 && Readable(static_cast<BYTE*>(ui0) + 0x208, 4) && !g_lockWanted) {
            g_lockWas = *reinterpret_cast<DWORD*>(static_cast<BYTE*>(ui0) + 0x208);
            *reinterpret_cast<DWORD*>(static_cast<BYTE*>(ui0) + 0x208) = 1;
            g_lockWanted = true;
            ds2::log().Write("thirdperson: UICamera lock word +0x208 was %lu, set to 1 while third person is on", g_lockWas);
        }
    }
    if ((s == Off || s == Out) && g_lockWanted) {
        void* ui0 = g_uiCamera ? g_uiCamera() : nullptr;
        if (ui0 && Readable(static_cast<BYTE*>(ui0) + 0x208, 4)) *reinterpret_cast<DWORD*>(static_cast<BYTE*>(ui0) + 0x208) = g_lockWas;
        g_lockWanted = false;
    }
    if (s == In) {
        g_wowFollow = true;
    }
    g_state = s;
    if (s == In) g_logged = 0;
    g_stateT = 0;
    g_holdUntil = 0;
    ds2::log().Write("thirdperson: %s", s == In ? "on" : s == Out ? "off (easing back to the game's camera)" : "off");
}

void Enter(bool byPlayer) {
    if (!InteractiveGame() || widescreen::photo::Active()) {
        ds2::log().Write("thirdperson: not now (%s)", InteractiveGame() ? "photo mode" : "not in a game");
        return;
    }
    void* ui = g_uiCamera ? g_uiCamera() : nullptr;
    SPos h;
    if (!ui || !Readable(static_cast<BYTE*>(ui) + 0x10, 0x60) || !GetHero(&h)) {
        ds2::log().Write("thirdperson: not now (no camera controller or no hero)");
        return;
    }
    if (g_state == Off && (byPlayer || !g_saved)) {   // (after a map change the game has put its camera at that place's start: the player's own view is the one kept from before)
        BYTE* u = static_cast<BYTE*>(ui);
        SPos c, t;
        std::memcpy(&c, u + kUiCam, 0x28);
        std::memcpy(&t, u + kUiTgt, 0x28);
        g_convFail = false;
        t = InNode(t, c.guid());
        h = InNode(h, c.guid());
        if (!g_convFail) {
            const float v[3] = {c.v[0] - t.v[0], c.v[1] - t.v[1], c.v[2] - t.v[2]};
            g_saveDist = Len3(v);
            g_savePitch = std::atan2(v[1], std::sqrt(v[0] * v[0] + v[2] * v[2]));
            g_saveUp = t.v[1] - h.v[1];
            if (!(g_saveUp > 0 && g_saveUp < 5.0f)) g_saveUp = 1.5f;
            g_saved = std::isfinite(g_saveDist) && g_saveDist > 1.0f;
        }
        g_convFail = false;
    }
    g_wrote = false;
    g_prevHValid = false;
    std::memset(g_vel, 0, sizeof(g_vel));
    Begin(In);
}

void Leave() {
    if (g_state == In || g_state == On) Begin(Out);
}

void Toggle() {
    if (g_state == Off || g_state == Out) Enter(true);
    else Leave();
}

// The engine's camera collision (UICamera::CameraCollision, Steam 0x45cc5e, byte-matched in recon/camera/collision.cpp): thiscall (this = UICamera, camera world vector, pivot world
// vector, commit, occluders), result in AL. It lengthens the pivot -> camera segment by 0.85 m, tests it against the opaque nodes of the camera's region that carry bounds_camera
// (occluders = 0) and with commit moves the camera to the nearest hit minus the margin (the hit is first lengthened to at least 1.7 m). The game's own integrator calls it on the
// state it keeps and answers a hit by tilting the camera up (the pull-in branch never runs): in an interior that turned the third-person view into a top-down one. So the
// game's call is switched off (UICamera +0x208, the lock word the test checks first, set while third person is on) and this plugin asks the same function on the pose it wrote and
// pulls only the picture in (the SiegeCamera), keeping the player's distance in the UICamera state. The world vectors come from the UICamera's own converters (0x45ba3f camera,
// 0x45ba7a pivot), so the node frame of the call is the engine's. Not available in Broken World (its code is call-obfuscated: no match for the bytes).
using VecOut_t = float*(__fastcall*)(void* ui, void* edx, float* out);
using Collision_t = char(__fastcall*)(void* ui, void* edx, float* camera, const float* target, int commit, int occluders);
VecOut_t g_camWorld, g_pivWorld;
Collision_t g_collision;

char SafeCollision(void* ui, float* cam, const float* tgt) {
    __try {
        return g_collision(ui, nullptr, cam, tgt, 1, 0);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        g_collide = false;
        ds2::log().Write("thirdperson: the engine's camera collision raised an access violation: switched off for this session");
        return 0;
    }
}

void FindCollision() {
    g_camWorld = reinterpret_cast<VecOut_t>(ds2::FindUnique("55 8B EC 56 8B F1 8B 0D ?? ?? ?? ?? 8D 46 48 50 E8 ?? ?? ?? ?? 83 C6 38 85 C0 74 10 56 FF 75 08 8B C8 E8"));
    g_pivWorld = reinterpret_cast<VecOut_t>(ds2::FindUnique("55 8B EC 56 8B F1 8B 0D ?? ?? ?? ?? 8D 46 20 50 E8 ?? ?? ?? ?? 83 C6 10 85 C0 74 10 56 FF 75 08 8B C8 E8"));
    g_collision = reinterpret_cast<Collision_t>(ds2::FindUnique("55 8B EC 81 EC 80 00 00 00 53 56 57 8B F9 8B 0D ?? ?? ?? ?? FF B1 C0 00 00 00 E8 ?? ?? ?? ?? 8B F0 85 F6 89 75 EC 0F 84"));
    if (!g_collision) {
        // Broken World (0x46511d): the same function, but its `sub esp, 0x80` was moved into a SecuROM slot (`jmp [slot]` in its place, six bytes: what BindSlots resolves) and
        // its calls are real calls again; the camera converter (0x463edf in the Steam layout) is obfuscated there and not needed: the pivot converter (BW 0x463f1a, the Steam
        // pattern matches it) reads a SiegePos at +0x10 and its node guid at +0x20 of `this`, so a copy of the camera's SiegePos at +0x10 of a scratch object gives the same answer.
        g_collision = reinterpret_cast<Collision_t>(ds2::FindUnique("55 8B EC FF 25 ?? ?? ?? ?? 53 56 57 8B F9 8B 0D ?? ?? ?? ?? FF B1 C0 00 00 00 E8 ?? ?? ?? ?? 8B F0 85 F6 89 75 EC 0F 84"));
        if (g_collision) ds2::log().Write("thirdperson: camera collision: the Broken World layout (the first instruction in a SecuROM slot)");
    }
    if (!g_pivWorld || !g_collision) {
        ds2::log().Write("thirdperson: camera collision: the engine's functions were not found: the pose is not tested against walls");
        g_collide = false;
    } else {
        ds2::log().Write("thirdperson: camera collision: engine test at %p, converters %p / %p", reinterpret_cast<void*>(g_collision), reinterpret_cast<void*>(g_camWorld),
                         reinterpret_cast<void*>(g_pivWorld));
    }
}

// The world vector of the camera position kept at UICamera +0x38: the engine's camera converter where it was found, else the pivot converter on a scratch object holding the
// same SiegePos at +0x10 (the node guid is then at +0x20, where the converter reads it).
void CamWorld(BYTE* ui, float* out) {
    if (g_camWorld) {
        g_camWorld(ui, nullptr, out);
        return;
    }
    alignas(8) BYTE fake[0x60] = {};
    std::memcpy(fake + 0x10, ui + 0x38, 0x28);
    g_pivWorld(fake, nullptr, out);
}

// After the pose is written: ask the engine whether the pivot -> camera segment runs into a wall and pull the picture in front of it. Returns the pulled distance (0 = no pull).
float ApplyCollision(BYTE* ui, void* cam, DWORD camSiegePos, const SPos& pivot, const SPos& camera) {
    if (!g_collide || !g_collision || !g_pivWorld) return 0;
    float cw[3], tw[3];
    CamWorld(ui, cw);
    g_pivWorld(ui, nullptr, tw);
    float d0 = std::sqrt((cw[0] - tw[0]) * (cw[0] - tw[0]) + (cw[1] - tw[1]) * (cw[1] - tw[1]) + (cw[2] - tw[2]) * (cw[2] - tw[2]));
    if (!(d0 > 0.5f) || !std::isfinite(d0)) return 0;
    float c2[3] = {cw[0], cw[1], cw[2]};
    DWORD* lock = reinterpret_cast<DWORD*>(ui + 0x208);
    DWORD saved = *lock;
    *lock = 0;   // the test is skipped while the lock word is set
    char hit = SafeCollision(ui, c2, tw);
    *lock = saved;
    if (!hit) return 0;
    float d1 = std::sqrt((c2[0] - tw[0]) * (c2[0] - tw[0]) + (c2[1] - tw[1]) * (c2[1] - tw[1]) + (c2[2] - tw[2]) * (c2[2] - tw[2])) - g_colMargin;
    if (d1 < 1.7f) d1 = 1.7f < d0 ? 1.7f : d0;
    if (!(d1 < d0 - 0.02f)) return 0;
    float f = d1 / d0;
    SPos pc = camera;
    for (int i = 0; i < 3; ++i) pc.v[i] = pivot.v[i] + (camera.v[i] - pivot.v[i]) * f;
    std::memcpy(static_cast<BYTE*>(cam) + camSiegePos, &pc, 0x28);   // the picture only: the UICamera keeps the distance the player chose
    return d1;
}

// Hero velocity in the camera's node space: a sample at least 80 ms old.
void Velocity(const SPos& h, const BYTE* node, const LARGE_INTEGER& now, const LARGE_INTEGER& freq) {
    if (!g_prevHValid) {
        g_prevH = h;
        g_prevHT = now;
        g_prevHValid = true;
        return;
    }
    float dt = static_cast<float>(now.QuadPart - g_prevHT.QuadPart) / static_cast<float>(freq.QuadPart);
    if (dt < 0.08f) return;
    g_convFail = false;
    SPos p = InNode(g_prevH, node);
    if (g_convFail) {
        g_convFail = false;
        g_prevH = h;
        g_prevHT = now;
        return;
    }
    if (dt > 0.5f) {
        std::memset(g_vel, 0, sizeof(g_vel));
    } else {
        for (int i = 0; i < 3; ++i) g_vel[i] = (h.v[i] - p.v[i]) / dt;
    }
    g_prevH = h;
    g_prevHT = now;
}

// The camera's physical yaw, accumulated: the world frame the engine reports (SiegeCamera +0x178 / +0x184) is re-rooted from time to time (the
// vectors then turn by a multiple of 90 degrees while the picture does not), so the yaw of two samples is compared in ONE node's space: the previous
// pair is converted into the current node. Trace only.
SPos g_pyC, g_pyT;
bool g_pyValid = false;
float g_physYaw = 0;   // degrees, unwrapped
void TraceYaw(const SPos& C, const SPos& T, const BYTE* node) {
    if (g_pyValid) {
        g_convFail = false;
        SPos pc = InNode(g_pyC, node), pt = InNode(g_pyT, node);
        if (!g_convFail) {
            float a = std::atan2(pc.v[0] - pt.v[0], pc.v[2] - pt.v[2]), b = std::atan2(C.v[0] - T.v[0], C.v[2] - T.v[2]);
            g_physYaw += Wrap(b - a) / kDeg;
        }
        g_convFail = false;
    }
    g_pyC = C;
    g_pyT = T;
    g_pyValid = true;
}

// Trace only (the vanilla camera): the hero's velocity against the game's own view direction.
void TraceOnly(void* cam, DWORD camSiegePos, DWORD tgtSiegePos) {
    SPos hero;
    BYTE* c = static_cast<BYTE*>(cam);
    if (!Readable(c + tgtSiegePos, 0x28) || !GetHero(&hero)) return;
    SPos C, T;
    std::memcpy(&C, c + camSiegePos, 0x28);
    std::memcpy(&T, c + tgtSiegePos, 0x28);
    const BYTE* node = C.guid();
    T = InNode(T, node);
    SPos H = InNode(hero, node);
    LARGE_INTEGER now, freq;
    QueryPerformanceCounter(&now);
    QueryPerformanceFrequency(&freq);
    Velocity(H, node, now, freq);
    float vh = std::sqrt(g_vel[0] * g_vel[0] + g_vel[2] * g_vel[2]);
    float vx = C.v[0] - T.v[0], vz = C.v[2] - T.v[2], hl = std::sqrt(vx * vx + vz * vz);
    g_trNodeYaw = std::atan2(vx, vz) / kDeg;
    TraceYaw(C, T, node);
    g_trSpeed = vh;
    g_trHeroHead = vh > 0.8f ? std::atan2(g_vel[0], g_vel[2]) / kDeg : 9999.0f;
    g_trErel = vh > 0.8f ? Wrap(std::atan2(g_vel[0], g_vel[2]) - std::atan2(-vx, -vz)) / kDeg : 0;
    g_trPitch = std::atan2(C.v[1] - T.v[1], hl) / kDeg;
    g_trDist = std::sqrt(vx * vx + vz * vz + (C.v[1] - T.v[1]) * (C.v[1] - T.v[1]));
    g_trSwing = false;
    g_trLift = 0;
}


// ---- the mouse scheme ("same as WoW") ------------------------------------------------------------------------------
// UIGame's input callbacks are registered by name; each is a tiny thunk that tests UIGame +0x96 (buttons swapped) and jumps to the
// left-button or the right-button handler (Steam: "context_down" 0x4797c9 / "context_up" 0x4790ca, "selection_down" 0x4797a3 /
// "selection_up" 0x4797b6; found at start-up by the registration `push <name>; lea ecx,[ebp-4]; mov edi, <thunk>`). They run only for
// clicks no interface window took, so hooking them leaves both buttons over inventory, panels and dialogues alone.
// Which physical button is which: measured with the harness, a left click (WM_LBUTTONDOWN) reaches the "selection_*" thunks and a right click the
// "context_*" ones: the input bindings name the callbacks, and UIGame +0x96 (the swap setting) decides inside the thunk which handler runs, so in
// the default setting the left button ends in ContextAction (use / get / open / talk) and the right button in SelectionAction (attack, break, talk,
// use, get; the game's tooltips: RIGHT-CLICK to attack). The hooks sit in front of the swap, so they are the physical buttons whatever the setting.
// While third person is on with HeroCameraMouse=wow both pairs are swallowed and replaced:
//   hold + move past 4 pixels -> the engine's own free look (UICamera::SetFreeLook: pointer hidden and recentred, mouse deltas
//     turn the camera in modes 5 / 7), left button = orbit, right button = mouse-look (walk.cpp turns the hero with it);
//   left click: object under the pointer: hostile or NPC -> becomes the target (no action); an item or usable object -> the game's own
//     left click (picks up, opens, uses); bare ground -> the target is cleared;
//   right click: hostile -> target + auto-attack (SelectionAction, re-issued when the hero is idle until it dies, another order, or
//     he walks away); NPC / item / container / door / breakable -> SelectionAction on it (talk, pick up, open, use, break); nothing
//     under the pointer but a hostile target -> attack the target.
using Thunk_t = int(__fastcall*)(void* self, void* edx);
using FreeLook_t = void(__fastcall*)(void* ui, void* edx, int on);
using MouseGet_t = int(__fastcall*)(void* shell, void* edx);
using MouseSet_t = void(__fastcall*)(void* shell, void* edx, int v);
using GoBool_t = bool(__fastcall*)(void* go, void* edx);
using GoPtr_t = void*(__fastcall*)(void* go, void* edx);
using IsEnemy_t = bool(__fastcall*)(void* mind, void* edx, const void* go);
using CommandObject_t = bool(__cdecl*)(void* obj, const char* name, const void* goid, bool queue);
using ResolveGo_t = void*(__fastcall*)(const void* goid, void* edx);
using GetLife_t = int(__fastcall*)(void* aspect, void* edx);
using ToStr_t = const char*(__cdecl*)(int);
using JobOf_t = int(__fastcall*)(void* mind, void* edx);
using GetCursorPos_t = BOOL(WINAPI*)(LPPOINT);
using SetCursorPos_t = BOOL(WINAPI*)(int, int);
FreeLook_t g_setFreeLook;
MouseGet_t g_mouseX, g_mouseY;
MouseSet_t g_setMouseX, g_setMouseY;
Singleton_t g_shell, g_goDb, g_commands;
GoBool_t g_isSelectable, g_hasActor, g_isScreenPartyMember;
using FocusGo_t = const void*(__fastcall*)(void* db, void* edx);
FocusGo_t g_focusGoDiag;
GoPtr_t g_getMind, g_getAspect, g_getGoid;
IsEnemy_t g_isEnemy;
CommandObject_t g_selectionAction, g_contextAction;
using RSAttack_t = bool(__fastcall*)(void* mind, void* edx, const void* goid, int qplace, int origin);
RSAttack_t g_rsAttack;
ResolveGo_t g_resolveGo;
GetLife_t g_lifeState;
ToStr_t g_lifeName, g_jobName;
JobOf_t g_jobOf;
GetCursorPos_t g_getCursorPos;   // the exe's own import slots: a test harness (ds2dev) replaces them with a virtual pointer
SetCursorPos_t g_setCursorPos;

struct Button {
    const char* name;
    Thunk_t down = nullptr, up = nullptr;   // the game's own handlers (the trampolines of the hooked thunks)
    bool pending = false, look = false, swallowUp = false, held = false;
    DWORD downMs = 0, looseMs = 0;
    int x = 0, y = 0;
    POINT screen{};
};
Button g_left{"left"}, g_right{"right"};
bool g_mouseReady = false;   // the hooks are in
bool g_both = false;   // both buttons held in the world: run forward (tp::BothButtons) with the camera in mouse-look
void* g_uiGame = nullptr;
DWORD g_targetId = 0;   // the selected target's goid (0 = none); the goid, not a pointer: the Go may die
bool g_autoAttack = false;
DWORD g_autoAt = 0;
ds2::party::AttackAgain g_again;   // for a player who joined
int g_clicks = 0, g_looks = 0;

bool Targeting() { return g_wanted && (g_state == In || g_state == On) && !widescreen::photo::Active(); }   // Tab chooses an enemy, with either mouse
bool Scheme() { return g_wow && Targeting(); }

int MouseX() {
    void* sh = g_shell ? g_shell() : nullptr;
    return sh && g_mouseX ? g_mouseX(sh, nullptr) : 0;
}
int MouseY() {
    void* sh = g_shell ? g_shell() : nullptr;
    return sh && g_mouseY ? g_mouseY(sh, nullptr) : 0;
}

bool Alive(void* go) {
    void* a = go && g_getAspect ? g_getAspect(go, nullptr) : nullptr;
    const char* n = a && g_lifeState && g_lifeName ? g_lifeName(g_lifeState(a, nullptr)) : nullptr;
    return n && !std::strncmp(n, "ls_alive", 8);
}

void* HeroMind() {
    void* hero = ds2::party::Hero();
    return hero && g_getMind ? g_getMind(hero, nullptr) : nullptr;
}

bool ServerLocal() {
    static auto fn = Export<bool(__cdecl*)()>("?IsServerLocal@@YA_NXZ");
    return fn && fn();
}

bool Hostile(void* go) {
    void* mind = HeroMind();
    return go && mind && g_isEnemy && g_hasActor && g_hasActor(go, nullptr) && Alive(go) && g_isEnemy(mind, nullptr, go);
}

// The Go under the pointer, the way the game's own click finds it (Steam 0x478afd): the LAST selectable entry of the GoDb hover
// list (begin / end at GoDb +0x24 / +0x28) whose +0xc3 bit 6 is clear. A member of the screen party is not a target.
// First choice: the renderer's pick of the last frame (SiegeEngine +0x40: nearest hit goid +0x34, its distance +0x3c, FLT_MAX when nothing was hit; the list of every
// hit goid begins / ends at +0x40 / +0x44 of that object): the nearest selectable one. The GoDb hover list below was empty at every test click, also with the pointer
// over an NPC that showed the hover cursor.
void* PickGo() {
    BYTE* pick = nullptr;
    void* engine = g_engine ? g_engine() : nullptr;
    if (engine && Readable(static_cast<BYTE*>(engine) + 0x40, 4)) pick = *reinterpret_cast<BYTE**>(static_cast<BYTE*>(engine) + 0x40);
    if (!pick || !Readable(pick, 0x60) || !g_resolveGo || !g_isSelectable) return nullptr;
    float dist = *reinterpret_cast<float*>(pick + 0x3c);
    if (!(dist > 0 && dist < 1e20f)) return nullptr;
    DWORD ids[16];
    int n = 0;
    ids[n++] = *reinterpret_cast<DWORD*>(pick + 0x34);
    DWORD* b = *reinterpret_cast<DWORD**>(pick + 0x40);
    DWORD* e = *reinterpret_cast<DWORD**>(pick + 0x44);
    if (b && e > b && e - b <= 64 && Readable(b, (e - b) * 4)) {
        if (g_trace) ds2::log().Write("thirdperson: pick: nearest goid %08lX at %.2f m, %d goids in the hit list", ids[0], dist, static_cast<int>(e - b));
        for (DWORD* i = b; i != e && n < 16; ++i) ids[n++] = *i;
    }
    for (int i = 0; i < n; ++i) {
        void* go = ids[i] ? g_resolveGo(reinterpret_cast<const void*>(static_cast<uintptr_t>(ids[i])), nullptr) : nullptr;
        if (go && Readable(go, 0xd0) && g_isSelectable(go, nullptr) && !(static_cast<BYTE*>(go)[0xc3] & 0x40)) {
            if (g_isScreenPartyMember && g_isScreenPartyMember(go, nullptr)) continue;
            return go;
        }
    }
    return nullptr;
}

DWORD g_testHover = 0;   // harness: pretend the pointer is over this goid (DS2MovementTestClick)
bool g_testNothing = false;   // ... or over nothing

void* HoverGo() {
    if (g_testNothing) return nullptr;
    if (g_testHover && g_resolveGo) return g_resolveGo(reinterpret_cast<const void*>(static_cast<uintptr_t>(g_testHover)), nullptr);
    if (void* go = PickGo()) return go;
    BYTE* db = static_cast<BYTE*>(g_goDb ? g_goDb() : nullptr);
    if (!db || !Readable(db + 0x24, 8) || !g_isSelectable) return nullptr;
    void** b = *reinterpret_cast<void***>(db + 0x24);
    void** e = *reinterpret_cast<void***>(db + 0x28);
    if (!b || e < b || e - b > 256 || !Readable(b, (e - b) * sizeof(void*) + 4)) return nullptr;
    void* hit = nullptr;
    for (void** i = b; i != e; ++i) {
        if (!Readable(*i, 0xd0)) continue;
        if (g_isSelectable(*i, nullptr) && !(static_cast<BYTE*>(*i)[0xc3] & 0x40)) hit = *i;
    }
    if (hit && g_isScreenPartyMember && g_isScreenPartyMember(hit, nullptr)) return nullptr;
    return hit;
}

// The goid is the dword at Go +0x68 (the game's own click copies it from there, Steam 0x478afd); Go::GetGoid returned a pointer whose dword read 0 at the first test.
DWORD GoidValue(void* go) { return go && Readable(static_cast<BYTE*>(go) + 0x68, 4) ? *reinterpret_cast<DWORD*>(static_cast<BYTE*>(go) + 0x68) : 0; }

// A Goid_* argument of the exports (GetGo, SelectionAction, RSAttack ...) is the goid value itself passed as a pointer (as the game's scripts do).
const void* AsGoid(DWORD id) { return reinterpret_cast<const void*>(static_cast<uintptr_t>(id)); }

void* TargetGo() { return g_targetId && g_resolveGo ? g_resolveGo(AsGoid(g_targetId), nullptr) : nullptr; }

void* Commands() {
    void** slot = static_cast<void**>(g_commands ? g_commands() : nullptr);
    return slot && Readable(slot, 4) ? *slot : nullptr;
}

bool IssueSelection(DWORD id) {
    void* obj = Commands();
    return obj && g_selectionAction && id && g_selectionAction(obj, "selection_action$", AsGoid(id), false);
}

// commands.skrit: selection_action$ talks only to a FRIEND of the first member (and otherwise attacks, which a neutral person refuses); context_action$ also talks, uses, opens and gets.
bool IssueContext(DWORD id) {
    void* obj = Commands();
    return obj && g_contextAction && id && g_contextAction(obj, "context_action$", AsGoid(id), false);
}

void SetTarget(void* go) {
    g_targetId = go ? GoidValue(go) : 0;
    if (!go) g_autoAttack = false;
    ds2::log().Write("thirdperson: target %s (goid %08lX)", go ? "selected" : "cleared", g_targetId);
}

// The attack order: the game's own selection_action$; when the skrit refuses it (it did for a hostile clone at the test place: accepted=0) the order the
// click commands end in, GoMind::RSAttack(goid, QP_CLEAR = 5, AO_USER = 1) on the screen hero.
bool IssueAttack(DWORD id, const char** how) {
    *how = "selection_action$";
    if (IssueSelection(id)) return true;
    *how = "RSAttack";
    void* mind = HeroMind();
    return mind && g_rsAttack && id && g_rsAttack(mind, nullptr, AsGoid(id), 5, 1);
}

ds2::party::Goid g_autoHero = nullptr;   // who attacks: another member of the party does not go on with it
bool g_struck = false;                   // the attack was ordered at least once since it was armed
bool g_fighting = false;                 // a walking key is held towards the enemy within reach: the hero stands and fights
void ArmAttack() {
    g_autoAttack = true;
    g_autoHero = ds2::party::IdOf(ds2::party::Hero());
    g_autoAt = GetTickCount();
    g_struck = false;
    ds2::log().Write("thirdperson: auto-attack armed on goid %08lX", g_targetId);
}

// A power of the power bar waits for its place or its target (UICommands::IsActiveSkillMode).
bool PowerArmed() {
    using Armed_t = bool(__fastcall*)(void*, void*);
    static const auto armed = Export<Armed_t>("?IsActiveSkillMode@UICommands@@QAE_NXZ");
    void* ui = g_commands ? g_commands() : nullptr;
    return ui && armed && armed(ui, nullptr);
}

// How far the attack reaches from here, in metres: the game's own distance for the weapon or spell in hand and the size of the enemy, and half a metre that the attack order walks itself.
float Reach(void* hero, void* go) {
    static auto const ideal = Export<float(__fastcall*)(void*, void*, const void*)>("?GetIdealAttackDistance@GoMind@@QBEMPBVGo@@@Z");
    void* const mind = ds2::party::MindOf(hero);
    return mind && ideal && go ? ideal(mind, nullptr, go) + 0.5f : 0.0f;
}
// The game's look between the two says no for single moments in the middle of a fight, so it counts only for the start of one (`sight`), and not right in front of the enemy.
bool InReach(void* hero, void* go, bool sight = true, float more = 0) {
    ds2::party::Pos a, b;
    if (!ds2::party::PosOf(hero, &a) || !ds2::party::PosOf(go, &b)) return false;
    return ds2::party::Distance(a, b) < Reach(hero, go) + more && (!sight || ds2::party::Distance(a, b) < 0.6f * Reach(hero, go) || widescreen::movement::Sees(hero, go));
}

// The automatic attack, as in World of Warcraft: a right click on an enemy arms it (the outline blinks), the player does the walking, and whenever the enemy is within reach the hero strikes.
// It ends with the enemy, when another member of the party is chosen, when the target is dropped (a left click on the ground) or left far behind.
constexpr float kForgetMetres = 40.0f;
const char* g_autoWaits = "off";   // what it waits for (`mv auto`)
void EndAuto(const char* why) {
    g_autoAttack = false;
    g_autoWaits = "off";
    ds2::log().Write("thirdperson: auto-attack ends (%s)", why);
}

void AutoStep() {
    if (!g_autoAttack) return;
    void* const go = TargetGo();
    void* const hero = ds2::party::Hero();
    if (!Scheme() || !go || !Alive(go) || !hero) return EndAuto(!go || !Alive(go) ? "the target is gone" : "third person is off");
    if (ds2::party::IdOf(hero) != g_autoHero) return EndAuto("another member of the party was chosen");
    const DWORD now = GetTickCount();
    if (PowerArmed()) {   // the order to attack would use the power on this target
        g_autoWaits = "a power is armed";
        g_autoAt = now + 300;
        return;
    }
    ds2::party::Pos a, b;
    if (ds2::party::PosOf(hero, &a) && ds2::party::PosOf(go, &b) && ds2::party::Distance(a, b) > kForgetMetres) {
        EndAuto("the target is far away");
        g_targetId = 0;
        return;
    }
    const auto wait = [](const char* what) { g_autoWaits = what; };
    if (static_cast<LONG>(now - g_autoAt) < 0) return wait("the last order is new");
    if (!InReach(hero, go)) return wait(InReach(hero, go, false) ? "out of sight" : "out of reach");
    if (widescreen::movement::Walking() && !g_fighting) return wait("the hero walks");   // the player walks past or away
    const bool host = ds2::party::ServerLocal();
    if (host ? !ds2::party::Idles(ds2::party::Job(hero)) && !g_fighting : g_struck && !g_again.Due(hero, now)) return wait("another job");
    if (host && ds2::party::Occupied(hero)) return wait("a fight goes on");
    if (!widescreen::movement::SwingOver()) return wait("the swing is not over");   // the game calls a hero idle at times while the swing still plays: a new order would cut it and start the next one early
    const char* how = "";
    const std::string was = std::string(ds2::party::Job(hero)) + " " + ds2::party::Chore(hero) + " " + widescreen::movement::SwingState();
    const bool ok = IssueAttack(g_targetId, &how);
    g_struck = true;
    g_autoWaits = "nothing";
    g_autoAt = now + 300;
    g_again.Ordered(now);
    if (!ok) return EndAuto("the game refused the order");
    ds2::log().Detail("thirdperson: auto-attack strikes via %s (%s)", how, was.c_str());
}

void StartLook(Button& b) {
    void* ui = g_uiCamera ? g_uiCamera() : nullptr;
    if (!ui || !g_setFreeLook) return;
    b.pending = false;
    b.look = true;
    if (&b == &g_left) g_wowFollow = false;   // an orbit: the view stays where it was put until the hero walks or turns
    ++g_looks;
    if (g_getCursorPos) g_getCursorPos(&b.screen);
    g_setFreeLook(ui, nullptr, 1);
    ds2::log().Write("thirdperson: %s button: %s on (pointer at %d,%d)", b.name, &b == &g_right ? "mouse-look" : "orbit", b.x, b.y);
}

void EndLook(Button& b) {
    if (!b.look) return;
    b.look = false;
    void* ui = g_uiCamera ? g_uiCamera() : nullptr;
    if (ui && g_setFreeLook) g_setFreeLook(ui, nullptr, 0);
    void* sh = g_shell ? g_shell() : nullptr;
    int bx = MouseX(), by = MouseY();
    if (sh && g_setMouseX && g_setMouseY) {   // the pointer comes back where it was
        g_setMouseX(sh, nullptr, b.x);
        g_setMouseY(sh, nullptr, b.y);
    }
    if (g_setCursorPos) g_setCursorPos(b.screen.x, b.screen.y);
    ds2::log().Write("thirdperson: %s button: look off (pointer was %d,%d at the end, put back to %d,%d)", b.name, bx, by, b.x, b.y);
}

// The player let go of the enemy: the order to attack goes on by itself in the game, so the hero has to be stopped as well.
void StopFight() {
    void* const hero = ds2::party::Hero();
    widescreen::movement::SwingDrop();
    if (!hero || !g_struck || ds2::party::IdOf(hero) != g_autoHero) return;
    g_struck = false;
    if (ds2::party::ServerLocal() && !ds2::party::Occupied(hero)) return;   // it does something else by now
    widescreen::movement::SwingCut(hero);
    ds2::party::OrderStop(hero);
}

void Click(Button& b) {
    ++g_clicks;
    if (PowerArmed() && g_uiGame && g_left.down && g_right.down) {
        // As in World of Warcraft the left button uses it where the pointer is, the right one puts it away. In the game it is the other way round, so the click goes to the
        // game's own handler of the other button, which does all the rest (enemy or ground, out of range, the ring).
        Button& native = &b == &g_left ? g_right : g_left;
        ds2::log().Write("thirdperson: %s click with a power armed: %s", b.name, &b == &g_left ? "used" : "put away");
        native.down(g_uiGame, nullptr);
        native.up(g_uiGame, nullptr);
        return;
    }
    void* go = HoverGo();
    DWORD id = go ? GoidValue(go) : 0;
    bool hostile = go && Hostile(go);
    bool actor = go && g_hasActor && g_hasActor(go, nullptr);
    ds2::log().Write("thirdperson: %s click at %d,%d: under the pointer goid %08lX %s (actor %d, alive %d, IsEnemy %d, server-local %d)", b.name, MouseX(), MouseY(), id,
                     !go ? "(nothing)" : hostile ? "hostile" : actor ? "actor (friend / neutral)" : "object", actor ? 1 : 0, go && Alive(go) ? 1 : 0,
                     go && HeroMind() && g_isEnemy && g_isEnemy(HeroMind(), nullptr, go) ? 1 : 0, ServerLocal() ? 1 : 0);
    if (&b == &g_left) {
        if (!go) {
            const bool fought = g_autoAttack;
            if (g_targetId) SetTarget(nullptr);
            if (fought) StopFight();
        } else if (hostile || actor) {
            const bool goes_on = g_autoAttack && hostile;
            if (g_autoAttack && !hostile) StopFight();
            SetTarget(go);   // select only: no move, no attack, no talk
            g_autoAttack = goes_on;   // (an automatic attack that runs goes over to the new enemy)
        } else {
            // an item or usable object: the game's own left-click order, context_action$ (pick up, open, use) on that goid
            bool ok = IssueContext(id);
            ds2::log().Write("thirdperson: left click on an object: context_action$ goid %08lX accepted=%d", id, ok ? 1 : 0);
        }
    } else {
        if (go && hostile) {
            const bool again = g_autoAttack && id == g_targetId;   // (a second click on the same enemy changes nothing)
            if (!again) SetTarget(go), ArmAttack();
        } else if (go) {
            bool ok = IssueSelection(id);
            bool viaContext = false;
            if (!ok) ok = viaContext = IssueContext(id);
            ds2::log().Write("thirdperson: action on goid %08lX: %s accepted=%d", id, viaContext ? "context_action$ (selection_action$ refused it)" : "selection_action$", ok ? 1 : 0);
        } else if (g_targetId && TargetGo() && Alive(TargetGo())) {
            if (!g_autoAttack && Hostile(TargetGo())) ArmAttack();
        }
    }
}

// Harness (ds2dev `tpclick GOID L|R`): the click logic of the mouse scheme with the pointer taken to be over GOID (0 = over nothing). The pointer path itself
// (hover, press / release hooks) is exercised by real harness clicks; this is for the cases a test cannot aim at (a moving clone, an NPC behind a fence).
void TestClick(DWORD goid, bool right) {
    if (!Scheme()) return;
    g_testHover = goid;
    g_testNothing = !goid;
    Button& b = right ? g_right : g_left;
    if (!g_uiGame) {
        static auto game = Export<Singleton_t>("?FUBI_GetClassSingleton@UIGame@@CAPAV1@XZ");
        g_uiGame = game ? game() : nullptr;
    }
    Click(b);
    g_testHover = 0;
    g_testNothing = false;
}

// Both buttons held (either order): the second press fires no click and the first one's click is cancelled; the camera goes into mouse-look (the hero's facing follows it, as for
// the right button alone) and tp::BothButtons says "run forward". Releasing either button ends it; the other one's release is swallowed.
void BothStart() {
    g_both = true;
    g_left.pending = g_right.pending = false;
    if (!g_right.look) {
        if (g_left.look) {   // the camera is already in free look (an orbit that had begun): the right button takes it over as mouse-look
            g_right.look = true;
            if (g_getCursorPos) g_getCursorPos(&g_right.screen);
        } else {
            StartLook(g_right);
        }
    }
    ds2::log().Write("thirdperson: both buttons held: run forward");
}

void BothEnd() {
    if (!g_both) return;
    g_both = false;
    EndLook(g_left);
    EndLook(g_right);
    ds2::log().Write("thirdperson: both buttons: run ends");
}

int OnDown(Button& b, Button& other, void* self, void* edx) {
    if (!Scheme()) {
        if (&b == &g_left && g_targetId && Targeting()) SetTarget(nullptr);   // (the game's own mouse: a click elsewhere forgets the enemy chosen with Tab)
        return b.down(self, edx);
    }
    g_uiGame = self;
    b.held = true;
    b.swallowUp = true;
    b.looseMs = 0;
    b.downMs = GetTickCount();
    b.x = MouseX();
    b.y = MouseY();
    if (other.held) {
        b.pending = false;
        BothStart();
        return 1;
    }
    b.pending = true;
    return 1;
}

int OnUp(Button& b, void* self, void* edx) {
    b.held = false;
    if (g_both) {
        BothEnd();
        b.pending = false;
        b.swallowUp = false;
        return 1;
    }
    if (b.look) {
        EndLook(b);
        b.swallowUp = false;
        return 1;
    }
    if (b.pending) {
        b.pending = false;
        b.swallowUp = false;
        g_uiGame = self;
        if (Scheme()) Click(b);
        return 1;
    }
    if (b.swallowUp) {   // the press was swallowed, third person ended before the release
        b.swallowUp = false;
        return 1;
    }
    return b.up(self, edx);
}

// The game does not report every release (both buttons let go in the same frame: only one of them), and a button that counts as held would make the next press of the other one
// "both buttons": what is no longer pressed for a tenth of a second is let go here.
void ReleaseLost(Button& b, int vk) {
    if (!b.held) return;
    static DWORD const slot = ds2::ImportSlot("USER32.dll", "GetAsyncKeyState");
    if (!slot) return;
    if (GetSystemMetrics(SM_SWAPBUTTON)) vk = vk == VK_LBUTTON ? VK_RBUTTON : VK_LBUTTON;   // (the key state knows the buttons by their place)
    const DWORD now = GetTickCount();
    if ((*reinterpret_cast<SHORT(WINAPI**)(int)>(slot))(vk) & 0x8000) { b.looseMs = 0; return; }
    if (!b.looseMs) b.looseMs = now ? now : 1;
    if (now - b.looseMs < 100) return;
    b.held = b.pending = b.swallowUp = false;
    if (g_both) BothEnd();
    else EndLook(b);
    ds2::log().Detail("thirdperson: %s button: let go without a report", b.name);
}

int __fastcall HookLeftDown(void* self, void* edx) { return OnDown(g_left, g_right, self, edx); }
int __fastcall HookLeftUp(void* self, void* edx) { return OnUp(g_left, self, edx); }
int __fastcall HookRightDown(void* self, void* edx) { return OnDown(g_right, g_left, self, edx); }
int __fastcall HookRightUp(void* self, void* edx) { return OnUp(g_right, self, edx); }

// The persistent outline of the selected target (selection-pipeline.md sections 2 and 7). The engine's hover update (Steam 0x7e81e4, once per frame before the render) keeps
// GoDb +0x24 .. +0x28, a vector of Go*, of the "hovered" Gos: it clears the "hit this frame" bit (Go +0xc4 bit 4) of every listed Go, sets it for every goid the last render's
// pick hit, appends such a Go (and sends we_mousehover, which sets Go +0xc1 bit 7: the outline) and removes every listed Go whose bit is still clear (we_unmousehover).
// The pick list is a std::list the engine allocates and frees itself, so the target cannot be added there; instead the hover update is wrapped (found by its first bytes,
// Steam only: Broken World's copy is obfuscated and is not found) and, when it returns, the selected target is put into the vector (within the vector's capacity), with both
// bits set. The next frame's update removes it again (nothing hit it) and this hook puts it back before the render: the outline stays. Stopping the re-adding clears it by
// the engine's own pass (target lost or dead, third person off, a new map).
using HoverUpdate_t = void*(__fastcall*)(void* db, void* edx);
HoverUpdate_t g_hoverOrig = nullptr;
using HoverAppend_t = void(__fastcall*)(void* vec, void* edx, void** value);   // vector<Go*>::push_back (Steam 0x49ff71): ensure room, store *value at the end
HoverAppend_t g_hoverAppend = nullptr;
int g_hlLogged = 0;

// The selected target as long as it is there and alive; it is forgotten otherwise.
void* LivingTarget() {
    if (!g_targetId || !Targeting() || !g_resolveGo) return nullptr;
    void* go = TargetGo();
    if (go && Readable(go, 0xd0) && (!g_hasActor || !g_hasActor(go, nullptr) || Alive(go))) return go;
    ds2::log().Write("thirdperson: target %08lX is gone or dead: outline and selection cleared", g_targetId);
    g_targetId = 0;
    g_autoAttack = false;
    return nullptr;
}

// What is outlined: the pad's target while a pad steers (DS2Controller, DS2MovementFocus; in both views), the selected one otherwise.
DWORD g_padFocus = 0;
void* OutlinedGo(DWORD* id) {
    void* go = g_padFocus && g_resolveGo ? g_resolveGo(AsGoid(g_padFocus), nullptr) : nullptr;
    if (go && Readable(go, 0xd0)) return *id = g_padFocus, go;
    go = LivingTarget();
    *id = go ? g_targetId : 0;
    return go;
}

// Broken World, where the hover update is not found: the outline's own bit is set and cleared here. Both games keep it in the same place: Go::IsMouseShadowed (0x4f4c4f in the
// base game, 0x502edf in Broken World) is the same `mov al,[ecx+0C1h]; shr al,7; ret`, which is checked before the first use.
void Hide();
void OutlineByBit() {
    static DWORD marked = 0;
    static int usable = -1;
    if (g_hoverOrig || !g_resolveGo) return;
    DWORD id = 0;
    void* const go = OutlinedGo(&id);
    if (!id && !marked) return;
    if (usable < 0) {
        static const BYTE kCode[] = {0x8A, 0x81, 0xC1, 0, 0, 0, 0xC0, 0xE8, 0x07, 0xC3};
        void* const f = reinterpret_cast<void*>(GetProcAddress(GetModuleHandleA(nullptr), "?IsMouseShadowed@Go@@QBE_NXZ"));
        usable = f && Readable(f, sizeof(kCode)) && !std::memcmp(f, kCode, sizeof(kCode));
        ds2::log().Write(usable ? "thirdperson: outline: set on the target itself" : "SKIP thirdperson: outline of the target (Go::IsMouseShadowed is not the known code)");
    }
    if (usable != 1) return;
    if (marked && marked != id) {
        BYTE* const old = static_cast<BYTE*>(g_resolveGo(AsGoid(marked), nullptr));
        if (old && Readable(old, 0xd0) && HoverGo() != old) old[0xc1] &= 0x7f;
        marked = 0;
    }
    if (go) static_cast<BYTE*>(go)[0xc1] |= 0x80, marked = id;
    Hide();
}

// While the automatic attack is armed the outline blinks: 0.4 s there, 0.25 s not. The bit is only hidden between the engine's own update and the end of the picture (Unhide), because the
// update takes a listed Go without it for a new one and lists it twice.
DWORD g_blinked = 0;
bool BlinkOff() { return g_autoAttack && !g_padFocus && GetTickCount() % 650 >= 400; }
void Hide() {
    BYTE* const go = BlinkOff() ? static_cast<BYTE*>(TargetGo()) : nullptr;
    if (!go || !Readable(go, 0xd0) || !(go[0xc1] & 0x80)) return;
    go[0xc1] &= 0x7f;
    g_blinked = g_targetId;
}
void Unhide() {
    BYTE* const go = g_blinked && g_resolveGo ? static_cast<BYTE*>(g_resolveGo(AsGoid(g_blinked), nullptr)) : nullptr;
    g_blinked = 0;
    if (go && Readable(go, 0xd0)) go[0xc1] |= 0x80;
}

void ReapplyOutline(void* db) {
    DWORD id = 0;
    void* const go = db ? OutlinedGo(&id) : nullptr;
    if (!go) return;
    BYTE* d = static_cast<BYTE*>(db);
    if (!Readable(d + 0x24, 12)) return;
    void*** pb = reinterpret_cast<void***>(d + 0x24);
    void*** pe = reinterpret_cast<void***>(d + 0x28);
    BYTE* g = static_cast<BYTE*>(go);
    for (void** i = *pb; i != *pe; ++i)
        if (*i == go) {   // already listed (the pointer is on it)
            g[0xc4] |= 0x10;
            return;
        }
    if (!g_hoverAppend) return;
    void* value = go;
    g_hoverAppend(d + 0x24, nullptr, &value);   // the engine's own append (it grows the vector with the engine's allocator)
    g[0xc4] |= 0x10;
    g[0xc1] |= 0x80;
    if (g_hlLogged++ < 3) ds2::log().Write("thirdperson: outline: target %08lX put into the hover vector (%d entries now)", id, static_cast<int>(*pe - *pb));
}

void* __fastcall HookHoverUpdate(void* db, void* edx) {
    Unhide();
    void* r = g_hoverOrig(db, edx);
    ReapplyOutline(db);
    Hide();
    return r;
}

// Once, when the camera behind the hero is first switched on or a pad marks its first target.
void InstallOutline() {
    static bool done = false;
    if (done) return;
    done = true;
    DWORD site = ds2::FindUnique("55 8B EC 83 EC 2C A1 ?? ?? ?? ?? 80 78 4D 00 89 4D F8 0F 85 DE 00 00 00 80 78 4E 00 0F 85 D4 00 00 00 53 56 8D 59 24");
    if (!site) {
        ds2::log().Write("thirdperson: outline: the engine's hover update was not found (Broken World): the outline is set on the target itself");
        return;
    }
    // The append is the call inside the hover update that passes the vector (this + 0x24) and a pointer to the Go: its code is the same in every vector<T*> instance, so it is
    // taken from that call (the target of an E8 in the first 0x120 bytes whose code starts like push_back).
    DWORD app = 0;
    static const BYTE kAppend[9] = {0x55, 0x8B, 0xEC, 0x56, 0x6A, 0x01, 0x8B, 0xF1, 0xE8};
    for (DWORD i = 0; i < 0x120 && !app; ++i) {
        const BYTE* c = reinterpret_cast<const BYTE*>(site + i);
        if (c[0] != 0xE8) continue;
        DWORD target = site + i + 5 + *reinterpret_cast<const LONG*>(c + 1);
        if (Readable(reinterpret_cast<const void*>(target), 9) && std::memcmp(reinterpret_cast<const void*>(target), kAppend, 9) == 0) app = target;
    }
    if (!app) {
        ds2::log().Write("thirdperson: outline: the engine's vector append was not found: the selected target is not outlined");
        return;
    }
    g_hoverAppend = reinterpret_cast<HoverAppend_t>(app);
    BYTE expect[6];
    std::memcpy(expect, reinterpret_cast<void*>(site), 6);
    g_hoverOrig = reinterpret_cast<HoverUpdate_t>(ds2::Detour(site, expect, 6, reinterpret_cast<void*>(HookHoverUpdate), "thirdperson: hover update (outline of the selected target)"));
}

// Once per camera update.
void MouseStep() {
    if (g_trace && g_state != Off) {   // diagnostics for the harness: what the pointer is over (a sweep with `move` finds a clone by this line)
        static DWORD lastHover = 0xFFFFFFFF;
        void* h = HoverGo();
        DWORD id = h ? GoidValue(h) : 0;
        if (id != lastHover) {
            lastHover = id;
            ds2::log().Write("tphover goid %08lX %s", id, !h ? "nothing" : Hostile(h) ? "hostile" : (g_hasActor && g_hasActor(h, nullptr)) ? "actor" : "object");
        }
    }
    OutlineByBit();
    if (g_targetId && !Targeting()) g_targetId = 0;
    if (!g_wow) return;
    ReleaseLost(g_left, VK_LBUTTON);
    ReleaseLost(g_right, VK_RBUTTON);
    Button* bs[2] = {&g_left, &g_right};
    for (Button* b : bs) {
        if (!Scheme()) {
            b->pending = false;
            b->held = false;
            g_both = false;
            if (b->look) EndLook(*b);
        } else if (b->pending) {
            int dx = MouseX() - b->x, dy = MouseY() - b->y;
            if (dx * dx + dy * dy > g_lookPx * g_lookPx) StartLook(*b);
        }
    }
    AutoStep();
}

// The thunk a named input callback is registered with: `push <string>; lea ecx,[ebp-4]; mov edi, <thunk>` in UIGame's input set-up. Several
// contexts register the same name; the one in UIGame is the thunk that starts with `cmp byte [ecx+0x96], 0`.
DWORD CallbackThunk(const char* name) {
    auto base = reinterpret_cast<const BYTE*>(GetModuleHandleA(nullptr));
    auto nt = reinterpret_cast<const IMAGE_NT_HEADERS*>(base + reinterpret_cast<const IMAGE_DOS_HEADER*>(base)->e_lfanew);
    auto sec = IMAGE_FIRST_SECTION(nt);
    size_t len = std::strlen(name) + 1;
    DWORD found = 0;
    for (int i = 0; i < nt->FileHeader.NumberOfSections; ++i) {
        const BYTE* d = base + sec[i].VirtualAddress;
        size_t n = sec[i].Misc.VirtualSize;
        if (sec[i].Characteristics & IMAGE_SCN_MEM_EXECUTE) continue;
        for (size_t o = 0; o + len + 1 < n; ++o) {
            if (d[o] || std::memcmp(d + o + 1, name, len) != 0) continue;   // "\0name\0"
            DWORD va = reinterpret_cast<DWORD>(d + o + 1);
            for (int j = 0; j < nt->FileHeader.NumberOfSections; ++j) {
                if (!(sec[j].Characteristics & IMAGE_SCN_MEM_EXECUTE)) continue;
                const BYTE* c = base + sec[j].VirtualAddress;
                size_t cn = sec[j].Misc.VirtualSize;
                for (size_t k = 0; k + 14 < cn; ++k) {
                    if (c[k] != 0x68 || *reinterpret_cast<const DWORD*>(c + k + 1) != va || c[k + 5] != 0x8D || c[k + 6] != 0x4D || c[k + 7] != 0xFC || c[k + 8] != 0xBF) continue;
                    DWORD thunk = *reinterpret_cast<const DWORD*>(c + k + 9);
                    const BYTE* t = reinterpret_cast<const BYTE*>(thunk);
                    if (Readable(t, 9) && t[0] == 0x80 && t[1] == 0xB9 && t[2] == 0x96 && t[3] == 0 && t[4] == 0 && t[5] == 0 && t[6] == 0) found = thunk;
                }
            }
        }
    }
    return found;
}

// The four thunks as a family: "selection_down" is registered with `mov edi, <thunk>` right before its push in both exes (Steam and Broken World);
// the thunks sit one after another (19 bytes each: cmp byte [ecx+0x96],0 / je +5 / jmp A / jmp B): selection_down, selection_up, context_down.
// context_up is the one more thunk whose two jump targets are selection_up's, swapped (Steam 0x4790ca; the registration of the "_up" names has no
// direct push in Broken World, so they cannot be found by name there).
struct ThunkInfo {
    bool ok = false;
    DWORD t1 = 0, t2 = 0;
};
ThunkInfo Decode(DWORD at) {
    ThunkInfo r;
    const BYTE* t = reinterpret_cast<const BYTE*>(at);
    if (!Readable(t, 19) || t[0] != 0x80 || t[1] != 0xB9 || t[2] != 0x96 || t[3] || t[4] || t[5] || t[6] || t[7] != 0x74 || t[8] != 0x05 || t[9] != 0xE9 || t[14] != 0xE9) return r;
    r.t1 = at + 14 + *reinterpret_cast<const LONG*>(t + 10);
    r.t2 = at + 19 + *reinterpret_cast<const LONG*>(t + 15);
    r.ok = true;
    return r;
}

bool FindThunks(DWORD out[4]) {   // left down, left up, right down, right up
    // The three consecutive thunks (selection_down, selection_up, context_down) are found by their shape alone: the registration of the names is not at the same
    // place in Broken World (there the `push <name>` the Steam exe has belongs to the movie context), but the thunks are the same code (Broken World 0x482322 /
    // 0x482335 / 0x482348 and context_up at 0x481c49, targets swapped the same way).
    auto base = reinterpret_cast<const BYTE*>(GetModuleHandleA(nullptr));
    auto nt = reinterpret_cast<const IMAGE_NT_HEADERS*>(base + reinterpret_cast<const IMAGE_DOS_HEADER*>(base)->e_lfanew);
    auto sec = IMAGE_FIRST_SECTION(nt);
    DWORD sd = 0;
    for (int j = 0; j < nt->FileHeader.NumberOfSections && !sd; ++j) {
        if (!(sec[j].Characteristics & IMAGE_SCN_MEM_EXECUTE)) continue;
        const BYTE* c = base + sec[j].VirtualAddress;
        size_t cn = sec[j].Misc.VirtualSize;
        for (size_t k = 0; k + 19 * 3 < cn; ++k) {
            if (c[k] != 0x80 || c[k + 1] != 0xB9 || c[k + 2] != 0x96) continue;
            DWORD at = reinterpret_cast<DWORD>(c + k);
            if (Decode(at).ok && Decode(at + 19).ok && Decode(at + 38).ok) {
                sd = at;
                break;
            }
        }
    }
    if (!sd) return false;
    DWORD su = sd + 19, cd = sd + 38;
    ThunkInfo isu = Decode(su);
    DWORD cu = 0;
    for (int j = 0; j < nt->FileHeader.NumberOfSections && !cu; ++j) {
        if (!(sec[j].Characteristics & IMAGE_SCN_MEM_EXECUTE)) continue;
        const BYTE* c = base + sec[j].VirtualAddress;
        size_t cn = sec[j].Misc.VirtualSize;
        for (size_t k = 0; k + 19 < cn; ++k) {
            if (c[k] != 0x80 || c[k + 1] != 0xB9 || c[k + 2] != 0x96) continue;
            DWORD at = reinterpret_cast<DWORD>(c + k);
            if (at == su) continue;
            ThunkInfo i = Decode(at);
            if (i.ok && i.t1 == isu.t2 && i.t2 == isu.t1) {
                cu = at;
                break;
            }
        }
    }
    if (!cu) return false;
    out[0] = sd;   // left button: the "selection_*" input callbacks (input_bindings.gas: selection_down = left_down)
    out[1] = su;
    out[2] = cd;   // right button: the "context_*" callbacks
    out[3] = cu;
    return true;
}

Thunk_t HookThunk(DWORD at, Thunk_t hook, const char* what) {
    BYTE expect[7];
    std::memcpy(expect, reinterpret_cast<void*>(at), 7);
    return reinterpret_cast<Thunk_t>(ds2::Detour(at, expect, 7, reinterpret_cast<void*>(hook), what));
}

// ---- the edge of the window ------------------------------------------------------------------------------------
// The game turns (left, right) and tilts (top, bottom) its camera while the pointer is on the window's edge. Behind the hero the walk follows the view, so with W held the hero ran in a
// circle. World of Warcraft has nothing of the kind. The game's two functions (UIGame, src/ui/ui_game_edge_46ba32.cpp) still run, but are told that the edge is switched off for this
// moment: that also ends a turn that is under way. The player's own setting ("screen_edge_tracking") is not touched.
using Edge_t = void(__fastcall*)(BYTE* ui, void*);
Edge_t g_edgeSides = nullptr, g_edgeTop = nullptr;
constexpr size_t kEdgeSides = 0x4DE, kEdgeTop = 0x4DF;   // UIGame: the pointer turns the camera at the sides, tilts it at the top and bottom

void Edge(Edge_t original, BYTE* ui, size_t flag) {
    if (!Scheme() || !ui[flag]) return original(ui, nullptr);
    ui[flag] = 0;
    original(ui, nullptr);
    ui[flag] = 1;
}
void __fastcall HookEdgeSides(BYTE* ui, void*) { Edge(g_edgeSides, ui, kEdgeSides); }
void __fastcall HookEdgeTop(BYTE* ui, void*) { Edge(g_edgeTop, ui, kEdgeTop); }

void InstallEdge() {
    static const BYTE kHead[6] = {0x55, 0x8B, 0xEC, 0x83, 0xEC, 0x0C};
    const DWORD sides = ds2::FindUnique("55 8B EC 83 EC 0C 53 D9 E8 56 8B F1 D8 A6 C4 04 00 00 51"), top = ds2::FindUnique("55 8B EC 83 EC 0C 53 D9 E8 56 8B F1 D8 A6 C8 04 00 00 51");
    const auto asks = [](DWORD at, BYTE flag) {   // cmp [esi+flag], bl: the switch this function looks at
        const BYTE want[6] = {0x38, 0x9E, flag, 0x04, 0x00, 0x00};
        return at && std::memcmp(reinterpret_cast<const void*>(at + 99), want, sizeof(want)) == 0;
    };
    if (!asks(sides, 0xDE) || !asks(top, 0xDF)) {
        ds2::log().Write("SKIP thirdperson: the camera at the window's edge was not found in this game (%08lX %08lX): the edge still turns the view behind the hero", sides, top);
        return;
    }
    g_edgeSides = reinterpret_cast<Edge_t>(ds2::Detour(sides, kHead, sizeof(kHead), reinterpret_cast<void*>(HookEdgeSides), "thirdperson: the window's sides do not turn the view behind the hero"));
    g_edgeTop = reinterpret_cast<Edge_t>(ds2::Detour(top, kHead, sizeof(kHead), reinterpret_cast<void*>(HookEdgeTop), "thirdperson: the window's top and bottom do not tilt the view behind the hero"));
}

void InstallMouse() {
    g_shell = Export<Singleton_t>("?FUBI_GetClassSingleton@UIShell@@CAPAV1@XZ");
    g_goDb = Export<Singleton_t>("?FUBI_GetClassSingleton@GoDb@@CAPAV1@XZ");
    g_commands = Export<Singleton_t>("?FUBI_GetClassSingleton@UICommands@@CAPAV1@XZ");
    g_setFreeLook = Export<FreeLook_t>("?SetFreeLook@UICamera@@QAEX_N@Z");
    g_mouseX = Export<MouseGet_t>("?GetMouseX@UIShell@@QBEHXZ");
    g_mouseY = Export<MouseGet_t>("?GetMouseY@UIShell@@QBEHXZ");
    g_setMouseX = Export<MouseSet_t>("?SetMouseX@UIShell@@QAEXH@Z");
    g_setMouseY = Export<MouseSet_t>("?SetMouseY@UIShell@@QAEXH@Z");
    g_focusGoDiag = Export<FocusGo_t>("?GetFocusGo@GoDb@@QBEPBUGoid_@@XZ");
    g_isSelectable = Export<GoBool_t>("?IsSelectable@Go@@QBE_NXZ");
    g_hasActor = Export<GoBool_t>("?HasActor@Go@@QBE_NXZ");
    g_isScreenPartyMember = Export<GoBool_t>("?IsScreenPartyMember@Go@@QBE_NXZ");
    g_getMind = Export<GoPtr_t>("?GetMind@Go@@QAEPAVGoMind@@XZ");
    g_getAspect = Export<GoPtr_t>("?GetAspect@Go@@QAEPAVGoAspect@@XZ");
    g_getGoid = Export<GoPtr_t>("?GetGoid@Go@@QBEPBUGoid_@@XZ");
    g_isEnemy = Export<IsEnemy_t>("?IsEnemy@GoMind@@QBE_NPBVGo@@@Z");
    g_selectionAction = Export<CommandObject_t>("?SelectionAction@@YA_NPAVObject@Skrit@@PBDPBUGoid_@@_N@Z");
    g_rsAttack = Export<RSAttack_t>("?RSAttack@GoMind@@QAE_NPBUGoid_@@W4eQPlace@@W4eActionOrigin@@@Z");
    g_contextAction = Export<CommandObject_t>("?ContextAction@@YA_NPAVObject@Skrit@@PBDPBUGoid_@@_N@Z");
    g_resolveGo = Export<ResolveGo_t>("?GetGo@Goid_@@ABEPAVGo@@XZ");
    FadeInit();
    g_lifeState = Export<GetLife_t>("?GetLifeState@GoAspect@@QBE?AW4eLifeState@@XZ");
    g_lifeName = Export<ToStr_t>("?ToString@@YAPBDW4eLifeState@@@Z");
    g_jobName = Export<ToStr_t>("?ToString@@YAPBDW4eJobAbstractType@@@Z");
    g_jobOf = Export<JobOf_t>("?GetFrontActionJat@GoMind@@QBE?AW4eJobAbstractType@@XZ");
    if (DWORD s = ds2::ImportSlot("USER32.dll", "GetCursorPos")) g_getCursorPos = *reinterpret_cast<GetCursorPos_t*>(s);
    if (DWORD s = ds2::ImportSlot("USER32.dll", "SetCursorPos")) g_setCursorPos = *reinterpret_cast<SetCursorPos_t*>(s);
    DWORD th[4] = {0, 0, 0, 0};
    FindThunks(th);
    DWORD ld = th[0], lu = th[1], rd = th[2], ru = th[3];
    ds2::log().Write("thirdperson: mouse scheme: left button thunks %08lX / %08lX, right button thunks %08lX / %08lX", ld, lu, rd, ru);
    if (!ld || !lu || !rd || !ru || !g_setFreeLook || !g_goDb || !g_shell || !g_mouseX || !g_mouseY || !g_isSelectable || !g_hasActor || !g_getMind ||
        !g_getGoid || !g_isEnemy || !g_selectionAction || !g_resolveGo || !g_commands) {
        ds2::log().Write("SKIP thirdperson: the mouse scheme needs the game's input callbacks or exports (not all found) - the game's own buttons");
        g_wow = false;
        return;
    }
    InstallOutline();
    InstallEdge();
    g_left.down = HookThunk(ld, HookLeftDown, "thirdperson: left button press");
    g_left.up = HookThunk(lu, HookLeftUp, "thirdperson: left button release");
    g_right.down = HookThunk(rd, HookRightDown, "thirdperson: right button press");
    g_right.up = HookThunk(ru, HookRightUp, "thirdperson: right button release");
    if (!g_left.down || !g_left.up || !g_right.down || !g_right.up) {
        ds2::log().Write("SKIP thirdperson: a button callback could not be hooked - the game's own buttons (restart the game: some hooks may be in)");
        g_wow = false;
    }
}

// ---- objects between the camera and the hero ------------------------------------------------------------------
// At 5 m the pivot -> camera segment often runs through foliage, fences, banners, statues. Nothing in the engine tests Gos on that segment (camera-pipeline.md section 8), so every
// 100 ms the Gos in a sphere about the segment (AIQuery::GetOccupantsInSphere, 0x83e485) are taken and the ones within FadeWidth of the segment (plus a part of their own radius)
// and nearer the camera than the hero are hidden: nema::Aspect::SetHideMeshFlag (0x541840), the call GoAspect::RCSetHideMeshFlag (0x841016) makes on every machine, made here on
// this machine only (never the RC variant, which would send it to the other players). It is a hide, not a fade to translucent: no per-object alpha was found (the Go fader, Go +0x24,
// exists on a few Gos and no setter is exported). The flag goes back at once when the Go is off the segment, when third person is off, and when the world is not interactive.
// Not touched: the hero, the selected target, enemies (FadeEnemies=1 allows them), a Go that has a fader (a script fades it already), a mesh already hidden.
bool g_fadeObjects = true, g_fadeEnemies = false;
float g_fadeWidth = 0.6f;
using Occupants_t = bool(__fastcall*)(void* query, void* edx, const void* pos, float radius, void* out);
using HideMesh_t = void(__fastcall*)(void* nemaAspect, void* edx, bool hide);
using BoundRadius_t = float(__fastcall*)(void* aspect, void* edx);
Singleton_t g_aiQuery;
Occupants_t g_occupants;
HideMesh_t g_hideMesh;
BoundRadius_t g_boundRadius;
struct GoList {
    void** first;
    void** last;
};
GoList g_found = {nullptr, nullptr};   // the engine fills (and grows) this one; kept for the session
std::vector<DWORD> g_hidden;           // goids hidden now
DWORD g_fadeLast = 0;
double g_fadeUs = 0;
unsigned g_fadePasses = 0, g_fadeLogged = 0;
bool g_fadeBroken = false;

void* NemaOf(void* go) {
    void* a = go && g_getAspect ? g_getAspect(go, nullptr) : nullptr;
    if (!a || !Readable(static_cast<BYTE*>(a) + 0x40, 4)) return nullptr;
    void* n = *reinterpret_cast<void**>(static_cast<BYTE*>(a) + 0x40);
    return n && Readable(static_cast<BYTE*>(n) + 0x10, 4) ? n : nullptr;
}

bool MeshHidden(void* nema) { return (*reinterpret_cast<DWORD*>(static_cast<BYTE*>(nema) + 0x10) & 0x10000) != 0; }   // nema::Aspect +0x10 bit 16, set by SetHideMeshFlag (0x541840)

bool SafeOccupants(void* q, const SPos* pos, float radius) {
    __try {
        g_found.last = g_found.first;
        return g_occupants(q, nullptr, pos, radius, &g_found);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        g_fadeBroken = true;
        ds2::log().Write("thirdperson: the object query raised an access violation: object fading is off for this session");
        return false;
    }
}

bool SafeHide(void* nema, bool hide) {
    __try {
        g_hideMesh(nema, nullptr, hide);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        g_fadeBroken = true;
        ds2::log().Write("thirdperson: SetHideMeshFlag raised an access violation: object fading is off for this session");
        return false;
    }
}

void FadeRestoreAll() {
    if (g_hidden.empty()) return;
    unsigned back = 0;
    for (DWORD id : g_hidden) {
        void* go = g_resolveGo ? g_resolveGo(AsGoid(id), nullptr) : nullptr;   // gone (map change, destroyed): nothing to put back
        void* nema = go ? NemaOf(go) : nullptr;
        if (nema && MeshHidden(nema) && SafeHide(nema, false)) ++back;
    }
    if (g_trace) ds2::log().Write("thirdperson: objects: %u shown again (%u were hidden)", back, static_cast<unsigned>(g_hidden.size()));
    g_hidden.clear();
}

// pivot (T) and camera (C) in `node`; both carry the node's guid
void FadePass(const SPos& T, const SPos& C, const BYTE* node) {
    if (!g_fadeObjects || g_fadeBroken || !g_occupants || !g_hideMesh || !g_aiQuery || !g_resolveGo || !g_getPlacement || !g_getPosition || !g_getAspect) {
        FadeRestoreAll();
        return;
    }
    DWORD tick = GetTickCount();
    if (tick - g_fadeLast < 100) return;
    g_fadeLast = tick;
    LARGE_INTEGER t0, t1, freq;
    QueryPerformanceCounter(&t0);
    void* q = g_aiQuery();
    if (!q) return;
    float ab[3] = {C.v[0] - T.v[0], C.v[1] - T.v[1], C.v[2] - T.v[2]};
    float len2 = ab[0] * ab[0] + ab[1] * ab[1] + ab[2] * ab[2];
    if (len2 < 0.25f) {   // camera on the hero: nothing in between
        FadeRestoreAll();
        return;
    }
    float len = std::sqrt(len2);
    SPos mid = T;
    for (int i = 0; i < 3; ++i) mid.v[i] += ab[i] * 0.5f;
    std::vector<DWORD> now;
    unsigned dN = 0, dFader = 0, dParty = 0, dEnemy = 0, dNoNema = 0, dHidOther = 0, dPos = 0, dBehind = 0, dFar = 0;
    if (SafeOccupants(q, &mid, len * 0.5f + 1.0f) && g_found.first && g_found.last >= g_found.first) {
        void* const hero = ds2::party::Hero();
        unsigned n = static_cast<unsigned>(g_found.last - g_found.first);
        if (n > 400) n = 400;
        dN = n;
        for (unsigned i = 0; i < n; ++i) {
            void* go = g_found.first[i];
            if (!go || go == hero || !Readable(go, 0x90)) continue;
            DWORD id = GoidValue(go);
            if (!id || id == g_targetId) continue;
            if (*reinterpret_cast<void**>(static_cast<BYTE*>(go) + 0x24)) { ++dFader; continue; }   // a Go fader: a script fades it
            const bool party = g_isScreenPartyMember && g_isScreenPartyMember(go, nullptr);   // a companion in the way is hidden too: it stands close behind the hero often
            if (party) ++dParty;
            if (!g_fadeEnemies && Hostile(go)) { ++dEnemy; continue; }
            void* nema = NemaOf(go);
            if (!nema) { ++dNoNema; continue; }
            bool mine = false;
            for (DWORD h : g_hidden)
                if (h == id) mine = true;
            if (!mine && MeshHidden(nema)) { ++dHidOther; continue; }   // hidden by something else
            void* pl = g_getPlacement(go, nullptr);
            const BYTE* pp = pl ? static_cast<const BYTE*>(g_getPosition(pl, nullptr)) : nullptr;
            if (!pp || !Readable(pp, 0x28)) { ++dPos; continue; }
            SPos gp;
            std::memcpy(&gp, pp, 0x28);
            g_convFail = false;
            gp = InNode(gp, node);
            if (g_convFail) {
                g_convFail = false;
                continue;
            }
            float ap[3] = {gp.v[0] - T.v[0], gp.v[1] - T.v[1], gp.v[2] - T.v[2]};
            float t = (ap[0] * ab[0] + ap[1] * ab[1] + ap[2] * ab[2]) / len2;
            if (t < 0.1f || t > 1.1f) { ++dBehind; continue; }   // behind the hero (or at him), or behind the camera
            if (t > 1.0f) t = 1.0f;
            float d[3] = {ap[0] - ab[0] * t, ap[1] - ab[1] * t, ap[2] - ab[2] * t};
            float r = 0;
            void* asp = g_getAspect(go, nullptr);
            if (asp && g_boundRadius) {
                r = g_boundRadius(asp, nullptr);
                if (!(r >= 0) || r > 3.0f) r = 3.0f;
            }
            if (party) d[1] = 0;   // (its position is at its feet: beside the line, whatever its height)
            else if (d[1] < 0 && d[1] > -2.0f * r) d[1] = 0;   // (so is that of a banner, a post or a tree: the line passes it below its top)
            if (party ? std::sqrt(d[0] * d[0] + d[2] * d[2]) <= 0.55f && t > 0.15f : Len3(d) <= g_fadeWidth + 0.35f * r) now.push_back(id);
            else ++dFar;
            if (g_trace && !party && t > 0.1f && std::sqrt(d[0] * d[0] + d[2] * d[2]) < 1.5f) {   // (each one near the line once: what was decided, and why)
                static std::vector<DWORD> told;
                static auto const name = Export<const char*(__fastcall*)(void*, void*)>("?GetTemplateName@Go@@QBEPBDXZ");
                const DWORD key = id ^ (Len3(d) <= g_fadeWidth + 0.35f * r ? 1u << 31 : 0);
                if (told.size() < 300 && std::find(told.begin(), told.end(), key) == told.end()) {
                    told.push_back(key);
                    ds2::log().Write("thirdperson: object %08lX %s: at %.2f of the line, %.2f beside it, %.2f above, radius %.2f: %s", id, name ? name(go, nullptr) : "?", t,
                                     std::sqrt(d[0] * d[0] + d[2] * d[2]), ap[1] - ab[1] * t, r, Len3(d) <= g_fadeWidth + 0.35f * r ? "hidden" : "left");
                }
            }
        }
    }
    // put back the ones that are clear now, hide the new ones
    std::vector<DWORD> keep;
    for (DWORD id : g_hidden) {
        bool still = false;
        for (DWORD n : now)
            if (n == id) still = true;
        if (still) {
            keep.push_back(id);
            continue;
        }
        void* go = g_resolveGo(AsGoid(id), nullptr);
        void* nema = go ? NemaOf(go) : nullptr;
        if (nema && MeshHidden(nema)) SafeHide(nema, false);
    }
    for (DWORD id : now) {
        bool had = false;
        for (DWORD k : keep)
            if (k == id) had = true;
        if (had) continue;
        void* go = g_resolveGo(AsGoid(id), nullptr);
        void* nema = go ? NemaOf(go) : nullptr;
        if (nema && !MeshHidden(nema) && SafeHide(nema, true)) keep.push_back(id);
    }
    g_hidden.swap(keep);
    QueryPerformanceCounter(&t1);
    QueryPerformanceFrequency(&freq);
    g_fadeUs += 1e6 * static_cast<double>(t1.QuadPart - t0.QuadPart) / static_cast<double>(freq.QuadPart);
    static size_t lastHid = 0;
    if (g_trace && g_fadeLogged < 200 && (now.size() != lastHid || (g_fadePasses < 3 && dN))) {
        ++g_fadeLogged;
        lastHid = now.size();
        ds2::log().Write("thirdperson: objects: found %u: fader %u, party %u, enemy %u, no mesh %u, hidden by others %u, no position %u, not between %u, off the line %u -> %u hide, %u hidden now",
                         dN, dFader, dParty, dEnemy, dNoNema, dHidOther, dPos, dBehind, dFar, static_cast<unsigned>(now.size()), static_cast<unsigned>(g_hidden.size()));
    }
    if (++g_fadePasses % 100 == 0 && g_trace && g_fadeLogged < 200) {
        ++g_fadeLogged;
        ds2::log().Write("thirdperson: objects: %u passes, %.1f us each, %u hidden now", g_fadePasses, g_fadeUs / g_fadePasses, static_cast<unsigned>(g_hidden.size()));
    }
}

void FadeInit() {
    g_aiQuery = Export<Singleton_t>("?FUBI_GetClassSingleton@AIQuery@@CAPAV1@XZ");
    g_occupants = Export<Occupants_t>("?GetOccupantsInSphere@AIQuery@@QAE_NABUSiegePos@@MAAUGopColl@@@Z");
    g_hideMesh = Export<HideMesh_t>("?SetHideMeshFlag@Aspect@nema@@QAEX_N@Z");
    g_boundRadius = Export<BoundRadius_t>("?GetBoundingSphereRadius@GoAspect@@QBEMXZ");
    ds2::log().Write("thirdperson: objects between the camera and the hero: query %s, hide %s, radius %s", g_occupants ? "found" : "MISSING", g_hideMesh ? "found" : "MISSING", g_boundRadius ? "found" : "missing (size ignored)");
}

}  // namespace

namespace widescreen::tp {

bool Active() { return g_wanted && g_state != Off; }
bool Look(float x, float y) {
    if (!Active()) return false;
    g_stickX = x, g_stickY = y;
    g_stickAt = x || y ? (std::max)(1ul, GetTickCount()) : 0;
    return true;
}

void Probe(void* cam, const float in[4], const float out[4]) {
    void* engine = g_engine ? g_engine() : nullptr;
    if (!g_wanted || g_state == Off || !engine || !g_getCamera || g_getCamera(engine, nullptr) != cam) return;
    for (int i = 0; i < 4; ++i) g_limIn[i] = in[i], g_limOut[i] = out[i];
}

int UseButton() { return Scheme() ? 0 : 1; }
unsigned TargetId() { return g_padFocus ? g_padFocus : Targeting() ? g_targetId : 0; }
void PadFocus(unsigned goid) {
    if (goid == g_padFocus && !goid) return;
    if (!g_resolveGo && goid) {   // the camera behind the hero was never on: the outline needs only this
        g_resolveGo = Export<ResolveGo_t>("?GetGo@Goid_@@ABEPAVGo@@XZ");
        if (g_resolveGo) InstallOutline();
    }
    g_padFocus = goid;
    OutlineByBit();   // (Broken World; Steam's outline follows with the next hover update)
}

int TestClickExport(unsigned goid, bool right) {
    if (!g_wanted || !Scheme()) return 0;
    TestClick(goid, right);
    return 1;
}

bool Behind() { return g_wanted && (g_state == In || g_state == On) && !photo::Active(); }
bool Looking() { return Scheme() && g_right.look; }
bool BothButtons() { return Scheme() && g_both; }

bool PowerReady() { return PowerArmed(); }
void EndOfPicture() { if (!g_hoverOrig) Unhide(); }

// The player walks in direction `yaw` (an angle in the node of `pos`): towards the enemy of the automatic attack and within reach of it? Then the hero stands and fights.
bool Fights(void* hero, const ds2::party::Pos& pos, float yaw) {
    void* const go = g_autoAttack && !PowerArmed() ? TargetGo() : nullptr;
    ds2::party::Pos at;
    float x = 0, z = 0;
    // No swing for a while although the enemy looks near enough: it cannot be reached from here, and the player walks on for a moment.
    constexpr DWORD kTry = 700, kWayRound = 2500, kWalkOn = 1000;
    // With something thin between the two the game's attack walks the hero round it, a little out of reach or to the enemy's side. The player still holds the same key then.
    constexpr float kStep = 1.5f;
    constexpr DWORD kPause = 300;
    static DWORD since = 0, swung = 0, walkOn = 0;
    static ds2::party::Pos stood{}, began{};
    static float beganYaw = 0;
    const DWORD now = GetTickCount();
    const bool fought = g_fighting;
    g_fighting = false;
    if (walkOn && now - walkOn < kWalkOn) return false;
    walkOn = 0;
    const auto leave = [&](const char* why) {
        if (fought) ds2::log().Detail("thirdperson: the hero leaves the fight (%s): %.2f m, reach %.2f, in sight %d, %.0f degrees off", why, std::sqrt(x * x + z * z), Reach(hero, go),
                                      go && widescreen::movement::Sees(hero, go), ds2::party::Wrap(std::atan2(x, z) - yaw) / ds2::party::kDeg);
        return false;
    };
    if (!go || !Alive(go) || !ds2::party::PosOf(go, &at) || !ds2::party::Between(pos, at, &x, &z)) return leave("no enemy");
    // (Between two swings the hero stands idle for a moment. With people in the way the game had led him to the far side of the enemy, and there he ran on after a single blow.)
    const bool attacks = fought && (ds2::party::Occupied(hero) || now - swung < kPause);
    if (!InReach(hero, go, !fought, attacks ? kStep : 0)) return leave("out of reach");
    const auto off = [yaw](float a) { return std::fabs(ds2::party::Wrap(a - yaw)) >= 60.0f * ds2::party::kDeg; };
    float same = 0;
    if (off(std::atan2(x, z)) && !(attacks && ds2::party::YawInNode(beganYaw, began, pos.node(), &same) && !off(same))) return leave("another direction");
    if (!fought) began = pos, beganYaw = yaw;
    if (!fought || widescreen::movement::Swinging()) since = swung = now, stood = pos;
    else if (ds2::party::Distance(stood, pos) > 0.1f) since = now, stood = pos;
    if (now - since > kTry || now - swung > kWayRound) {
        walkOn = now ? now : 1;
        return leave("no swing");
    }
    return g_fighting = true;
}
void NotFighting() { g_fighting = false; }
std::string AutoState() {
    void* const hero = ds2::party::Hero();
    void* const go = g_autoAttack ? TargetGo() : nullptr;
    ds2::party::Pos a, b;
    char line[200];
    sprintf_s(line, "auto on=%d waits for: %s | %.2f m, reach %.2f, in sight %d, job %s", g_autoAttack, g_autoWaits,
              go && hero && ds2::party::PosOf(hero, &a) && ds2::party::PosOf(go, &b) ? ds2::party::Distance(a, b) : 0.0f, Reach(hero, go), go && widescreen::movement::Sees(hero, go),
              hero ? ds2::party::Job(hero) : "");
    return line;
}

// camera.cpp, every update of the main camera: widened limits while third person is on (widen only; the interface's own cameras keep the game's).
bool Limits(void* cam, float* minPitch, float* maxPitch, float* minDist) {
    if (g_state == Off || !g_wanted || !g_getCamera) return false;
    void* engine = g_engine ? g_engine() : nullptr;
    if (!engine || g_getCamera(engine, nullptr) != cam) return false;
    *minPitch = *minPitch > 0 && *minPitch < g_minPitch ? *minPitch : g_minPitch;
    if (g_maxPitch > *maxPitch) *maxPitch = g_maxPitch;
    *minDist = *minDist > 0 && *minDist < g_minDistance ? *minDist : g_minDistance;
    return true;
}

void Step(void* cam, DWORD camSiegePos, DWORD tgtSiegePos) {
    if (!g_wanted) return;
    void* engine = g_engine ? g_engine() : nullptr;
    if (!engine || g_getCamera(engine, nullptr) != cam) return;   // the main camera only
    MouseStep();
    if (g_state == Off) {
        FadeRestoreAll();
        if (!g_on) {   // switched off, and the game has its camera back
            g_wanted = false;
            return;
        }
        if (g_trace) TraceOnly(cam, camSiegePos, tgtSiegePos);
        if (g_resume && !widescreen::photo::Active()) {   // wanted, but the world was not interactive (map change, teleport, load): back one second after it is again
            if (InteractiveGame()) {
                DWORD now = GetTickCount();
                if (!g_interactiveSince) g_interactiveSince = now;
                if (now - g_interactiveSince > (g_atOnce ? 0u : 1000u)) {
                    g_interactiveSince = 0;
                    g_atOnce = false;
                    Enter(false);
                    if (g_state == Off) g_interactiveSince = now;   // not possible yet (no hero): try again in a second
                }
            } else {
                g_interactiveSince = 0;
            }
        }
        return;
    }
    if (!InteractiveGame()) {   // the game ended, a cutscene began, a map is loading: off for now, wanted still (g_resume)
        FadeRestoreAll();
        if (g_lockWanted) {   // the lock word goes back with it
            void* ui0 = g_uiCamera ? g_uiCamera() : nullptr;
            if (ui0 && Readable(static_cast<BYTE*>(ui0) + 0x208, 4)) *reinterpret_cast<DWORD*>(static_cast<BYTE*>(ui0) + 0x208) = g_lockWas;
            g_lockWanted = false;
        }
        g_state = Off;
        g_wrote = false;
        g_targetId = 0;
        g_autoAttack = false;
        g_interactiveSince = 0;
        ds2::log().Write("thirdperson: off for now (the game is no longer interactive: map change, teleport, load); it comes back when the world is");
        return;
    }
    if (widescreen::photo::Active()) {   // photo mode owns the camera
        FadeRestoreAll();                // (and shows everything)
        return;
    }
    void* ui = g_uiCamera ? g_uiCamera() : nullptr;
    SPos hero;
    if (!ui || !Readable(static_cast<BYTE*>(ui) + 0x10, 0x60) || !Readable(static_cast<BYTE*>(cam) + tgtSiegePos, 0x28) || !GetHero(&hero)) return;
    BYTE* u = static_cast<BYTE*>(ui);
    if (g_lockWanted && Readable(u + 0x1e8, 12)) {
        // The integrator's collision back-off state (0x45d1a1): +0x1e8 = the tilt it added when the camera was blocked, +0x1ec / +0x1f0 = seconds blocked / clear. It tilts the pose
        // back down at return_degrees_per_second once the view has been clear for 2 s (+0x188): after a teleport into a room the stock camera had tilted up 9 degrees before third
        // person came back, and 3 s later the pose slid from 20 to 13 degrees. The game's own collision is off while third person is on, so there is nothing to give back.
        float* tilt = reinterpret_cast<float*>(u + 0x1e8);
        if (tilt[0] != 0.0f || tilt[1] != 0.0f || tilt[2] != 0.0f) {
            static int logged = 0;
            if (g_trace && logged < 6) {
                ++logged;
                ds2::log().Write("thirdperson: the game's collision tilt (%.3f rad, blocked %.2f s, clear %.2f s) cleared", tilt[0], tilt[1], tilt[2]);
            }
            tilt[0] = tilt[1] = tilt[2] = 0.0f;
        }
    }

    LARGE_INTEGER now, freq;
    QueryPerformanceCounter(&now);
    QueryPerformanceFrequency(&freq);
    float dt = g_last.QuadPart ? static_cast<float>(now.QuadPart - g_last.QuadPart) / static_cast<float>(freq.QuadPart) : 0.0f;
    g_last = now;
    if (dt < 0 || dt > 0.1f) dt = dt < 0 ? 0 : 0.1f;
    g_stateT += dt;
    g_time += dt;

    // the game's state, all in the node of its camera
    SPos C, Tui;
    std::memcpy(&C, u + kUiCam, 0x28);
    std::memcpy(&Tui, u + kUiTgt, 0x28);
    BYTE nodeBuf[0x18];
    std::memcpy(nodeBuf, C.guid(), 0x18);
    const BYTE* node = nodeBuf;
    SPos Tui0 = Tui;
    g_convFail = false;
    Tui = InNode(Tui0, node);
    SPos H = InNode(hero, node);
    if (g_convFail) {   // the hero's node (or the pivot's) cannot be reached from the camera's node: work in the hero's node instead
        if (++g_convFails <= 6)
            ds2::log().Write("thirdperson: node conversion failed (camera node %08lX, hero node %08lX, pivot node %08lX): working in the hero's node", *reinterpret_cast<const DWORD*>(nodeBuf),
                             *reinterpret_cast<const DWORD*>(hero.guid()), *reinterpret_cast<const DWORD*>(Tui0.guid()));
        std::memcpy(nodeBuf, hero.guid(), 0x18);
        g_convFail = false;
        C = InNode(C, node);
        Tui = InNode(Tui0, node);
        H = hero;
        if (g_convFail) return;   // nothing consistent to write this frame: the game's own pose is shown
    }
    g_convFail = false;
    if (g_trace && std::memcmp(hero.guid(), node, 0x18) != 0) {   // diagnostics: is the conversion into the camera's node a rigid map? (distance by two routes)
        static int logged = 0;
        static auto diff = Export<void(__cdecl*)(float*, const void*, const void*)>("?GetSiegeDifference@@YAXAAUvector_3@@ABUSiegePos@@1@Z");
        float d[3] = {0, 0, 0};
        if (diff && logged < 12) {
            ++logged;
            diff(d, &C, &hero);
            float mine[3] = {H.v[0] - C.v[0], H.v[1] - C.v[1], H.v[2] - C.v[2]};
            ds2::log().Write("tpdiag cam node %08lX hero node %08lX: |engine diff| %.2f (%.2f %.2f %.2f) | converted |H-C| %.2f (%.2f %.2f %.2f) | hero raw %.2f %.2f %.2f -> %.2f %.2f %.2f",
                             *reinterpret_cast<const DWORD*>(node), *reinterpret_cast<const DWORD*>(hero.guid()), Len3(d), d[0], d[1], d[2], Len3(mine), mine[0], mine[1], mine[2],
                             hero.v[0], hero.v[1], hero.v[2], H.v[0], H.v[1], H.v[2]);
        }
    }
    float trackH = *reinterpret_cast<float*>(u + 0x17c);   // tracking_height_offset (1.51)
    float height = trackH > 0.3f && trackH < 4.0f ? trackH : 1.5f;

    float v[3] = {C.v[0] - Tui.v[0], C.v[1] - Tui.v[1], C.v[2] - Tui.v[2]};
    float hl = std::sqrt(v[0] * v[0] + v[2] * v[2]);
    float dist = Len3(v);
    if (!(dist > 0.05f) || !std::isfinite(dist)) return;
    float yaw = hl > 1e-4f ? std::atan2(v[0], v[2]) : 0.0f, pitch = std::atan2(v[1], hl);

    // did the player turn the camera since we wrote it? (the swing waits then)
    if (g_wrote) {
        SPos wc = InNode(g_wroteC, node), wt = InNode(g_wroteT, node);
        float w[3] = {wc.v[0] - wt.v[0], wc.v[1] - wt.v[1], wc.v[2] - wt.v[2]};
        float wyaw = std::atan2(w[0], w[2]);
        if (!g_convFail && std::fabs(Wrap(yaw - wyaw)) > 0.004f) g_holdUntil = g_stateT + 1.2f;
        g_convFail = false;
    }

    Velocity(H, node, now, freq);
    float vh = std::sqrt(g_vel[0] * g_vel[0] + g_vel[2] * g_vel[2]);
    g_trNode = *reinterpret_cast<const DWORD*>(node);
    g_trHeroNode = *reinterpret_cast<const DWORD*>(hero.guid());
    g_trUiNode = *reinterpret_cast<const DWORD*>(u + kUiTgt + 0x10);

    float k = g_stateT < kEase ? 1.0f - std::exp(-dt * 9.0f) : 0.0f;   // ease factor this step
    bool easing = g_stateT < kEase;
    SPos goalT = H;
    goalT.v[1] += height;
    float newYaw = yaw, newPitch = pitch, newDist = dist;
    SPos newT;
    bool finishing = false;

    if (g_state == Out) {
        // back to the distance and the angle of before; the direction stays, so that the player does not lose the way
        SPos gt = H;
        gt.v[1] += g_saveUp;
        const float gy = yaw, gp = g_savePitch, gd = g_saveDist;
        if (!easing) {
            newYaw = gy, newPitch = gp, newDist = gd, newT = gt;
            finishing = true;
        } else {
            newYaw = yaw + Wrap(gy - yaw) * k;
            newPitch = pitch + (gp - pitch) * k;
            newDist = dist + (gd - dist) * k;
            newT = Tui;
            for (int i = 0; i < 3; ++i) newT.v[i] += (gt.v[i] - Tui.v[i]) * k;
        }
        goalT = gt;
    } else {
        if (easing) {
            newPitch = pitch + (g_goPitch * kDeg - pitch) * k;
            newDist = dist + (g_goDistance - dist) * k;
            newT = Tui;
            for (int i = 0; i < 3; ++i) newT.v[i] += (goalT.v[i] - Tui.v[i]) * k;
        } else {
            newT = goalT;
            if (g_state == On) g_goDistance = dist, g_goPitch = pitch / kDeg;   // the wheel and the drag are remembered
        }
        if (g_state == In && !easing) g_state = On;
        // the view swings behind the hero's facing
        g_trSwing = false;
        g_trErel = 0;
        float face = 0;
        if (widescreen::movement::Facing(node, &face)) {
            // the facing moved (A / D, the right button's look) or the hero walks: the view follows again after a left-button orbit
            const float e = Wrap(face - (newYaw + kPi));   // newYaw + pi: the horizontal direction the camera looks along
            const bool turnedView = g_stateT <= g_holdUntil;   // the player turns the view with the middle button or a key
            const unsigned turns = widescreen::movement::FacingTurns();
            if (turns != g_wowTurns) {
                g_wowTurns = turns;
                if (!g_left.look) g_wowFollow = true;
            }
            if (vh > 0.8f && !g_left.look && !turnedView) g_wowFollow = true;
            else if (turnedView && !g_right.look && !g_left.look) g_wowFollow = false;
            g_trErel = e / kDeg;
            if (g_wowFollow && !g_left.look && !g_right.look && std::fabs(e) > 0.02f) {
                float step = e * (1.0f - std::exp(-dt * g_wowSwing));
                float cap = 720.0f * kDeg * dt;
                newYaw += step > cap ? cap : step < -cap ? -cap : step;
                g_trSwing = true;
            }
        }
        if (g_stickAt && GetTickCount() - g_stickAt < 300 && g_state == On) {   // the right stick: the curve gives fine turns near the middle
            newYaw -= widescreen::movement::Right() * g_stickX * std::fabs(g_stickX) * g_stickTurn * dt;
            newPitch = (std::min)(75.0f * kDeg, (std::max)(8.0f * kDeg, newPitch - g_stickY * std::fabs(g_stickY) * g_stickTilt * dt));
            g_wowFollow = false;
        }
        g_trSpeed = vh;
        g_trHold = g_stateT <= g_holdUntil;
    }

    // the camera
    float cp = std::cos(newPitch), sp = std::sin(newPitch);
    SPos newC = C;
    newC.v[0] = newT.v[0] + newDist * cp * std::sin(newYaw);
    newC.v[1] = newT.v[1] + newDist * sp;
    newC.v[2] = newT.v[2] + newDist * cp * std::cos(newYaw);

    // never below the ground: the camera and two points of the sight line. The lift is for the PICTURE only: the UICamera keeps the pose the player asked for. (Written into the
    // UICamera too, it was read back as the game's pose and added to again at every step: in the treehouse and the shrine the camera climbed to 38 deg / 6.3 m and 47 deg / 8 m and
    // stayed, after a map change, a slope or a teleport, whatever Pitch / Distance said. GroundLift=0 gave 20 deg / 5 m on the same maps.)
    const SPos stateC = newC;
    g_trLift = 0;
    if (g_ground && g_hit && g_state != Out && IsServerLocalNow()) {
        float lift = 0;
        static const float frac[3] = {1.0f, 0.75f, 0.5f};
        for (int i = 0; i < 3; ++i) {
            SPos at = newT;
            for (int j = 0; j < 3; ++j) at.v[j] = newT.v[j] + (newC.v[j] - newT.v[j]) * frac[i];
            float gy;
            if (!GroundY(at, 1.5f, node, &gy)) continue;
            // a "ground" more than a metre above the pivot is a floor above, a ceiling or a wall's top (an interior: the treehouse, the shrine), not a slope the camera can be under;
            // taken as ground it lifted the picture 2 m at 20 degrees (the engine's own collision, below, is the answer to walls)
            if (gy > newT.v[1] + 1.0f) {
                if (g_trace && g_riseLogged < 8) {
                    ++g_riseLogged;
                    ds2::log().Write("thirdperson: ground %.2f m above the pivot at %d%% of the line ignored (pivot y %.2f, camera y %.2f)", gy - newT.v[1], static_cast<int>(frac[i] * 100), newT.v[1], newC.v[1]);
                }
                continue;
            }
            float need = gy + (i == 0 ? g_clearance : 0.3f);
            if (need > at.v[1]) {
                float camY = newT.v[1] + (need - newT.v[1]) / frac[i];
                if (camY - newC.v[1] > lift) lift = camY - newC.v[1];
            }
        }
        if (lift > 6.0f) lift = 6.0f;
        // up at once, down at 3 m/s: the picture does not jump when the ground under the line of sight changes
        g_liftNow = lift > g_liftNow ? lift : (g_liftNow - 3.0f * dt > lift ? g_liftNow - 3.0f * dt : lift);
    } else {
        g_liftNow = 0;
    }
    if (g_liftNow > 0.001f) {
        newC.v[1] += g_liftNow;
        g_trLift = g_liftNow;
    }

    // WoW-style pull-in: the first hit of the terrain geometry (every node's mesh, not only the nodes the map flagged) on the segment from just in front of the pivot to just behind the
    // camera; the picture goes in front of it (WallMargin), never closer than 1.5 m to the pivot; in at once, back out at 4 m/s. The UICamera keeps the distance the player asked for.
    const SPos picC = newC;
    float ourDist = 0;
    g_trPull = 0;
    if (g_pull && !g_pullBroken && g_hit && g_state != Out && IsServerLocalNow()) {
        float dv[3] = {newC.v[0] - newT.v[0], newC.v[1] - newT.v[1], newC.v[2] - newT.v[2]};
        float D = Len3(dv);
        if (D > 1.6f && std::isfinite(D)) {
            LARGE_INTEGER q0, q1, qf;
            QueryPerformanceCounter(&q0);
            float uu[3] = {dv[0] / D, dv[1] / D, dv[2] / D};
            // five parallel rays, the line of sight and four about it at 0.4 m (the camera is a body, not a line: a post beside the line cuts into the picture): up / down / sideways
            float rx[3] = {uu[2], 0.0f, -uu[0]};   // u x up, horizontal
            float rl = std::sqrt(rx[0] * rx[0] + rx[2] * rx[2]);
            if (rl < 1e-3f) { rx[0] = 1; rx[2] = 0; rl = 1; }
            rx[0] /= rl; rx[2] /= rl;
            float ry[3] = {rx[1] * uu[2] - rx[2] * uu[1], rx[2] * uu[0] - rx[0] * uu[2], rx[0] * uu[1] - rx[1] * uu[0]};   // u x rx: the other perpendicular
            static const float off[5][2] = {{0, 0}, {1, 0}, {-1, 0}, {0, 1}, {0, -1}};
            float allowed = 1e9f;
            for (int ray = 0; ray < 5; ++ray) {
                float o[3];
                for (int j = 0; j < 3; ++j) o[j] = (rx[j] * off[ray][0] + ry[j] * off[ray][1]) * 0.4f;
                SPos a = newT, b = newC;
                for (int j = 0; j < 3; ++j) {
                    a.v[j] = newT.v[j] + uu[j] * 0.5f + o[j];   // the hero's own body and floor are in the first half metre
                    b.v[j] = newC.v[j] + uu[j] * 0.3f + o[j];
                }
                SPos hit;
                std::memset(&hit, 0, sizeof(hit));
                float hn[3] = {0, 0, 0};
                if (SafePullHit(&a, &b, &hit, hn)) {
                    g_convFail = false;
                    SPos h = InNode(hit, node);
                    if (!g_convFail && std::isfinite(h.v[0])) {
                        float hv[3] = {h.v[0] - newT.v[0], h.v[1] - newT.v[1], h.v[2] - newT.v[2]};
                        float along = hv[0] * uu[0] + hv[1] * uu[1] + hv[2] * uu[2] - g_colMargin;
                        if (along < 1.5f) along = 1.5f;
                        if (along < allowed) allowed = along;
                        ++g_pullHits;
                    }
                    g_convFail = false;
                }
            }
            if (g_pullNow > D) g_pullNow = D;   // not pulled: the rate limits count from the distance the camera has
            if (allowed < g_pullNow) g_pullNow = allowed > g_pullNow - 12.0f * dt ? allowed : g_pullNow - 12.0f * dt;   // in fast (12 m/s: the walk test saw 0.4 - 1.2 m jumps when the nearest hit changed), not in one step
            else if (g_time >= g_pullHoldUntil) g_pullNow = g_pullNow + 4.0f * dt < allowed ? g_pullNow + 4.0f * dt : allowed;
            if (allowed < 1e8f) g_pullHoldUntil = g_time + g_pullHold;   // a hit: hold what the pull has for a moment before easing out
            if (g_pullNow < D - 0.01f) {
                for (int j = 0; j < 3; ++j) newC.v[j] = newT.v[j] + uu[j] * g_pullNow;
                ourDist = g_pullNow;
                g_trPull = g_pullNow;
            }
            if (g_trace) {   // the picture distance step by step: the largest jump, how often the pull flips in / out within 0.5 s
                float fin = ourDist > 0 ? ourDist : D;
                if (g_stLast >= 0 && std::fabs(fin - g_stLast) > g_stMax) g_stMax = std::fabs(fin - g_stLast);
                g_stLast = fin;
                bool pulledNow = ourDist > 0;
                if (pulledNow != g_stPulled) {
                    ++g_stTrans;
                    if (g_time - g_stFlipT < 0.5f) ++g_stFast;
                    g_stFlipT = g_time;
                    g_stPulled = pulledNow;
                }
                ++g_stSteps;
                if (pulledNow) ++g_stPulledSteps;
                if (g_time - g_stWindowT >= 5.0f) {
                    if (g_stWindowT > 0 && g_pullLogged < 400) {
                        ++g_pullLogged;
                        ds2::log().Write("tppullstat: %.1f s, %u steps, largest step %.2f m, pull in/out %u times, %u of them within 0.5 s of the one before, pulled %.0f%% of the steps (hold %.2f s)", g_time - g_stWindowT, g_stSteps, g_stMax,
                                         g_stTrans, g_stFast, 100.0 * g_stPulledSteps / (g_stSteps ? g_stSteps : 1), g_pullHold);
                    }
                    g_stWindowT = g_time;
                    g_stSteps = g_stTrans = g_stFast = g_stPulledSteps = 0;
                    g_stMax = 0;
                }
            }
            QueryPerformanceCounter(&q1);
            QueryPerformanceFrequency(&qf);
            g_pullUs += 1e6 * static_cast<double>(q1.QuadPart - q0.QuadPart) / static_cast<double>(qf.QuadPart);
            if (++g_pullCalls % 300 == 0 && g_trace && g_pullLogged < 40) {
                ++g_pullLogged;
                ds2::log().Write("thirdperson: pull: %u tests, %.1f us each, %u hits, allowed now %.2f of %.2f m", g_pullCalls, g_pullUs / g_pullCalls, g_pullHits, g_pullNow > 1e8f ? D : g_pullNow, D);
            }
        }
    }

    // the new pose, as seen after the lift
    float fv[3] = {newC.v[0] - newT.v[0], newC.v[1] - newT.v[1], newC.v[2] - newT.v[2]};
    float fyaw = std::atan2(fv[0], fv[2]);
    g_trYaw = fyaw / kDeg;
    g_trPitch = std::atan2(fv[1], std::sqrt(fv[0] * fv[0] + fv[2] * fv[2])) / kDeg;
    g_trDist = Len3(fv);
    g_trNodeYaw = fyaw / kDeg;
    g_trHeroHead = vh > 0.8f ? std::atan2(g_vel[0], g_vel[2]) / kDeg : 9999.0f;
    if (g_logged < 14) {
        ++g_logged;
        float lag[3] = {Tui.v[0] - goalT.v[0], Tui.v[1] - goalT.v[1], Tui.v[2] - goalT.v[2]};
        ds2::log().Write("thirdperson: step %s t=%.2f: ui yaw %.1f pitch %.1f dist %.2f, target lag %.2f m, hero speed %.2f m/s, new yaw %.1f pitch %.1f dist %.2f lift %.2f, mode %d",
                         g_state == In ? "in" : g_state == On ? "on" : "out", g_stateT, yaw / kDeg, pitch / kDeg, dist, Len3(lag), vh, fyaw / kDeg, g_trPitch, g_trDist, g_trLift,
                         *reinterpret_cast<int*>(u));
    }

    // write: the game's controller state (its input goes on from it) and the engine camera (this frame's picture)
    SPos wt = newT;   // newT came from a position converted into `node`: its guid is the camera's
    std::memcpy(u + kUiCam, &stateC, 0x28);
    std::memcpy(u + kUiTgt, &wt, 0x28);
    BYTE* c = static_cast<BYTE*>(cam);
    std::memcpy(c + camSiegePos, &newC, 0x28);
    std::memcpy(c + tgtSiegePos, &wt, 0x28);
    g_trCol = 0;
    if (g_state != Out) g_trCol = ApplyCollision(u, cam, camSiegePos, wt, picC);
    if (ourDist > 0 && (g_trCol <= 0 || ourDist < g_trCol)) std::memcpy(c + camSiegePos, &newC, 0x28);   // ours is the nearer one (the engine's call may have written its own)
    g_wroteC = stateC;
    g_wroteT = wt;
    g_wrote = true;
    if (g_state == In || g_state == On) {
        FadePass(wt, newC, node);
    } else {
        FadeRestoreAll();
    }
    if (g_trace) TraceYaw(newC, wt, node);
    if (finishing) {
        g_state = Off;
        g_wrote = false;
        ds2::log().Write("thirdperson: the game's camera has the pose of before again (yaw %.1f pitch %.1f dist %.2f)", fyaw / kDeg, g_trPitch, g_trDist);
    }
}

// camera.cpp, after the engine update: the world positions are known. Trace only.
void After(void* cam, DWORD camWorld, DWORD tgtWorld) {
    if (!g_wanted || !g_trace) return;
    void* engine = g_engine ? g_engine() : nullptr;
    if (!engine || g_getCamera(engine, nullptr) != cam) return;
    LARGE_INTEGER now, freq;
    QueryPerformanceCounter(&now);
    QueryPerformanceFrequency(&freq);
    float clock = static_cast<float>(now.QuadPart) / static_cast<float>(freq.QuadPart);
    if (clock < g_nextTrace) return;
    g_nextTrace = clock + (g_state == Off ? 1.0f : 0.2f);
    const float* c = reinterpret_cast<const float*>(static_cast<BYTE*>(cam) + camWorld);
    const float* t = reinterpret_cast<const float*>(static_cast<BYTE*>(cam) + tgtWorld);
    float yawW = std::atan2(c[0] - t[0], c[2] - t[2]) / kDeg;
    float theta = yawW - g_trNodeYaw;   // the node's turn about the vertical axis
    float heroW = g_trHeroHead > 9000.0f ? 9999.0f : g_trHeroHead + theta;
    while (heroW < 9000.0f && heroW > 180.0f) heroW -= 360.0f;
    while (heroW < 9000.0f && heroW < -180.0f) heroW += 360.0f;
    ds2::log().Write("tptrace t=%.2f state=%d camyaw_w=%.1f pitch=%.1f dist=%.2f hero_speed=%.2f hero_head_w=%.1f e_rel=%.1f swing=%d hold=%d lift=%.2f col=%.2f lim=%.0f,%.0f,%.1f,%.1f>%.0f,%.0f,%.1f,%.1f yawp=%.1f face=%.1f node=%08lX hnode=%08lX unode=%08lX cam_w=%.2f,%.2f,%.2f",
                     clock, static_cast<int>(g_state), yawW, g_trPitch, g_trDist, g_trSpeed, heroW, g_trErel, g_trSwing ? 1 : 0, g_trHold ? 1 : 0, g_trLift, g_trCol, g_limIn[0], g_limIn[1], g_limIn[2], g_limIn[3], g_limOut[0], g_limOut[1], g_limOut[2], g_limOut[3], g_physYaw, g_trFace, g_trNode, g_trHeroNode, g_trUiNode, c[0], c[1], c[2]);
}

}  // namespace widescreen::tp

// ---- keys --------------------------------------------------------------------------------------------------
namespace {

int ParseKey(const char* s, int def) {
    static const struct {
        const char* name;
        int vk;
    } names[] = {{"insert", VK_INSERT}, {"delete", VK_DELETE}, {"home", VK_HOME}, {"end", VK_END}, {"pageup", VK_PRIOR},
                 {"pagedown", VK_NEXT}, {"return", VK_RETURN}, {"enter", VK_RETURN}, {"space", VK_SPACE}, {"pause", VK_PAUSE},
                 {"scrolllock", VK_SCROLL}, {"tab", VK_TAB}, {"backspace", VK_BACK}, {"apps", VK_APPS}};
    if (!*s) return def;
    if (!_stricmp(s, "none")) return 0;
    for (auto& n : names)
        if (!_stricmp(s, n.name)) return n.vk;
    if (s[0] == 'F' || s[0] == 'f') {
        int n = std::atoi(s + 1);
        if (n >= 1 && n <= 24) return VK_F1 + n - 1;
    }
    if (std::strlen(s) == 1 && std::isalnum(static_cast<unsigned char>(s[0]))) return std::toupper(static_cast<unsigned char>(s[0]));
    int v = static_cast<int>(std::strtol(s, nullptr, 0));
    return v > 0 && v < 256 ? v : def;
}

}  // namespace

namespace widescreen::tp {
namespace {

float Num(const char* v, float def, float lo, float hi) {
    const float f = *v ? static_cast<float>(std::atof(v)) : def;
    return f < lo ? lo : f > hi ? hi : f;
}

// The first time the camera is switched on: what it needs of the engine.
bool Prepare() {
    static int ready = -1;
    if (ready >= 0) return ready == 1;
    ready = 0;
    g_engine = Export<Singleton_t>("?FUBI_GetClassSingleton@SiegeEngine@siege@@CAPAV12@XZ");
    g_getCamera = Export<GetCamera_t>("?GetCamera@SiegeEngine@siege@@QBEABVSiegeCamera@2@XZ");
    g_uiCamera = Export<Singleton_t>("?FUBI_GetClassSingleton@UICamera@@CAPAV1@XZ");
    g_worldState = Export<Singleton_t>("?FUBI_GetClassSingleton@WorldState@@CAPAV1@XZ");
    g_getPlacement = Export<PtrThis_t>("?GetPlacement@Go@@QAEPAVGoPlacement@@XZ");
    g_getPosition = Export<PtrThis_t>("?GetPosition@GoPlacement@@QBEABUSiegePos@@XZ");
    g_convert = Export<Convert_t>("?ConvertSiegePosToNode@@YAXAAUSiegePos@@ABVdatabase_guid@siege@@@Z");
    g_hit = Export<HitTest_t>("?HitTestTerrain@@YA_NABUSiegePos@@0AAU1@AAUvector_3@@@Z");
    g_currentState = Export<ThisRet_t>("?GetCurrentState@WorldState@@QBE?AW4eWorldState@@XZ");
    g_inGameInteractive = Export<Free_t>("?IsInGameInteractive@@YA_NW4eWorldState@@@Z");
    g_dir2D = Export<Dir2D_t>("?GetWorld2DDirection@GoPlacement@@QBEXAAUvector_3@@@Z");
    if (!g_engine || !g_getCamera || !g_uiCamera || !g_worldState || !g_getPlacement || !g_getPosition || !g_convert ||
        !g_currentState || !g_inGameInteractive) {
        ds2::log().Write("SKIP thirdperson: an engine export is missing - no camera behind the hero");
        return false;
    }
    if (!g_hit) ds2::log().Write("thirdperson: HitTestTerrain missing - no ground lift");
    const bool wow = g_wow;
    g_wow = true;
    InstallMouse();   // (it says g_wow = false when it cannot)
    g_mouseReady = g_wow;
    g_wow = wow && g_mouseReady;
    FindCollision();
    ready = 1;
    return true;
}

void SwitchOn() {
    g_on = g_wanted = g_resume = g_atOnce = true;
    g_interactiveSince = 0;
    ds2::log().Write("thirdperson: ready (key %d, %.1f m, %.0f deg)", g_key, g_distance, g_pitch);
}

}  // namespace

void Install(const ds2::Ini& ini) {
    char v[32];
    ini.String("Movement", "HeroCameraKey", "Home", v, sizeof(v));
    g_key = ParseKey(v, VK_HOME);
    ini.String("Movement", "TargetKey", "Tab", v, sizeof(v));
    g_targetKey = ParseKey(v, VK_TAB);
    ini.String("Movement", "HeroCameraDistance", "5", v, sizeof(v));
    g_goDistance = g_distance = Num(v, 5.0f, 2.0f, 15.0f);
    ini.String("Movement", "HeroCameraPitch", "20", v, sizeof(v));
    g_goPitch = g_pitch = Num(v, 20.0f, 8.0f, 60.0f);
    ini.String("Movement", "HeroCameraMouse", "wow", v, sizeof(v));
    g_wow = _stricmp(v, "game") != 0;
    g_fadeObjects = ini.Bool("Movement", "HideObjects", true);
    if (ini.Bool("Movement", "HeroCamera", false) && Prepare()) SwitchOn();
}

void Trace(bool on) { g_trace = on; }

float PivotHeight() {   // the point the camera looks at, over the world's zero (tests: a lift)
    static auto const ui = Export<Singleton_t>("?FUBI_GetClassSingleton@UICamera@@CAPAV1@XZ");
    void* const u = ui ? ui() : nullptr;
    float w[3] = {};
    if (!u || !g_pivWorld) return 0;
    g_pivWorld(u, nullptr, w);
    return w[1];
}

int ApplyLive(const char* key, const char* value) {
    if (!_stricmp(key, "HeroCamera")) {
        if (std::atoi(value)) {
            if (!Prepare()) return -1;
            if (!g_on) SwitchOn();
        } else if (g_on) {
            g_on = g_resume = false;
            Leave();
            ds2::log().Write("thirdperson: switched off");
        }
        return 1;
    }
    if (!_stricmp(key, "HeroCameraKey")) return g_key = ParseKey(value, VK_HOME), 1;
    if (!_stricmp(key, "TargetKey")) return g_targetKey = ParseKey(value, VK_TAB), 1;
    const bool distance = !_stricmp(key, "HeroCameraDistance");
    if (distance || !_stricmp(key, "HeroCameraPitch")) {
        if (distance) g_goDistance = g_distance = Num(value, 5.0f, 2.0f, 15.0f);
        else g_goPitch = g_pitch = Num(value, 20.0f, 8.0f, 60.0f);
        if (g_state == On) g_state = In, g_stateT = 0;   // ease there now
        return 1;
    }
    if (!_stricmp(key, "HeroCameraMouse")) {
        const bool wow = _stricmp(value, "game") != 0;
        if (wow && g_wanted && !g_mouseReady) return -1;
        return g_wow = wow, 1;
    }
    if (!_stricmp(key, "HideObjects")) return g_fadeObjects = std::atoi(value) != 0, 1;
    return 0;
}

bool OnKey(int vk, bool down, bool repeat) {
    static int ours = 0;   // the press was ours: its repeats and its release are too
    if (!vk || (vk != g_key && vk != g_targetKey)) return false;
    if (down && repeat) return ours == vk;
    if (!down) {
        const bool was = ours == vk;
        if (was) ours = 0;
        return was;
    }
    if (!g_on || !InteractiveGame() || !widescreen::movement::WorldHasKeys()) return false;
    if (vk == g_key) {
        Toggle();
    } else {
        if (!Targeting() || widescreen::movement::Modifier(VK_CONTROL) || widescreen::movement::Modifier(VK_MENU)) return false;
        const ds2::party::Goid next = widescreen::movement::NextEnemy(ds2::party::Hero(), g_targetId ? AsGoid(g_targetId) : nullptr, widescreen::movement::Modifier(VK_SHIFT));
        if (void* const go = next && g_resolveGo ? g_resolveGo(next, nullptr) : nullptr)
            if (GoidValue(go) != g_targetId) {
                const bool goes_on = g_autoAttack;
                SetTarget(go);
                g_autoAttack = goes_on;
            }
    }
    ours = vk;
    return true;
}

}  // namespace widescreen::tp
