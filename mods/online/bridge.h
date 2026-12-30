// Lifts and moving bridges in the MMO (bridge.cpp): every game runs its own, so a person on one of them needs more than a place on it.
#pragma once
#include <cstdint>

namespace bridge {

bool Install();              // false: something of the game was not found, people on bridges are shown as before

// Sender. A place on a lift or moving bridge becomes the same place seen from the nearest landing, which stands still. True: changed; moving: it is on its way.
bool FromLanding(uint32_t* node, float* at, float& heading, bool& moving);

// Watcher, once per frame and person. A person who starts to cross in a town takes this game's own bridge along, when one waits at the same place and nobody
// of the own party stands on it: the place becomes one on that bridge. True: the person stands on something that moves and does not walk.
bool Ride(uint32_t id, bool crossing, bool town, uint32_t* node, float* at, float& heading);
void Forget();               // the world is left

}  // namespace bridge

// The world space both frames are placed in (ghost.cpp). False: a node is not loaded.
namespace frames {
bool Placed(uint32_t node);   // it belongs to the world around the hero, not only to what is loaded
bool World(const uint32_t* node, const float* at, float* out);
bool Into(const uint32_t* frame, const uint32_t* node, float* at, float& heading);     // the place and the heading of a node in the frame of another one
}
