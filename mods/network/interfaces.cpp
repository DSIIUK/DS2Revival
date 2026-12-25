#include "../multiplayer/multiplayer.h"
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace mp {

bool TestLoopback() {
    char flag[32] = {};
    return GetEnvironmentVariableA("DS2DEV_DOCS", nullptr, 0) &&
        GetEnvironmentVariableA("DS2DEV_LOOPBACK", flag, sizeof(flag)) && flag[0] == '1';
}

// 1 = 127.0.0.1; "127.x.y.z" gives each private instance its own loopback address (two-instance tests).
unsigned long TestLoopbackNet() {
    char flag[32] = {};
    GetEnvironmentVariableA("DS2DEV_LOOPBACK", flag, sizeof(flag));
    unsigned a, b, c, d;
    if (!std::strncmp(flag, "127.", 4) && sscanf_s(flag, "%u.%u.%u.%u", &a, &b, &c, &d) == 4 && b < 256 && c < 256 && d < 256)
        return htonl((a << 24) | (b << 16) | (c << 8) | d);
    return htonl(INADDR_LOOPBACK);
}

bool PrimaryIPv4(in_addr* out) {
    if (TestLoopback()) { out->s_addr = TestLoopbackNet(); return true; }
    SOCKET s = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (s == INVALID_SOCKET) return false;
    sockaddr_in probe{};
    probe.sin_family = AF_INET;
    probe.sin_port = htons(9);
    probe.sin_addr.s_addr = htonl(0xC0000201);  // 192.0.2.1 (TEST-NET-1): only a route lookup, nothing is sent
    sockaddr_in local{};
    int len = sizeof(local);
    bool ok = connect(s, reinterpret_cast<sockaddr*>(&probe), sizeof(probe)) == 0 &&
              getsockname(s, reinterpret_cast<sockaddr*>(&local), &len) == 0;
    closesocket(s);
    if (ok) *out = local.sin_addr;
    return ok;
}

}  // namespace mp
