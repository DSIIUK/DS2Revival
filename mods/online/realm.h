// DS2Online realm (docs/mmo/entry-point.md, option A): the "Online World" row in the GameSpy-mode portal list, and the GP identity
// (profile id and login ticket) read from the game's own SDK connection. Kept in its own translation unit; online.cpp makes one call.
#pragma once
#include "../common/plugin.h"

namespace online {

// Called from DllMain after the MMO's switch, [Instances] Enabled=1 and the Steam v2.3 check. Patches the group-list request so it carries the
// `ds2online` marker field (the server shows the realm row only to such requests), traces the lobby's portal-join handler (test aid, DS2ONLINE_TEST=1)
// and registers a per-frame poll that reads the GP identity once a login completes.
void InstallRealm();

// The GP identity of the signed-in GameSpy-mode profile, read from the SDK connection object (wrapper singleton 0xbcb2c4 -> profile member at +8
// -> connection handle at +4 -> profile id at +0x1bc, login ticket at +0x490). False before a login completed. `ticket` receives a NUL terminated
// string of at most 24 characters. Never touches the password.
bool GpIdentity(uint32_t& profileId, char (&ticket)[25]);

}  // namespace online
