// The connection to the world service (docs/mmo/world-protocol.md): one TCP connection on a thread of its own, messages to and from the game's main thread
// through two queues. Knows how to sign in with the game's login ticket, to resume after a dropped connection and to keep the connection alive; what the
// messages mean is the business of its user (mmo.cpp).
#pragma once
#include <cstdint>
#include <string>
#include <vector>

namespace world {

enum Type : uint8_t {
    kHello = 1, kChallenge = 2, kAuth = 3, kWelcome = 4, kReject = 5, kPing = 6, kPong = 7,
    kCharEnter = 10, kCharInfo = 11, kPlace = 12, kPartyPut = 13, kPartyAck = 14, kPartyGet = 15, kPartyData = 16,
    kChat = 20, kChatLine = 21, kNotice = 22,
    kRegion = 30, kRegionInfo = 31, kWho = 33, kPlayers = 34,
    kEvent = 40, kEventHit = 41, kPerson = 45, kPersonAnswer = 46, kClock = 50,
};
using Bytes = std::vector<uint8_t>;
struct Hash { uint8_t b[32] = {}; bool operator==(const Hash& o) const; bool operator!=(const Hash& o) const { return !(*this == o); } bool Zero() const; std::string Hex() const; };

// Little-endian reader and writer of a payload; a read past the end sets bad and gives zeros.
struct Out {
    Bytes v;
    Out& U8(unsigned x) { v.push_back(static_cast<uint8_t>(x)); return *this; }
    Out& U16(unsigned x) { return U8(x).U8(x >> 8); }
    Out& U32(uint32_t x) { return U16(x & 0xffff).U16(x >> 16); }
    Out& F32(float x);
    Out& Raw(const void* p, size_t n) { const uint8_t* b = static_cast<const uint8_t*>(p); v.insert(v.end(), b, b + n); return *this; }
    Out& S8(const std::string& s) { const size_t n = s.size() < 255 ? s.size() : 255; return U8(static_cast<unsigned>(n)).Raw(s.data(), n); }
    Out& S16(const std::string& s) { const size_t n = s.size() < 4000 ? s.size() : 4000; return U16(static_cast<unsigned>(n)).Raw(s.data(), n); }
};
struct In {
    const uint8_t* p;
    size_t n;
    bool bad = false;
    explicit In(const Bytes& b) : p(b.data()), n(b.size()) {}
    const uint8_t* Take(size_t k) { if (k > n) { bad = true; n = 0; return nullptr; } const uint8_t* r = p; p += k; n -= k; return r; }
    unsigned U8() { const uint8_t* b = Take(1); return b ? b[0] : 0; }
    unsigned U16() { const uint8_t* b = Take(2); return b ? b[0] | b[1] << 8 : 0; }
    uint32_t U32() { const uint32_t lo = U16(); return lo | static_cast<uint32_t>(U16()) << 16; }
    float F32();
    std::string Str(size_t k) { const uint8_t* b = Take(k); return b ? std::string(reinterpret_cast<const char*>(b), k) : std::string(); }
    std::string S8() { return Str(U8()); }
    std::string S16() { return Str(U16()); }
    Hash H() { Hash h; if (const uint8_t* b = Take(32)) for (int i = 0; i < 32; ++i) h.b[i] = b[i]; return h; }
};

struct Msg { uint8_t type; Bytes data; };

enum State { Closed, Connecting, Online, Lost, Refused };   // Lost: was online, trying to come back by itself

// Starts signing in with the GP identity (profile id + login ticket). The ticket is kept in memory until the service has answered, then wiped.
void Connect(const std::string& host, int port, uint32_t profile, const char* ticket);
void Close();                       // says nothing more to the service and ends the thread
State Now();
std::string Why();                  // text of the last refusal or connection error
constexpr uint32_t kMaxParty = 99 * 0x3c00;      // the largest party the vault can hold: the game stores fewer than 100 records of 0x3c00 bytes
unsigned Signings();                // counts WELCOMEs: a changed number = the connection is new, tell the service again who and where you are
void Send(uint8_t type, const Out& payload);
void Send(uint8_t type);
bool Poll(Msg& m);                  // next message for the main thread

// For the ghost hub (UDP HELLO_AUTH): profile, session, and the first 16 bytes of the HMAC over a counter. False when there is no session.
bool HubProof(uint32_t& profile, uint32_t& session, uint32_t counter, uint8_t (&proof)[16]);

Hash Sha256(const void* p, size_t n);

}  // namespace world
