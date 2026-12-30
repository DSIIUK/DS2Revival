// Camera options ([Camera] section of DS2Widescreen.ini), Dungeon Siege II (Steam v2.3) and Broken World.
// See docs/architecture/camera.md.
//
// The game camera (siege::SiegeCamera) holds the limits the map's main.gas [camera] block sets at load
// (WorldMap camera loader, Steam sub_7a3514): max_distance / min_distance (metres), max_azimuth /
// min_azimuth (degrees above the ground) and fov (degrees, stored in radians). The wheel zoom
// (UICamera::MouseDeltaZ) and the pitch drag clamp against those fields directly, and every consumer of the
// field of view (projection, culling frustum, mouse picking) reads the camera's own value, so changing the
// camera fields keeps the view, the culling and the picking consistent. The field offsets are read at run time
// from the exported getters (SiegeCamera::GetMaxDistance etc. are "fld [ecx+N]; ret").
//
// Once per frame the camera's update (Steam sub_6d2980, called from the frame function: builds the culling
// frustum and the projection) is hooked. Before it runs:
//   MaxZoom=F    the max distance becomes F x the game's value (whatever set it: map load, scripts);
//   MinPitch=D / MaxPitch=D   the pitch limits are widened to D (never narrowed);
//   FOV=auto|D|game   the game's FOV is horizontal (projection _11 = cot(fov/2), _22 = _11 x aspect), designed
//                for 4:3, so wide screens lose height (21:9: 27 deg vertical instead of 47). auto (default) keeps
//                the 4:3 vertical view (Hor+); a number sets the vertical FOV of the normal game camera (60 deg map
//                FOV), other FOVs (cutscenes) are scaled alike; only the full-screen view is changed;
//   ZoomStep=P   fraction of the distance one wheel notch zooms (camera.gas zoom_delta_percentage, 0.25).
//   FogDistance=M   the fog starts and ends M metres further out (at most 40) at every zoom; with fog on the projection's
//                far plane is the fog's far distance, so the view reaches that far too. Too far shows the edge of the
//                terrain the game has loaded around the party.
// MaxZoom, MinPitch, MaxPitch, ZoomStep and FogDistance are off unless set.
//
// KeepView / StartDistance / StartPitch: the game puts the camera at the map's start values on every arrival (a save load and a
// teleport: the world state goes loading_save_game / teleport -> in game): the map's main.gas [camera] distance and azimuth, or the
// start group's CameraPosition, which for the places measured is the maximum distance (18 m) at the flattest pitch (32 deg), so a
// player who zoomed in had to do it again after every load or teleport. The camera update hook watches the main camera while the
// game is interactive; once the player has changed the distance or the pitch from what the arrival gave, it remembers them, and on
// the next arrival (after the camera has settled for a few frames) it sets the same distance and pitch through the game's own
// pending-zoom and pending-pitch fields of UICamera (the ones the wheel and the pitch keys fill and the camera integrator consumes
// and clamps against the map's limits). The position, the yaw and everything cutscenes and scripts do stay the game's.
// Each field is "shadowed": the value the game last wrote is the base, our value is derived from it, and a
// value that differs from what we wrote is taken as a new base (map change, scripted camera).
//
// Zooming out further must not put the hero into the fog. Fog near/far and the far clip plane are distances from
// the camera (Rapi::SetFogNearFar, Steam sub_507370; Rapi::SetFarClip, sub_5046c0; with fog on, the projection's
// far plane is the fog's far distance). The mood update (Steam sub_90734e) already moves the fog with the zoom:
// every frame it calls SetFogNearFar with the mood's distances plus (camera distance - the camera's max
// distance), so the fog is tuned for full zoom-out and comes closer when zoomed in. With a raised max distance
// that offset would pull the fog in by the added range, so the hook adds the added range back: the fog then
// sits where the game puts it for its own max distance, extended beyond it. Without fog the far clip (the map's
// farclip, set once at load) is moved out by how far the camera is beyond the game's own max distance. Within
// the game's own zoom range nothing changes.
#include "../common/livefeature.h"
#include <cmath>
#include <cstdlib>
#include <cstring>

namespace widescreen {
bool WideMenusOn();   // display.cpp: [Display] WideMenus (spike)
bool FrontEndShown(); // display.cpp: the game shows the menus outside the world
}

namespace widescreen::cursor { int ApplyLive(const char* value); int ApplyLiveDs1(bool on); }   // cursor.cpp: [Display] CursorScale, DS1Cursor
namespace widescreen::lootbeams { int ApplyLive(const char* value); }   // lootbeams.cpp: [Display] LootBeams

namespace widescreen::viewdist {   // viewdist.cpp: [Camera] ViewDistance, a passive frustum around the party
void Configure(const ds2::Ini& ini);
bool Wanted();
void Resolve();
void OnFrame();
int ApplyLive(const char* value, bool hooked);
}  // namespace widescreen::viewdist

namespace widescreen::photo {   // photo.cpp: wider limits and its own field of view while photo mode is on
bool Wanted();
void NoZoom();
bool Limits(void* cam, float* zoom, float* minPitch, float* maxPitch);   // only for the game's main camera
void Fov(float gameFov, float aspect, float* out);
void OnUpdate(void* cam, DWORD fovOff, DWORD limitsOff);
bool Detached(void* cam);
}  // namespace widescreen::photo

namespace widescreen::tp {   // thirdperson.cpp: the camera behind the hero, [Movement]
bool Active();   // the view is not the player's normal one (on, or swinging in or out)
bool Limits(void* cam, float* minPitch, float* maxPitch, float* minDist);   // only for the game's main camera
void Step(void* cam, DWORD camSiegePos, DWORD tgtSiegePos);
void After(void* cam, DWORD camWorld, DWORD tgtWorld);
void Probe(void* cam, const float in[4], const float out[4]);   // the limits as the hook found them and left them (trace)
}  // namespace widescreen::tp

namespace {

constexpr float kPi = 3.14159265f;
constexpr float kDeg = kPi / 180.0f;

// settings (0 = leave the game's value)
float g_maxZoom = 1.0f;
float g_minPitch = 0, g_maxPitch = 0;
int g_fovMode = 0;   // 0 game, 1 auto (Hor+), 2 vertical degrees
float g_fovVertical = 0;
float g_zoomStep = 0;
bool g_keepView = true;                        // KeepView: the distance and pitch the player chose survive a load and a teleport
float g_startDistance = 0, g_startPitch = 0;   // StartDistance / StartPitch: the view of an arrival when none is kept (0 = the game's)

// SiegeCamera field offsets (from the exported getters)
DWORD o_fov, o_maxAz, o_minAz, o_maxDist, o_minDist, o_camPos, o_targetPos, o_basis, o_camSiegePos, o_tgtSiegePos;
using ViewportSize_t = unsigned(__fastcall*)(void* cam, void* edx);
ViewportSize_t g_viewportW, g_viewportH;
using ViewportNorm_t = float(__fastcall*)(void* cam, void* edx);
ViewportNorm_t g_viewportNW, g_viewportNH;
using Singleton_t = void*(__cdecl*)();
Singleton_t g_uiCamera;
DWORD o_zoomStep = 0;   // UICamera: zoom_delta_percentage (read from UICamera::MouseDeltaZ, which multiplies by it)

struct Shadow {
    bool valid = false;
    float base = 0, written = 0;
    // The game's current value: a value we did not write is a new base.
    float Base(float now) {
        if (!valid || now != written) base = now, valid = true;
        return base;
    }
};
Shadow s_zoomStep;

// The update hook sees several cameras (the world's, the interface's 3D views): each has its own shadows and its own
// "we wrote this last" flags, so a value written for one is never taken for another's, and photo mode's values
// (main camera only) are always put back by the camera they were written to.
struct CamLog {
    float base = 0, now = 0;
    int count = 0;
};
struct CamState {
    void* cam = nullptr;
    CamLog log[5];   // what LogChange last wrote for this camera, per field
    Shadow fov, maxAz, minAz, maxDist, minDist;
    bool zoomOn = false, minOn = false, maxOn = false, fovOn = false, minDistOn = false, logged = false;
};
CamState g_cams[8];
int g_camNext = 0;

CamState& StateOf(void* cam) {
    for (CamState& c : g_cams)
        if (c.cam == cam) return c;
    CamState& c = g_cams[g_camNext];
    g_camNext = (g_camNext + 1) % 8;
    c = CamState();
    c.cam = cam;
    return c;
}

float& F(void* obj, DWORD off) { return *reinterpret_cast<float*>(static_cast<BYTE*>(obj) + off); }

// ---- fog and far clip ------------------------------------------------------------------------------
using FogNearFar_t = DWORD(__fastcall*)(void* rapi, void* edx, float nearDist, float farDist);
using FarClip_t = DWORD(__fastcall*)(void* rapi, void* edx, const float* farDist);
FogNearFar_t g_fogNearFar;
FarClip_t g_farClip;
void* g_rapi = nullptr;
float g_drawnFov = 0;                    // the horizontal field of view the main view was drawn with, radians (0 = none yet)
constexpr DWORD kRapiFov = 0xE4C;        // the renderer's stored projection FOV (WideMenus: the hero view reads it)
constexpr DWORD kRapiFarClip = 0x109C;   // the renderer's far clip (written by SetFarClip; part of its signature)
float g_extra = 0;      // metres the camera is beyond the game's max distance (far clip)
float g_fogShift = 0;   // metres the max distance was raised by (fog: undoes the mood's camera offset)
float g_fogExtra = 0;   // [Camera] FogDistance: metres the fog is pushed out at every zoom

// Only the mood update calls this (both calls include its camera-distance offset).
DWORD __fastcall HookFogNearFar(void* rapi, void* edx, float nearDist, float farDist) {
    return g_fogNearFar(rapi, edx, nearDist + g_fogShift + g_fogExtra, farDist + g_fogShift + g_fogExtra);
}

// Far clip values we passed on and the game's value each came from. The 3D views in the interface (Steam
// sub_4705a6) save the renderer's far clip, set their own and restore the saved one: that is our value coming
// back, not a new game value, and must not get the extra distance a second time.
struct FarWrite {
    float written, base;
};
FarWrite g_farWrites[8];
int g_farNext = 0;

float FarBase(float v) {
    for (const FarWrite& w : g_farWrites)
        if (w.written == v && v != 0) return w.base;
    return v;
}

DWORD SetFar(void* rapi, void* edx, float base) {
    float v = base + g_extra;
    g_farWrites[g_farNext] = {v, base};
    g_farNext = (g_farNext + 1) % 8;
    return g_farClip(rapi, edx, &v);
}

DWORD __fastcall HookFarClip(void* rapi, void* edx, const float* farDist) {
    g_rapi = rapi;
    return SetFar(rapi, edx, FarBase(*farDist));
}

void ApplyExtra(float extra) {
    if (std::fabs(extra - g_extra) < 0.25f && !(extra == 0 && g_extra != 0)) return;
    g_extra = extra;
    if (g_rapi) SetFar(g_rapi, nullptr, FarBase(F(g_rapi, kRapiFarClip)));
}

// ---- field of view ---------------------------------------------------------------------------------
// The game's FOV is horizontal for the whole (any-aspect) screen and was designed on 4:3.
float WantedFov(float gameFov, float aspect) {
    if (!(gameFov > 0.01f && gameFov < 3.1f) || !(aspect > 0.2f && aspect < 10.0f)) return gameFov;
    float tanV = std::tan(gameFov * 0.5f) * 0.75f;   // vertical half-angle tangent the 4:3 design shows
    if (g_fovMode == 2) {
        const float tanRef = std::tan(60.0f * kDeg * 0.5f) * 0.75f;   // the maps' 60 deg -> 46.8 deg vertical
        tanV *= std::tan(g_fovVertical * kDeg * 0.5f) / tanRef;
    }
    float h = 2.0f * std::atan(tanV * aspect);
    return h > 170.0f * kDeg ? 170.0f * kDeg : h;
}

// ---- the view kept across a load or a teleport ---------------------------------------------------------
// World states (the eWorldState table, tools/ds2state.py): 12 = loading_save_game, 18 = ingame_movie, 19 = teleport, 42 = mp_ingame.
constexpr int kStateLoadingSave = 12, kStateMovie = 18, kStateTeleport = 19, kStateMpIngame = 42;
using ThisRet_t = int(__fastcall*)(void* self, void* edx);
using InGameInteractive_t = unsigned char(__cdecl*)(int state);
using GetCamera_t = void*(__fastcall*)(void* engine, void* edx);
Singleton_t g_worldStateSingleton, g_engineSingleton;
ThisRet_t g_currentState, g_previousState;
InGameInteractive_t g_inGameInteractive;
GetCamera_t g_engineCamera;
DWORD o_uiZoom = 0, o_uiPitch = 0;   // UICamera: pending zoom (metres, positive = closer) and pending pitch (radians, positive = flatter)
bool g_viewReady = false;

namespace view {
enum Phase { Out, Settle, Applying, Watch };
Phase phase = Out;
bool wasIn = false, haveRef = false, tracking = false, kept = false;
// R63: the first time a hero is in the world as the host of a multiplayer game, the opening movie starts before the game has placed the camera.
// It stands 1 m from the hero, nearer than the game lets any player go, and is then only pushed out to the shortest distance (3 m) instead of the
// map's own start view, which the joiner gets. (The original does the same.) unplaced: seen during such a movie; farStart: being put right.
bool unplaced = false, farStart = false;
int stable = 0, holdoff = 0;
DWORD t0 = 0;
float prevD = 0, prevE = 0, prevT[3];
float keptD = 0, keptE = 0;   // the view the player chose (metres, degrees above the ground)
float refD = 0, refE = 0;     // what the camera showed after the last arrival: a change from it is the player's
float loggedD = 0, loggedE = 0;
int logged = 0;

void Note(const char* fmt, float a, float b, float c = 0, float d = 0) {
    if (logged < 60) ++logged, ds2::log().Detail(fmt, a, b, c, d);
}

// The game's own limits of the distance (the map's camera block; the longest one is also where the camera starts). The shortest one lies behind the longest.
float Shortest(void* cam) {
    float v = F(cam, o_maxDist + 4);
    return v > 0.5f && v < F(cam, o_maxDist) ? v : 0.0f;
}
float Farthest(void* cam) {
    CamState& st = StateOf(cam);
    return st.zoomOn ? st.maxDist.Base(F(cam, o_maxDist)) : F(cam, o_maxDist);   // without MaxZoom
}

float Elevation(const float* c, const float* t, float* dist) {
    float dx = c[0] - t[0], dy = c[1] - t[1], dz = c[2] - t[2];
    float d = std::sqrt(dx * dx + dy * dy + dz * dz);
    *dist = d;
    return d > 0.01f ? std::asin(dy / d) / kDeg : 0.0f;
}

// The camera behind the hero has the view: what it shows is not the player's choice for the normal view. When it goes away the view it leaves
// behind (the player's own, put back by it) is the new reference.
void Pause() {
    if (phase == Watch) holdoff = 30, haveRef = tracking = false;
}

// Called once per update of the main camera (before the game's own update).
void Step(void* cam) {
    void* ws = g_worldStateSingleton();
    void* ui = g_uiCamera();
    if (!ws || !ui) return;
    int state = g_currentState(ws, nullptr);
    const float* c = &F(cam, o_camPos);
    const float* t = &F(cam, o_targetPos);
    float dist, elev = Elevation(c, t, &dist);
    int mode = *reinterpret_cast<int*>(ui);
    if (!(g_inGameInteractive(state) & 0xFF)) {   // a menu, a loading screen, a cutscene
        wasIn = false;
        phase = Out;
        if (state == kStateMovie && mode == 5 && dist < Shortest(cam) - 0.3f) unplaced = true;
        return;
    }
    float& pendZoom = F(ui, o_uiZoom);
    float& pendPitch = F(ui, o_uiPitch);
    bool modeOk = mode == 5 || mode == 7;   // the game's own modes; the others are tools and cutscene movers
    DWORD now = GetTickCount();
    if (!wasIn) {   // entered the game: after a load or a teleport the camera is at the game's start values
        wasIn = true;
        int prev = g_previousState(ws, nullptr);
        stable = 0;
        t0 = now;
        prevD = prevE = 1e9f;
        farStart = state == kStateMpIngame && prev == kStateMovie && unplaced && dist < Shortest(cam) + 0.1f;
        if (state == kStateMpIngame) unplaced = false;
        if (farStart) {
            phase = Settle;
            Note("camera: the opening movie came before the start view: distance %.1f m, pitch %.1f deg", dist, elev);
        } else if (prev == kStateLoadingSave || prev == kStateTeleport) {
            phase = Settle;
            Note("camera: arrival after world state %.0f: distance %.1f m, pitch %.1f deg", static_cast<float>(prev), dist, elev);
        } else {
            phase = Watch;   // back from a menu or a cutscene: not an arrival; what the camera shows now is the new reference (the memory stays)
            holdoff = 30;
            haveRef = tracking = false;
        }
    }
    if (phase == Settle || phase == Applying) {
        // "Settled": the view has not changed for a few frames (the game places the camera at once, then the camera agent's smoothing
        // may still carry it to a new view over a couple of hundred milliseconds).
        bool same = std::fabs(dist - prevD) < 0.02f && std::fabs(elev - prevE) < 0.1f && std::fabs(t[0] - prevT[0]) < 0.02f &&
                    std::fabs(t[1] - prevT[1]) < 0.02f && std::fabs(t[2] - prevT[2]) < 0.02f;
        stable = same ? stable + 1 : 0;
        prevD = dist, prevE = elev, prevT[0] = t[0], prevT[1] = t[1], prevT[2] = t[2];
        if (phase == Settle) {
            bool give = now - t0 > 4000;
            if ((stable >= 3 && modeOk) || give) {
                float wantD = 0, wantE = 0;
                if (!give) {
                    if (farStart) wantD = Farthest(cam);
                    else if (g_keepView && kept) wantD = keptD, wantE = keptE;
                    else wantD = g_startDistance, wantE = g_startPitch;
                }
                if (wantD > 0 || wantE > 0) {
                    if (wantD > 0) pendZoom = dist - wantD;
                    if (wantE > 0) pendPitch = (elev - wantE) * kDeg;
                    phase = Applying, t0 = now, stable = 0;
                    Note("camera: view %.1f m, %.1f deg (the game's %.1f m, %.1f deg)", wantD, wantE, dist, elev);
                } else {
                    phase = Watch, refD = dist, refE = elev, haveRef = true, tracking = false, holdoff = 0;
                }
            }
        } else {   // Applying: the camera integrator consumes the pending values (it clears them), then the camera settles
            bool done = pendZoom == 0.0f && pendPitch == 0.0f;
            if (!done) stable = 0;   // the camera has not started to move yet
            if ((done && stable >= 6) || now - t0 > 3000) {
                pendZoom = pendPitch = 0.0f;
                phase = Watch, refD = dist, refE = elev, haveRef = true, tracking = false, holdoff = 0;
                Note("camera: view now %.1f m, %.1f deg", dist, elev);
            }
        }
        return;
    }
    // Watch: the first change the player makes from the arrival's view starts the memory; from then on it follows the camera.
    if (holdoff > 0) {
        --holdoff;
        return;
    }
    if (!modeOk || pendZoom != 0.0f || pendPitch != 0.0f) return;
    if (!haveRef) refD = dist, refE = elev, haveRef = true;
    if (!tracking && (std::fabs(dist - refD) > 0.3f || std::fabs(elev - refE) > 0.8f)) tracking = true;
    if (tracking) {
        if (!kept || std::fabs(dist - loggedD) > 2.0f || std::fabs(elev - loggedE) > 4.0f) {
            Note("camera: view chosen %.1f m, %.1f deg", dist, elev);
            loggedD = dist, loggedE = elev;
        }
        kept = true, keptD = dist, keptE = elev;
    }
}
}  // namespace view

// ---- per frame: the camera's update ------------------------------------------------------------------
using Update_t = DWORD(__fastcall*)(void* cam, void* edx);
Update_t g_update;

// Log a field once per new (game value, our value) pair, per camera (two cameras - or one camera whose value the game
// sets differently for two passes - alternating every frame must not log every frame: a two-hour game wrote a 66 MB log),
// and at most kMaxLogged lines per camera and field: after that one closing line says that the rest is not logged.
constexpr int kMaxLogged = 12;
void LogChange(CamState& st, int i, const char* fmt, float base, float now, unsigned w = 0, unsigned h = 0) {
    CamLog& l = st.log[i];
    if (l.count > kMaxLogged) return;
    if (std::fabs(l.base - base) > 1e-3f || std::fabs(l.now - now) > 1e-3f) {
        l.base = base, l.now = now;
        if (l.count++ < kMaxLogged) ds2::log().Detail(fmt, base, now, w, h);
        else ds2::log().Detail("camera: camera %p changes too often - further changes of this value are not logged", st.cam);
    }
}

DWORD __fastcall HookUpdate(void* cam, void* edx) {
    unsigned w = g_viewportW(cam, nullptr), h = g_viewportH(cam, nullptr);
    bool full = w && h && g_viewportNW(cam, nullptr) > 0.99f && g_viewportNH(cam, nullptr) > 0.99f;   // the main view
    widescreen::photo::OnUpdate(cam, o_fov, o_maxAz < o_minAz ? o_maxAz : o_minAz);
    if (o_camSiegePos && o_tgtSiegePos) widescreen::tp::Step(cam, o_camSiegePos, o_tgtSiegePos);   // the pose, before the engine builds the view
    CamState& st = StateOf(cam);
    if (!st.logged) {   // which cameras the game runs through this update (the world's and the interface's 3D views)
        st.logged = true;
        ds2::log().Detail("camera: update hook sees camera %p, viewport %ux%u (%.2f x %.2f of the screen)", cam, w, h, g_viewportNW(cam, nullptr), g_viewportNH(cam, nullptr));
    }
    float zoom = g_maxZoom > 1.0f ? g_maxZoom : 1.0f, minPitch = g_minPitch, maxPitch = g_maxPitch;
    bool photo = widescreen::photo::Limits(cam, &zoom, &minPitch, &maxPitch);   // photo mode widens the main camera's limits (never narrows)
    if (full) widescreen::viewdist::OnFrame();
    float minDist = 0;
    const float limIn[4] = {F(cam, o_minAz), F(cam, o_maxAz), o_minDist ? F(cam, o_minDist) : 0.0f, F(cam, o_maxDist)};
    widescreen::tp::Limits(cam, &minPitch, &maxPitch, &minDist);   // behind the hero: flatter and steeper pitch, closer minimum distance (while it is on)
    if (o_minDist && (minDist > 0 || st.minDistOn)) {
        float& f = F(cam, o_minDist);
        float base = st.minDist.Base(f);
        f = st.minDist.written = minDist > 0 && minDist < base ? minDist : base;
        st.minDistOn = minDist > 0;
    }
    // The memory of the player's own view must not learn the distance and pitch of the camera behind the hero.
    if (g_viewReady && full && !photo && cam == g_engineCamera(g_engineSingleton(), nullptr)) {
        if (widescreen::tp::Active()) view::Pause();
        else view::Step(cam);
    }
    if (zoom > 1.0f || st.zoomOn) {
        float& f = F(cam, o_maxDist);
        float base = st.maxDist.Base(f);
        if (base > 0.5f && base < 1000.0f) {
            f = st.maxDist.written = base * zoom;
            st.zoomOn = zoom > 1.0f;
            g_fogShift = f - base;
            if (zoom > 1.0f) LogChange(st, 0, "camera: max zoom distance %.1f -> %.1f m", base, f);
            const float* c = &F(cam, o_camPos);
            const float* t = &F(cam, o_targetPos);
            float dx = c[0] - t[0], dy = c[1] - t[1], dz = c[2] - t[2];
            float dist = std::sqrt(dx * dx + dy * dy + dz * dz), extra = dist - base;
            float most = f - base;
            ApplyExtra(extra < 0 ? 0 : extra > most ? most : extra);
        }
    }
    if (minPitch > 0 || st.minOn) {
        float& f = F(cam, o_minAz);
        float base = st.minAz.Base(f);
        f = st.minAz.written = minPitch > 0 && minPitch < base ? minPitch : base;
        st.minOn = minPitch > 0;
        if (g_minPitch > 0) LogChange(st, 1, "camera: flattest pitch %.0f -> %.0f deg", base, f);
    }
    if (maxPitch > 0 || st.maxOn) {
        float& f = F(cam, o_maxAz);
        float base = st.maxAz.Base(f);
        f = st.maxAz.written = maxPitch > base ? maxPitch : base;
        st.maxOn = maxPitch > 0;
        if (g_maxPitch > 0) LogChange(st, 2, "camera: steepest pitch %.0f -> %.0f deg", base, f);
    }
    if (g_fovMode || photo || st.fovOn) {
        float& f = F(cam, o_fov);
        float base = st.fov.Base(f);
        if (full) {
            float aspect = static_cast<float>(w) / static_cast<float>(h);
            float want = g_fovMode ? WantedFov(base, aspect) : base;
            if (photo) widescreen::photo::Fov(want, aspect, &want);
            f = st.fov.written = want;
            st.fovOn = g_fovMode || photo;
            if (g_fovMode && !photo) LogChange(st, 3, "camera: horizontal FOV %.1f -> %.1f deg (viewport %ux%u)", base / kDeg, f / kDeg, w, h);
        }
    }
    if (g_zoomStep > 0 && g_uiCamera && o_zoomStep) {
        if (void* ui = g_uiCamera()) {
            float& f = F(ui, o_zoomStep);
            float base = s_zoomStep.Base(f);
            if (base > 0.01f && base < 1.0f) {
                f = s_zoomStep.written = g_zoomStep;
                LogChange(st, 4, "camera: zoom step %.2f -> %.2f", base, f);
            }
        }
    }
    {
        const float limOut[4] = {F(cam, o_minAz), F(cam, o_maxAz), o_minDist ? F(cam, o_minDist) : 0.0f, F(cam, o_maxDist)};
        widescreen::tp::Probe(cam, limIn, limOut);
    }
    DWORD r = g_update(cam, edx);
    if (full && o_fov) g_drawnFov = F(cam, o_fov);   // before WideMenus puts the game's value back, below
    widescreen::tp::After(cam, o_camPos, o_targetPos);   // trace only
    // Refresh (Steam 0x6d2980, BW 0x6e4f30) resolves the two node positions
    // before building its frustum from a separate tracking-camera matrix.
    // In free flight use the resolved world direction, including node rotation.
    // The engine retains its own orientation outside this one frustum update.
    if (photo && widescreen::photo::Detached(cam) && o_basis && o_basis == o_targetPos + 36 &&
        o_basis + 9 * sizeof(float) <= (o_maxAz < o_minAz ? o_maxAz : o_minAz)) {
        const float* p = &F(cam, o_camPos);
        const float* t = &F(cam, o_targetPos);
        float x = t[0] - p[0], y = t[1] - p[1], z = t[2] - p[2];
        float horizontal = std::sqrt(x*x + z*z), len = std::sqrt(horizontal*horizontal + y*y);
        if (horizontal > .001f && len < 1000.f) {
            float* m = &F(cam, o_basis);
            const float sx = x/horizontal, cz = z/horizontal, sp = y/len, cp = horizontal/len;
            const float basis[] = {cz, -sx*sp, x/len, 0, cp, sp, -sx, -cz*sp, z/len};
            float saved[9];
            std::memcpy(saved, m, sizeof(saved));
            std::memcpy(m, basis, sizeof(basis));
            r = g_update(cam, edx);
            std::memcpy(m, saved, sizeof(saved));
        }
    }
    // WideMenus: the front end's own 3D code reads the camera's FOV field again after the update (the hero view fits the character
    // to it: with the widened value he was 0.56 times too small at 1433x600), while the projection and culling the update just built
    // keep the widened view. So the field gets the game's value back at once; the next update widens it again.
    // Only there: "Continue" enters the world without the menu's leave function, so WideMenusOn() stays true, and the world's mouse picking (Steam 0x6de610)
    // reads this field too: with the 4:3 value a click reached what is drawn nearer to the middle of a wide picture.
    if (full && widescreen::WideMenusOn() && widescreen::FrontEndShown() && g_fovMode) {
        float& f = F(cam, o_fov);
        if (st.fov.valid && f == st.fov.written) {
            f = st.fov.base;
            // The renderer remembers the projection's FOV (Rapi +0xE4C, stored by the update's SetProjection: the same offset in the Steam
            // exe, 0x501128, and in Broken World, whose SetProjection has the identical "mov [esi+0xe4c], eax"); the interface's 3D views
            // (the front end's hero) save it and draw with it. The renderer is the one SetFarClip was called on (g_rapi, no exe-specific
            // address), and the field is only changed while it still holds exactly the value the update wrote.
            auto rapi = static_cast<BYTE*>(g_rapi);
            if (rapi && !IsBadWritePtr(rapi + kRapiFov, 4)) {
                float& rf = *reinterpret_cast<float*>(rapi + kRapiFov);
                if (rf == st.fov.written) rf = st.fov.base;
            }
        }
    }
    return r;
}

// "fld dword [ecx+disp32]; ret" (D9 81) or "lea eax,[ecx+disp32]; ret" (8D 81) at an exported getter.
DWORD GetterOffset(const char* name, BYTE opcode) {
    auto p = reinterpret_cast<const BYTE*>(GetProcAddress(GetModuleHandleA(nullptr), name));
    if (!p || p[0] != opcode || p[1] != 0x81 || p[6] != 0xC3) return 0;
    return *reinterpret_cast<const DWORD*>(p + 2);
}

float Setting(const ds2::Ini& ini, const char* key) {
    char v[32];
    ini.String("Camera", key, "", v, sizeof(v));
    return static_cast<float>(std::atof(v));
}

bool DetourAt(const char* pattern, size_t len, void* hook, void** original, const char* what) {
    DWORD site = ds2::FindUnique(pattern);
    if (!site) {
        ds2::log().Write("SKIP camera: %s not found", what);
        return false;
    }
    BYTE expect[16];
    std::memcpy(expect, reinterpret_cast<const void*>(site), len);
    *original = ds2::Detour(site, expect, len, hook, what);
    return *original != nullptr;
}

}  // namespace

namespace widescreen {

void InstallCamera(const ds2::Ini& ini) {
    g_maxZoom = Setting(ini, "MaxZoom");
    if (g_maxZoom > 4.0f) g_maxZoom = 4.0f;
    g_fogExtra = Setting(ini, "FogDistance");
    if (!(g_fogExtra > 0)) g_fogExtra = 0;
    if (g_fogExtra > 40.0f) g_fogExtra = 40.0f;
    g_minPitch = Setting(ini, "MinPitch");
    if (g_minPitch > 0 && g_minPitch < 5.0f) g_minPitch = 5.0f;
    g_maxPitch = Setting(ini, "MaxPitch");
    if (g_maxPitch > 89.0f) g_maxPitch = 89.0f;
    char fov[32];
    ini.String("Camera", "FOV", "auto", fov, sizeof(fov));   // game = the original (wide screens lose height)
    float deg = static_cast<float>(std::atof(fov));
    if (_stricmp(fov, "auto") == 0) g_fovMode = 1;
    else if (deg >= 20.0f) g_fovMode = 2, g_fovVertical = deg > 100.0f ? 100.0f : deg;
    g_zoomStep = Setting(ini, "ZoomStep");
    if (g_zoomStep > 0.9f) g_zoomStep = 0.9f;
    g_keepView = ini.Bool("Camera", "KeepView", true);
    g_startDistance = Setting(ini, "StartDistance");
    if (g_startDistance < 0.5f) g_startDistance = 0;
    if (g_startDistance > 100.0f) g_startDistance = 100.0f;
    g_startPitch = Setting(ini, "StartPitch");
    if (g_startPitch < 1.0f) g_startPitch = 0;
    if (g_startPitch > 89.0f) g_startPitch = 89.0f;
    widescreen::viewdist::Configure(ini);
    o_fov = GetterOffset("?GetFieldOfView@SiegeCamera@siege@@QAEMXZ", 0xD9);
    o_maxAz = GetterOffset("?GetMaxAzimuth@SiegeCamera@siege@@QAEMXZ", 0xD9);
    o_minAz = GetterOffset("?GetMinAzimuth@SiegeCamera@siege@@QAEMXZ", 0xD9);
    o_maxDist = GetterOffset("?GetMaxDistance@SiegeCamera@siege@@QAEMXZ", 0xD9);
    o_minDist = GetterOffset("?GetMinDistance@SiegeCamera@siege@@QAEMXZ", 0xD9);
    o_camSiegePos = GetterOffset("?GetCameraSiegePos@SiegeCamera@siege@@QBEABUSiegePos@@XZ", 0x8D);
    o_tgtSiegePos = GetterOffset("?GetTargetSiegePos@SiegeCamera@siege@@QBEABUSiegePos@@XZ", 0x8D);
    o_camPos = GetterOffset("?GetCameraPosition@SiegeCamera@siege@@QBEABUvector_3@@XZ", 0x8D);
    o_basis = GetterOffset("?GetMatrixOrientation@SiegeCamera@siege@@QAEABUmatrix_3x3@@XZ", 0x8D);
    o_targetPos = GetterOffset("?GetTargetPosition@SiegeCamera@siege@@QBEABUvector_3@@XZ", 0x8D);
    HMODULE exe = GetModuleHandleA(nullptr);
    g_viewportW = reinterpret_cast<ViewportSize_t>(GetProcAddress(exe, "?GetViewportWidth@SiegeCamera@siege@@QAEIXZ"));
    g_viewportH = reinterpret_cast<ViewportSize_t>(GetProcAddress(exe, "?GetViewportHeight@SiegeCamera@siege@@QAEIXZ"));
    g_viewportNW = reinterpret_cast<ViewportNorm_t>(GetProcAddress(exe, "?GetViewportNormalizedWidth@SiegeCamera@siege@@QAEMXZ"));
    g_viewportNH = reinterpret_cast<ViewportNorm_t>(GetProcAddress(exe, "?GetViewportNormalizedHeight@SiegeCamera@siege@@QAEMXZ"));
    g_uiCamera = reinterpret_cast<Singleton_t>(GetProcAddress(exe, "?FUBI_GetClassSingleton@UICamera@@CAPAV1@XZ"));
    if (!o_fov || !o_maxAz || !o_minAz || !o_maxDist || !o_camPos || !o_targetPos || !g_viewportW || !g_viewportH ||
        !g_viewportNW || !g_viewportNH) {
        ds2::log().Write("SKIP camera: SiegeCamera getters not as expected - camera options off");
        return;
    }
    ds2::log().Detail("camera: SiegeCamera fov +%lX, pitch +%lX..+%lX, max distance +%lX, position +%lX, target +%lX",
                     o_fov, o_minAz, o_maxAz, o_maxDist, o_camPos, o_targetPos);
    // UICamera::MouseDeltaZ: "fsqrt; fst [ebp-4]; fmul dword [esi+disp32]" = distance x zoom_delta_percentage.
    if (g_zoomStep > 0) {
        auto z = reinterpret_cast<const BYTE*>(GetProcAddress(exe, "?MouseDeltaZ@UICamera@@QAEMH@Z"));
        for (int i = 0; z && i < 0x100 && !o_zoomStep; ++i)
            if (!std::memcmp(z + i, "\xD9\xFA\xD9\x55\xFC\xD8\x8E", 7)) o_zoomStep = *reinterpret_cast<const DWORD*>(z + i + 7);
        if (!o_zoomStep || !g_uiCamera) ds2::log().Write("SKIP camera: ZoomStep (UICamera zoom code not as expected)");
    }

    {   // the view memory, and the host's start view (always: no option belongs to it)
        // UICamera::MouseDeltaZ ends "lea eax,[esi+disp32]; fld st0; fadd dword [eax]": that is the pending zoom; the pending pitch sits 0x10 before it
        // (the camera integrator, Steam 0x45d1a1, reads them at +0x1e4 / +0x1f4; Broken World has the same layout).
        auto z = reinterpret_cast<const BYTE*>(GetProcAddress(exe, "?MouseDeltaZ@UICamera@@QAEMH@Z"));
        for (int i = 0; z && i < 0x180 && !o_uiZoom; ++i)
            if (z[i] == 0x8D && z[i + 1] == 0x86 && z[i + 4] == 0 && z[i + 5] == 0 && z[i + 6] == 0xD9 && z[i + 7] == 0xC0 && z[i + 8] == 0xD8 && z[i + 9] == 0x00)
                o_uiZoom = *reinterpret_cast<const DWORD*>(z + i + 2);
        if (o_uiZoom > 0x20) o_uiPitch = o_uiZoom - 0x10;
        g_worldStateSingleton = reinterpret_cast<Singleton_t>(GetProcAddress(exe, "?FUBI_GetClassSingleton@WorldState@@CAPAV1@XZ"));
        g_engineSingleton = reinterpret_cast<Singleton_t>(GetProcAddress(exe, "?FUBI_GetClassSingleton@SiegeEngine@siege@@CAPAV12@XZ"));
        g_engineCamera = reinterpret_cast<GetCamera_t>(GetProcAddress(exe, "?GetCamera@SiegeEngine@siege@@QBEABVSiegeCamera@2@XZ"));
        g_currentState = reinterpret_cast<ThisRet_t>(GetProcAddress(exe, "?GetCurrentState@WorldState@@QBE?AW4eWorldState@@XZ"));
        g_previousState = reinterpret_cast<ThisRet_t>(GetProcAddress(exe, "?GetPreviousState@WorldState@@QBE?AW4eWorldState@@XZ"));
        g_inGameInteractive = reinterpret_cast<InGameInteractive_t>(GetProcAddress(exe, "?IsInGameInteractive@@YA_NW4eWorldState@@@Z"));
        g_viewReady = o_uiZoom && g_uiCamera && g_worldStateSingleton && g_engineSingleton && g_engineCamera && g_currentState && g_previousState &&
                      g_inGameInteractive;
        if (g_viewReady)
            ds2::log().Detail("camera: view memory on (KeepView=%d, StartDistance %.1f, StartPitch %.1f; UICamera pending zoom +%lX, pitch +%lX)", g_keepView ? 1 : 0,
                              g_startDistance, g_startPitch, o_uiZoom, o_uiPitch);
        else
            ds2::log().Write("SKIP camera: KeepView / StartDistance / StartPitch (UICamera pending zoom or a world state export not as expected)");
    }

    const bool photo = widescreen::photo::Wanted();   // photo mode (photo.cpp) needs the same hooks
    // Further zoom needs the fog and far clip moved out with the camera.
    if (g_maxZoom > 1.0f || photo || g_fogExtra > 0) {
        bool fog = DetourAt("55 8B EC 51 D9 45 0C 56 D8 5D 08 8B F1 DF E0 F6 C4 41 7B 60 D9 05 ?? ?? ?? ?? C7 45 FC 00 00 00 00",
                            7, reinterpret_cast<void*>(HookFogNearFar), reinterpret_cast<void**>(&g_fogNearFar),
                            "camera: Rapi::SetFogNearFar (fog follows the zoom)");
        bool clip = !(g_maxZoom > 1.0f || photo) || DetourAt("55 8B EC 56 8B F1 8B 4D 08 D9 01 D8 9E 98 10 00 00 DF E0 F6 C4 05 0F 8B 8F 00 00 00 8B 01 89 86 9C 10 00 00",
                             6,
                             reinterpret_cast<void*>(HookFarClip), reinterpret_cast<void**>(&g_farClip),
                             "camera: Rapi::SetFarClip (far plane follows the zoom)");
        if (!fog || !clip) {
            ds2::log().Write("SKIP camera: MaxZoom and FogDistance need the fog hooks - zoom limit and fog left alone");
            g_maxZoom = 1.0f;
            g_fogExtra = 0;
            widescreen::photo::NoZoom();
        } else if (g_fogExtra > 0) {
            ds2::log().Write("camera: fog %.1f m further out", g_fogExtra);
        }
    }
    widescreen::viewdist::Resolve();
    DetourAt("55 8B EC 83 EC 20 53 56 8B F1 57 8D 8E 38 01 00 00 E8 ?? ?? ?? ?? 84 C0 8D 8E 28 01 00 00 74 23", 6,
             reinterpret_cast<void*>(HookUpdate), reinterpret_cast<void**>(&g_update), "camera: SiegeCamera update");
}

}  // namespace widescreen

/// A setting changed while the game runs (the in-game settings page, DS2RevivalUI.asi, docs/handoff/ingame-settings-spike.md and
// docs/handoff/live-settings-audit.md). The page asks every loaded Revival plugin; each answers for its own keys.
// Returns 1 = applied now, 0 = not a live setting of this plugin, -1 = a restart is needed (the hook the value drives was not
// installed at start-up because the value was off). The camera values are read by the camera update hook at every update (and
// the hook puts the game's own value back when a value goes off), [Camera] FogDistance by HookFogNearFar at every fog update.
namespace widescreen {
int ApplyLiveMaxFps(const char* value);   // display.cpp
int ApplyLiveDeviceThread(const char* key, const char* value);   // display.cpp
namespace wideinv { bool Complete(); }   // wideinv.cpp
int ApplyLiveDisplay(const char* key, const char* value);   // display.cpp (Resolution, Mode)
namespace photo { int ApplyLive(const char* key, const char* value); }   // photo.cpp
namespace hud { int ApplyLive(const char* key, const char* value); }     // hud.cpp
namespace movement { int ApplyLive(const char* key, const char* value); }   // mods/movement
}  // namespace widescreen

namespace {

int ApplyLiveCamera(const char* key, const char* value) {
    const float num = static_cast<float>(std::atof(value));
    if (_stricmp(key, "KeepView") == 0) {   // read at every arrival (the settle step of the view memory); the memory itself runs whenever the hooks are up
        if (!g_viewReady) return -1;
        g_keepView = std::atoi(value) != 0;
        ds2::log().Write("camera: KeepView changed live to %d", g_keepView ? 1 : 0);
        return 1;
    }
    if (_stricmp(key, "ViewDistance") == 0) return widescreen::viewdist::ApplyLive(value, g_update != nullptr);
    if (_stricmp(key, "FogDistance") == 0) {
        if (!g_fogNearFar) return -1;
        g_fogExtra = num > 40.0f ? 40.0f : num > 0 ? num : 0;
        ds2::log().Write("camera: FogDistance changed live to %.1f m", g_fogExtra);
        return 1;
    }
    const bool known = !_stricmp(key, "FOV") || !_stricmp(key, "MaxZoom") || !_stricmp(key, "MinPitch") || !_stricmp(key, "MaxPitch") ||
                       !_stricmp(key, "ZoomStep") || !_stricmp(key, "StartDistance") || !_stricmp(key, "StartPitch");
    if (!known) return 0;
    if (!g_update) return -1;   // the camera update hook is only installed when some camera option was on at start-up
    if (!_stricmp(key, "FOV")) {
        if (_stricmp(value, "auto") == 0) g_fovMode = 1;
        else if (num >= 20.0f) g_fovMode = 2, g_fovVertical = num > 100.0f ? 100.0f : num;
        else g_fovMode = 0;   // "game" (the hook puts the game's value back: CamState::fovOn)
        ds2::log().Write("camera: FOV changed live to %s (mode %d)", value, g_fovMode);
    } else if (!_stricmp(key, "MaxZoom")) {
        const float v = num > 4.0f ? 4.0f : num;
        if (v > 1.0f && !(g_fogNearFar && g_farClip)) return -1;   // further zoom needs the fog and far clip hooks (installed only for MaxZoom > 1 / photo mode / fog)
        g_maxZoom = v > 1.0f ? v : 1.0f;
        ds2::log().Write("camera: MaxZoom changed live to %.2f", g_maxZoom);
    } else if (!_stricmp(key, "MinPitch")) {
        g_minPitch = num > 0 && num < 5.0f ? 5.0f : num > 0 ? num : 0;
        ds2::log().Write("camera: MinPitch changed live to %.0f", g_minPitch);
    } else if (!_stricmp(key, "MaxPitch")) {
        g_maxPitch = num > 89.0f ? 89.0f : num > 0 ? num : 0;
        ds2::log().Write("camera: MaxPitch changed live to %.0f", g_maxPitch);
    } else if (!_stricmp(key, "ZoomStep")) {
        const float v = num > 0.9f ? 0.9f : num > 0 ? num : 0;
        if (v > 0 && !(g_uiCamera && o_zoomStep)) return -1;   // the UICamera zoom field is only looked up when ZoomStep was on at start-up
        if (v == 0 && g_zoomStep > 0 && g_uiCamera && o_zoomStep && s_zoomStep.valid) {   // off: the game's own step goes back
            if (void* ui = g_uiCamera()) {
                float& f = F(ui, o_zoomStep);
                if (f == s_zoomStep.written) f = s_zoomStep.base;
            }
        }
        g_zoomStep = v;
        ds2::log().Write("camera: ZoomStep changed live to %.2f", g_zoomStep);
    } else {   // StartDistance / StartPitch: used at the next arrival by the view memory
        const bool dist = !_stricmp(key, "StartDistance");
        float v = num;
        if (dist) v = v < 0.5f ? 0 : v > 100.0f ? 100.0f : v;
        else v = v < 1.0f ? 0 : v > 89.0f ? 89.0f : v;
        if (v > 0 && !g_viewReady) return -1;
        (dist ? g_startDistance : g_startPitch) = v;
        ds2::log().Write("camera: %s changed live to %.1f (used at the next arrival)", key, v);
    }
    return 1;
}

}  // namespace

// For a plugin that turns a place in the world into a point of the picture (mods/controller): GetFieldOfView of the game's camera is the 4:3 value while WideMenus is on.
extern "C" __declspec(dllexport) float DS2CameraFov() { return g_drawnFov; }

#pragma comment(linker, "/EXPORT:DS2ApplyLiveSetting=_DS2ApplyLiveSetting@12")
extern "C" int __stdcall DS2ApplyLiveSetting(const char* section, const char* key, const char* value) {
    if (!section || !key || !value) return 0;
    ds2::live::Running() = true;   // what is patched from here on: the other threads may be in the bytes
    if (_stricmp(section, "Camera") == 0) return ApplyLiveCamera(key, value);
    if (_stricmp(section, "Photo") == 0) return widescreen::photo::ApplyLive(key, value);
    if (_stricmp(section, "Movement") == 0) return widescreen::movement::ApplyLive(key, value);
    if (_stricmp(section, "Display") == 0) {
        if (_stricmp(key, "WideInventories") == 0) {   // a switchable patch of its own (wideinv.cpp)
            const int r = ds2::LiveFeature::Apply(section, key, value);
            return r == 1 && std::atoi(value) && !widescreen::wideinv::Complete() ? -1 : r;
        }
        if (_stricmp(key, "MaxFps") == 0) return widescreen::ApplyLiveMaxFps(value);
        if (_strnicmp(key, "DeviceThread", 12) == 0) return widescreen::ApplyLiveDeviceThread(key, value);
        if (_stricmp(key, "CursorScale") == 0) return widescreen::cursor::ApplyLive(value);
        if (_stricmp(key, "DS1Cursor") == 0) return widescreen::cursor::ApplyLiveDs1(std::atoi(value) != 0);
        if (_stricmp(key, "LootBeams") == 0) return widescreen::lootbeams::ApplyLive(value);
        if (_stricmp(key, "HdFeatures") == 0) widescreen::hud::ApplyLive(key, value);   // the portraits here, the menus below
        if (int r = widescreen::ApplyLiveDisplay(key, value)) return r;
        return widescreen::hud::ApplyLive(key, value);
    }
    return 0;
}
