// [Movement]: start-up, the settings page's live changes, and what other plugins may call.
#include "movement.h"
#include "../common/d3dhub.h"

namespace widescreen::movement {
namespace {

void OnFrame(IDirect3DDevice9*) {
    Frame();
    SwingFrame();
    tp::EndOfPicture();
    Follow();
}

// Between two frames the game is not in the middle of its own update, so orders are given there.
bool ConnectFrame() {
    static int have = -1;
    if (have >= 0) return have == 1;
    have = 0;
    const ds2::d3dhub::Api* const hub = ds2::d3dhub::Connect("DS2Widescreen");
    ds2::d3dhub::Callbacks cb;
    cb.name = "DS2Widescreen movement";
    cb.priority = ds2::d3dhub::kPrioHud;
    cb.Frame = OnFrame;
    if (hub && (hub->Register(&cb) & ds2::d3dhub::kHavePresent)) have = 1;
    if (!have) ds2::log().Write("SKIP movement: no frame hook: no walking with the keyboard");
    return have == 1;
}

bool On(const char* v) { return std::atoi(v) != 0; }

}  // namespace

void Install(const ds2::Ini& ini) {
    InstallKeys(ini);
    WalkInstall(ini);
    FollowInstall(ini);
    tp::Install(ini);
    const bool walk = ini.Bool("Movement", "WalkKeys", false) || ini.Bool("Movement", "HeroCamera", false);
    if (walk) WalkHooks();
    if (walk || ini.Bool("Movement", "CloseFollow", false)) ConnectFrame();
}

int ApplyLive(const char* key, const char* value) {
    if (!_stricmp(key, "Keys")) return ApplyLiveKeys(value);
    if ((!_stricmp(key, "WalkKeys") || !_stricmp(key, "HeroCamera") || !_stricmp(key, "CloseFollow")) && On(value) && !ConnectFrame()) return -1;
    if (!_stricmp(key, "CloseFollow")) return FollowLive(value);
    if ((!_stricmp(key, "WalkKeys") || !_stricmp(key, "HeroCamera")) && On(value)) WalkHooks();
    if (const int r = WalkLive(key, value)) return r;
    return tp::ApplyLive(key, value);
}

}  // namespace widescreen::movement

// The controller plugin (DS2Controller.asi) walks with this: a stick, x to the right and y forward, -1 to 1, again at least every 300 ms while it is held.
extern "C" __declspec(dllexport) void DS2MovementStick(float x, float y) {
    if (x || y) widescreen::movement::ConnectFrame(), widescreen::movement::WalkHooks();
    widescreen::movement::SetPad(x, y);
}
// The right stick turns the camera behind the hero, x to the right and y up; 0 = that camera is off, the plugin turns the game's own then.
extern "C" __declspec(dllexport) int DS2MovementLook(float x, float y) { return widescreen::tp::Look(x, y) ? 1 : 0; }
// For "Attack by itself" (DS2Fixes, mods/gameplay/autoengage.cpp): 1 while the player walks with the keys (it does not order an attack then), and the target chosen with the mouse
// behind the hero (a goid, 0 = none), which it takes first.
extern "C" __declspec(dllexport) int DS2MovementSteering() { return widescreen::movement::Steering() ? 1 : 0; }
extern "C" __declspec(dllexport) void DS2MovementFocus(unsigned goid) { widescreen::tp::PadFocus(goid); }   // the pad's target (every tick, 0 = none): it gets the game's own outline
extern "C" __declspec(dllexport) int DS2MovementUseButton() { return widescreen::tp::UseButton(); }   // for the click with which the pad uses a power where its ring is
extern "C" __declspec(dllexport) unsigned DS2MovementTarget() { return widescreen::tp::TargetId(); }
// The tests (ds2dev `mv ...`, tools/mv*.py).
extern "C" __declspec(dllexport) int DS2MovementCommand(const char* line, char* out, int cap) {
    const std::string r = widescreen::movement::Command(line ? line : "");
    if (!out || cap <= 0) return 0;
    strncpy_s(out, static_cast<size_t>(cap), r.c_str(), _TRUNCATE);
    return 1;
}
extern "C" __declspec(dllexport) int DS2MovementTestClick(unsigned goid, int right) { return widescreen::tp::TestClickExport(goid, right != 0); }
