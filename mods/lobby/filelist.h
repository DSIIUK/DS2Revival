// Which archives differ between the host and a joining player, so that the message can name them (docs/multiplayer/mod-compatibility.md, "Which files differ").
#pragma once
#include <windows.h>
#include <string>
#include <vector>

namespace filelist {

struct File {
    std::string name;      // without folder and ending
    DWORD sum = 0;         // of the archive's index, which has a checksum of every file in it
    DWORD date = 0;        // when it was built, 20180327
    char kind = 'x';       // 'm' holds a map, 'd' other data of the world, 'x' only looks, sounds and the like
};

// The pure part (mods/lobby/test/filelist_test.cpp).
std::vector<std::string> Pack(std::vector<File> files);              // the first part is the head: how many parts follow; no part is longer than kPart
int Parts(const std::string& head);                                  // how many follow, 0 = not ours
std::vector<File> Unpack(const std::vector<std::string>& parts);     // without the head
std::vector<std::string> Compare(const std::vector<File>& host, const std::vector<File>& mine, int* harmless);   // one line per archive that matters
std::string Text(const std::vector<std::string>& lines, int harmless, size_t room);     // room: lines of the message box that are free for the files
constexpr size_t kPart = 220;

// In the game.
void Install();                // the host puts its list into the staging room, the joiner reads it there
std::string Differences(size_t room);   // for a message box, which holds 13 lines of about 60 characters: starts with an empty line; empty = no list from the host (another version, a LAN game), or nothing differs

}  // namespace filelist
