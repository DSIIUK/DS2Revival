// DS2Online.asi: the one plugin of the online world (the MMO, ghost players, dedicated host, instance join). The MMO is on by default,
// everything else in it is off; [Multiplayer] Mmo=0 in DS2Revival.ini installs nothing. Entry points of the parts that live in their own translation units; online.cpp calls them
// after the switch and the Steam v2.3 check.
#pragma once
#include "../common/plugin.h"

namespace online {

// ghost.cpp: other people as local ghost objects ([Ghost] section, hub address [Online] HubServer / HubPort). Installs nothing with [Ghost] Enabled=0.
void InstallGhost(HMODULE self, const ds2::Ini& ini);

// dedicated.cpp: a multiplayer host with no hero of its own and a frame limit ([Dedicated] Enabled / Fps). Installs nothing with [Dedicated] Enabled=0.
void InstallDedicated(const ds2::Ini& ini);

// fubi.cpp: our own FuBi functions (script-callable, RS/RC) added to the exe's FuBi table right after its own export scan ([Fubi] Enabled, default 0;
// needs the MMO's switch). THE one part that changes the FuBi sync digest: call it from DllMain before the exe's start-up reaches 0x8f6468 (docs/mmo/instance-join.md section 14).
void InstallFubi(HMODULE self, const ds2::Ini& ini);

// Instance entry over the hub socket of the ghost part (messages 8 ENTER and 9 ENTER_INFO, docs/mmo/ghost-protocol.md). Single threaded: the ghost's timer and
// the join driver's frame callback run on the game's main thread.
struct EnterInfo {
    uint16_t rev;        // echo of the request's rev
    uint8_t status;      // 0 queued, 1 starting, 2 ready, 3 refused
    uint8_t reason;      // 0 none, 1 bad key or fingerprint, 2 too big, 3 disabled, 4 no free slot, 5 full, 6 key not allowed, 7 fingerprint mismatch
    uint16_t port;
    uint8_t ip[4];
    char game[33];       // NUL terminated
    uint8_t token[16];
    uint16_t seconds;
};
// True when the hub knows this client as a live member of a room: hub mode on, socket open, server address known, the room named.
bool GhostHubReady();
// Sends ENTER (158 bytes) from the ghost socket (same sender id and address as the room messages). key: "map" or "map/area"; tag 0 = alone; fp: 48 bytes.
bool GhostSendEnter(const char* key, uint32_t tag, const uint8_t* fp, uint16_t rev);
// The newest ENTER_INFO whose rev is `rev` (false before the first answer).
bool GhostEnterInfo(uint16_t rev, EnterInfo& out);

}  // namespace online
