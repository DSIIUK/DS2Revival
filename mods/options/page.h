#pragma once
#include "../common/plugin.h"

namespace options {
bool Init(const char* ini);
void OnFrame(HWND window);
bool Asleep();   // neither the Options menu nor the main menu is on the screen: nothing here is urgent

}  // namespace options
