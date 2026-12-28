// DS2Fixes: Broken World's main menu does not wait for the look-up of a nonsense host name ([Fixes] FastStart).
//
// Every time the main menu opens the game starts GameSpy's availability check (Broken World 0x5a6ac9, Steam 0x596cf4): it builds the name
// "dsiege2.available.gamespy.com" on the stack, unless another host is set, and looks it up. In the Broken World exe that runs without the disc
// the jump over the building (jne, 75 14) was made unconditional (EB 14), so the name is never built and whatever the stack held is looked up.
// The name server refuses that at once, but Windows then asks the local network (LLMNR, NetBIOS) and waits: 2.7 s on the main thread, in
// which nothing is drawn. Afterwards the function returns without having started a check.
//
// Here it returns at once when no other host is set: the same result without the wait. The new code stands in the bytes that the unconditional
// jump left unused. An exe with the original jump (Steam, the disc's) does not have the pattern and is left alone.
#include "../common/plugin.h"

namespace {

//   cmp [ebp-4],0; jmp +14h; push [ebp+8]; push "%s.available.gamespy.com"; lea eax,[ebp-50h]; push eax; call sprintf; add esp,0Ch;
//   cmp [ebp-4],0; je +9; mov [ebp-64h],the other host; jmp +6; lea eax,[ebp-50h]; mov [ebp-64h],eax
constexpr char kPattern[] = "83 7D FC 00 EB 14 FF 75 08 68 ?? ?? ?? ?? 8D 45 B0 50 E8 ?? ?? ?? ?? 83 C4 0C 83 7D FC 00 74 09 C7 45 9C ?? ?? ?? ?? EB 06 8D 45 B0 89 45 9C";
constexpr DWORD kJump = 4, kSecondTest = 0x1A;   // from the pattern's start
constexpr BYTE kJumpBytes[] = {0xEB, 0x14, 0xFF, 0x75, 0x08, 0x68};
// further on, after the look-up: mov [ebp-8],eax; cmp [ebp-8],0; jne +5; jmp <the end of the function>
constexpr DWORD kFailed = 0x44;
constexpr BYTE kFailedBytes[] = {0x89, 0x45, 0xF8, 0x83, 0x7D, 0xF8, 0x00, 0x75, 0x05, 0xE9};

}  // namespace

void InstallAvailableCheck() {
    if (ds2::ExeKind() != ds2::Exe::BrokenWorld) return;
    const DWORD at = ds2::FindUnique(kPattern);
    if (!at) return;   // the original jump: the name is built
    const DWORD failed = at + kFailed, site = at + kJump;
    if (std::memcmp(reinterpret_cast<const void*>(failed), kFailedBytes, sizeof(kFailedBytes)) != 0) {
        ds2::log().Write("SKIP FastStart, nonsense host name: the code behind the look-up is different (%08lX)", at);
        return;
    }
    LONG rel;
    std::memcpy(&rel, reinterpret_cast<const void*>(failed + sizeof(kFailedBytes)), 4);
    const DWORD end = failed + sizeof(kFailedBytes) + 4 + static_cast<DWORD>(rel);
    // je <end>; jmp <the second test>
    BYTE code[8] = {0x0F, 0x84, 0, 0, 0, 0, 0xEB, static_cast<BYTE>(kSecondTest - kJump - 8)};
    const DWORD over = end - (site + 6);
    std::memcpy(code + 2, &over, 4);
    BYTE before[8];
    std::memcpy(before, reinterpret_cast<const void*>(site), 8);
    if (std::memcmp(before, kJumpBytes, sizeof(kJumpBytes)) != 0) return;
    ds2::PatchBytes(site, before, code, sizeof(code), "no look-up of a nonsense host name in the main menu");
}
