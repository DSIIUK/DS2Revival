// Shared between the DS2Multiplayer translation units.
#pragma once
#include <winsock2.h>
#include "../common/patch.h"

namespace mp {

// This PC's main IPv4 address (the adapter that holds the default route).
bool PrimaryIPv4(in_addr* out);

// The replacement server ([Network] Server); empty if none.
const char* ServerName();

// DirectPlay relay (relay.cpp): tunnels joiners to hosts they cannot reach directly.
void InstallRelay(const ds2::Ini& ini);

}  // namespace mp
