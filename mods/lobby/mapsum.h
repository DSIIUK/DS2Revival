// The fingerprint of a map as this PC would play it: which creatures, objects and pieces of ground it has. Two PCs that get different numbers for the
// same map play in different worlds (docs/multiplayer/mod-compatibility.md, "Maps"). Pure file reading, no game code: mods/lobby/test/mapsum_test.cpp.
#pragma once
#include <windows.h>
#include <string>
#include <vector>

namespace mapsum {

struct Sums {
    bool found = false;       // some archive holds the map
    WORD world = 0;           // which creatures, objects and triggers stand where, the layout of the ground, the walking areas
    WORD terrain = 0;         // the pieces of ground the map is built from (.sno), which come from other archives
    int files = 0, pieces = 0, missing = 0;   // for the log: map files, pieces of ground the map names, those that no archive has
};

// `archives`: the open archives (.ds2res, .ds2map), the one the game searches first at the front.
std::vector<std::string> Names(const std::vector<std::wstring>& archives);   // the folder names of all maps in them, lower case

// One archive, for the list of files a host sends (filelist.h).
struct About {
    DWORD sum = 0;            // over its size and checksums; the checksum of the index covers every file's name, size and checksum
    DWORD date = 0;           // when it was built: 20180327
    char kind = 'x';          // 'm' it holds a map, 'd' other files below world/, 'x' neither
};
bool Describe(const std::wstring& path, About* about);

Sums Compute(const std::vector<std::wstring>& archives, const std::string& map);   // the map's folder name, any case

}  // namespace mapsum
