// DS2Fixes: a party save no longer crashes the game when the radar file cannot be created.
//
// What happens in the game: every save of a party (the multiplayer party autosave every 2 minutes and at world entry, MohawkGame::
// AutoSaveParty, and the single-player saves go through the same worker, GameSave's save function, Steam v2.3 0x41FD37) writes two
// archive files, <hero>.ds2party and <hero>.ds2radar. Each is written to a temporary file (<name>.tmp) through a "tank builder"
// object that a factory (Steam 0x419B5C) returns, or 0 when the temporary file cannot be deleted / created (another program or a
// second game process holds it open, a read-only leftover, ...). The worker tests the party builder for 0 and skips the whole save
// then, but it does NOT test the radar builder: it hands it to the radar writer (Steam 0x417A6F, "radar.ds2"), which calls the
// builder's begin-file function with this = 0 and dies reading 0x35C (Steam 0x61B381 -> 0x61C91D; Broken World: 0x6379D8 -> 0x638F74,
// fault at 0x6392D3). The game then shows its "Exception Detected" box. Found with a private two-game multiplayer test on one
// documents folder; reproduced on demand by holding <hero>.ds2radar.tmp open (docs/handoff/mp-host-crash-after-join.md).
//
// The fix: the radar writer is detoured; with a null builder it does nothing (the party file is saved normally, the radar file
// keeps its previous version, the worker's finish step already accepts a missing radar builder) and one line is logged per
// occurrence. With a real builder the original runs unchanged.
//
// Sites (found by their bytes, never by a fixed address):
//   Steam v2.3   0x00417A6F  __thiscall(GameSave*, builder), ret 4;  first 7 bytes 55 8B EC 83 EC 3C 56
//   Broken World 0x01831F23  (inside the exe's protection-rewritten code section ".rld"; same function, same signature of the
//                            body after its obfuscated prologue: 55 8D 2D <counter> 81 ED <n> FF 4D 00 0F 84 <rel32> 8B EC ...);
//                            the first 7 bytes (push ebp; lea ebp,[counter]) are moved to the trampoline.
// Other uses of the radar builder in the worker are safe: the finish call (Steam 0x41217A) and the release (0x409C1F) test it for 0.
// Not covered (a different, UI-triggered function, "copy party" Steam 0x41B457): it hands the PARTY builder to the writer
// 0x4169B3 without a test.
//
// [Fixes] SafeRadarSave = 1 (default), 0 = off.
#include "../common/plugin.h"
#include <cstdlib>
#include <cstring>
#include <string>

namespace {

// __thiscall(GameSave*), one stack arg popped by the callee: __fastcall with the unused edx.
using RadarWriter_t = int(__fastcall*)(void* self, void* edx, void* builder);
RadarWriter_t g_radarWriter;
int g_skipped;

int __fastcall HookRadarWriter(void* self, void* edx, void* builder) {
    if (!builder) {
        ++g_skipped;
        ds2::log().Write("save: radar file could not be created, saved without it (#%d)", g_skipped);
        return 0;
    }
    return g_radarWriter(self, edx, builder);
}

// Steam: the whole function head (prologue, the "radar.ds2" string, the file-name object).
constexpr char kSteamPattern[] = "55 8B EC 83 EC 3C 56 57 8B F9 68 ?? ?? ?? ?? 8D 4D FC E8 ?? ?? ?? ?? 6A 00 6A 01 8D 45 FC 50 8D 4D C4 E8";
// Broken World: the rewritten prologue and the same first instructions of the body.
constexpr char kBwPattern[] =
    "55 8D 2D ?? ?? ?? ?? 81 ED ?? ?? ?? ?? FF 4D 00 0F 84 ?? ?? ?? ?? 8B EC 83 EC 3C 56 57 8B F9 68 ?? ?? ?? ?? 8D 4D FC";

// FindUnique looks only in the first (code) section; Broken World keeps this function in the protection's own code section.
DWORD FindUniqueInCode(const char* pattern) {
    BYTE bytes[64];
    bool any[64];
    size_t n = 0;
    for (const char* p = pattern; *p && n < sizeof(bytes);) {
        if (*p == ' ') { ++p; continue; }
        if (p[0] == '?') {
            any[n] = true, bytes[n++] = 0;
            p += p[1] == '?' ? 2 : 1;
        } else {
            any[n] = false, bytes[n++] = static_cast<BYTE>(std::strtoul(std::string(p, 2).c_str(), nullptr, 16));
            p += 2;
        }
    }
    const IMAGE_NT_HEADERS32* nt = ds2::ExeHeaders();
    const IMAGE_SECTION_HEADER* sec = IMAGE_FIRST_SECTION(nt);
    const BYTE* image = reinterpret_cast<const BYTE*>(GetModuleHandleA(nullptr));
    DWORD found = 0;
    for (unsigned s = 0; s < nt->FileHeader.NumberOfSections; ++s) {
        if (!(sec[s].Characteristics & IMAGE_SCN_MEM_EXECUTE)) continue;
        const BYTE* start = image + sec[s].VirtualAddress;
        const size_t size = sec[s].Misc.VirtualSize;
        for (size_t i = 0; n && i + n <= size; ++i) {
            size_t k = 0;
            while (k < n && (any[k] || start[i + k] == bytes[k])) ++k;
            if (k == n) {
                if (found) return 0;   // ambiguous
                found = reinterpret_cast<DWORD>(start + i);
            }
        }
    }
    return found;
}

}  // namespace

void InstallSafeRadarSave(ds2::Exe exe) {
    const bool bw = exe == ds2::Exe::BrokenWorld;
    if (!bw && exe != ds2::Exe::Steam23) return;
    DWORD site = FindUniqueInCode(bw ? kBwPattern : kSteamPattern);
    if (!site) {
        ds2::log().Write("SKIP radar-save fix: the radar writer was not found (or not unique)");
        return;
    }
    BYTE head[7];   // whole instructions, no relative operands: push ebp ... (Steam), push ebp; lea ebp,[abs] (Broken World)
    std::memcpy(head, reinterpret_cast<void*>(site), sizeof(head));
    g_radarWriter = static_cast<RadarWriter_t>(
        ds2::Detour(site, head, sizeof(head), reinterpret_cast<void*>(HookRadarWriter), "radar file writer (null builder tolerated)"));
}
