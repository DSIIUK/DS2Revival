// The host's list of archives reaches the joiner through the staging room on the chat server, where the host's game already keeps its settings as "room keys"
// (SETCHANKEY, "b_r_hostname" and so on) and a joining game asks for the ones it knows (GETCHANKEY). We add keys of our own right after the game's first ones,
// when nobody else is in the room yet, and ask for them right after the joiner's game has asked for its own. Players without this never see them.
// The chat connection and the room's name come from the game's own calls. No chat server in a LAN game: no list there, the messages stay as they are.
// Steam v2.3 addresses only.
#include "filelist.h"
#include "mapcheck.h"
#include "mapsum.h"
#include "../common/patch.h"
#include <cstring>
#include <map>

namespace filelist {
namespace {

using SetKeys_t = void(__cdecl*)(void* chat, const char* room, const char* user, int num, const char** keys, const char** values);
using GotKeys_t = void(__cdecl*)(void* chat, int ok, const char* room, const char* user, int num, const char** keys, const char** values, void* param);
using GetKeys_t = void(__cdecl*)(void* chat, const char* room, const char* user, int num, const char** keys, GotKeys_t got, void* param, int blocking);
constexpr DWORD kSetKeys = 0x5a6003, kSetKeysSite = 0x59e1b1;    // chatSetChannelKeysA, called by peerSetRoomKeysA
constexpr DWORD kGetKeys = 0x5a6135, kGetKeysSite = 0x5b11d5;    // chatGetChannelKeysA, called by the operation that reads a room's keys
constexpr char kStaging[] = "#GSP!";
// "b_ds2r_f" = the head, "b_ds2r_f1" ... = the parts. The name has to have "b_" in it: the server tells everybody in the room about a new key, and the game
// looks for "b_" in that line without checking that it is there (0x5c2a5a): any other name crashes every game in the room.
constexpr char kKey[] = "b_ds2r_f";

std::string g_sentRoom, g_room;                                  // where our list stands; the room whose list we read
std::vector<std::string> g_parts;                                // [0] = the head
bool g_logged = false;                                           // this room's differences are in the log

bool StagingRoom(const char* room, const char* user) { return room && !std::strncmp(room, kStaging, sizeof(kStaging) - 1) && (!user || !*user); }

// The open archives, and the ones in the game's Maps folder: the game closes a map's archive when another map is chosen, so that a list of the open ones alone
// depends on the moment it is made.
std::vector<std::wstring> Installed() {
    std::vector<std::wstring> all = mapcheck::Archives();
    wchar_t exe[MAX_PATH] = {};
    GetModuleFileNameW(nullptr, exe, MAX_PATH - 1);
    std::wstring dir = exe;
    dir = dir.substr(0, dir.find_last_of(L"\\/") + 1) + L"Maps\\";
    WIN32_FIND_DATAW f;
    const HANDLE find = FindFirstFileW((dir + L"*.ds2map").c_str(), &f);
    if (find == INVALID_HANDLE_VALUE) return all;
    const size_t open = all.size();
    do {
        bool known = false;
        for (size_t i = 0; i < open && !known; ++i) known = !_wcsicmp(all[i].substr(all[i].find_last_of(L"\\/") + 1).c_str(), f.cFileName);
        if (!known) all.push_back(dir + f.cFileName);
    } while (FindNextFileW(find, &f));
    FindClose(find);
    return all;
}

std::vector<File> Mine() {
    std::vector<File> out;
    for (const std::wstring& path : Installed()) {
        mapsum::About a;
        if (!mapsum::Describe(path, &a)) continue;
        const size_t slash = path.find_last_of(L"\\/"), from = slash == std::wstring::npos ? 0 : slash + 1, dot = path.find_last_of(L'.');
        const std::wstring name = path.substr(from, dot == std::wstring::npos || dot < from ? std::wstring::npos : dot - from);
        char narrow[256] = {};
        WideCharToMultiByte(CP_UTF8, 0, name.c_str(), -1, narrow, sizeof(narrow) - 1, nullptr, nullptr);
        File f;
        f.name = narrow;
        f.sum = a.sum;
        f.date = a.date;
        f.kind = a.kind;
        out.push_back(f);
    }
    return out;
}

void __cdecl HookSetKeys(void* chat, const char* room, const char* user, int num, const char** keys, const char** values) {
    const auto set = reinterpret_cast<SetKeys_t>(kSetKeys);
    set(chat, room, user, num, keys, values);
    if (!StagingRoom(room, user) || num < 5) return;             // later changes come one by one, with players in the room
    bool opening = false;                                        // the first keys of a new room, all of the game's at once
    for (int i = 0; i < num; ++i) opening |= keys[i] && !std::strcmp(keys[i], "b_r_hostname");
    if (!opening) return;
    g_sentRoom = room;
    const DWORD t0 = GetTickCount();
    const std::vector<std::string> parts = Pack(Mine());
    for (size_t i = 0; i < parts.size(); ++i) {
        const std::string key = i ? kKey + std::to_string(i) : kKey;
        const char *k = key.c_str(), *v = parts[i].c_str();
        set(chat, room, nullptr, 1, &k, &v);
    }
    ds2::log().Write("file list: joiners can read ours in the staging room (%u parts, %lu ms)", static_cast<unsigned>(parts.size()), GetTickCount() - t0);
}

void __cdecl GotKeys(void* chat, int ok, const char* room, const char* user, int num, const char** keys, const char** values, void* param);

// The game's chat code expects the values alone as the answer, in the order asked for. Our server answers with name and value for each, so that the first
// "value" is the name. Asked for twice in one request, the value is there in both cases: "name, value" or "value, value".
void Ask(void* chat, const char* room, int part) {
    const std::string key = part ? kKey + std::to_string(part) : kKey;
    const char* twice[2] = {key.c_str(), key.c_str()};
    reinterpret_cast<GetKeys_t>(kGetKeys)(chat, room, "", 2, twice, GotKeys, reinterpret_cast<void*>(part), 0);
}

void __cdecl GotKeys(void* chat, int ok, const char* room, const char*, int num, const char** keys, const char** values, void* param) {
    if (!ok || !room || g_room != room || num < 2 || !keys || !values || !keys[0] || !values[0] || !values[1]) return;
    const std::string value = std::string(std::strcmp(values[0], keys[0]) ? values[0] : values[1]).substr(0, kPart);
    const int part = reinterpret_cast<int>(param);
    if (part) {
        if (part < static_cast<int>(g_parts.size())) g_parts[part] = value;
        return;
    }
    const int n = Parts(value);
    ds2::log().Write(n ? "file list: the host has one, reading it (%d parts)" : "file list: the host sends none", n);
    if (!n || !g_parts.empty()) return;
    g_parts.assign(n + 1, std::string());
    g_parts[0] = value;
    for (int p = 1; p <= n; ++p) Ask(chat, room, p);
}

void __cdecl HookGetKeys(void* chat, const char* room, const char* user, int num, const char** keys, GotKeys_t got, void* param, int blocking) {
    const auto get = reinterpret_cast<GetKeys_t>(kGetKeys);
    get(chat, room, user, num, keys, got, param, blocking);
    if (!StagingRoom(room, user) || g_sentRoom == room) return;  // our own room
    g_room = room;
    g_parts.clear();
    g_logged = false;
    Ask(chat, room, 0);
}

}  // namespace

std::string Differences(size_t room) {
    if (g_parts.empty()) return std::string();
    const bool log = !g_logged;
    g_logged = true;
    for (const std::string& p : g_parts)
        if (p.empty()) {
            if (log) ds2::log().Write("file list: the host's has not arrived completely - not compared");
            return std::string();
        }
    const std::vector<File> host = Unpack({g_parts.begin() + 1, g_parts.end()}), mine = Mine();
    int harmless = 0;
    const std::vector<std::string> lines = Compare(host, mine, &harmless);
    if (log) ds2::log().Write("file list: the host has %u archives, we have %u; %u differ, %d more only in looks or sounds", static_cast<unsigned>(host.size()),
                     static_cast<unsigned>(mine.size()), static_cast<unsigned>(lines.size()), harmless);
    if (log) {
        for (const std::string& l : lines) ds2::log().Write("  %s", l.c_str());
        for (const File& f : host) ds2::log().Detail("  host: %c %08lX %lu %s", f.kind, f.sum, f.date, f.name.c_str());    // for comparing by hand
        for (const File& f : mine) ds2::log().Detail("  ours: %c %08lX %lu %s", f.kind, f.sum, f.date, f.name.c_str());
    }
    return Text(lines, harmless, room);
}

void Install() {
    ds2::RedirectCall(kSetKeysSite, kSetKeys, reinterpret_cast<DWORD>(&HookSetKeys), "join: the host's list of archives goes into the staging room");
    ds2::RedirectCall(kGetKeysSite, kGetKeys, reinterpret_cast<DWORD>(&HookGetKeys), "join: read the host's list of archives");
}

}  // namespace filelist
