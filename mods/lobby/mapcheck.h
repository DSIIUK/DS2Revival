// The map at joining (mapcheck.cpp): the host stamps its map's fingerprint into the version information, the joiner compares.
#pragma once
#include <windows.h>
#include <string>
#include <vector>

namespace mapcheck {

constexpr int kMagic = 0x3f;   // NetPipeSession::Info::m_Magic: the host's session counter in the original, our stamp when the host has this plugin

// The open archives in the game's own order, the one it searches first at the front.
std::vector<std::wstring> Archives();

// The stamp for the map the host has chosen; 0 = none (no map chosen, or it is in no archive).
DWORD Stamp();

// True = do not join. `text` is what to tell the player; it stays empty when the box is already up (the game calls ConnectTo from two places for one
// start of the host). A host without the stamp (the original game, an older DS2 Revival) is never refused, and a player who tries again after
// reading the text gets in, unless the map is not there at all: that would crash.
bool Refuse(const BYTE* info, std::string* text);

}  // namespace mapcheck
