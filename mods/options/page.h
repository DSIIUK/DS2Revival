#pragma once
#include "../common/plugin.h"

namespace options {
bool Init(const char* ini);
bool SearchKey();   // Ctrl+F: the search box takes the keyboard; false = the page is not up
void OnFrame(HWND window);
bool Asleep();   // neither the Options menu nor the main menu is on the screen: nothing here is urgent

}  // namespace options
