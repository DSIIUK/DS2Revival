// A word before somebody makes an account: which password to choose. "New Account" of the game's GameSpy sign-in opens its screen "gamespy_new_account" with the script
// call UIShell.ShowInterfaceOnTop; our box opens in front of it, before anything is typed.
//
// Why: the game sends a new password scrambled with a fixed key (server/ds2master/gp.py, passwordenc), so whoever sees the traffic can read it, and its sign-in to the online vault
// proves the password itself (gstats authp: md5 of the password and a number), so a server has to keep it readable. Neither can be changed without changing every player's game.
// The server has no way to reset one, as e-mail addresses are never confirmed.
#include "../multiplayer/multiplayer.h"
#include "../common/menubox.h"
#include <cstring>

namespace mp {
namespace {

constexpr char kScreen[] = "gamespy_new_account";
constexpr wchar_t kTitle[] = L"Choose a throwaway password";
constexpr wchar_t kText[] =
    L"Make up a random password that you use nowhere else.\n\n"
    L"This sign-in is GameSpy's from 2005 and not secure. Others can read the password on its way, and our server has to store it in a form that can be read.\n\n"
    L"Write it down: a lost password cannot be reset.";

using ShowOnTop_t = void(__fastcall*)(void* shell, void* edx, const char* const* name);
ShowOnTop_t g_showOnTop;

void __fastcall HookShowOnTop(void* shell, void* edx, const char* const* name) {
    const bool ours = name && *name && !_stricmp(*name, kScreen);
    g_showOnTop(shell, edx, name);
    if (ours) ds2::log().Write(ds2::menubox::Show(kTitle, kText) ? "sign-up: the player was told to use a password of its own" : "sign-up: FAIL no message box here, the player was not told");
}

}  // namespace

void InstallSignUpNotice() {
    static constexpr BYTE kHead[] = {0x55, 0x8b, 0xec, 0x51, 0xd9, 0xee};
    const DWORD site = reinterpret_cast<DWORD>(GetProcAddress(GetModuleHandleA(nullptr), "?ShowInterfaceOnTop@UIShell@@QAEXABV?$gpbstring@D@@@Z"));
    if (!site) { ds2::log().Write("SKIP sign-up notice: the game's function was not found"); return; }
    g_showOnTop = reinterpret_cast<ShowOnTop_t>(ds2::DetourOrChain(site, kHead, sizeof(kHead), reinterpret_cast<void*>(HookShowOnTop), "sign-up: a word about passwords"));
}

}  // namespace mp
