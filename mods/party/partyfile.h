// Party files (<hero>.ds2party) with more than six members, in a form that the original game reads too.
//
// A party file is a small archive ("DSg2Tank", tools/tank.py). The game keeps member_0 to member_5 in it, the list party_info.ds2, and for everyone
// waiting at the Inn a file disbanded_<n>.ds2 and a row in disbanded_member_info.ds2. Anything else it does not know it leaves out at its next save, so
// a member_6 would be gone after one save in the original game (or with this plugin deleted).
//
// So a party of more than six is never left on the disk that way. ToOriginal turns the members from the seventh on into guests at the Inn, which is
// ordinary data for every version of the game, and adds one small file of our own (kMarker) that says who they are. FromOriginal turns them back when
// the game with the plugin opens the file. If the original game saves in between, our file is left out and the members simply stay guests at the Inn.
// Member file and Inn file hold the same data; the Inn file has two numbers more after the template name (static id and object number at that time).
//
// No game code or address here: mods/party/test/partyfile_test.cpp runs it on real save files.
#pragma once
#include <windows.h>
#include <string>
#include <vector>

namespace partyfile {

constexpr char kMarker[] = "revival_party.ds2";
constexpr int kStock = 6;       // members the original game keeps
constexpr int kMost = 32;       // members this code accepts (the game itself puts no number on it)

struct Chunk { DWORD size, packed, extra, offset; };
struct Entry {
    std::string name, data;     // the content, unpacked
    std::string stored;         // as it was stored, when it was packed and has not changed
    std::vector<Chunk> chunks;  // ... and its blocks
    DWORD chunkSize = 0;
    BYTE time[8] = {};
    void Set(std::string d) { data.swap(d); stored.clear(); chunks.clear(); chunkSize = 0; }
};
struct File {
    std::string head;             // the archive's header up to the data
    std::vector<Entry> entries;   // in the order they are stored
    Entry* Find(const std::string& name);
    void Remove(const std::string& name);
};

bool Read(const std::string& bytes, File& out);   // false: not an archive we understand to the last byte (then leave the file alone)
std::string Write(const File& f);
bool HasMarker(const std::string& bytes);         // quick look at the archive's index
int Members(const File& f);                       // member files without a gap, from member_0

// What the Inn's list says about a template: its portrait and whether it is a pet. false: unknown template.
using Describe = bool (*)(const std::string& tpl, std::string& portrait, bool& pet);

enum Result { kNothingToDo, kDone, kRefused };
Result ToOriginal(File& f, int keep, Describe describe, std::string* why);   // keep: how many stay members (at most kStock)
Result FromOriginal(File& f, std::string* why);
int Guests(const File& f);                        // rows of the Inn's list (our own included), -1 = unreadable

}  // namespace partyfile
