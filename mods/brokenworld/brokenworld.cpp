// DS2BrokenWorld.asi - Dungeon Siege II: Broken World next to the Steam game, without a registry script, and
// Steam-made heroes imported into it. Delete the .asi to turn it off.
//
// The expansion is its own exe (v2.30.0.4277). Layout: <Dungeon Siege 2>/Broken World/DungeonSiege2.exe
// with its Resources/x*.ds2res and Maps/x*.ds2map; the base game's resources come from the parent folder,
// which we hand to it as the (virtual) DS2 install directory - no registry script needed.
// The Steam exe starts it automatically when that folder exists ([BrokenWorld] Launch=auto; hold Shift
// while starting, or set Launch=off, for the original game).
#include "../common/plugin.h"
#include "../common/vreg.h"
#include <intrin.h>
#include "cpuid_sites.h"

namespace {

// --- Install paths --------------------------------------------------------------------------------------
// Broken World finds the base game through AppPath / InstallationDirectory of the DS2 install key ("In order to
// play Dungeon Siege 2: Broken World, you must first install the full version of Dungeon Siege 2"; config var
// ds2_install_path -> %ds2_install_path%/Resources and /Maps) and itself through AppPath of its own key. Steam
// installs have neither; served when the real values are missing (mods/common/vreg.h).
char g_ds2Dir[MAX_PATH];   // the base game
char g_bwDir[MAX_PATH];    // Broken World's own folder

LSTATUS ServeInstallPaths(HKEY key, const char* name, LPDWORD type, LPBYTE data, LPDWORD size) {
    if (_stricmp(name, "AppPath") != 0 && _stricmp(name, "InstallationDirectory") != 0) return ERROR_FILE_NOT_FOUND;
    const char* dir = key == ds2::vreg::kBwKey ? g_bwDir : g_ds2Dir;
    return dir[0] ? ds2::vreg::ServeString(dir, type, data, size) : ERROR_FILE_NOT_FOUND;
}

// Broken World reads a party's party_info.ds2 only if its format version is 0x3d (DS2 retail), 0x3f (its own)
// or the value of a crack-relocated constant at 0x17ffac8 that the crack left at 0 (only reference: the check
// "cmp eax,[0x17ffac8]" at 0x1811c62). The Steam v2.3 base game saves format 0x3e (party writer sub_41724b),
// so every Steam-made party failed to convert or import ("Failed to transfer vaulted character file ...
// corrupted"). Fill the constant with 0x3e.
constexpr DWORD kBwPartyVersionCheck = 0x1811c57;
constexpr BYTE kBwPartyVersionCheckBytes[] = {0x83, 0xF8, 0x3D, 0x89, 0x87, 0x98, 0x00, 0x00, 0x00, 0x74, 0x2D,
                                             0x3B, 0x05, 0xC8, 0xFA, 0x7F, 0x01, 0x74, 0x25, 0x83, 0xF8, 0x3F};
constexpr DWORD kBwPartyVersionSlot = 0x17ffac8;
constexpr DWORD kSteamPartyVersion = 0x3e;

void AcceptSteamParties(const ds2::Ini& ini) {
    if (!ini.Bool("BrokenWorld", "AcceptSteamParties", true)) return;
    if (std::memcmp(reinterpret_cast<const void*>(kBwPartyVersionCheck), kBwPartyVersionCheckBytes,
                    sizeof(kBwPartyVersionCheckBytes)) != 0) {
        ds2::log().Write("SKIP Broken World: party format check not found (different exe?)");
        return;
    }
    const DWORD zero = 0;
    ds2::PatchBytes(kBwPartyVersionSlot, &zero, &kSteamPartyVersion, sizeof(DWORD),
                    "Broken World: accept party format 0x3e (Steam DS2 characters)");
}

// After the format check, Broken World compares the party's content_crc (CRC of the game data it was saved
// with) against what it knows (check at 0x41495a = jmp [0x17feef8], __thiscall(crc) -> bool, in the protected
// section). Steam v2.3 parties carry the Steam data's CRC 0xD4EE6791, which a 2006 exe cannot know. Wrap the
// check: also accept the CRCs in [BrokenWorld] AcceptContentCrcs (hex, comma separated).
// The slot is lazily bound: at start-up it holds a crack resolver stub (0x1871150 in the file) that, on the first
// call, writes the real function's address (0x181d35a) into the slot - over our wrapper - so only the first party
// read was ever wrapped. After every call the wrapper adopts whatever the slot now holds and puts itself back.
constexpr DWORD kBwContentCheckStub = 0x41495a;
constexpr BYTE kBwContentCheckStubBytes[] = {0xFF, 0x25, 0xF8, 0xEE, 0x7F, 0x01};
constexpr DWORD kBwContentCheckSlot = 0x17feef8;
using ContentCheck_t = bool(__fastcall*)(void* self, void* edx, DWORD crc);
ContentCheck_t g_bwContentCheck;
DWORD g_extraCrcs[8];
int g_extraCrcCount;

bool __fastcall BwContentCheck(void* self, void* edx, DWORD crc);

void RehookContentCheck() {
    auto slot = reinterpret_cast<DWORD*>(kBwContentCheckSlot);
    DWORD mine = reinterpret_cast<DWORD>(BwContentCheck), now = *slot;
    if (now == mine) return;
    g_bwContentCheck = reinterpret_cast<ContentCheck_t>(now);
    DWORD old;
    if (!VirtualProtect(slot, 4, PAGE_EXECUTE_READWRITE, &old)) return;
    InterlockedCompareExchange(reinterpret_cast<volatile LONG*>(slot), static_cast<LONG>(mine), static_cast<LONG>(now));
    VirtualProtect(slot, 4, old, &old);
}

bool __fastcall BwContentCheck(void* self, void* edx, DWORD crc) {
    bool known = g_bwContentCheck(self, edx, crc);
    RehookContentCheck();
    if (known) return true;
    for (int i = 0; i < g_extraCrcCount; ++i)
        if (crc == g_extraCrcs[i]) {
            ds2::log().Write("Broken World: party content CRC %08lX accepted (base game data)", crc);
            return true;
        }
    ds2::log().Write("Broken World: party content CRC %08lX not accepted", crc);
    return false;
}

void AcceptSteamContentCrc(const ds2::Ini& ini) {
    char list[256];
    ini.String("BrokenWorld", "AcceptContentCrcs", "D4EE6791", list, sizeof(list));
    char* ctx = nullptr;
    for (char* tok = strtok_s(list, ", ", &ctx); tok && g_extraCrcCount < 8; tok = strtok_s(nullptr, ", ", &ctx))
        g_extraCrcs[g_extraCrcCount++] = std::strtoul(tok, nullptr, 16);
    if (!g_extraCrcCount) return;
    if (std::memcmp(reinterpret_cast<const void*>(kBwContentCheckStub), kBwContentCheckStubBytes,
                    sizeof(kBwContentCheckStubBytes)) != 0) {
        ds2::log().Write("SKIP Broken World: content CRC check stub not found (different exe?)");
        return;
    }
    DWORD orig = *reinterpret_cast<const DWORD*>(kBwContentCheckSlot);
    g_bwContentCheck = reinterpret_cast<ContentCheck_t>(orig);
    ds2::PatchPointer(kBwContentCheckSlot, orig, reinterpret_cast<void*>(BwContentCheck),
                      "Broken World: accept the Steam base game's content CRC for imported parties");
}

using LaunchGetCommandLineA_t = LPSTR(WINAPI*)();
LaunchGetCommandLineA_t g_launchGetCommandLineA;
char g_bwExe[MAX_PATH];

// First GetCommandLineA call = CRT start-up of the Steam exe (loader lock released, no game code run yet).
LPSTR WINAPI LaunchBrokenWorld() {
    LPSTR cmd = g_launchGetCommandLineA();
    static bool done = false;
    if (done) return cmd;
    done = true;
    const char* args = cmd;   // the arguments without the exe path
    if (*args == '"') {
        args = std::strchr(args + 1, '"');
        args = args ? args + 1 : "";
    } else {
        while (*args && *args != ' ') ++args;
    }
    char line[4096], dir[MAX_PATH];
    sprintf_s(line, "%c%s%c%s", 34, g_bwExe, 34, args);
    strcpy_s(dir, g_bwExe);
    if (char* s = std::strrchr(dir, 92)) *s = 0;
    STARTUPINFOA si{sizeof(si)};
    PROCESS_INFORMATION pi{};
    if (CreateProcessA(g_bwExe, line, nullptr, nullptr, FALSE, 0, nullptr, dir, &si, &pi)) {
        ds2::log().Write("started Broken World (pid %lu): %s", pi.dwProcessId, line);
        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);
        ExitProcess(0);
    }
    ds2::log().Write("could not start Broken World (%lu); running the original game", GetLastError());
    return cmd;
}

void SetupBrokenWorldLauncher(const ds2::Ini& ini) {
    char mode[16], dir[MAX_PATH];
    ini.String("BrokenWorld", "Launch", "auto", mode, sizeof(mode));
    if (_stricmp(mode, "off") == 0) return;
    ds2::ExeDir(dir, sizeof(dir));
    sprintf_s(g_bwExe, "%s%cBroken World%cDungeonSiege2.exe", dir, 92, 92);
    if (!ds2::FileExists(g_bwExe)) return;
    if (GetAsyncKeyState(VK_SHIFT) < 0) {
        ds2::log().Write("Broken World found, Shift held: starting the original game");
        return;
    }
    g_launchGetCommandLineA = static_cast<LaunchGetCommandLineA_t>(ds2::HookImport(
        "KERNEL32.dll", "GetCommandLineA", reinterpret_cast<void*>(LaunchBrokenWorld), "GetCommandLineA (Broken World launcher)"));
}

// --- Frame rate: CPUID under a hypervisor -------------------------------------------------------------------
// Broken World's crack kept SecuROM's code virtual machine in its rebuilt .rld section, and the game calls
// protected functions every frame (world update). Each VM dispatcher executes CPUID leaf 1 as filler: the result
// is thrown away ("mov eax,1; push ebx; cpuid; mov eax,0xf41; pop ebx; mov cl,al", junk interleaved). On bare
// metal CPUID costs ~100 cycles, but whenever Windows runs its hypervisor (Memory Integrity / VBS, Hyper-V, WSL2,
// Docker, Virtual Machine Platform, Windows Sandbox...) every CPUID traps to it: measured ~400 ns each, and 76% of
// the main thread's samples sat right after one (in the jail, ~45 fps instead of 100+). That is why turning off
// Memory Integrity helps some players and not others (anything else may keep the hypervisor running).
// Each dispatcher CPUID (tools/bw_cpuid_sites.py -> cpuid_sites.h; CRC-checked) jumps to a stub that returns the
// leaf-1 values read once at start-up - exactly what the hardware returns - and runs a real CPUID for any other
// leaf. Flags are preserved; the instructions displaced by the 5-byte jump run in the stub.
DWORD Crc32(const BYTE* p, size_t n) {
    DWORD c = 0xFFFFFFFF;
    for (size_t i = 0; i < n; ++i) {
        c ^= p[i];
        for (int k = 0; k < 8; ++k) c = (c >> 1) ^ (0xEDB88320 & (0 - (c & 1)));
    }
    return ~c;
}

void FastCpuid(const ds2::Ini& ini) {
    if (!ini.Bool("BrokenWorld", "FastCpuid", true)) return;
    int leaf1[4];
    __cpuid(leaf1, 1);
    constexpr size_t kStub = 64, kSites = sizeof(kCpuidSites) / sizeof(kCpuidSites[0]);
    auto pool = static_cast<BYTE*>(VirtualAlloc(nullptr, kSites * kStub, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE));
    if (!pool) return;
    int patched = 0, skipped = 0;
    for (size_t i = 0; i < kSites; ++i) {
        const CpuidSite& site = kCpuidSites[i];
        auto at = reinterpret_cast<BYTE*>(site.va);
        if (site.span > 16 || Crc32(at, site.span) != site.crc) {
            ++skipped;
            continue;
        }
        BYTE* stub = pool + i * kStub;
        BYTE* p = stub;
        auto put32 = [&p](DWORD v) { std::memcpy(p, &v, 4); p += 4; };
        *p++ = 0x9C;                                   // pushfd
        *p++ = 0x83, *p++ = 0xF8, *p++ = 0x01;         // cmp eax, 1
        *p++ = 0x75;                                   // jne other_leaf
        BYTE* toOther = p++;
        *p++ = 0x9D;                                   // popfd
        *p++ = 0xB8, put32(static_cast<DWORD>(leaf1[0]));   // mov eax, leaf1.eax
        *p++ = 0xBB, put32(static_cast<DWORD>(leaf1[1]));   // mov ebx, leaf1.ebx
        *p++ = 0xB9, put32(static_cast<DWORD>(leaf1[2]));   // mov ecx, leaf1.ecx
        *p++ = 0xBA, put32(static_cast<DWORD>(leaf1[3]));   // mov edx, leaf1.edx
        *p++ = 0xEB;                                   // jmp displaced
        BYTE* toDisplaced = p++;
        *toOther = static_cast<BYTE>(p - (toOther + 1));
        *p++ = 0x9D;                                   // other_leaf: popfd
        *p++ = 0x0F, *p++ = 0xA2;                      //             cpuid
        *toDisplaced = static_cast<BYTE>(p - (toDisplaced + 1));
        std::memcpy(p, at + 2, site.copy);             // displaced: the instructions the jump overwrites
        p += site.copy;
        DWORD next = site.next ? site.next : site.va + 2 + site.copy;
        *p++ = 0xE9, put32(next - (reinterpret_cast<DWORD>(p) + 4));
        BYTE patch[16];
        patch[0] = 0xE9;
        DWORD rel = reinterpret_cast<DWORD>(stub) - (site.va + 5);
        std::memcpy(patch + 1, &rel, 4);
        std::memset(patch + 5, 0x90, site.span - 5);
        DWORD old;
        if (!VirtualProtect(at, site.span, PAGE_EXECUTE_READWRITE, &old)) {
            ++skipped;
            continue;
        }
        std::memcpy(at, patch, site.span);
        VirtualProtect(at, site.span, old, &old);
        ++patched;
    }
    FlushInstructionCache(GetCurrentProcess(), nullptr, 0);
    ds2::log().Write("%s Broken World: %d SecuROM-VM CPUIDs answered from a cache (%d not matched)",
                     patched ? "OK  " : "SKIP", patched, skipped);
}

// --- Camera rotation: undo repackers' mouse hacks ------------------------------------------------------------
// Holding the middle button rotates the camera with the mouse "fixed": the game hides the cursor, and every frame
// the helper sub_614a72 puts it back at the window centre (SetCursorPos at 0x614b5a) while the mouse handler
// (0x612618..) turns the distance from the centre into rotation. Some Broken World downloads carry hand edits on
// top of the crack that break this: the SetCursorPos call NOP'd and the "distance from centre" branch at 0x612622
// forced off (so the distance keeps growing and the camera spins far too fast), and the cursor-hiding calls
// (ShowCursor, 0x613adb and 0x617509) skipped. The unmodified crack and the Steam game do none of this, and
// DS2Widescreen handles the recentring in a borderless window. Each edit is undone only where the exe holds
// exactly that edit (checked with the instruction bytes around it).
struct JumpRevert {
    DWORD va;
    BYTE jcc;   // the original conditional jump opcode (74 je / 75 jne), now EB jmp
};
constexpr JumpRevert kMouseJumps[] = {
    {0x612622, 0x74},   // mouse handler: use the distance from the centre when the mouse is fixed
    {0x613adb, 0x75},   // activation: show/hide the cursor
    {0x617509, 0x74},   // mouse fixed: hide the cursor
};
constexpr DWORD kRecenterCall = 0x614b5a;   // "push eax; call [SetCursorPos]; mov al,[ebp-1]; leave"

void RestoreMouse(const ds2::Ini& ini) {
    if (!ini.Bool("BrokenWorld", "RestoreMouse", true)) return;
    int restored = 0;
    for (const JumpRevert& j : kMouseJumps) {
        auto at = reinterpret_cast<const BYTE*>(j.va);
        if (at[-2] == 0x85 && at[-1] == 0xC0 && at[0] == 0xEB) {   // test eax,eax; jmp (edited)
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
        restored += ds2::PatchBytes(kRecenterCall, nops, patch, 6, "Broken World: restore the camera's cursor recentring") ? 1 : 0;
    }
    ds2::log().Write("Broken World: %d repacker mouse edit(s) undone", restored);
}

void SetupBrokenWorld(const ds2::Ini& ini, const ds2::Plugin& plugin) {
    // Base game = the parent folder, or [BrokenWorld] BaseGame.
    char base[MAX_PATH];
    ini.String("BrokenWorld", "BaseGame", "", base, sizeof(base));
    if (!base[0]) strcpy_s(base, plugin.baseDir);
    ds2::ExeDir(g_bwDir, sizeof(g_bwDir));
    if (ds2::LooksLikeDs2Folder(base)) {
        strcpy_s(g_ds2Dir, base);
        ds2::log().Write("Broken World: base game in %s", g_ds2Dir);
        // binkw32.dll / mss32.dll are delay-loaded by name from the exe's system folder; the expansion's
        // copies are identical to the base game's, so let the search find those instead of duplicating.
        char sys[MAX_PATH], own[MAX_PATH];
        sprintf_s(own, "%s\\system\\binkw32.dll", g_bwDir);
        if (!ds2::FileExists(own)) {
            sprintf_s(sys, "%s\\system", g_ds2Dir);
            SetDllDirectoryA(sys);
            ds2::log().Write("Broken World: DLL search includes %s", sys);
        }
    } else {
        ds2::log().Write("Broken World: no Dungeon Siege 2 (Resources/Logic.ds2res) in %s - set [BrokenWorld] BaseGame", base);
    }
    ds2::vreg::Install(ServeInstallPaths, true, true, "install paths");
    AcceptSteamParties(ini);
    AcceptSteamContentCrc(ini);
    FastCpuid(ini);
    RestoreMouse(ini);
}

}  // namespace

BOOL WINAPI DllMain(HMODULE self, DWORD reason, LPVOID) {
    if (reason != DLL_PROCESS_ATTACH) return TRUE;
    DisableThreadLibraryCalls(self);
    ds2::Plugin plugin;
    if (!ds2::StartPlugin(self, "DS2BrokenWorld", plugin)) return TRUE;
    ds2::Ini ini(plugin.ini);
    if (plugin.exe == ds2::Exe::BrokenWorld)
        SetupBrokenWorld(ini, plugin);
    else
        SetupBrokenWorldLauncher(ini);
    return TRUE;
}
