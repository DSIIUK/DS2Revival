// People of the online world that no map knows (people.cpp, docs/mmo/server-npcs.md): the world service says who stands where, what they say and what can be answered,
// and every game puts them into its own world. Another person, or other words, is a change on the server; nothing here has to be updated for it.
#pragma once
#include "world.h"
#include <string>

namespace people {

bool Install();                                              // the two places where the game asks for words and hears an answer; false: nobody comes
void Person(world::In& in);                                  // message of the service: somebody is there, says other words now, or is gone
void Tick(const std::string& region);                        // in the world, every frame; region: where the player is now
void Leave();                                                // before the world is saved: they are not a part of it, and come back by themselves
void Stop();                                                 // out of the world

}  // namespace people
