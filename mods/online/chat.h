// Text of the MMO in the game's own chat line (chat.cpp): what is typed in the console (Enter) goes to the other players instead of only to this screen, and
// what the world service sends is shown there.
#pragma once
#include <string>

namespace chat {

bool Install();              // false: not the expected code, the console stays as it is
void Show(const std::string& utf8, unsigned argb);
enum : unsigned { kSpeech = 0xffffffff, kWorld = 0xffffd080, kInfo = 0xff99ffcc, kEvent = 0xffff9060 };

}  // namespace chat
