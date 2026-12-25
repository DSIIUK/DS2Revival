#pragma once
#include "../common/patch.h"
#include <string>
#include <vector>

namespace tank {
// --- the tank reader (a minimal tools/tank.py: find one file by path and unpack it) ------------------------------------------
struct Chunk {
    DWORD usize, csize, extra, off;
};
struct TankEntry {
    DWORD size = 0, offset = 0;
    WORD format = 0;
    std::vector<Chunk> chunks;
};

struct Tank {
    std::wstring path;
    DWORD dataOffset = 0;
    std::string index;   // dir set .. end of the index
    DWORD fileset = 0;   // relative to index
    DWORD nfiles = 0;
};

std::string Lower(std::string s);
bool ReadAll(const std::wstring& path, std::string& out);
DWORD U32(const std::string& s, size_t at, bool& bad);
WORD U16(const std::string& s, size_t at, bool& bad);
bool OpenTank(const std::wstring& path, Tank& t);
bool FindInTank(const Tank& t, const std::string& want, TankEntry& out);
bool ReadEntry(const Tank& t, const TankEntry& e, std::string& out);
}  // namespace tank
