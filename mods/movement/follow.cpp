// [Movement] CloseFollow: the game's normal camera without its slack.
//
// The game moves the point its camera looks at only once the hero is 3 m away from it (UICamera +0x170, meters_until_retrack of config/camera.gas), and the camera agent then eases after it
// (+0xb4, camera_smooth_tightness, 9): on the run the hero drifts towards the edge of the picture. Both are plain numbers read in every frame. With CloseFollow on they are 0.05 m and 60; switched off,
// the game's own go back. The camera behind the hero does not use them.
#include "movement.h"

namespace widescreen::movement {
namespace {

using namespace ds2::party;

constexpr float kSlack = 0.05f, kTightness = 60.0f;
bool g_on = false, g_changed = false;
float g_ownSlack = 3.0f, g_ownTightness = 9.0f;

float* Slack() {   // recognised by its neighbours: zoom_delta_percentage (0.25) and tracking_height_offset (1.51)
    static auto const s = Export<Single>("?FUBI_GetClassSingleton@UICamera@@CAPAV1@XZ");
    BYTE* const u = static_cast<BYTE*>(s ? s() : nullptr);
    if (!u || !Readable(u + 0x160, 0x20)) return nullptr;
    const float zoom = *reinterpret_cast<float*>(u + 0x178), height = *reinterpret_cast<float*>(u + 0x17c);
    return zoom > 0.001f && zoom < 1.0f && height > 0.3f && height < 4.0f ? reinterpret_cast<float*>(u + 0x170) : nullptr;
}
float* Tightness() {
    static auto const s = Export<Single>("?FUBI_GetClassSingleton@CameraAgent@@CAPAV1@XZ");
    BYTE* const a = static_cast<BYTE*>(s ? s() : nullptr);
    if (!a || !Readable(a + 0xb4, 4)) return nullptr;
    float* const f = reinterpret_cast<float*>(a + 0xb4);
    return *f >= 0.0f && *f < 200.0f ? f : nullptr;
}

}  // namespace

void Follow() {   // once a frame
    if (!g_on && !g_changed) return;
    float* const slack = Slack();
    float* const tight = Tightness();
    if (!slack || !tight) return;
    if (g_on) {
        if (*slack != kSlack) g_ownSlack = *slack, *slack = kSlack;   // (the game reads its file again now and then)
        if (*tight != kTightness) g_ownTightness = *tight, *tight = kTightness;
        g_changed = true;
        return;
    }
    if (*slack == kSlack) *slack = g_ownSlack;
    if (*tight == kTightness) *tight = g_ownTightness;
    g_changed = false;
}

void FollowInstall(const ds2::Ini& ini) { g_on = ini.Bool("Movement", "CloseFollow", false); }
int FollowLive(const char* value) {
    g_on = std::atoi(value) != 0;
    ds2::log().Write("movement: the normal camera follows %s", g_on ? "closely" : "as in the game");
    return 1;
}

// How far the hero is from the point the picture is centred on, in metres on the ground (the tests).
float Lag(const Pos& hero) {
    static auto const cam = Export<Obj>("?GetCamera@SiegeEngine@siege@@QBEABVSiegeCamera@2@XZ");
    static auto const target = Export<Obj>("?GetTargetSiegePos@SiegeCamera@siege@@QBEABUSiegePos@@XZ");
    void* const e = One("?FUBI_GetClassSingleton@SiegeEngine@siege@@CAPAV12@XZ");
    void* const c = e && cam ? cam(e, nullptr) : nullptr;
    const void* const t = c && target ? target(c, nullptr) : nullptr;
    Pos p;
    if (!t || !Readable(t, sizeof(Pos))) return -1.0f;
    std::memcpy(&p, t, sizeof(p));
    return Distance(hero, p);
}

}  // namespace widescreen::movement
