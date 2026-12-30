// The hero editor's window, made of the game's own frames, buttons and fonts (gamegui.h), over the options menu. What is chosen in it is only a plan:
// "Review changes" lists it, and the answer to that list changes the hero (hero.h). In the main menu it shows the copies of the saves alone.
#pragma once
#include <windows.h>

namespace options {

bool IsHeroButton(int row);          // the row that opens it (settings_table.h)
const char* HeroGrey();              // why it cannot be opened now (null = it can)
void OpenHeroWindow();
bool HeroWindowUp();
bool HeroMessage(UINT m, WPARAM w, LPARAM l);   // from the game's window, before the game sees it; true = it is not for the game
void HeroTick();
void HeroTest(const char* cmd);      // tests only

}  // namespace options
