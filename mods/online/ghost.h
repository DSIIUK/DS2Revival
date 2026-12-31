// The other players of the MMO as local ghost objects (ghost.cpp, docs/mmo/ghost-protocol.md), and their names over their heads.
#pragma once
#include <cstdint>
#include <string>

namespace ghosts {

// In the world: shows the own hero to the others and the others here, over the hub at host:port (UDP). id: the profile the world session belongs to
// (world::HubProof signs the way in). Stop says goodbye and takes the ghosts out of the world.
void Start(uint32_t id, const std::string& name, const std::string& host, int port);
void Stop();

int Shown();                 // how many ghosts stand in this world now

// For the world events (shared.cpp) and the service's own people (people.cpp), who come into the world the same way.
const void* Monster(const char* model, uint32_t node, float x, float y, float z);      // an ordinary enemy at that place; nullptr: its ground is not loaded, or no such template
const void* Person(const char* model, uint32_t node, float x, float y, float z, float heading);      // somebody whom nobody can hurt, looking that way
void Remove(const void* goid);
void* Hero();

}  // namespace ghosts
