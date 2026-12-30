// See world.h.
#define _CRT_SECURE_NO_WARNINGS
#define _WINSOCK_DEPRECATED_NO_WARNINGS
#include <winsock2.h>
#include <ws2tcpip.h>
#include "world.h"
#include "engine.h"
#include "../common/plugin.h"
#include <bcrypt.h>
#include <cstdio>
#include <cstring>
#include <deque>
#pragma comment(lib, "bcrypt.lib")
#pragma comment(lib, "ws2_32.lib")

namespace world {
namespace {

constexpr uint16_t kVersion = 2, kWithEdition = 3;      // 3: HELLO ends with the edition. Dungeon Siege II is what a 2 means, so it goes on saying that, and a service that has not been updated still knows it
constexpr uint32_t kMaxFrame = kMaxParty + 512;
constexpr DWORD kPingMs = 15000, kSilentMs = 45000, kConnectMs = 8000, kRetryMs = 5000;

struct Lock {
    static CRITICAL_SECTION& Cs() { static CRITICAL_SECTION c; static bool once = (InitializeCriticalSection(&c), true); (void)once; return c; }
    Lock() { EnterCriticalSection(&Cs()); }
    ~Lock() { LeaveCriticalSection(&Cs()); }
};

// All below is guarded by Lock.
std::deque<Msg> g_in, g_out;
State g_state = Closed;
std::string g_why, g_host;
int g_port;
uint32_t g_profile, g_session;
char g_ticket[25];
uint8_t g_key[32];
bool g_haveKey;
unsigned g_signings;
LONG g_run;                    // number of the connection thread that may work; Close and Connect raise it

void Set(State s, const std::string& why = "") { Lock l; g_state = s; if (!why.empty()) g_why = why; }

bool Hmac(const void* key, size_t keyLen, const Bytes& data, uint8_t (&out)[32]) {
    BCRYPT_ALG_HANDLE a = nullptr;
    BCRYPT_HASH_HANDLE h = nullptr;
    bool ok = BCryptOpenAlgorithmProvider(&a, BCRYPT_SHA256_ALGORITHM, nullptr, key ? BCRYPT_ALG_HANDLE_HMAC_FLAG : 0) == 0;
    ok = ok && BCryptCreateHash(a, &h, nullptr, 0, static_cast<PUCHAR>(const_cast<void*>(key)), static_cast<ULONG>(keyLen), 0) == 0;
    ok = ok && BCryptHashData(h, const_cast<PUCHAR>(data.data()), static_cast<ULONG>(data.size()), 0) == 0;
    ok = ok && BCryptFinishHash(h, out, 32, 0) == 0;
    if (h) BCryptDestroyHash(h);
    if (a) BCryptCloseAlgorithmProvider(a, 0);
    return ok;
}
bool Same(const uint8_t* a, const uint8_t* b, size_t n) { uint8_t d = 0; while (n--) d |= *a++ ^ *b++; return d == 0; }
Out Label(const char* s) { Out o; o.Raw(s, std::strlen(s)); return o; }

struct Conn {
    SOCKET s = INVALID_SOCKET;
    Bytes rx;
    LONG run;
    DWORD heard = 0;
    ~Conn() { if (s != INVALID_SOCKET) closesocket(s); }
    bool Mine() const { return run == g_run; }

    bool Open(const std::string& host, int port) {
        addrinfo hints{}, *list = nullptr;
        hints.ai_family = AF_INET;
        hints.ai_socktype = SOCK_STREAM;
        char p[8];
        sprintf_s(p, "%d", port);
        if (getaddrinfo(host.c_str(), p, &hints, &list) || !list) return false;
        s = socket(AF_INET, SOCK_STREAM, 0);
        u_long nb = 1;
        ioctlsocket(s, FIONBIO, &nb);
        connect(s, list->ai_addr, static_cast<int>(list->ai_addrlen));
        freeaddrinfo(list);
        fd_set w, e;
        FD_ZERO(&w); FD_SET(s, &w);
        FD_ZERO(&e); FD_SET(s, &e);
        timeval tv{kConnectMs / 1000, 0};
        if (select(0, nullptr, &w, &e, &tv) <= 0 || !FD_ISSET(s, &w)) return false;
        BOOL on = TRUE;
        setsockopt(s, IPPROTO_TCP, TCP_NODELAY, reinterpret_cast<const char*>(&on), sizeof(on));
        heard = GetTickCount();
        return true;
    }
    bool Write(uint8_t type, const Bytes& d) {
        Out f;
        f.U32(static_cast<uint32_t>(d.size() + 1)).U8(type).Raw(d.data(), d.size());
        const char* p = reinterpret_cast<const char*>(f.v.data());
        int left = static_cast<int>(f.v.size());
        const DWORD start = GetTickCount();
        while (left > 0) {
            const int n = send(s, p, left, 0);
            if (n > 0) { p += n; left -= n; continue; }
            if (WSAGetLastError() != WSAEWOULDBLOCK || GetTickCount() - start > 20000) return false;
            fd_set w;
            FD_ZERO(&w); FD_SET(s, &w);
            timeval tv{1, 0};
            select(0, nullptr, &w, nullptr, &tv);
        }
        return true;
    }
    // One frame if there is one: 1 yes, 0 not yet (waited up to ms), -1 the connection is gone.
    int Read(Msg& m, DWORD ms) {
        for (int pass = 0; pass < 2; ++pass) {
            if (rx.size() >= 5) {
                uint32_t len;
                std::memcpy(&len, rx.data(), 4);
                if (len < 1 || len > kMaxFrame) return -1;
                if (rx.size() >= 4 + len) {
                    m.type = rx[4];
                    m.data.assign(rx.begin() + 5, rx.begin() + 4 + len);
                    rx.erase(rx.begin(), rx.begin() + 4 + len);
                    return 1;
                }
            }
            if (pass) return 0;
            fd_set r;
            FD_ZERO(&r); FD_SET(s, &r);
            timeval tv{static_cast<long>(ms / 1000), static_cast<long>(ms % 1000 * 1000)};
            if (select(0, &r, nullptr, nullptr, &tv) <= 0) return GetTickCount() - heard > kSilentMs ? -1 : 0;
            char buf[16384];
            const int n = recv(s, buf, sizeof(buf), 0);
            if (n == 0 || (n < 0 && WSAGetLastError() != WSAEWOULDBLOCK)) return -1;
            if (n > 0) { rx.insert(rx.end(), buf, buf + n); heard = GetTickCount(); }
        }
        return 0;
    }
    int Wait(Msg& m, DWORD ms) {
        const DWORD start = GetTickCount();
        while (Mine() && GetTickCount() - start < ms) if (int r = Read(m, 200)) return r;
        return 0;
    }
};

// 1 signed in, 0 try again later, -1 refused (the reason is in g_why).
int SignIn(Conn& c) {
    uint8_t secret[32] = {}, mine[16], proof[32];
    size_t secretLen;
    uint32_t profile, session;
    bool resume;
    {
        Lock l;
        resume = g_haveKey;
        profile = g_profile;
        session = resume ? g_session : 0;
        secretLen = resume ? 32 : std::strlen(g_ticket);
        std::memcpy(secret, resume ? static_cast<const void*>(g_key) : g_ticket, secretLen);
    }
    struct Wipe { uint8_t (&b)[32]; ~Wipe() { SecureZeroMemory(b, 32); } } wipe{secret};
    if (BCryptGenRandom(nullptr, mine, sizeof(mine), BCRYPT_USE_SYSTEM_PREFERRED_RNG)) return 0;
    Msg m;
    Out hello;
    hello.U16(eng::Bw() ? kWithEdition : kVersion).U8(resume).U32(profile).Raw(mine, 16).U32(session).S8("DS2Online 0.1");
    if (eng::Bw()) hello.U8(1);
    if (!c.Write(kHello, hello.v)) return 0;
    int r = c.Wait(m, 10000);
    if (r == 1 && m.type == kChallenge && m.data.size() == 16) {
        const Bytes theirs = m.data;
        if (!Hmac(secret, secretLen, Label("ds2world-auth-1").Raw(mine, 16).Raw(theirs.data(), 16).U32(profile).v, proof) || !c.Write(kAuth, Out().Raw(proof, 32).v)) return 0;
        r = c.Wait(m, 10000);
        if (r == 1 && m.type == kWelcome) {
            In in(m.data);
            const uint32_t s = in.U32();
            const Hash back = in.H();
            if (in.bad || !Hmac(secret, secretLen, Label("ds2world-srv-1").Raw(theirs.data(), 16).Raw(mine, 16).v, proof) || !Same(proof, back.b, 32)) {
                Set(Refused, "The world service could not prove who it is.");
                return -1;
            }
            Lock l;
            if (!resume) {
                Hmac(secret, secretLen, Label("ds2world-key-1").Raw(mine, 16).Raw(theirs.data(), 16).v, g_key);
                g_haveKey = true;
                SecureZeroMemory(g_ticket, sizeof(g_ticket));
            }
            g_session = s;
            ++g_signings;
            g_state = Online;
            g_in.push_back(m);
            return 1;
        }
    }
    if (r == 1 && m.type == kReject) {
        In in(m.data);
        const unsigned reason = in.U8();
        const std::string text = in.S16();
        ds2::log().Write("world: refused, reason %u: %s", reason, text.c_str());
        Set(Refused, text.empty() ? "The world service refused the sign-in." : text);
        return -1;
    }
    return 0;
}

DWORD WINAPI Thread(void* arg) {
    const LONG run = static_cast<LONG>(reinterpret_cast<intptr_t>(arg));
    WSADATA wd;
    WSAStartup(MAKEWORD(2, 2), &wd);
    int tries = 0;
    while (run == g_run) {
        std::string host;
        int port;
        bool known;
        { Lock l; host = g_host; port = g_port; known = g_haveKey; }
        Conn c;
        c.run = run;
        const bool open = c.Open(host, port);
        const int in = open ? SignIn(c) : 0;
        if (in < 0) return 0;
        if (in == 0) {
            ds2::log().Write("world: %s (%s:%d), attempt %d", open ? "no answer to the sign-in" : "no connection", host.c_str(), port, ++tries);
            if (!known && tries >= 2) { if (run == g_run) Set(Refused, "The online world cannot be reached at the moment."); return 0; }
            for (DWORD t = GetTickCount(); run == g_run && GetTickCount() - t < kRetryMs;) Sleep(100);
            continue;
        }
        tries = 0;
        ds2::log().Write("world: signed in at %s:%d (profile %u, session %u%s)", host.c_str(), port, g_profile, g_session, known ? ", resumed" : "");
        DWORD ping = GetTickCount();
        bool alive = true;
        while (alive && c.Mine()) {
            Msg m;
            for (;;) {
                { Lock l; if (g_out.empty()) break; m = std::move(g_out.front()); g_out.pop_front(); }
                if (!c.Write(m.type, m.data)) { alive = false; break; }
            }
            if (GetTickCount() - ping > kPingMs) { ping = GetTickCount(); alive = alive && c.Write(kPing, Out().U32(ping).v); }
            const int r = alive ? c.Read(m, 30) : -1;
            if (r < 0) break;
            if (r == 0 || m.type == kPong) continue;
            if (m.type == kPing) { c.Write(kPong, m.data); continue; }
            if (m.type == kReject) {
                In in2(m.data);
                in2.U8();
                Set(Refused, in2.S16());
                ds2::log().Write("world: the service ended the session: %s", Why().c_str());
                return 0;
            }
            Lock l;
            g_in.push_back(std::move(m));
        }
        if (run != g_run) {   // Close: what is still in the queue goes out first
            for (;;) {
                Msg m;
                { Lock l; if (g_out.empty() || g_state != Closed) break; m = std::move(g_out.front()); g_out.pop_front(); }
                if (!c.Write(m.type, m.data)) break;
            }
            shutdown(c.s, SD_SEND);
            return 0;
        }
        Set(Lost);
        ds2::log().Write("world: the connection was lost - trying to come back");
    }
    return 0;
}

}  // namespace

bool Hash::operator==(const Hash& o) const { return std::memcmp(b, o.b, 32) == 0; }
bool Hash::Zero() const { for (uint8_t x : b) if (x) return false; return true; }
std::string Hash::Hex() const { char s[65]; for (int i = 0; i < 32; ++i) sprintf_s(s + 2 * i, 3, "%02x", b[i]); return s; }
Out& Out::F32(float x) { uint32_t u; std::memcpy(&u, &x, 4); return U32(u); }
float In::F32() { const uint32_t u = U32(); float x; std::memcpy(&x, &u, 4); return x; }

void Connect(const std::string& host, int port, uint32_t profile, const char* ticket) {
    LONG run;
    {
        Lock l;
        g_in.clear(); g_out.clear();
        g_host = host; g_port = port; g_profile = profile; g_session = 0; g_haveKey = false; g_why.clear();
        strncpy_s(g_ticket, ticket, _TRUNCATE);
        g_state = Connecting;
        run = InterlockedIncrement(&g_run);
    }
    if (HANDLE h = CreateThread(nullptr, 0, Thread, reinterpret_cast<void*>(static_cast<intptr_t>(run)), 0, nullptr)) CloseHandle(h);
}
void Close() {
    Lock l;
    g_state = Closed;
    InterlockedIncrement(&g_run);
    g_haveKey = false;
    SecureZeroMemory(g_ticket, sizeof(g_ticket));
    SecureZeroMemory(g_key, sizeof(g_key));
    g_in.clear();
}
State Now() { Lock l; return g_state; }
std::string Why() { Lock l; return g_why; }
unsigned Signings() { Lock l; return g_signings; }
void Send(uint8_t type, const Out& o) { Lock l; if (g_state == Online || g_state == Connecting) g_out.push_back({type, o.v}); }
void Send(uint8_t type) { Send(type, Out()); }
bool Poll(Msg& m) { Lock l; if (g_in.empty()) return false; m = std::move(g_in.front()); g_in.pop_front(); return true; }

bool HubProof(uint32_t& profile, uint32_t& session, uint32_t counter, uint8_t (&proof)[16]) {
    Lock l;
    if (!g_haveKey || g_state != Online) return false;
    uint8_t full[32];
    if (!Hmac(g_key, 32, Label("ds2world-hub-1").U32(g_session).U32(counter).v, full)) return false;
    std::memcpy(proof, full, 16);
    profile = g_profile;
    session = g_session;
    return true;
}

Hash Sha256(const void* p, size_t n) {
    Hash h;
    Bytes d(static_cast<const uint8_t*>(p), static_cast<const uint8_t*>(p) + n);
    Hmac(nullptr, 0, d, h.b);
    return h;
}

}  // namespace world
