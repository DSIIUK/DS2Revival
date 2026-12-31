// Shared between the DS2Multiplayer translation units.
#pragma once
#include <winsock2.h>
#include "../common/patch.h"

namespace mp {

void InstallLoopback();
void SetupVirtualProductKey(const ds2::Ini& ini, ds2::Exe exe);
void InstallVirtualCdKey(const ds2::Ini& ini, ds2::Exe exe);   // [Network] VirtualCdKey: the above when on
int ApplyLiveVirtualCdKey(bool on);
void InstallStaging(const ds2::Ini& ini);
void InstallStagingScreens();              // staging_screens.cpp: load the staging screens before the game fills them (R44)
void InstallStagingRedraw();               // staging_redraw.cpp: a new difficulty while playing does not redraw the staging area (R87)
void InstallNetwork(const ds2::Ini& ini);
void InstallLobbyServer(const ds2::Ini& ini, ds2::Exe exe);
void InstallSteamMenuFixes(const ds2::Ini& ini, ds2::Exe exe);   // does nothing but note the values on Broken World

int ApplySingleLanAddress(bool on);
int ApplyDirectConnectTimeout(const char* value);
int ApplyLobbySetting(const char* key, bool on);

// Private harness only: DS2DEV_DOCS plus DS2DEV_LOOPBACK=1. Never changes player networking.
bool TestLoopback();
unsigned long TestLoopbackNet();   // network-order address of this instance's loopback (DS2DEV_LOOPBACK=1 or 127.x.y.z)

// This PC's main IPv4 address (the adapter that holds the default route).
bool PrimaryIPv4(in_addr* out);

// The replacement server ([Network] Server); empty if none.
const char* ServerName();

// In-game news / version check (news.cpp): [Network] NewsUrl.
bool NewsEnabled(const ds2::Ini& ini);   // NewsUrl is set and usable (then DistroId is served non-zero)
void InstallNews(const ds2::Ini& ini, ds2::Exe exe);
int ApplyLiveNewsScreen(bool on);   // news.cpp: DS2ApplyLiveSetting; 1 applied, -1 the redirect hooks are not installed
int ApplyLiveNewsBanner(bool on);   // news_ui.cpp: the same for [Network] NewsBanner
struct NewsTarget {                       // where NewsUrl points
    wchar_t host[256];
    unsigned short port;
    bool secure;
};
void InstallNewsUi(const ds2::Ini& ini, ds2::Exe exe, const NewsTarget& target);   // news_ui.cpp: banner text, button, dialog
bool NewsBannerPatched();               // news_ui.cpp: the banner text, button and dialog are ours (only then is the check marked as the plugin's)
void ReadSeen(char* out, size_t cap);     // the news item the player last opened ("" = none)
bool ReadRevivalVersionNums(int* major, int* minor, int* patch, int* beta);   // beta: 0 = a release, N = betaN of it

// A joiner whose game differs from the host's (exe file, version) gets a message and is returned to the game list instead of
// hanging in the staging area (version_check.cpp, roadmap R8): [Multiplayer] JoinVersionMessage.
void InstallJoinVersionCheck(const ds2::Ini& ini, ds2::Exe exe);

// "New Account" of the GameSpy sign-in: a box that asks for a password that is used nowhere else (signup.cpp).
void InstallSignUpNotice();

// DirectPlay relay (relay.cpp): tunnels joiners to hosts they cannot reach directly.
void InstallRelay(const ds2::Ini& ini);
int ApplyLiveRelay(const char* mode);

// DirectPlay 8 shim (dp8shim.cpp): [Network] DirectPlay = auto (default) | native | shim.
void InstallDirectPlayShim(const ds2::Ini& ini);
int ApplyLiveDirectPlay(const char* mode);
// A shim DirectPlay8Client/Server/Address regardless of the mode (tools/dp8test).
HRESULT CreateDirectPlayShim(const GUID& clsid, const GUID& iid, void** out);

}  // namespace mp
