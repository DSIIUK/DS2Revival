// DS2Fixes: parties of more than six members ([Fixes] PartySize; docs/handoff/large-parties.md).
//
// The world itself puts no number on a party. What holds six is the save (six member files, and the list of who is saved is the party panel with its six
// places), the question how many may join (the journal's "party_size", raised by the campaign), and the interface (partyui.cpp).
//
// Two parts:
//   * Keeping: always on, whatever the setting says. The save takes everyone and the load brings everyone back, so a smaller number, or the setting
//     switched off, never costs a member: the party stays as it is, only nobody new can join. On the disk a party of more than six is stored in a form the
//     original game reads (partyfile.h): six members, the others as guests at the Inn. That covers the game without this plugin.
//   * Joining: PartySize = how many may be in the party; 6 = the game's own rule (what the campaign allows).
//
// Files: the game writes <hero>.ds2party.tmp, renames the old file to .ds2bak1 and then the new one to its name (MoveFileW), and reads party files through
// CreateFileW. Both calls are caught in the exe's import table. Before the rename the new file is turned into the form for the original game; an opened
// file of that form is handed over turned back, as a temporary file that is deleted when the game closes it. The game never sees the difference.
#include "../common/plugin.h"
#include "../common/codesearch.h"
#include "party.h"
#include "partyfile.h"
#include <cstring>
#include <mutex>

namespace party {

int g_size = kStock;   // [Fixes] PartySize
bool g_keeping;        // everything below went in

template <class T> T Export(const char* name) { return reinterpret_cast<T>(GetProcAddress(GetModuleHandleA(nullptr), name)); }

// --- The members ------------------------------------------------------------------------------------------------------------------------------
using Get = void*(__fastcall*)(void*, void*);
using GetId = const DWORD*(__fastcall*)(void*, void*);
using Is = bool(__fastcall*)(void*, void*);
struct Calls {
    void*(__cdecl* server)() = Export<void*(__cdecl*)()>("?FUBI_GetClassSingleton@Server@@CAPAV1@XZ");
    Get screenParty = Export<Get>("?GetScreenParty@Server@@QAEPAVGo@@XZ");
    Get children = Export<Get>("?GetChildren@Go@@QBEABUGopColl@@XZ");
    GetId goid = Export<GetId>("?GetGoid@Go@@QBEPBUGoid_@@XZ");
    Is isMember = Export<Is>("?IsScreenPartyMember@Go@@QBE_NXZ"), isPlayers = Export<Is>("?IsAnyHumanPartyMember@Go@@QBE_NXZ");
    bool Whole() const { return server && screenParty && children && goid && isMember && isPlayers; }
};
const Calls& C() { static const Calls c; return c; }

int Everyone(void** gos, int room) {
    void* server = C().Whole() ? C().server() : nullptr;
    void* team = server ? C().screenParty(server, nullptr) : nullptr;
    if (!team) return 0;
    void*** list = static_cast<void***>(C().children(team, nullptr));
    int n = 0;
    if (list && list[0] && list[1] > list[0] && list[1] - list[0] < 4096)
        for (void** at = list[0]; at < list[1] && n < room; ++at)
            if (*at && C().isMember(*at, nullptr)) gos[n++] = *at;
    return n;
}
int MembersOf(void* team) {
    void*** list = team ? static_cast<void***>(C().children(team, nullptr)) : nullptr;
    int n = 0;
    if (list && list[0] && list[1] > list[0] && list[1] - list[0] < 4096)
        for (void** at = list[0]; at < list[1]; ++at)
            if (*at && C().isPlayers(*at, nullptr)) ++n;
    return n;
}
bool IsMember(void* go) { return C().isMember(go, nullptr); }
DWORD GoidOf(void* go) { return reinterpret_cast<DWORD>(C().goid(go, nullptr)); }

namespace {

// The party panel's list of its members (Steam 0x4A0ED3): used by the save, by "select all", by the shops. It holds the six of the panel; the others are added.
using Append = void(__fastcall*)(void* list, void*, const DWORD* goid);
using Collect = void(__fastcall*)(void* self, void*, DWORD* list);
Collect g_collect;
Append g_append;

void __fastcall HookCollect(void* self, void*, DWORD* list) {
    g_collect(self, nullptr, list);
    void* gos[partyfile::kMost];
    const int n = Everyone(gos, partyfile::kMost);
    for (int i = 0; i < n; ++i) {
        const DWORD id = GoidOf(gos[i]);
        bool have = false;
        for (const DWORD* p = reinterpret_cast<DWORD*>(list[0]); p && p < reinterpret_cast<DWORD*>(list[1]); ++p) have |= *p == id;
        if (!have) g_append(list, nullptr, &id);
    }
}

// How many may join. Only the one question "is there room for one more?" (dialogue, Inn, pet shop) gets the setting's number. Everybody else who asks gets the
// campaign's own: the innkeepers' scripts sell the next place by it ("exactly three?"), and the function that raises it compares with it. So nothing of the setting
// reaches the story or the save.
using MaxAllowed = int(__fastcall*)(void* self, void*);
MaxAllowed g_maxAllowed;
using IsMultiPlayer = bool(__cdecl*)();
IsMultiPlayer g_isMultiPlayer;

// The game's question is "are there exactly as many as allowed?": a party that is larger already (a lower setting, a companion of a quest) would count as
// one with room. So the answer is never less than the number of those who are there.
int Children() {
    void* server = C().Whole() ? C().server() : nullptr;
    void* team = server ? C().screenParty(server, nullptr) : nullptr;
    void*** list = team ? static_cast<void***>(C().children(team, nullptr)) : nullptr;
    return list && list[0] && list[1] > list[0] ? static_cast<int>(list[1] - list[0]) : 0;
}

int __fastcall HookRoom(void* self, void*) {
    const int own = g_maxAllowed(self, nullptr);
    const bool lobby = g_isMultiPlayer && g_isMultiPlayer();    // (there the number is the host's: lobby.cpp)
    const int allowed = !lobby && g_size > kStock ? g_size : own, there = Children();
    return there > allowed ? there : allowed;
}

// --- The files --------------------------------------------------------------------------------------------------------------------------------
using CreateFileW_t = HANDLE(WINAPI*)(LPCWSTR, DWORD, DWORD, LPSECURITY_ATTRIBUTES, DWORD, DWORD, HANDLE);
using MoveFileW_t = BOOL(WINAPI*)(LPCWSTR, LPCWSTR);
CreateFileW_t g_createFile;
MoveFileW_t g_moveFile;

bool EndsWith(const wchar_t* s, const wchar_t* end) {
    const size_t a = s ? wcslen(s) : 0, b = wcslen(end);
    return a > b && !_wcsicmp(s + a - b, end);
}
bool Load(const wchar_t* path, std::string& out) {
    HANDLE h = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, 0, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    LARGE_INTEGER size = {};
    DWORD got = 0;
    bool ok = GetFileSizeEx(h, &size) && size.QuadPart > 0 && size.QuadPart < (64 << 20);
    if (ok) out.resize(static_cast<size_t>(size.QuadPart)), ok = ReadFile(h, &out[0], static_cast<DWORD>(out.size()), &got, nullptr) && got == out.size();
    CloseHandle(h);
    return ok;
}
bool Store(HANDLE h, const std::string& data) {
    DWORD put = 0;
    return WriteFile(h, data.data(), static_cast<DWORD>(data.size()), &put, nullptr) && put == data.size();
}

// The Inn's list shows a portrait and whether it is a pet; the game's template database knows both by the template's name.
bool Describe(const std::string& tpl, std::string& portrait, bool& pet) {
    static auto db = Export<void*(__cdecl*)()>("?FUBI_GetClassSingleton@ContentDb@@CAPAV1@XZ");
    static auto exists = Export<bool(__fastcall*)(void*, void*, const char*)>("?DoesTemplateExist@ContentDb@@QBE_NPBD@Z");
    static auto has = Export<bool(__fastcall*)(void*, void*, const char*, const char*)>("?DoesTemplateHaveComponent@ContentDb@@QBE_NPBD0@Z");
    static auto text = Export<const char**(__fastcall*)(void*, void*, const char**, const char*)>("?GetTemplateString@ContentDb@@QAE?AV?$gpbstring@D@@PBD@Z");
    void* self = db && exists && has && text ? db() : nullptr;
    if (!self || !exists(self, nullptr, tpl.c_str())) return false;
    pet = has(self, nullptr, tpl.c_str(), "pet");
    const char* found = nullptr;
    text(self, nullptr, &found, (tpl + ":actor:portrait_icon").c_str());
    if (found) portrait = found;
    return true;
}

}  // namespace
std::string PortraitOf(void* go) {
    static auto name = Export<const char*(__fastcall*)(void*, void*)>("?GetTemplateName@Go@@QBEPBDXZ");
    const char* tpl = name ? name(go, nullptr) : nullptr;
    std::string icon;
    bool pet;
    return tpl && Describe(tpl, icon, pet) ? icon : std::string();
}
namespace {

// Before the first save with more than six: the last save with six or fewer is kept beside it under this name (the game does not look at it).
constexpr wchar_t kBefore[] = L".before-large-party";

constexpr int kInn = 20;   // guests the original Dungeon Siege II keeps at the Inn when it saves (Broken World keeps all: docs/handoff/inn-capacity.md)
bool g_innHasLimit;          // ... so this is that game

bool SeventhFile(const std::string& d) { return d.find("member_6.ds2") != std::string::npos; }   // (the names stand unpacked in the archive's index)

void Protect(const wchar_t* fresh, const wchar_t* name) {
    std::string bytes, why;
    void* gos[partyfile::kMost];
    const int world = Everyone(gos, partyfile::kMost);
    if (!Load(fresh, bytes) || (world <= kStock && !SeventhFile(bytes))) return;
    partyfile::File f;
    if (!partyfile::Read(bytes, f)) {
        ds2::log().Write("party: a save with more than six members could not be read back; it is left as the game wrote it");
        return;
    }
    const int members = partyfile::Members(f);
    // Companions of a quest are in the party but not in its file; the original game's panel has six places for all of them, and saves who has a place.
    const int company = world > members ? world - members : 0, keep = kStock - company < 1 ? 1 : kStock - company;
    if (members <= keep) return;
    // The save of before: the game has already renamed it to .ds2bak1.
    std::string before;
    const std::wstring bak = std::wstring(name) + L".ds2bak1";
    const bool first = Load(bak.c_str(), before) && !partyfile::HasMarker(before) && !SeventhFile(before);
    if (first) CopyFileW(bak.c_str(), (std::wstring(name) + kBefore).c_str(), FALSE);
    const partyfile::Result r = partyfile::ToOriginal(f, keep, Describe, &why);
    if (r != partyfile::kDone) {
        ds2::log().Write("party: %d members saved, but not in the form for the original game (%s)", members, why.c_str());
        return;
    }
    const std::string out = partyfile::Write(f);
    const std::wstring next = std::wstring(fresh) + L"2";
    HANDLE h = CreateFileW(next.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    const bool ok = h != INVALID_HANDLE_VALUE && Store(h, out) && FlushFileBuffers(h);
    if (h != INVALID_HANDLE_VALUE) CloseHandle(h);
    if (!ok || !MoveFileExW(next.c_str(), fresh, MOVEFILE_REPLACE_EXISTING)) {
        DeleteFileW(next.c_str());
        ds2::log().Write("party: %d members saved, but the form for the original game could not be written (error %lu)", members, GetLastError());
        return;
    }
    const int guests = partyfile::Guests(f);
    ds2::log().Write("party: %d members saved; for the original game the last %d are guests at the Inn (%d there in all)%s", members, members - keep, guests,
                     first ? "; the save of before was kept" : "");
    static bool told;
    if (guests > kInn && g_innHasLimit && !told)
        told = true, Tell("Your party has " + std::to_string(members) + " members and " + std::to_string(guests - (members - keep)) + " more wait at the Inn. The game without DS2 Revival keeps only " +
             std::to_string(kInn) + " at the Inn: do not open this save there.");
    else if (first)
        Tell("A copy of your last save with six members or fewer was kept. Without DS2 Revival the seventh and later ones wait at the Inn, with all their items.");
}

BOOL WINAPI HookMoveFile(LPCWSTR from, LPCWSTR to) {
    if (EndsWith(from, L".ds2party.tmp") && EndsWith(to, L".ds2party")) Protect(from, to);
    return g_moveFile(from, to);
}

// Multiplayer allows six at most: a hero taken there comes with the six of the file, the others wait at the Inn of that copy.
bool InSinglePlayer(const wchar_t* path) {
    for (const wchar_t* p = path; (p = std::wcschr(p, L'\\')) != nullptr;)
        if (!_wcsnicmp(++p, L"SinglePlayer\\", 13)) return true;
    return false;
}

// The last file turned back: the game opens the same one dozens of times while it loads.
struct Turned {
    std::wstring path;
    FILETIME time = {};
    DWORD size = 0;
    std::string bytes;   // empty: nothing of ours in it
};
std::mutex g_lock;
Turned g_turned[8];
int g_next;

bool TurnedBack(const wchar_t* path, std::string& out) {
    WIN32_FILE_ATTRIBUTE_DATA a;
    if (!GetFileAttributesExW(path, GetFileExInfoStandard, &a) || a.nFileSizeHigh) return false;
    std::lock_guard<std::mutex> hold(g_lock);
    for (const Turned& t : g_turned)
        if (t.size == a.nFileSizeLow && !CompareFileTime(&t.time, &a.ftLastWriteTime) && t.path == path) return out = t.bytes, !out.empty();
    Turned& t = g_turned[g_next++ & 7];
    t.path = path, t.time = a.ftLastWriteTime, t.size = a.nFileSizeLow, t.bytes.clear();
    std::string bytes, why;
    partyfile::File f;
    if (!Load(path, bytes) || !partyfile::HasMarker(bytes) || !partyfile::Read(bytes, f)) return false;
    const partyfile::Result r = partyfile::FromOriginal(f, &why);
    if (r != partyfile::kDone) ds2::log().Write("party: the members kept at the Inn stay there: %s", why.c_str()), Tell("Some members of your party wait at the Inn: this save does not say clearly enough who belonged to the party.");
    t.bytes = partyfile::Write(f);
    return out = t.bytes, true;
}

HANDLE WINAPI HookCreateFile(LPCWSTR name, DWORD access, DWORD share, LPSECURITY_ATTRIBUTES sa, DWORD how, DWORD flags, HANDLE like) {
    std::string bytes;
    if (how != OPEN_EXISTING || (access & (GENERIC_WRITE | FILE_WRITE_DATA | DELETE)) || !EndsWith(name, L".ds2party") || !InSinglePlayer(name) || !TurnedBack(name, bytes))
        return g_createFile(name, access, share, sa, how, flags, like);
    wchar_t dir[MAX_PATH], temp[MAX_PATH];
    if (GetTempPathW(MAX_PATH, dir) && GetTempFileNameW(dir, L"ds2", 0, temp)) {
        const DWORD all = FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE;
        HANDLE w = CreateFileW(temp, GENERIC_WRITE | DELETE, all, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_TEMPORARY | FILE_FLAG_DELETE_ON_CLOSE, nullptr);
        if (w != INVALID_HANDLE_VALUE) {
            HANDLE r = Store(w, bytes) ? g_createFile(temp, access, all, sa, OPEN_EXISTING, flags, like) : INVALID_HANDLE_VALUE;
            CloseHandle(w);
            if (r != INVALID_HANDLE_VALUE) return r;
        }
        DeleteFileW(temp);
    }
    ds2::log().Write("party: no temporary file (error %lu): this party is loaded with six members, the others wait at the Inn", GetLastError());
    return g_createFile(name, access, share, sa, how, flags, like);
}

// --- Putting it in ------------------------------------------------------------------------------------------------------------------------------
DWORD CallTarget(DWORD site) { return *reinterpret_cast<BYTE*>(site) == 0xE8 ? site + 5 + *reinterpret_cast<LONG*>(site + 1) : 0; }

}  // namespace
// (Broken World keeps some functions in further code sections, so all of them are searched.)
DWORD FindCode(const char* pattern) {
    const ds2::Pattern p = ds2::ParsePattern(pattern);
    const IMAGE_NT_HEADERS32* nt = ds2::ExeHeaders();
    const IMAGE_SECTION_HEADER* sec = IMAGE_FIRST_SECTION(nt);
    const BYTE* image = reinterpret_cast<const BYTE*>(GetModuleHandleA(nullptr));
    DWORD found = 0;
    int n = 0;
    for (unsigned s = 0; s < nt->FileHeader.NumberOfSections && n < 2; ++s)
        if (sec[s].Characteristics & IMAGE_SCN_MEM_EXECUTE)
            ds2::ForEachMatch(image + sec[s].VirtualAddress, sec[s].Misc.VirtualSize, p, [&](const BYTE* at) { return found = reinterpret_cast<DWORD>(at), ++n < 2; });
    return n == 1 ? found : 0;
}
namespace {

bool InstallKeeping(bool bw) {
    struct Spot { const char* what; const char* pattern; int at; } const spots[] = {
        {"party save: member files", "FF 45 18 83 7D 18 06 75 ??", 6},
        {"party load: member files", bw ? "47 83 FF 06 75 ?? 80 7D 10 00" : "46 83 FE 06 75 ?? 80 7D 10 00", 3},
    };
    DWORD at[2];
    for (int i = 0; i < 2; ++i) {
        at[i] = FindCode(spots[i].pattern);
        if (!at[i]) return ds2::log().Write("SKIP PartySize: '%s' was not found (different exe build?), nothing patched", spots[i].what), false;
        at[i] += spots[i].at;
    }
    const DWORD collect = FindCode("55 8B EC 51 51 56 8B 71 4C 8B 06 89 45 FC EB ??"), append = collect ? CallTarget(collect + 0x35) : 0;
    const DWORD allowed = Export<DWORD>("?GetMaxAllowedPartyMembers@UIPartyManager@@QAEHXZ");
    const DWORD room = FindCode("56 57 BF A8 00 00 00 03 C7 8B 70 04 2B 30 C1 FE 02 E8 ?? ?? ?? ?? 3B C6 ?? 2C E8"), ask = room + 17;
    if (!append || !allowed || !room || CallTarget(ask) != allowed || !C().Whole())
        return ds2::log().Write("SKIP PartySize: the party's list or its limit was not found (different exe build?), nothing patched"), false;
    PanelSites panel;
    panel.update = FindCode("55 8B EC 83 EC 0C 53 56 57 8B F9 8D 87 ?? 01 00 00 8B 08 33 F6 3B 48 04");
    panel.copyCall = FindCode("8D 86 A8 00 00 00 50 8D 4D ?? E8 ?? ?? ?? ?? 8B 46 44 80 B8 89 00 00 00 00") + 10;
    panel.copy = panel.copyCall > 10 ? CallTarget(panel.copyCall) : 0;
    const DWORD bar = FindCode("E8 ?? ?? ?? ?? 51 8B 4D EC D9 1C 24 E8 ?? ?? ?? ??");
    panel.status = bar ? CallTarget(bar + 12) : 0;
    if (!panel.update || !panel.copy || !panel.status) return ds2::log().Write("SKIP PartySize: the party panel was not found (different exe build?), nothing patched"), false;
    g_innHasLimit = !bw;
    g_isMultiPlayer = Export<IsMultiPlayer>("?IsMultiPlayer@@YA_NXZ");
    g_append = reinterpret_cast<Append>(append);
    // First the files, then what makes larger parties possible at all.
    g_createFile = static_cast<CreateFileW_t>(ds2::HookImport("KERNEL32.dll", "CreateFileW", reinterpret_cast<void*>(HookCreateFile), "party files (open)"));
    g_moveFile = static_cast<MoveFileW_t>(ds2::HookImport("KERNEL32.dll", "MoveFileW", reinterpret_cast<void*>(HookMoveFile), "party files (saved)"));
    if (!g_createFile || !g_moveFile) return false;
    const BYTE six = 6, most = partyfile::kMost;
    for (int i = 0; i < 2; ++i) if (!ds2::PatchBytes(at[i], &six, &most, 1, spots[i].what)) return false;
    const BYTE head[] = {0x55, 0x8B, 0xEC, 0x51, 0x51, 0x56};
    g_collect = static_cast<Collect>(ds2::Detour(collect, head, sizeof(head), reinterpret_cast<void*>(HookCollect), "party: everyone, not only the panel's six"));
    g_maxAllowed = reinterpret_cast<MaxAllowed>(allowed);
    if (!ds2::RedirectCall(ask, allowed, reinterpret_cast<DWORD>(HookRoom), "party: is there room for one more?")) return false;
    return g_collect && InstallPanel(panel) && InstallLists(bw, append) && InstallLift() && InstallFormation() && InstallRemote() && InstallOverhead();
}

int Clamp(int n) { return n < kStock ? kStock : n > kLargest ? kLargest : n; }

}  // namespace

bool Set(int n) {
    if (!g_keeping) return false;
    g_size = Clamp(n);
    ds2::log().Write("PartySize: %d members may be in the party%s", g_size, g_size == kStock ? " (the game's own rule)" : "");
    return true;
}

}  // namespace party

static bool g_lobby = false;
void InstallPartySize(const ds2::Ini& ini, ds2::Exe exe) {
    if (exe != ds2::Exe::Steam23 && exe != ds2::Exe::BrokenWorld) return;
    party::g_keeping = party::InstallKeeping(exe == ds2::Exe::BrokenWorld);
    if (party::Set(ini.Int("Fixes", "PartySize", 6)) && party::g_size > party::kStock) ds2::log().Feature("PartySize");
    g_lobby = party::InstallLobby();
    const int lobby = ini.Int("Fixes", "LobbyPartySize", 0);
    if (g_lobby) party::SetLobby(lobby);
    if (g_lobby && lobby > 1) ds2::log().Feature("LobbyPartySize");
}
int ApplyLobbyPartySize(int n) { return g_lobby ? party::SetLobby(n), 1 : n ? -1 : 1; }

// The setting changed while the game runs: 1 = done, -1 = not in this exe.
int ApplyPartySize(int n) { return party::Set(n) || n <= party::kStock ? 1 : -1; }
