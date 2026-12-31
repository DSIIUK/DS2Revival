// [Movement]: walking with the keyboard, the camera behind the hero, and what the two share (docs/architecture/movement.md).
#pragma once
#include "../common/patch.h"
#include "heroes.h"
#include <string>
#include <vector>

namespace widescreen::photo {
bool Active();
}

// The camera behind the hero (mods/camera/thirdperson.cpp).
namespace widescreen::tp {
void Install(const ds2::Ini& ini);
int ApplyLive(const char* key, const char* value);   // [Movement] keys: 1 = done, 0 = not one of these, -1 = at the next start
bool Active();                                       // the camera is behind the hero now (or on its way there or back)
bool Behind();                                       // ... and the hero has a facing of its own (A and D turn it)
bool Looking();                                      // the right button is held and turns the view: the hero faces where the camera looks
bool BothButtons();                                  // both buttons are held: run forward
bool OnKey(int vk, bool down, bool repeat);          // true = the key is ours
bool Look(float x, float y);                         // a stick turns the camera (x right, y up, again every 300 ms at least); false = the camera is not behind the hero
bool PowerReady();                                   // a power of the power bar waits for its target
bool Fights(void* hero, const ds2::party::Pos& pos, float yaw);   // walking towards the enemy of the automatic attack, within reach: the hero stands and fights
void NotFighting();
std::string AutoState();   // (tests)
void EndOfPicture();
int UseButton();       // the mouse button that uses an armed power: 1 = the right one, as in the game, 0 = the left one, with the World of Warcraft mouse
unsigned TargetId();   // the pad's target while a pad steers, else the selected one
void PadFocus(unsigned goid);
int TestClickExport(unsigned goid, bool right);
float PivotHeight();                                  // (tests)
void Trace(bool on);                                  // the camera's own lines in the log (tests)
}

namespace widescreen::movement {
void Install(const ds2::Ini& ini);
int ApplyLive(const char* key, const char* value);

// panels.cpp: may the keyboard walk now? Not while a menu, a window, a conversation or a text box wants the keys.
bool WorldHasKeys();
bool Modifier(int vk);   // Ctrl, Alt or Shift is held
std::string WhyNot();                                // the same for the log and the tests

// keys.cpp
void InstallKeys(const ds2::Ini& ini);
int ApplyLiveKeys(const char* value);
void WantKeys(bool on);                              // the walking keys belong to us (walk.cpp decides)
bool Held(int which);                                // 0 forward, 1 back, 2 left, 3 right
bool AnyHeld();
void CheckKeys();                                    // once a frame: a key whose release never arrived is let go
void TestKey(int which, bool down);

// around.cpp
struct Thing {
    enum Kind { Enemy, Person, Object, Item } kind = Object;
    ds2::party::Goid id = nullptr;
    float metres = 0, yaw = 0;                       // from the hero, the angle in the space of the hero's node
};
bool IsEnemy(ds2::party::Go hero, ds2::party::Go other);
std::vector<Thing> Around(ds2::party::Go hero, float radius);   // nearest first
bool Sees(ds2::party::Go hero, ds2::party::Go other);   // nothing in the way between the two, nobody either: a blow gets there
bool InView(ds2::party::Go hero, ds2::party::Go other);   // no wall between the two
ds2::party::Goid NextEnemy(ds2::party::Go hero, ds2::party::Goid chosen, bool back);   // the Tab key: the enemies in view, nearest first, each once
std::string Near(ds2::party::Go hero, float radius);            // (tests)

// follow.cpp
void FollowInstall(const ds2::Ini& ini);
int FollowLive(const char* value);
void Follow();
float Lag(const ds2::party::Pos& hero);

// walk.cpp
void WalkInstall(const ds2::Ini& ini);
void WalkHooks();   // the route and the swings; before the first step
bool WalkKeysOn();     // [Movement] WalkKeys
bool Walking();        // a key or a stick asks the hero to walk now
void SwingInstall();   // a swing runs its full length (swing.cpp)
void SwingFrame();
void SwingCut(ds2::party::Go hero);   // call it before an order that moves or stops the hero
bool Swinging();       // a swing of the hero is under way, or an attack order waits for its end
bool SwingOver();      // the hero's last swing has had its full time
void SwingDrop();      // the player walks on: no attack order waits any more
std::string SwingState();   // (tests)
bool RouteInstall();   // the straight way first (route.cpp)
void RouteCounts(unsigned* asked, unsigned* straight);
void RouteStep(float metres);
std::string RouteLog(bool on);   // harness: the last routes asked for, with their points
int WalkLive(const char* key, const char* value);
void Frame();
bool Facing(const BYTE* node, float* yaw);           // the hero's own facing as an angle in that node (only while tp::Behind())
unsigned FacingTurns();                              // counts the changes of the facing
bool Steering();                                     // the player walks with the keys, or did a moment ago
void SetPad(float x, float y);                       // a stick, x right and y forward
float Right();                                       // +1 when turning right makes an angle smaller
bool CameraYaw(const BYTE* node, float* yaw);        // where the camera looks
std::string Command(const char* line);               // the tests (ds2dev `mv ...`)
}
