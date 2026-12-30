// What all players of the MMO have together besides seeing each other (shared.cpp, docs/mmo/world-protocol.md): world events - a monster whose one life
// everybody in the region takes from, each on a copy in the own world - and the time of day.
#pragma once
#include "world.h"
#include <string>

namespace shared {

void Event(world::In& in, const std::string& region);        // messages of the service; region: where the player is now
void Clock(world::In& in, bool use);
void Tick(const std::string& region);                        // in the world, every frame
void Stop();                                                 // out of the world: the copies go, the game's own time comes back

}  // namespace shared
