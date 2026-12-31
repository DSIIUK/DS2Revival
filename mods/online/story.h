// The world a character enters for the first time knows what the character has done already (story.cpp).
#pragma once

namespace story {

void Enter();                // while a world loads: both quest books are read, no object of the map is there yet
void Tick();                 // in the world, every frame

}  // namespace story
