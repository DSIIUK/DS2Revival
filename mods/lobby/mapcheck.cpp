// Joiner and host with different versions of a map (docs/multiplayer/mod-compatibility.md, "Maps").
//
// The game compares two players' data when one joins, but not the maps: world/maps is not among the folders it sums up. With another version of a mod's
// map, or a leftover archive of an older one, the join works and each PC then builds its own world: creatures and bosses the host fights are missing on the
// joiner's screen (the host only sends "this one is there"; the rest comes from the joiner's own map file), and the ground differs. Without the map
// at all the joiner's game crashes.
//
// The version information a host sends (NetPipeSession::Info, 0x43 bytes) ends in m_WorldState (+0x3b), which the host keeps up to date, and m_Magic
// (+0x3f), the counter of the sessions this PC has seen. The only reader of m_Magic compares two answers of the same host for equality (0x8d0564, together
// with the session's own GUID), so any value does that stays the same for one session. The host puts the stamp there: what the map is called and its fingerprint
// (mapsum.h), in 32 bits. The joiner computes the same from its own archives. Nothing else on the wire changes, and players without this notice nothing.
// Steam v2.3 addresses only.
#include "mapcheck.h"
#include "filelist.h"
#include "mapsum.h"
#include "../common/patch.h"
#include <algorithm>
#include <cstring>
#include <map>
#include <vector>

namespace mapcheck {
namespace {

// The stamp: 4 bits tag, 8 bits the map's name, 10 bits what stands where, 10 bits the ground. The original's counter starts at 1 and never gets near the tag.
constexpr DWORD kTag = 0xD;                      // the first way of computing the fingerprint; another tag is not ours to judge
DWORD Ten(WORD v) { return (v ^ (v >> 10)) & 0x3ff; }
DWORD NameKey(const std::string& map) {          // `map` in lower case
    DWORD h = 0x811c9dc5;
    for (char c : map) h = (h ^ static_cast<BYTE>(c)) * 0x01000193;
    return (h ^ (h >> 8) ^ (h >> 16) ^ (h >> 24)) & 0xff;
}
DWORD Pack(const std::string& map, const mapsum::Sums& s) { return kTag << 28 | NameKey(map) << 20 | Ten(s.world) << 10 | Ten(s.terrain); }

constexpr DWORD kTankMgr = 0xbcb24c;             // TankMgr*: +0 the MasterFileMgr, +8 all archives (std::list<TankEntry>: its ring's head at +0xc), +0x14 the current MapInfo*,
                                                 // set (0x82012b) as soon as the host picks a map in the staging area
constexpr DWORD kTankList = 0xc, kTankOfNode = 0x18;   // as the mount function walks it (0x81fcf0)
constexpr DWORD kEntryOfHandle = 0x618cb9;       // MasterFileMgr+0xc: handle -> {file manager, owned, priority, prefix}
constexpr DWORD kTankFileMgrVtable = 0xab0fb8;
constexpr DWORD kTankHandle = 0x340, kTankName = 0x384, kTankPriority = 0x3c8 + 0x34;   // TankFileMgr: the open file (-1 = none), its path, its header

template <class T>
T At(const void* p, DWORD offset) { return *reinterpret_cast<const T*>(static_cast<const BYTE*>(p) + offset); }

struct Open {
    DWORD order;           // lower = searched first
    std::wstring path;
};

void AddTank(const void* mgr, DWORD order, std::vector<Open>* out) {
    if (!mgr || At<DWORD>(mgr, 0) != kTankFileMgrVtable || At<int>(mgr, kTankHandle) == -1) return;
    const char* name = At<const char*>(mgr, kTankName);
    if (!name || !*name) return;
    wchar_t wide[1024];
    if (!MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, name, -1, wide, 1024) && !MultiByteToWideChar(CP_ACP, 0, name, -1, wide, 1024)) return;
    for (const Open& o : *out)
        if (!_wcsicmp(o.path.c_str(), wide)) return;
    out->push_back({order, wide});
}

}  // namespace

// The master lists what is mounted, mods included (their place is DS2ModLoader's choice); a map archive (.ds2map)
// may be missing there, so the TankMgr's own list is added, at the place the game would give each.
std::vector<std::wstring> Archives() {
    std::vector<Open> open;
    const void* mgr = *reinterpret_cast<void**>(kTankMgr);
    const void* master = mgr ? At<void*>(mgr, 0) : nullptr;
    if (!master) return {};
    using EntryOf_t = void*(__fastcall*)(const void*, void*, DWORD);
    const DWORD* const end = At<DWORD*>(master, 0x60);
    for (const DWORD* h = At<DWORD*>(master, 0x5c); h && h < end; ++h)
        if (const void* e = reinterpret_cast<EntryOf_t>(kEntryOfHandle)(static_cast<const BYTE*>(master) + 0xc, nullptr, *h))
            AddTank(At<void*>(e, 0), At<DWORD>(e, 8), &open);
    const void* const head = At<void*>(mgr, kTankList);   // a ring of {next, previous, TankEntry}
    int guard = 0;
    for (const void* n = head ? At<void*>(head, 0) : nullptr; n && n != head && ++guard < 4096; n = At<void*>(n, 0)) {
        const void* tank = At<void*>(n, kTankOfNode);
        if (tank) AddTank(tank, 0x3fffffff - At<DWORD>(tank, kTankPriority), &open);   // as at 0x81febb
    }
    std::stable_sort(open.begin(), open.end(), [](const Open& a, const Open& b) { return a.order < b.order; });
    std::vector<std::wstring> out;
    for (const Open& o : open) out.push_back(o.path);
    return out;
}

namespace {

// Differences the player has been told about, and when: the next try goes through, but not the second call for the same start of the host.
std::map<ULONGLONG, DWORD> g_told;
constexpr DWORD kSameStart = 3000;

}  // namespace

DWORD Stamp() {
    const void* mgr = *reinterpret_cast<void**>(kTankMgr);
    const void* map = mgr ? At<void*>(mgr, 0x14) : nullptr;
    const char* p = map ? At<const char*>(map, 8) : nullptr;
    std::string name = p ? p : "";
    for (char& c : name)
        if (c >= 'A' && c <= 'Z') c += 'a' - 'A';
    if (name.empty()) {
        ds2::log().Write("map check: no map chosen yet - joiners cannot compare theirs");
        return 0;
    }
    const DWORD t0 = GetTickCount();
    const std::vector<std::wstring> archives = Archives();
    const mapsum::Sums s = mapsum::Compute(archives, name);
    const DWORD stamp = s.found ? Pack(name, s) : 0;
    ds2::log().Write("map check: hosting '%s': stamp %08X, world %04X, ground %04X (%d files, %d pieces of ground, %d of them missing; %u archives, %lu ms)",
                     name.c_str(), stamp, s.world, s.terrain, s.files, s.pieces, s.missing, static_cast<unsigned>(archives.size()), GetTickCount() - t0);
    return stamp;
}

bool Refuse(const BYTE* info, std::string* text) {
    DWORD host;
    std::memcpy(&host, info + kMagic, sizeof(host));
    if (host >> 28 != kTag) {
        ds2::log().Write("map check: the host sends no fingerprint of its map (%08X) - not compared", host);
        return false;
    }
    const DWORD t0 = GetTickCount();
    const std::vector<std::wstring> archives = Archives();
    DWORD mine = 0;                              // the stamp of our map of that name; two maps can share the 8 bits of a name, then any that fits will do
    std::string name;
    for (const std::string& map : mapsum::Names(archives)) {
        if (NameKey(map) != (host >> 20 & 0xff)) continue;
        mine = Pack(map, mapsum::Compute(archives, map));
        name = map;
        if (mine == host) break;
    }
    ds2::log().Write("map check: the host's map has the stamp %08X, ours %08X ('%s'; %lu ms)", host, mine, mine ? name.c_str() : "not installed here",
                     GetTickCount() - t0);
    if (mine == host) return false;
    const ULONGLONG key = static_cast<ULONGLONG>(host) << 32 | mine;
    const auto told = g_told.find(key);
    if (told != g_told.end()) {
        if (t0 - told->second < kSameStart) return true;
        if (mine) {
            ds2::log().Write("map check: the player was told and tries again - joining");
            return false;
        }
    }
    g_told[key] = t0;
    if (!mine) {
        *text = "You cannot join this game: you do not have the map the host plays.\n\n"
                "Install the same mod or map as the host, in the same version, then try again.";
        *text += filelist::Differences(4) + "\n\nOK takes you back to the game list.";
        return true;
    }
    const DWORD differs = mine ^ host;
    *text = "The host has another version of this map than you.\n\n";
    *text += differs >> 10 ? "Monsters, bosses or objects can be missing on your screen, or stand somewhere else." : "The ground is not the same.";
    if (differs & 0x3ff) *text += " Where the ground differs, you can get stuck or see nothing.";
    const std::string files = filelist::Differences(4);
    *text += files.empty() ? "\n\nBoth of you need the same version of the mod or map, without leftover files of an older one." : files;
    *text += "\n\nOK takes you back to the game list. To play anyway, join again.";
    return true;
}

}  // namespace mapcheck
