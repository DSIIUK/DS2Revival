// The one hook on the engine's effect loader, shared by everything that changes a stock effect's text on its way to the Direct3D effect compiler
// (glow.cpp, shadows.cpp). Nothing is written to disk and no game file changes.
#pragma once
#include <string>

namespace gfx::effecttext {

// Looks at one effect's text. Returns the text to use instead, or an empty string to leave it alone. Called on the thread that loads the effects.
using Patch_t = std::string (*)(const char* source, unsigned length);

// Adds a patcher (once per function) and puts the hook in with the first one. False = the loader was not found; the game's effects stay as they are.
bool Add(Patch_t patch);

}  // namespace gfx::effecttext
