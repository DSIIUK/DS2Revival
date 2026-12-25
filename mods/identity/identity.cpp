#define _CRT_RAND_S
#include "../multiplayer/multiplayer.h"
#include "../common/vreg.h"
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace {

// --- Virtual product registry key (CD-key hash) -----------------------------------------
// Online play needs the CD-key hash the retail installer stored as REG_BINARY "DoubleHash" (8 bytes)
// under HKLM\Software\Microsoft\Microsoft Games\DungeonSiege2 (reader sub_4e5290, formatted "%.19I64d";
// check in sub_4d0f62 -> "Could not find a valid CDKey"). Steam installs have no such key. When the real
// key is missing we serve DoubleHash/PID/DistroId ourselves (mods/common/vreg.h); a real key always wins.
// Broken World reads its online CD key from its own install key (PID, DistroId), served the same way.
unsigned long long g_cdKeyHash;
char g_pid[64];
DWORD g_distroId;
bool g_keyOn = false;          // [Network] VirtualCdKey; off: the hooks (once in) answer nothing of their own
bool g_keyInstalled = false;
char g_iniPath[MAX_PATH];      // for a key that is first switched on while the game runs
ds2::Exe g_exe;

LSTATUS ServeCdKey(HKEY key, const char* name, LPDWORD type, LPBYTE data, LPDWORD size) {
    using ds2::vreg::Serve;
    if (!g_keyOn) return ERROR_FILE_NOT_FOUND;
    if (key == ds2::vreg::kBwKey) {
        if (_stricmp(name, "PID") == 0) {
            // Broken World's PID doubles as its online CD key (sent as CDKEY to chat), format XXXX-XXXX-XXXX-XXXX:
            // derived from this user's identity so every player is distinct.
            char bwPid[24];
            sprintf_s(bwPid, "%04X-%04X-%04X-%04X", static_cast<unsigned>(g_cdKeyHash >> 48) & 0xFFFF,
                      static_cast<unsigned>(g_cdKeyHash >> 32) & 0xFFFF, static_cast<unsigned>(g_cdKeyHash >> 16) & 0xFFFF,
                      static_cast<unsigned>(g_cdKeyHash) & 0xFFFF);
            return ds2::vreg::ServeString(bwPid, type, data, size);
        }
        if (_stricmp(name, "DistroId") == 0) {
            static const DWORD kBwDistroId = 0x47C;   // what the Broken World installer wrote
            return Serve(REG_DWORD, &kBwDistroId, sizeof(kBwDistroId), type, data, size);
        }
        return ERROR_FILE_NOT_FOUND;
    }
    if (_stricmp(name, "DoubleHash") == 0) return Serve(REG_BINARY, &g_cdKeyHash, sizeof(g_cdKeyHash), type, data, size);
    if (_stricmp(name, "PID") == 0) return ds2::vreg::ServeString(g_pid, type, data, size);
    if (_stricmp(name, "DistroId") == 0) return Serve(REG_DWORD, &g_distroId, sizeof(g_distroId), type, data, size);
    return ERROR_FILE_NOT_FOUND;
}

// A real key that holds only RegPatch-style data (GenesisFR's RegPatchDS2.bat: AppPath, InstallationDirectory, a dummy
// PID; no DoubleHash, no DistroId) leaves the online CD key missing ("Could not find a valid CDKey"; Broken World would send
// 0000-0000-0000-0000 as every player's key). Our own per-user values answer where the real key has none or only a dummy
// PID; a genuine retail value (an 8-byte non-zero DoubleHash, a PID with a digit other than 0, a DistroId) still wins.
bool DummyPid(DWORD type, const BYTE* data, DWORD size) {
    if (type != REG_SZ || !data) return false;
    bool any = false;
    for (DWORD i = 0; i < size && data[i]; ++i) {
        if (data[i] != '0' && data[i] != '-') return false;
        any = true;
    }
    return any;
}

bool BackfillCdKey(HKEY kind, const char* name, LSTATUS real, DWORD type, const BYTE* data, DWORD size) {
    if (!g_keyOn) return false;
    const bool missing = real != ERROR_SUCCESS;
    if (_stricmp(name, "PID") == 0) return missing || DummyPid(type, data, size) || (type != REG_SZ);
    if (_stricmp(name, "DistroId") == 0) return missing || type != REG_DWORD;
    if (kind == ds2::vreg::kDs2Key && _stricmp(name, "DoubleHash") == 0) {
        if (missing || type != REG_BINARY || size != 8) return true;
        for (DWORD i = 0; i < size; ++i)
            if (data[i]) return false;
        return true;   // all zero: not a key hash
    }
    return false;
}

}  // namespace

namespace mp {

void SetupVirtualProductKey(const ds2::Ini& ini, ds2::Exe exe) {
    // Identity: an explicit [Network] CdKeyHash wins; otherwise a per-user value kept in
    // HKCU\Software\DS2Revival (writable even when the game folder is not), generated on first run.
    char buf[64];
    ini.String("Network", "CdKeyHash", "", buf, sizeof(buf));
    g_cdKeyHash = _strtoui64(buf, nullptr, 10);
    HKEY user = nullptr;
    if (!g_cdKeyHash && RegCreateKeyExA(HKEY_CURRENT_USER, "Software\\DS2Revival", 0, nullptr, 0,
                                        KEY_QUERY_VALUE | KEY_SET_VALUE, nullptr, &user, nullptr) == ERROR_SUCCESS) {
        DWORD type = 0, size = sizeof(g_cdKeyHash);
        if (RegQueryValueExA(user, "CdKeyHash", nullptr, &type, reinterpret_cast<BYTE*>(&g_cdKeyHash), &size) !=
                ERROR_SUCCESS ||
            type != REG_QWORD)
            g_cdKeyHash = 0;
        if (!g_cdKeyHash) {  // first run: a random identity (63 bits so it prints as 19 digits max)
            unsigned int a = 0, b = 0;
            rand_s(&a);
            rand_s(&b);
            g_cdKeyHash = ((static_cast<unsigned long long>(a) << 32) | b) & 0x7FFFFFFFFFFFFFFFull;
            RegSetValueExA(user, "CdKeyHash", 0, REG_QWORD, reinterpret_cast<const BYTE*>(&g_cdKeyHash),
                           sizeof(g_cdKeyHash));
        }
        RegCloseKey(user);
    }
    char salt[64];   // test harness: distinct identities for several instances on one PC
    if (GetEnvironmentVariableA("DS2FIX_IDENTITY_SALT", salt, sizeof(salt)))
        for (const char* c = salt; *c; ++c) g_cdKeyHash = ((g_cdKeyHash * 1099511628211ull) ^ static_cast<BYTE>(*c)) & 0x7FFFFFFFFFFFFFFFull;
    ini.String("Network", "ProductId", "00000-000-0000000-00000", g_pid, sizeof(g_pid));
    // DistroId only gates the in-game version check (the news banner, news.cpp): non-zero when news is on.
    g_distroId = static_cast<DWORD>(ini.IntOrAuto("Network", "DistroId", mp::NewsEnabled(ini) ? 1 : 0));
    g_keyOn = g_keyInstalled = true;
    ds2::vreg::Install(ServeCdKey, true, exe == ds2::Exe::BrokenWorld, "virtual CD key", BackfillCdKey);
    ds2::log().Detail("virtual product key ready (CdKeyHash %llu)", g_cdKeyHash);
}

void InstallVirtualCdKey(const ds2::Ini& ini, ds2::Exe exe) {
    lstrcpynA(g_iniPath, ini.Path(), MAX_PATH);
    g_exe = exe;
    if (ini.Bool("Network", "VirtualCdKey", true)) SetupVirtualProductKey(ini, exe);
}

// The game reads the key from the registry each time it needs it (opening Multiplayer, the lobby), so the flag is enough.
int ApplyLiveVirtualCdKey(bool on) {
    if (on && !g_keyInstalled) SetupVirtualProductKey(ds2::Ini(g_iniPath), g_exe);
    g_keyOn = on;
    ds2::log().Write("multiplayer: VirtualCdKey changed live to %d", on ? 1 : 0);
    return 1;
}

}  // namespace mp
