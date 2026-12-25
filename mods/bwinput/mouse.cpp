#include "mouse.h"
#include "../common/livefeature.h"
#include "../common/exclusive_cursor.h"

namespace bw {

namespace {

// --- Camera rotation: undo repackers' mouse hacks ------------------------------------------------------------
// Holding the middle button rotates the camera with the mouse "fixed": the game hides the cursor, and every frame
// the helper sub_614a72 puts it back at the window centre (SetCursorPos at 0x614b5a) while the mouse handler
// (0x612618..) turns the distance from the centre into rotation. Some Broken World downloads carry hand edits on
// top of the crack that break this: the SetCursorPos call NOP'd and the "distance from centre" branch at 0x612622
// forced off (so the distance keeps growing and the camera spins far too fast), and the cursor-hiding calls
// (ShowCursor, 0x613adb and 0x617509) skipped. The unmodified crack and the Steam game do none of this, and
// DS2Widescreen handles the recentring in a borderless window. Each edit is undone only where the exe holds
// exactly that edit (checked with the instruction bytes around it). The two ShowCursor edits are the exception in the game's own
// exclusive fullscreen: there they are what brings the mouse pointer back (Windows 10+ shows none otherwise), so they stay
// ([Display] ExclusiveCursor, mods/common/exclusive_cursor.h, which DS2Widescreen also applies to an exe that lacks them).
// They are not the camera drag's pointer hiding (the main loop's start and the activation handler).
struct JumpRevert {
    DWORD va;
    BYTE jcc;          // the original conditional jump opcode (74 je / 75 jne), now EB jmp
    bool pointerFix;   // also one of the two edits [Display] ExclusiveCursor wants (common/exclusive_cursor.h)
};
constexpr JumpRevert kMouseJumps[] = {
    {0x612622, 0x74, false},   // mouse handler: use the distance from the centre when the mouse is fixed
    {0x613adb, 0x75, true},    // activation: show/hide the cursor
    {0x617509, 0x74, true},    // start of the main loop: hide the cursor in fullscreen
};
constexpr DWORD kRecenterCall = 0x614b5a;   // "push eax; call [SetCursorPos]; mov al,[ebp-1]; leave"


char g_iniPath[MAX_PATH];
bool g_edited = false;   // the exe carries an edit that is ours to undo

void UndoMouseEdits() {
    const ds2::Ini ini(g_iniPath);
    int restored = 0;
    // The exclusive-fullscreen pointer needs the two cursor-hiding edits (they are what brings the pointer back there): DS2Widescreen
    // skips them in the clean exe, and an exe that already carries them keeps them, when the game can be in exclusive fullscreen.
    char mode[32];
    ini.String("Display", "Mode", "borderless", mode, sizeof(mode));
    const bool keepPointer = ds2::excursor::Applies(ini.Bool("Display", "ExclusiveCursor", true), mode, GetCommandLineA());
    for (const JumpRevert& j : kMouseJumps) {
        auto at = reinterpret_cast<const BYTE*>(j.va);
        if (j.pointerFix && keepPointer) {
            ds2::log().Detail("Broken World: mouse edit @%08lX kept for the exclusive-fullscreen pointer ([Display] ExclusiveCursor)", j.va);
            continue;
        }
        if (at[-2] == 0x85 && at[-1] == 0xC0 && at[0] == 0xEB) {   // test eax,eax; jmp (edited)
            g_edited = true;
            const BYTE jmp = 0xEB;
            restored += ds2::PatchBytes(j.va, &jmp, &j.jcc, 1, "Broken World: undo a repacker's mouse edit") ? 1 : 0;
        }
    }
    auto call = reinterpret_cast<const BYTE*>(kRecenterCall);
    const BYTE nops[6] = {0x90, 0x90, 0x90, 0x90, 0x90, 0x90};
    DWORD slot = ds2::ImportSlot("USER32.dll", "SetCursorPos");
    if (slot && call[-1] == 0x50 && std::memcmp(call, nops, 6) == 0 && call[6] == 0x8A && call[7] == 0x45 &&
        call[8] == 0xFF && call[9] == 0xC9) {
        BYTE patch[6] = {0xFF, 0x15};   // call dword ptr [SetCursorPos]
        std::memcpy(patch + 2, &slot, 4);
        g_edited = true;
        restored += ds2::PatchBytes(kRecenterCall, nops, patch, 6, "Broken World: restore the camera's cursor recentring") ? 1 : 0;
    }
    ds2::log().Write("Broken World: %d repacker mouse edit(s) undone", restored);
}

ds2::LiveFeature g_mouse("BrokenWorld", "RestoreMouse", UndoMouseEdits);

}  // namespace

void RestoreMouse(const ds2::Ini& ini) {
    lstrcpynA(g_iniPath, ini.Path(), MAX_PATH);
    g_mouse.Start(ini.Bool("BrokenWorld", "RestoreMouse", true));
}

int ApplyLiveMouse(const char* value) {
    const int r = ds2::LiveFeature::Apply("BrokenWorld", "RestoreMouse", value);
    return r < 0 && !g_edited ? 1 : r;   // an exe without such edits: nothing to switch
}

}  // namespace bw
