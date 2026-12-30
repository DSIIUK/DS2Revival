// Parties of more than six members: what the parts of mods/party share.
#pragma once
#include <windows.h>
#include <string>
#include <vector>

namespace party {

constexpr int kStock = 6;       // the original game
constexpr int kLargest = 12;    // the highest number the setting takes (docs/handoff/large-parties.md says why)

extern int g_size;              // [Fixes] PartySize
extern bool g_keeping;

int Everyone(void** gos, int room);   // the screen party's members (Go*), in the game's order, however many there are
DWORD GoidOf(void* go);
bool IsMember(void* go);
std::string PortraitOf(void* go);       // its portrait's texture
void Tell(const std::string& what);     // panel.cpp: a message box in the next frame (a line of text in multiplayer)

extern unsigned g_games;                // panel.cpp: counts up when windows of the interface may be other ones than before
void* GoOf(DWORD goid);                 // panel.cpp: the object, or null
const std::vector<DWORD>& WithoutPlace();   // panel.cpp: the members that have no place in the panel
DWORD FindCode(const char* pattern);    // the one place in the exe's code (all sections), or 0
bool InstallLists(bool bw, DWORD append);   // lists.cpp
int MembersOf(void* team);              // how many members the party of this object has (any player's)
bool InstallLift();                     // lift.cpp
bool InstallFormation();                // formation.cpp
bool InstallRemote();                   // remote.cpp
bool InstallOverhead();                // overhead.cpp
bool InstallLobby();                   // lobby.cpp: [Fixes] LobbyPartySize
void SetLobby(int n);

struct PanelSites { DWORD update, copyCall, copy, status; };
bool InstallPanel(const PanelSites& s);

}  // namespace party
