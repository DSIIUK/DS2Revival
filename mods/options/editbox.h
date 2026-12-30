#pragma once

namespace options {
// The game's edit box (UIEditBox) scrolls a text that is too wide for it 8 characters at a time, also when fewer than 8 are left: the rest of the
// text then has a negative length and the game crashes while drawing it. GuardEditBoxScroll closes that hole; false = the code was not found.
bool GuardEditBoxScroll();
// The width of a text in an edit box's own font, in interface units; 0 = not known (no guard, or the box has no font yet).
int EditTextWidth(void* editBox, const char* text);
int FontTextWidth(void* font, const char* text);   // the same in any font of the game
}  // namespace options
