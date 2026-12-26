// Virtual registry keys, shared by several plugins.
//
// Steam installs have none of the retail registry keys. Plugins serve the values they need themselves: each
// plugin hooks the registry imports (the hooks chain through the exe's import table) and answers only the
// values it owns. A key that is missing for real opens as a fixed fake handle that every plugin recognises, so
// values served by different plugins (DS2Multiplayer: CD key; DS2BrokenWorld: install paths) share one key.
// A real key wins: its values are not touched, with one exception (Backfill below).
//
// Backfill: a key that exists but holds only part of the retail values (GenesisFR's RegPatchDS2.bat writes AppPath,
// InstallationDirectory and a dummy PID, no DoubleHash, no DistroId) would leave the online CD key missing. A plugin may
// install a Backfill; for a REAL handle of one of the two keys it then decides, per value, whether our own value replaces
// the real answer (value missing, or only a dummy). A genuine retail value is never replaced.
//
// CrossKey (Broken World's crossover "master code", docs/analysis/crossover-codes.md): the game writes it with
// RegSetValueEx into the install key and reads it back with RegQueryValueEx. On the fake key that write has no real
// handle behind it, so it is kept per Windows user under HKCU\Software\DS2Revival (writable without administrator
// rights, survives a restart) and served back from there. Nothing is shared between users.
#pragma once
#include "patch.h"

namespace ds2::vreg {

// HKLM\Software\Microsoft\Microsoft Games\DungeonSiege2 (retail DS2 install key)
const HKEY kDs2Key = reinterpret_cast<HKEY>(static_cast<ULONG_PTR>(0x7D520001));
// HKLM\Software\2K Games\Dungeon Siege 2 Broken World (the expansion's install key)
const HKEY kBwKey = reinterpret_cast<HKEY>(static_cast<ULONG_PTR>(0x7D520002));
constexpr char kDs2Path[] = "Software\\Microsoft\\Microsoft Games\\DungeonSiege2";
constexpr char kBwPath[] = "Software\\2K Games\\Dungeon Siege 2 Broken World";

// Answers a value of a fake key, or ERROR_FILE_NOT_FOUND when it is not this plugin's.
using Server = LSTATUS (*)(HKEY key, const char* name, LPDWORD type, LPBYTE data, LPDWORD size);
// For a real key (kind = kDs2Key / kBwKey): true when our own value (Server with `kind`) should replace what the real key
// answered (real = the real status, type/data/size = the real value when real is ERROR_SUCCESS).
using Backfill = bool (*)(HKEY kind, const char* name, LSTATUS real, DWORD type, const BYTE* data, DWORD size);

// Copies a value out RegQueryValueEx-style (size query, ERROR_MORE_DATA).
inline LSTATUS Serve(DWORD type, const void* data, DWORD size, LPDWORD outType, LPBYTE out, LPDWORD outSize) {
    if (outType) *outType = type;
    if (!outSize) return out ? ERROR_INVALID_PARAMETER : ERROR_SUCCESS;
    DWORD cap = *outSize;
    *outSize = size;
    if (!out) return ERROR_SUCCESS;
    if (cap < size) return ERROR_MORE_DATA;
    std::memcpy(out, data, size);
    return ERROR_SUCCESS;
}

inline LSTATUS ServeString(const char* s, LPDWORD type, LPBYTE data, LPDWORD size) {
    return Serve(REG_SZ, s, static_cast<DWORD>(std::strlen(s) + 1), type, data, size);
}

namespace detail {
using RegOpenKeyExA_t = LSTATUS(WINAPI*)(HKEY, LPCSTR, DWORD, REGSAM, PHKEY);
using RegOpenKeyA_t = LSTATUS(WINAPI*)(HKEY, LPCSTR, PHKEY);
using RegQueryValueExA_t = LSTATUS(WINAPI*)(HKEY, LPCSTR, LPDWORD, LPDWORD, LPBYTE, LPDWORD);
using RegCloseKey_t = LSTATUS(WINAPI*)(HKEY);
using RegSetValueExA_t = LSTATUS(WINAPI*)(HKEY, LPCSTR, DWORD, DWORD, const BYTE*, DWORD);

constexpr int kRealSlots = 16;

// The keys the exe asked for and that do not exist, remembered for a second: the game looks for its settings in the registry again and again (a party member's
// "recon_controls" in every frame, through several paths; Steam and Broken World), and opening a missing key costs 1 to 2% of a frame.
struct Missing {
    HKEY root;
    REGSAM sam;
    LSTATUS status;
    DWORD tick;
    char sub[160];
};

struct State {
    Server serve = nullptr;
    Backfill backfill = nullptr;
    CRITICAL_SECTION lock = {};                  // guards realHandle / realKind (initialised by Install)
    HKEY realHandle[kRealSlots] = {};            // real handles of the two keys, tracked only while a Backfill is installed
    HKEY realKind[kRealSlots] = {};
    Missing missing[8] = {};
    int nextMissing = 0;
    bool ds2 = false, bw = false;   // which keys this plugin fakes
    RegOpenKeyExA_t openEx = nullptr;
    RegOpenKeyA_t open = nullptr;
    RegQueryValueExA_t query = nullptr;
    RegCloseKey_t close = nullptr;
    RegSetValueExA_t set = nullptr;
};

inline State& state() {
    static State s;
    return s;
}

inline bool IsFake(HKEY k) { return k == kDs2Key || k == kBwKey; }

inline void TrackReal(HKEY h, HKEY kind) {
    State& st = state();
    EnterCriticalSection(&st.lock);
    int slot = -1;
    for (int i = 0; i < kRealSlots; ++i) {
        if (st.realHandle[i] == h) { slot = i; break; }          // a handle value reused after a close that bypassed us
        if (slot < 0 && !st.realHandle[i]) slot = i;
    }
    if (slot >= 0) { st.realHandle[slot] = h; st.realKind[slot] = kind; }
    LeaveCriticalSection(&st.lock);
}

inline HKEY RealKind(HKEY h) {
    State& st = state();
    HKEY kind = nullptr;
    EnterCriticalSection(&st.lock);
    for (int i = 0; i < kRealSlots && !kind; ++i)
        if (st.realHandle[i] == h) kind = st.realKind[i];
    LeaveCriticalSection(&st.lock);
    return kind;
}

inline void UntrackReal(HKEY h) {
    State& st = state();
    EnterCriticalSection(&st.lock);
    for (int i = 0; i < kRealSlots; ++i)
        if (st.realHandle[i] == h) st.realHandle[i] = nullptr;
    LeaveCriticalSection(&st.lock);
}

inline LSTATUS Fake(LSTATUS r, HKEY root, LPCSTR sub, PHKEY out) {
    if (r == ERROR_SUCCESS && state().backfill && root == HKEY_LOCAL_MACHINE && sub && out) {   // a real key: remember it for Backfill
        if (state().ds2 && _stricmp(sub, kDs2Path) == 0) TrackReal(*out, kDs2Key);
        else if (state().bw && _stricmp(sub, kBwPath) == 0) TrackReal(*out, kBwKey);
    }
    if (r == ERROR_SUCCESS || root != HKEY_LOCAL_MACHINE || !sub || !out) return r;
    if (state().ds2 && _stricmp(sub, kDs2Path) == 0)
        *out = kDs2Key;
    else if (state().bw && _stricmp(sub, kBwPath) == 0)
        *out = kBwKey;
    else
        return r;
    return ERROR_SUCCESS;
}

inline bool IsMissing(HKEY root, LPCSTR sub, REGSAM sam, LSTATUS* status) {
    State& st = state();
    const DWORD now = GetTickCount();
    bool hit = false;
    EnterCriticalSection(&st.lock);
    for (const Missing& m : st.missing)
        if (m.sub[0] && m.root == root && m.sam == sam && now - m.tick < 1000 && std::strcmp(m.sub, sub) == 0) {
            *status = m.status;
            hit = true;
            break;
        }
    LeaveCriticalSection(&st.lock);
    return hit;
}

inline void NoteMissing(HKEY root, LPCSTR sub, REGSAM sam, LSTATUS status) {
    State& st = state();
    EnterCriticalSection(&st.lock);
    Missing* m = nullptr;
    for (Missing& x : st.missing)
        if (x.root == root && x.sam == sam && std::strcmp(x.sub, sub) == 0) m = &x;
    if (!m) m = &st.missing[st.nextMissing++ & 7];
    *m = {root, sam, status, GetTickCount(), ""};
    strcpy_s(m->sub, sub);
    LeaveCriticalSection(&st.lock);
}

// The exe writes to the registry: whatever it created is seen by its next read.
inline void ForgetMissing() {
    State& st = state();
    EnterCriticalSection(&st.lock);
    for (Missing& m : st.missing) m.sub[0] = 0;
    LeaveCriticalSection(&st.lock);
}

inline LSTATUS WINAPI OpenEx(HKEY root, LPCSTR sub, DWORD opt, REGSAM sam, PHKEY out) {
    const bool keep = sub && *sub && out && std::strlen(sub) < sizeof(Missing::sub);
    LSTATUS r = ERROR_SUCCESS;
    if (!keep || !IsMissing(root, sub, sam, &r)) {
        r = state().openEx(root, sub, opt, sam, out);
        if (keep && (r == ERROR_FILE_NOT_FOUND || r == ERROR_PATH_NOT_FOUND)) NoteMissing(root, sub, sam, r);
    } else {
        *out = nullptr;
    }
    return Fake(r, root, sub, out);
}

inline LSTATUS WINAPI Open(HKEY root, LPCSTR sub, PHKEY out) {   // the older API (Broken World imports it)
    return Fake(state().open(root, sub, out), root, sub, out);
}

// The per-user home of CrossKey. The test harness (DS2FIX_IDENTITY_SALT) gets its own value so a test never touches
// the real user's.
inline void CrossKeyName(char* out, size_t cap) {
    char salt[64];
    if (GetEnvironmentVariableA("DS2FIX_IDENTITY_SALT", salt, sizeof(salt)))
        sprintf_s(out, cap, "CrossKey.%s", salt);
    else
        lstrcpynA(out, "CrossKey", static_cast<int>(cap));
}

inline bool IsCrossKey(HKEY key, LPCSTR name) {
#ifdef VREG_NO_CROSSKEY   // test build: the behaviour before the fix, with the calls logged
    (void)key; (void)name;
    return false;
#else
    return key == kBwKey && state().bw && name && _stricmp(name, "CrossKey") == 0;
#endif
}

inline LSTATUS WINAPI SetValue(HKEY key, LPCSTR name, DWORD res, DWORD type, const BYTE* data, DWORD size) {
    if (IsCrossKey(key, name)) {
        char vname[96];
        CrossKeyName(vname, sizeof(vname));
        HKEY user = nullptr;
        LSTATUS r = RegCreateKeyExA(HKEY_CURRENT_USER, "Software\\DS2Revival", 0, nullptr, 0, KEY_SET_VALUE, nullptr, &user, nullptr);
        if (r == ERROR_SUCCESS) {
            r = RegSetValueExA(user, vname, 0, type, data, size);
            RegCloseKey(user);
        }
        if (log().detail()) log().Write("vreg: CrossKey write (%lu bytes, type %lu) kept under HKCU\\Software\\DS2Revival\\%s: %ld", size, type, vname, static_cast<long>(r));
        return r;
    }
    ForgetMissing();
    LSTATUS r = state().set ? state().set(key, name, res, type, data, size) : ERROR_INVALID_HANDLE;
    if (key == kBwKey && log().detail()) log().Write("vreg: RegSetValueExA(Broken World key, '%s', %lu bytes) -> %ld", name ? name : "", size, static_cast<long>(r));
    return r;
}

// A value of a REAL key of ours: ask the real API first, let the plugin decide whether its own value replaces the answer.
inline LSTATUS QueryReal(HKEY key, HKEY kind, LPCSTR name, LPDWORD res, LPDWORD type, LPBYTE data, LPDWORD size) {
    BYTE buf[256];
    DWORD t = 0, n = sizeof(buf);
    LSTATUS r = state().query(key, name, res, &t, buf, &n);
    if (r == ERROR_MORE_DATA)   // far larger than any value we back-fill: a genuine value, the real API answers
        return state().query(key, name, res, type, data, size);
    if (!state().backfill(kind, name ? name : "", r, t, buf, r == ERROR_SUCCESS ? n : 0))
        return state().query(key, name, res, type, data, size);
    static LONG logged = 0;
    if (!InterlockedExchange(&logged, 1) && log().detail())
        log().Write("vreg: the real %s key has no usable '%s' (status %ld): answering from our own per-user value (RegPatch-style key)",
                    kind == kBwKey ? "Broken World" : "Dungeon Siege 2", name ? name : "", static_cast<long>(r));
    return state().serve(kind, name ? name : "", type, data, size);
}

inline LSTATUS WINAPI Query(HKEY key, LPCSTR name, LPDWORD res, LPDWORD type, LPBYTE data, LPDWORD size) {
    if (!IsFake(key)) {
        if (state().backfill) {
            HKEY kind = RealKind(key);
            if (kind) return QueryReal(key, kind, name, res, type, data, size);
        }
        return state().query(key, name, res, type, data, size);
    }
    if (IsCrossKey(key, name)) {
        char vname[96];
        CrossKeyName(vname, sizeof(vname));
        HKEY user = nullptr;
        LSTATUS r = RegOpenKeyExA(HKEY_CURRENT_USER, "Software\\DS2Revival", 0, KEY_QUERY_VALUE, &user);
        if (r == ERROR_SUCCESS) {
            r = RegQueryValueExA(user, vname, nullptr, type, data, size);
            RegCloseKey(user);
        }
        if (log().detail()) log().Write("vreg: CrossKey read -> %ld", static_cast<long>(r));
        return r == ERROR_SUCCESS || r == ERROR_MORE_DATA ? r : ERROR_FILE_NOT_FOUND;
    }
    LSTATUS r = state().serve(key, name ? name : "", type, data, size);
    if (r != ERROR_FILE_NOT_FOUND) return r;
    r = state().query(key, name, res, type, data, size);   // another plugin's value, or the real API
    return r == ERROR_INVALID_HANDLE ? ERROR_FILE_NOT_FOUND : r;
}

inline LSTATUS WINAPI Close(HKEY key) {
    if (IsFake(key)) return ERROR_SUCCESS;
    if (state().backfill) UntrackReal(key);
    return state().close(key);
}
}  // namespace detail

// Hook the registry imports; `ds2Key` / `bwKey` choose which missing keys this plugin fakes.
inline void Install(Server serve, bool ds2Key, bool bwKey, const char* who, Backfill backfill = nullptr) {
    auto& s = detail::state();
    InitializeCriticalSection(&s.lock);
    s.serve = serve;
    s.backfill = backfill;
    s.ds2 = ds2Key;
    s.bw = bwKey;
    char what[96];
    sprintf_s(what, "RegOpenKeyExA (%s)", who);
    s.openEx = static_cast<detail::RegOpenKeyExA_t>(HookImport("ADVAPI32.dll", "RegOpenKeyExA", reinterpret_cast<void*>(detail::OpenEx), what));
    sprintf_s(what, "RegQueryValueExA (%s)", who);
    s.query = static_cast<detail::RegQueryValueExA_t>(HookImport("ADVAPI32.dll", "RegQueryValueExA", reinterpret_cast<void*>(detail::Query), what));
    if (ImportSlot("ADVAPI32.dll", "RegSetValueExA")) {
        sprintf_s(what, "RegSetValueExA (%s)", who);
        s.set = static_cast<detail::RegSetValueExA_t>(HookImport("ADVAPI32.dll", "RegSetValueExA", reinterpret_cast<void*>(detail::SetValue), what));
    }
    sprintf_s(what, "RegCloseKey (%s)", who);
    s.close = static_cast<detail::RegCloseKey_t>(HookImport("ADVAPI32.dll", "RegCloseKey", reinterpret_cast<void*>(detail::Close), what));
    if (ImportSlot("ADVAPI32.dll", "RegOpenKeyA")) {
        sprintf_s(what, "RegOpenKeyA (%s)", who);
        s.open = static_cast<detail::RegOpenKeyA_t>(HookImport("ADVAPI32.dll", "RegOpenKeyA", reinterpret_cast<void*>(detail::Open), what));
    }
}

}  // namespace ds2::vreg
