// Which party vault the game's lobby works with. The MMO has characters of its own (docs/mmo/world-protocol.md, "The MMO's own characters"), kept by a second storage
// service on the port after the world service's. While the player is on the way into the MMO, the game's own Party Selection, its page for new heroes and its Delete talk to
// that service, and the files they download go to Save\OnlineWorld\lobby. The GameSpy Vault and Save\Gamespy are not touched; the other way round, ordinary multiplayer never
// gets to see a character of the MMO.
#pragma once
#include "../common/plugin.h"
#include <string>

namespace storage {

bool Install(const std::string& host, int port);     // host and port of the MMO's storage service; false: not possible, nothing may be used
void Use(bool mmo);                                  // which vault from now on; every frame, main thread
bool Mmo();

}  // namespace storage
