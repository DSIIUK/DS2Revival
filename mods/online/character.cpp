// See character.h.
#define _CRT_SECURE_NO_WARNINGS
#include "character.h"
#include "engine.h"
#include "storage.h"
#include "story.h"
#include <cstdio>
#include <cstring>
#include <algorithm>
#include <vector>

namespace character {
namespace {

bool g_private;
std::string g_folder = "OnlineWorld\\0";
const std::string kLobby = "OnlineWorld\\lobby";       // storage.cpp has it, too
constexpr const char* kTown = "a1_01_06_jngtown";    // the start group of the first town, Eirulan
constexpr const char* kFirst = "a1_01_06_house";     // its Prisoner Ward, where the main quest begins: the map's mp_default, the game's own choice for new heroes online
constexpr int kKeep = 5;                             // older versions per character on this PC (the service keeps its own)

// ---- hooks ------------------------------------------------------------------------------------------------------------------------
// 0x4186e0: every path of a party file starts here: "<save folder>\" + "Gamespy\", "MultiPlayer\" or "SinglePlayer\".
// Broken World has one number of switches in the place of the last two questions (0 or 1 SinglePlayer, 2 MultiPlayer, 4 Gamespy, 8 another folder of the player's, 16 the presaves).
using SaveRoot_t = void*(__thiscall*)(void* gameSave, void* out, bool withProfile, bool multi, bool gamespy);
using SaveRootBw_t = void*(__thiscall*)(void* gameSave, void* out, bool withProfile, DWORD what);
void* g_saveRoot;
void* OurSaveRoot(void* r, void* out) {
    const bool lobby = !g_private && storage::Mmo();                       // on the way in: only the folder of the GameSpy Vault is another one
    if (!g_private && !lobby) return r;
    std::string s = *static_cast<const char* const*>(out);
    for (const char* f : {"\\Gamespy\\", "\\SinglePlayer\\", "\\MultiPlayer\\"}) {
        const size_t at = s.rfind(f);
        if (at == std::string::npos) continue;
        if (lobby && std::strcmp(f, "\\Gamespy\\")) break;
        eng::Str n((s.substr(0, at + 1) + (lobby ? kLobby : g_folder) + s.substr(at + std::strlen(f) - 1)).c_str());
        std::swap(*static_cast<void**>(out), *reinterpret_cast<void**>(n.b));
        break;
    }
    return r;
}

void* __fastcall SaveRootHook(void* self, void*, void* out, bool withProfile, bool multi, bool gamespy) {
    return OurSaveRoot(reinterpret_cast<SaveRoot_t>(g_saveRoot)(self, out, withProfile, multi, gamespy), out);
}
void* __fastcall SaveRootHookBw(void* self, void*, void* out, bool withProfile, DWORD what) {
    void* r = reinterpret_cast<SaveRootBw_t>(g_saveRoot)(self, out, withProfile, what);
    return what & ~7u ? r : OurSaveRoot(r, out);
}

// 0x41f868: reads an opened party. After the party itself (0x41ee0e) it wants the explored map (<name>.ds2radar), which a party that comes from the service does not have:
// here that is an unexplored map, not a failure. The game writes the file with its next save.
using ReadPartyText_t = bool(__thiscall*)(void*, const char* data, int size, bool shownOnly);
ReadPartyText_t g_readPartyText;
using ReadOpened_t = bool(__thiscall*)(void*, bool shownOnly);
ReadOpened_t g_readOpened;
bool g_partyRead;
bool __fastcall ReadPartyTextHook(void* self, void*, const char* data, int size, bool shownOnly) { return g_partyRead = g_readPartyText(self, data, size, shownOnly); }
bool __fastcall ReadOpenedHook(void* self, void*, bool shownOnly) {
    g_partyRead = false;
    const bool ok = g_readOpened(self, shownOnly);
    if (ok || !g_private || !g_partyRead) return ok;
    ds2::log().Write("mmo: no explored map with this character yet");
    return true;
}

// ---- a party of a game with other mods ---------------------------------------------------------------------------------------------
// 0x4139d0: is a party with this content id one of this game? The id changes with every mod that has templates of its own, and the game leaves such a party out of the list: a
// player who changes their mods would not see their own characters any more. In the MMO the names in the party decide instead (FromAMod in mmo.cpp, before it is loaded).
using ContentCheck_t = bool(WINAPI*)(DWORD id);
ContentCheck_t g_contentCheck;
bool WINAPI ContentCheckHook(DWORD id) {
    if (g_contentCheck(id)) return true;
    if (!g_private && !storage::Mmo()) return false;
    static DWORD told;
    if (told != id) ds2::log().Write("mmo: a party of a game with other content (%08lX) is shown, too", id);
    told = id;
    return true;
}

// 0x7f8685: makes a hero from the saved state, here for the figure in the list. An item is read by the parts of its template, so a template that is not there leaves the rest of the
// file out of step, and the engine then copies from a wild address (0x408184). Its names are read first, by the layout in docs/formats/party.md and partyfile.py.
struct State {
    const BYTE* p;
    int n;
    bool bad = false;
    std::vector<std::string> items;
    const BYTE* Take(DWORD k) { if (bad || k > static_cast<DWORD>(n)) { bad = true; return nullptr; } const BYTE* r = p; p += k; n -= static_cast<int>(k); return r; }
    BYTE U8() { const BYTE* b = Take(1); return b ? *b : 0; }
    DWORD U32() { const BYTE* b = Take(4); DWORD v = 0; if (b) std::memcpy(&v, b, 4); return v; }
    DWORD Count(DWORD most) { const DWORD v = U32(); if (v > most) bad = true; return bad ? 0 : v; }
    std::string S() { const DWORD k = Count(4096); const BYTE* b = Take(k); return b ? std::string(reinterpret_cast<const char*>(b), strnlen(reinterpret_cast<const char*>(b), k)) : std::string(); }
    void Inventory(bool top, int depth) {
        if (depth > 3) { bad = true; return; }
        const bool grid = U8() != 0;
        Take(grid ? 8 + 9 : 9);                              // its size; only a pack, pages, the page shown
        S(); S();                                            // the head, the place in use
        if (top) S();                                        // the skin's tone
        U32();                                               // gold
        for (DWORD k = Count(5000); k && !bad; --k) {
            if (!U8()) continue;                             // not kept
            items.push_back(S());
            S();                                             // variation
            Take(24);                                        // goid, location, slot, worth, level, potion
            if (U8()) {
                for (int m = 0; m < 4; ++m) S();
                for (DWORD r = Count(64); r && !bad; --r) items.push_back(S());
            }
            S();                                             // a name of its own
            if (U8()) Inventory(false, depth + 1);           // a spell book
            U32();
            if (grid) { if (U8()) Take(8); else if (U8()) Take(12); }
        }
        if (!top && U8()) bad = true;                        // a corpse: not seen in any party
    }
    void Member(bool talks) {
        U32();
        if (talks) { const DWORD k = Count(64); U32(); for (DWORD i = 0; i < k && !bad; ++i) S(); }                 // a companion's conversations
        for (DWORD k = Count(1000); k && !bad; --k) { S(); Take(12); }                                              // skills
        Take(12);
        for (DWORD k = Count(16); k && !bad; --k) { S(); S(); }                                                     // quick slots
        S(); U32(); S(); S(); S(); S(); Take(8);                                                                    // class, slot, name, two pictures, life
        Inventory(true, 0);
    }
};
bool TemplateIsHere(const std::string& name) {
    static auto db = eng::Export<void*(__cdecl*)()>("?FUBI_GetClassSingleton@ContentDb@@CAPAV1@XZ");
    static auto exists = eng::Export<bool(__thiscall*)(const void*, const char*)>("?DoesTemplateExist@ContentDb@@QBE_NPBD@Z");
    void* content = db && exists ? db() : nullptr;
    return !content || name.empty() || exists(content, name.c_str());
}
using MakeHero_t = DWORD(__thiscall*)(void*, void* request, const char* tmpl, void* zero, const BYTE* state, int size);
MakeHero_t g_makeHero;
DWORD __fastcall MakeHeroHook(void* self, void*, void* request, const char* tmpl, void* zero, const BYTE* state, int size) {
    if (storage::Mmo() && state && size > 0) {
        State s{state, size};
        s.Member(false);
        if (s.bad) { s = State{state, size}; s.Member(true); }
        if (s.bad) ds2::log().Write("mmo: the state of %s (%d bytes) could not be read ahead", tmpl ? tmpl : "?", size);
        else for (const std::string& t : s.items) if (!TemplateIsHere(t)) {
            ds2::log().Write("mmo: no figure in the list for a party with %s: this game does not have it", t.c_str());
            return eng::Slot<const DWORD>(0xbe3144);                                                       // what the engine itself answers when there is nothing to make
        }
    }
    return g_makeHero(self, request, tmpl, zero, state, size);
}

// 0x402b01: GameMovie plays the films of a list in movies.gas. A party without a world of its own makes the game begin a campaign, which starts with the campaign's film.
using PlayFilms_t = void(__thiscall*)(void*, const char* list, float);
PlayFilms_t g_playFilms;
void __fastcall PlayFilmsHook(void* self, void*, const char* list, float fade) {
    g_playFilms(self, g_private && list && !std::strcmp(list, "movies:loaded_intro") ? "movies:none" : list, fade);     // without a film the game goes straight on
}

// 0x40fdf6: Config::Set of a string. The names of the active and last saved party belong to the player's own single player games.
using SetConfig_t = bool(__thiscall*)(void*, const char* key, const void* value, int);
SetConfig_t g_setConfig;
bool __fastcall SetConfigHook(void* self, void*, const char* key, const void* value, int a) {
    if (g_private && key && (!std::strcmp(key, "sp_active_party") || !std::strcmp(key, "sp_last_saved_party"))) return true;
    return g_setConfig(self, key, value, a);
}

// 0x7a42be: WorldMap::SAssignStartingPositions. The engine has a start position of its own per player (Player::SetStartingPosition, what the developers' setting
// "teleport" uses); it is set right before, so the hero is created where it belongs and nothing has to be teleported.
struct SiegePos { float x, y, z, pad; uint32_t node[2]; uint32_t cache[4]; };
struct Camera { SiegePos eye, at; float quat[4]; };
static_assert(sizeof(SiegePos) == 0x28 && sizeof(Camera) == 0x60, "engine layout");
using Assign_t = int(__thiscall*)(void*);
Assign_t g_assign;
Place g_start;
bool g_set, g_newHero;
void* LocalPlayer() { void* s = eng::Slot<void*>(0xbcb290); return s ? eng::At<void*(__thiscall*)(void*)>(0x820f72)(s) : nullptr; }
void* g_map;
unsigned g_profileId;
// A start group has a place for each of up to 18 players (WorldMap + 0x14: groups of 0x4c bytes, name + 0x14, places + 4 .. + 8; a place has 0x90 bytes: id, SiegePos + 8, camera + 0x30):
// everybody gets one of them, so that newcomers do not stand inside each other.
void OwnSpot(const char* group, SiegePos& pos, Camera& cam) {
    const BYTE* map = static_cast<const BYTE*>(g_map);
    for (const BYTE *g = *reinterpret_cast<const BYTE* const*>(map + 0x14), *end = *reinterpret_cast<const BYTE* const*>(map + 0x18); g && g < end; g += 0x4c) {
        const char* name = *reinterpret_cast<const char* const*>(g + 0x14);
        if (!name || std::strcmp(name, group)) continue;
        const BYTE *first = *reinterpret_cast<const BYTE* const*>(g + 4), *last = *reinterpret_cast<const BYTE* const*>(g + 8);
        const size_t n = first && last > first ? (last - first) / 0x90 : 0;
        if (n < 2) return;
        const BYTE* spot = first + g_profileId % n * 0x90;
        std::memcpy(&pos, spot + 8, sizeof(pos));
        std::memcpy(&cam, spot + 0x30, sizeof(cam));
        return;
    }
}
void SetStart() {
    BYTE* player = static_cast<BYTE*>(LocalPlayer());
    if (!player) return;
    if (!g_private) {                                // an ordinary game after ours: the engine's own places again
        if (g_set) player[eng::Bw() ? 0x142 : 0x141] = 0;
        g_set = false;
        return;
    }
    static auto first = eng::Export<bool(__thiscall*)(void*, const char*, SiegePos*, Camera*)>("?GetFirstStartingPosition@WorldMap@@QAE_NPBDAAUSiegePos@@AAUCameraPosition@@@Z");
    static auto regionOf = eng::Export<const void*(__thiscall*)(void*, const void*)>("?GetRegionNameForNode@WorldMap@@QBEABV?$gpbstring@D@@ABVdatabase_guid@siege@@@Z");
    SiegePos pos{};
    Camera cam{};
    cam.quat[3] = 1;
    const auto firstFn = first ? first : eng::At<decltype(first)>(0x7a1ee9);
    if (!firstFn(g_map, g_newHero ? kFirst : kTown, &pos, &cam)) return;  // the map is not there yet: this is called several times
    OwnSpot(g_newHero ? kFirst : kTown, pos, cam);
    bool saved = false;
    if (g_start.known) {
        SiegePos p{};
        p.x = g_start.x; p.y = g_start.y; p.z = g_start.z; p.node[0] = g_start.node[0]; p.node[1] = g_start.node[1];
        const auto regionFn = regionOf ? regionOf : eng::At<decltype(regionOf)>(0x7a23e5);
        const char* const* region = static_cast<const char* const*>(regionFn(g_map, p.node));
        if (region && *region && **region && std::strcmp(*region, "INVALID")) {             // a hero on a node that the map does not have: the world never comes up
            const float dx = cam.eye.x - cam.at.x, dy = cam.eye.y - cam.at.y, dz = cam.eye.z - cam.at.z;
            const bool near_ = cam.eye.node[0] == cam.at.node[0];
            pos = cam.eye = cam.at = p;
            if (near_) { cam.eye.x += dx; cam.eye.y += dy; cam.eye.z += dz; }
            else { cam.eye.y += 10; cam.eye.z += 8; }
            saved = true;
        } else ds2::log().Write("mmo: the saved place (node %08X) is not on this map - the town instead", g_start.node[0]);
    }
    eng::At<void(__thiscall*)(void*, const SiegePos*, const Camera*)>(0x825ecb)(player, &pos, &cam);
    g_set = true;
    ds2::log().Write("mmo: start position: %s, node %08X (%.1f %.1f %.1f)", saved ? "where the character was left" : g_newHero ? "where new heroes begin" : "the first town", pos.node[0], pos.x, pos.y, pos.z);
}
int __fastcall AssignHook(void* self) {
    if (g_private || g_set) { g_map = self; eng::Guarded(SetStart, "start position"); }
    if (g_private) story::Enter();
    return g_assign(self);
}

// ---- files ------------------------------------------------------------------------------------------------------------------------
std::string SaveFolder() {
    static std::string folder;
    if (folder.empty()) {
        eng::Str s("");
        void* const saves = eng::Slot<void*>(0xbcb224);
        if (eng::Bw()) reinterpret_cast<SaveRootBw_t>(g_saveRoot)(saves, s.b, false, 0);
        else reinterpret_cast<SaveRoot_t>(g_saveRoot)(saves, s.b, false, false, false);
        folder = *reinterpret_cast<const char* const*>(s.b);
        const size_t at = folder.rfind("\\SinglePlayer\\");
        folder = at == std::string::npos ? "" : folder.substr(0, at + 1);
    }
    return folder;
}
std::string PathIn(const std::string& mode, const std::string& name) { const std::string n = eng::Ansi(name); return SaveFolder() + mode + "\\" + n + "\\" + n + ".ds2party"; }
std::string Beside(const std::string& name, const char* file) { return SaveFolder() + g_folder + "\\" + eng::Ansi(name) + "\\" + file; }
bool SafeName(const std::string& n) { return !n.empty() && n.size() < 64 && n.find_first_of("\\/:*?\"<>|") == std::string::npos && n != "." && n != ".."; }

File ReadParty(const std::string& path) {
    File f;
    for (int attempt = 0; attempt < 10; ++attempt) {        // the game may still have it open
        HANDLE h = CreateFileA(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
        if (h == INVALID_HANDLE_VALUE) {
            if (GetLastError() != ERROR_SHARING_VIOLATION) return f;
            Sleep(20);
            continue;
        }
        const DWORD n = GetFileSize(h, nullptr);
        DWORD got = 0;
        if (n && n != INVALID_FILE_SIZE && n <= world::kMaxParty) {
            f.data.resize(n);
            f.ok = ReadFile(h, f.data.data(), n, &got, nullptr) && got == n;
        }
        CloseHandle(h);
        if (f.ok) f.hash = world::Sha256(f.data.data(), f.data.size());
        return f;
    }
    return f;
}
bool WriteWhole(const std::string& path, const void* data, size_t n) {
    const std::string temp = path + ".new";
    for (size_t at = SaveFolder().size(); (at = path.find('\\', at)) != std::string::npos; ++at) CreateDirectoryA(path.substr(0, at).c_str(), nullptr);
    HANDLE h = CreateFileA(temp.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) { ds2::log().Write("FAIL mmo: %s cannot be written, error %lu", temp.c_str(), GetLastError()); return false; }
    DWORD put = 0;
    const bool ok = WriteFile(h, data, static_cast<DWORD>(n), &put, nullptr) && put == n && FlushFileBuffers(h);
    CloseHandle(h);
    DieAt("temp");
    if (ok && MoveFileExA(temp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) return true;
    ds2::log().Write("FAIL mmo: %s cannot be replaced, error %lu", path.c_str(), GetLastError());
    DeleteFileA(temp.c_str());
    return false;
}
// before.1 (the newest) to before.5; refused.1 to refused.5
void Rotate(const std::string& name, const char* kind) {
    for (int i = kKeep - 1; i >= 1; --i)
        MoveFileExA(Beside(name, (kind + std::to_string(i)).c_str()).c_str(), Beside(name, (kind + std::to_string(i + 1)).c_str()).c_str(), MOVEFILE_REPLACE_EXISTING);
}
bool KeepOld(const std::string& name, const world::Bytes& data, const char* kind = "before.") {
    Rotate(name, kind);
    return WriteWhole(Beside(name, (kind + std::string("1")).c_str()), data.data(), data.size());
}
// The file that is about to be replaced. False: it is there and could not be kept, so it must not be replaced.
bool KeepCurrent(const std::string& name, const world::Hash* unless = nullptr) {
    const std::string path = PathIn(g_folder, name);
    if (GetFileAttributesA(path.c_str()) == INVALID_FILE_ATTRIBUTES) return true;
    const File old = Current(name);
    if (old.ok) return (unless && old.hash == *unless) || KeepOld(name, old.data);
    Rotate(name, "before.");                              // not readable as a party, but nobody knows what is in it
    return MoveFileExA(path.c_str(), Beside(name, "before.1").c_str(), MOVEFILE_REPLACE_EXISTING) != 0;
}
bool WriteNote(const std::string& name, uint32_t profile, const world::Hash& from, const world::Hash& sent = world::Hash()) {
    const std::string t = "profile=" + std::to_string(profile) + "\ngrew_from=" + from.Hex() + "\nsent=" + sent.Hex() + "\n";
    return WriteWhole(Beside(name, "world.txt"), t.data(), t.size());
}

}  // namespace

void DieAt(const char* point) {
    static const std::string file = [] {
        char test[8] = {}, die[MAX_PATH] = {};
        GetEnvironmentVariableA("DS2ONLINE_TEST", test, sizeof(test));
        GetEnvironmentVariableA("DS2ONLINE_DIE", die, sizeof(die));
        return std::string(test[0] == '1' ? die : "");
    }();
    if (file.empty()) return;
    char at[32] = {};
    if (FILE* f = fopen(file.c_str(), "rb")) { fread(at, 1, sizeof(at) - 1, f); fclose(f); }
    if (std::strcmp(at, point)) return;
    ds2::log().Write("mmo: test: the game ends here (%s)", point);
    TerminateProcess(GetCurrentProcess(), 99);
}

bool Install() {
    const BYTE root[] = {0x55, 0x8B, 0xEC, 0x51, 0x8B, 0x0D, 0x14, 0xB2, 0xBC, 0x00}, config[] = {0x55, 0x8B, 0xEC, 0x53, 0x56},
               text[] = {0x55, 0x8B, 0xEC, 0x83, 0xEC, 0x78}, opened[] = {0x55, 0x8B, 0xEC, 0x83, 0xEC, 0x0C}, films[] = {0x55, 0x8B, 0xEC, 0x83, 0xEC, 0x24}, assign[] = {0x55, 0x8B, 0xEC, 0x81, 0xEC, 0x28, 0x01, 0x00, 0x00},
               check[] = {0x55, 0x8B, 0xEC, 0x8B, 0x0D, 0x4C, 0xB2, 0xBC, 0x00}, make[] = {0x55, 0x8B, 0xEC, 0x83, 0xEC, 0x54};
    g_saveRoot = eng::Hook(0x4186e0, root, sizeof(root), eng::Bw() ? reinterpret_cast<void*>(SaveRootHookBw) : reinterpret_cast<void*>(SaveRootHook), "mmo: save folder");
    g_setConfig = reinterpret_cast<SetConfig_t>(eng::Hook(0x40fdf6, config, sizeof(config), reinterpret_cast<void*>(SetConfigHook), "mmo: the active party of single player stays"));
    g_assign = reinterpret_cast<Assign_t>(eng::Hook(0x7a42be, assign, sizeof(assign), reinterpret_cast<void*>(AssignHook), "mmo: start position"));
    g_readPartyText = reinterpret_cast<ReadPartyText_t>(eng::Hook(0x41ee0e, text, sizeof(text), reinterpret_cast<void*>(ReadPartyTextHook), "mmo: party text"));
    g_readOpened = reinterpret_cast<ReadOpened_t>(eng::Hook(0x41f868, opened, sizeof(opened), reinterpret_cast<void*>(ReadOpenedHook), "mmo: a party without an explored map"));
    g_playFilms = reinterpret_cast<PlayFilms_t>(eng::Hook(0x402b01, films, sizeof(films), reinterpret_cast<void*>(PlayFilmsHook), "mmo: no campaign film on the way in"));
    g_contentCheck = reinterpret_cast<ContentCheck_t>(eng::Hook(0x4139d0, check, sizeof(check), reinterpret_cast<void*>(ContentCheckHook), "mmo: parties of games with other mods"));
    g_makeHero = reinterpret_cast<MakeHero_t>(eng::Hook(0x7f8685, make, sizeof(make), reinterpret_cast<void*>(MakeHeroHook), "mmo: no figure for a party that cannot be read"));
    return g_saveRoot && g_setConfig && g_assign && g_readPartyText && g_readOpened && g_playFilms && g_contentCheck && g_makeHero;
}

bool Has(const std::string& tmpl) { return TemplateIsHere(tmpl); }

void Private(bool on) {
    if (on != g_private) ds2::log().Write("mmo: the game's saves go to %s", on ? g_folder.c_str() : "their usual folders");
    g_private = on;
}
// Two accounts on one PC may have characters of one name, and the lobby goes by the name. Only the folder's own files and those one folder below, one by one.
void Empty(const std::string& dir, int deeper) {
    WIN32_FIND_DATAA f;
    HANDLE h = FindFirstFileA((dir + "\\*").c_str(), &f);
    if (h == INVALID_HANDLE_VALUE) return;
    do {
        if (!std::strcmp(f.cFileName, ".") || !std::strcmp(f.cFileName, "..") || (f.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT)) continue;
        const std::string path = dir + "\\" + f.cFileName;
        if (!(f.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) DeleteFileA(path.c_str());
        else if (deeper) { Empty(path, deeper - 1); RemoveDirectoryA(path.c_str()); }
    } while (FindNextFileA(h, &f));
    FindClose(h);
}
std::string Folder() { return SaveFolder() + "OnlineWorld\\"; }
void EmptyLobby() {
    if (SaveFolder().empty()) return;
    CreateDirectoryA((SaveFolder() + "OnlineWorld").c_str(), nullptr);
    CreateDirectoryA((SaveFolder() + kLobby).c_str(), nullptr);
    Empty(SaveFolder() + kLobby, 1);
}
void Owner(uint32_t profile) { g_profileId = profile; g_folder = "OnlineWorld\\" + std::to_string(profile); }
void StartAt(const Place& p) { g_start = p; g_newHero = false; }

void SafeRespawn() {
    void* map = eng::Slot<void*>(0xbcb1d8);
    eng::Str group("");
    if (!map || !eng::At<bool(__thiscall*)(void*, void*)>(0x7a4654)(map, group.b)) return;                                  // WorldMap::GetDefaultStartingGroup
    const char* now = *reinterpret_cast<const char* const*>(group.b);
    if (std::strcmp(now, "default") && std::strncmp(now, "a0_", 3)) return;
    const int town = eng::At<int(__thiscall*)(void*, const char*)>(0x7a14bf)(map, kTown);                                   // GetStartGroupId, SSetDefaultStartGroup
    ds2::log().Write("mmo: the respawn place was '%s', it is the first town now (%d)", now, town);
    if (town) eng::At<void(__thiscall*)(void*, int, bool)>(0x7a151b)(map, town, true);
}

// UIMultiplayer (slot 0xbcb30c): 0x4dd14d stores the hero of the creation page, 0x4e34e6 gives it to the player when a multiplayer game has begun.
bool Made(NewHero& h) {
    const BYTE* mp = eng::Slot<const BYTE*>(0xbcb30c);
    if (!mp || !mp[0x80]) return false;
    auto text = [mp](int at) { const char* s = *reinterpret_cast<const char* const*>(mp + at); return std::string(s ? s : ""); };
    h.model = text(0x84);
    h.stash = text(0x88);
    h.skin[0] = text(0x8c);
    h.skin[1] = text(0x90);
    h.head = text(0x94);
    h.name = eng::Utf8(mp + 0x9c);
    return SafeName(h.name) && !h.model.empty();
}
bool StartNew(const NewHero& h) {
    void* player = LocalPlayer();
    void* map = eng::Slot<void*>(0xbcb1d8);
    BYTE* save = eng::Slot<BYTE*>(0xbcb224);
    if (!player || !map || !save) return false;
    g_newHero = true;
    const char* const* known = eng::At<const char* const*(__thiscall*)(void*)>(0x40f564)(eng::Slot<void*>(0xbcb228));       // GameProfile::GetMapName
    eng::Str world(known && *known && **known ? *known : "ds2_world"), mode("mercenary"), none("");
    if (!eng::At<bool(__thiscall*)(void*, const char*, bool, bool)>(0x7a80f5)(map, *reinterpret_cast<const char* const*>(world.b), false, false)) return false;    // WorldMap::SSet
    eng::At<void(__thiscall*)(void*, const void*)>(0x41834e)(save, world.p());                                              // GameSave::SetMapName, SetWorldMode
    eng::At<void(__thiscall*)(void*, const void*)>(0x40fb0b)(save, mode.p());
    for (DWORD journal : {0xbcb2c8u, 0xbcb2ccu}) {
        eng::At<void(__thiscall*)(void*)>(0x832d35)(eng::Slot<void*>(journal));                                             // JournalBase::Clear, then the difficulty's page
        eng::At<void(__thiscall*)(void*, const char*)>(0x832bd9)(eng::Slot<void*>(journal), "mercenary");
    }
    eng::WStr name(h.name.c_str());
    eng::Str model(h.model.c_str()), stash(h.stash.c_str()), skin0(h.skin[0].c_str()), skin1(h.skin[1].c_str()), head(h.head.c_str());
    eng::At<void*(__thiscall*)(void*, const void*)>(0x82abb6)(player, name.p());                                            // Player::RSSetName, RSSetHeroName, RSSetMemberData, ..
    eng::At<void*(__thiscall*)(void*, const void*)>(0x82b2e3)(player, name.p());
    eng::At<void*(__thiscall*)(void*, int, const void*, int, int, const void*, const void*)>(0x82d0fd)(player, 0, model.p(), 0, 0, eng::At<const void*>(0xbdc7d0), none.p());
    eng::At<void*(__thiscall*)(void*, const void*, const void*)>(0x82ada6)(player, stash.p(), none.p());
    if (!h.skin[1].empty()) eng::At<void*(__thiscall*)(void*, int, const void*)>(0x82a1e0)(player, 1, skin1.p());
    if (!h.skin[0].empty()) eng::At<void*(__thiscall*)(void*, int, const void*)>(0x82a1e0)(player, 0, skin0.p());
    if (!h.head.empty()) eng::At<void*(__thiscall*)(void*, const void*)>(0x82a2dd)(player, head.p());
    eng::Str group(kFirst);
    eng::At<void*(__thiscall*)(void*, const void*)>(0x82aecc)(player, group.p());
    if (BYTE* mp = eng::Slot<BYTE*>(0xbcb30c)) eng::At<void(__thiscall*)(void*, bool)>(0x4e7650)(mp, false);                 // the lobby's new hero is used up
    ds2::log().Write("mmo: a new hero: %s, %s", h.name.c_str(), h.model.c_str());
    eng::At<void(__thiscall*)(void*, int, double)>(0x7aadd6)(eng::Slot<void*>(0xbcb21c), eng::kWsLoadMap, 0.0);
    return true;
}

File Current(const std::string& name) { return SafeName(name) ? ReadParty(PathIn(g_folder, name)) : File(); }
// The state of the story's world is a file of its own in the archive (<map>_<difficulty>.ds2world), which a party of the GameSpy Vault does not have.
bool HasStory(const File& f) {
    static const char kEnd[] = ".ds2world";
    return f.ok && std::search(f.data.begin(), f.data.end(), kEnd, kEnd + sizeof(kEnd) - 1) != f.data.end();
}
// The game's archive, and its table of contents - which stands at the end - is complete by its own checksum (0x50): a file that was cut off fails. The service checks the rest.
bool LooksWhole(const world::Bytes& d) {
    if (d.size() <= 256 || std::memcmp(d.data(), "DSg2Tank", 8)) return false;
    uint32_t index, want, crc = ~0u;
    std::memcpy(&index, &d[0x0C], 4);
    std::memcpy(&want, &d[0x50], 4);
    if (index >= d.size()) return false;
    for (size_t i = index; i < d.size(); ++i) {
        crc ^= d[i];
        for (int k = 0; k < 8; ++k) crc = (crc >> 1) ^ (0xEDB88320u & (0u - (crc & 1)));
    }
    return ~crc == want;
}

bool Begin(const std::string& name, uint32_t profile, const world::Bytes& data, const world::Hash& from) {
    if (!SafeName(name) || !LooksWhole(data)) return false;
    const world::Hash next = world::Sha256(data.data(), data.size());
    if (!KeepCurrent(name, &next)) return false;
    DeleteFileA(Beside(name, "world.txt").c_str());      // killed between two of these steps: a file without its note is never sent, so nothing older or foreign can reach the service
    if (!WriteWhole(PathIn(g_folder, name), data.data(), data.size())) return false;
    DieAt("begin");
    return WriteNote(name, profile, from);
}

bool BeginNew(const std::string& name, uint32_t profile) {
    if (!SafeName(name)) return false;
    if (!KeepCurrent(name)) return false;                // of a hero of that name that was deleted
    for (const char* f : {".ds2party", ".ds2radar"}) DeleteFileA(Beside(name, (eng::Ansi(name) + f).c_str()).c_str());
    return WriteNote(name, profile, world::Hash());
}

bool Accepted(const std::string& name, uint32_t profile, const world::Hash& hash) {
    if (!SafeName(name)) return false;
    const bool ok = WriteNote(name, profile, hash);
    DieAt("note");
    return ok;
}

void Refused(const std::string& name, const world::Bytes& data) { if (SafeName(name) && !data.empty()) KeepOld(name, data, "refused."); }

void Sending(const std::string& name, uint32_t profile, const world::Hash& from, const world::Hash& hash) { if (SafeName(name)) WriteNote(name, profile, from, hash); }

bool Unsent(const std::string& name, uint32_t profile, File& file, world::Hash& from, world::Hash& sent) {
    if (!SafeName(name)) return false;
    char note[512] = {};
    HANDLE h = CreateFileA(Beside(name, "world.txt").c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    DWORD got = 0;
    ReadFile(h, note, sizeof(note) - 1, &got, nullptr);
    CloseHandle(h);
    auto hash = [&note](const char* key, world::Hash& to) {
        to = world::Hash();
        const char* hex = std::strstr(note, key);
        if (!hex || std::strlen(hex += std::strlen(key)) < 64) return false;
        for (int i = 0; i < 32; ++i) {
            unsigned v = 0;
            if (sscanf_s(hex + 2 * i, "%2x", &v) != 1) return false;
            to.b[i] = static_cast<uint8_t>(v);
        }
        return true;
    };
    if (std::strncmp(note, "profile=", 8) || std::strtoul(note + 8, nullptr, 10) != profile || !hash("grew_from=", from)) return false;
    hash("sent=", sent);
    file = Current(name);
    if (file.ok && !LooksWhole(file.data)) { ds2::log().Write("mmo: the last save of %s is not complete (%zu bytes); the one of the service is used", name.c_str(), file.data.size()); return false; }
    return file.ok && file.hash != from;
}

}  // namespace character
