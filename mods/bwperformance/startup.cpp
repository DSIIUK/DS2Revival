#include "startup.h"
#include "../common/patch.h"
#include <intrin.h>
#include "cpuid_sites.h"
#include "bind_tables.h"

namespace bw {

namespace {

bool g_slotsBound = false;          // BindSlots succeeded (slots pre-bound + hot VM program devirtualised)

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


}  // namespace

void FastCpuid(const ds2::Ini& ini) {
    if (!ini.Bool("BrokenWorld", "FastCpuid", true)) return;
    if (g_slotsBound) {             // the VM is essentially never entered now; the CPUID cache is redundant
        ds2::log().Write("Broken World: FastCpuid not needed (slots bound, hot VM program devirtualised)");
        return;
    }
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


namespace {

// --- Start-up binding: resolve every SecuROM indirection in memory on the crack players use --------------------
// Generalises the CPUID fix. At start-up, pre-bind all 2450 lazily bound slots to their real targets and write the
// 404 constants SecuROM's stubs would have written (tables in bind_tables.h, from tools/bwclean/data - addresses
// only), and devirtualise the one inline VM program that is >99.9% of all VM entries by restoring its original
// instructions. Those instructions are recovered at run time from the player's own Steam DungeonSiege2.exe (the base
// game Broken World runs from, see baseDir); we ship no Steam code bytes. Each slot is written only when it currently
// holds its resolver stub or the expected target; otherwise it is skipped and logged (a different crack/version).

// The same function is compiled many times over in the engine (all 51 places the Steam exe has it), and the crack
// virtualised only some: the rest of the running exe's own .text still holds it whole. Find those copies by the
// shape  <prefix at the entry> + 30 bytes + <tail at the continuation>  (prefix and tail read from the live
// entry stub, so nothing is embedded here) and take the 30 bytes only when at least two copies agree and none
// disagrees. Builds the clean function in RWX memory; 0 when the live image does not show it.
void* BuildDevirtFromImage(const ds2bind::Devirt& d, int* copies) {
    auto base = reinterpret_cast<const BYTE*>(GetModuleHandleA(nullptr));
    auto nt = reinterpret_cast<const IMAGE_NT_HEADERS32*>(base + reinterpret_cast<const IMAGE_DOS_HEADER*>(base)->e_lfanew);
    auto sec = IMAGE_FIRST_SECTION(nt);                    // .text
    const BYTE* text = base + sec->VirtualAddress;
    DWORD tlen = sec->Misc.VirtualSize;
    const BYTE* cont = reinterpret_cast<const BYTE*>(d.cont);
    const BYTE* prefix = reinterpret_cast<const BYTE*>(d.entry);
    const BYTE* mid = nullptr;
    int n = 0;
    for (DWORD i = d.stolenLen + d.prefixLen; i + d.tailLen <= tlen; ++i) {
        if (text[i] != cont[0] || std::memcmp(text + i, cont, d.tailLen) != 0) continue;
        if (std::memcmp(text + i - d.stolenLen - d.prefixLen, prefix, d.prefixLen) != 0) continue;
        const BYTE* m = text + i - d.stolenLen;
        if (!mid) mid = m;
        else if (std::memcmp(mid, m, d.stolenLen) != 0) return nullptr;   // copies disagree: not the shape we think
        ++n;
    }
    *copies = n;
    if (n < 2) return nullptr;
    DWORD total = d.prefixLen + d.stolenLen + d.tailLen;
    BYTE* fn = static_cast<BYTE*>(VirtualAlloc(nullptr, total, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE));
    if (!fn) return nullptr;
    std::memcpy(fn, prefix, d.prefixLen);
    std::memcpy(fn + d.prefixLen, mid, d.stolenLen);
    std::memcpy(fn + d.prefixLen + d.stolenLen, cont, d.tailLen);
    return fn;
}

// Fallback: the same bytes from the player's Steam exe; 0 on any mismatch.
void* BuildDevirtFromSteam(const ds2bind::Devirt& d, const char* baseDir) {
    if (!baseDir[0]) return nullptr;
    char path[MAX_PATH];
    sprintf_s(path, "%s\\DungeonSiege2.exe", baseDir);
    HANDLE fh = CreateFileA(path, GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
    if (fh == INVALID_HANDLE_VALUE) return nullptr;
    DWORD size = GetFileSize(fh, nullptr), got = 0;
    BYTE* buf = static_cast<BYTE*>(HeapAlloc(GetProcessHeap(), 0, size ? size : 1));
    void* result = nullptr;
    if (buf && ReadFile(fh, buf, size, &got, nullptr) && got >= 0x200) {
        auto dos = reinterpret_cast<IMAGE_DOS_HEADER*>(buf);
        auto nt = reinterpret_cast<IMAGE_NT_HEADERS32*>(buf + dos->e_lfanew);
        if (dos->e_magic == IMAGE_DOS_SIGNATURE && dos->e_lfanew + sizeof(*nt) <= got &&
            nt->Signature == IMAGE_NT_SIGNATURE && nt->FileHeader.TimeDateStamp == ds2bind::kSteamTimestamp) {
            auto sec = IMAGE_FIRST_SECTION(nt);             // the first section is .text
            if (sec->PointerToRawData + sec->SizeOfRawData <= got) {
                const BYTE* text = buf + sec->PointerToRawData;
                DWORD tlen = sec->SizeOfRawData;
                const BYTE* cont = reinterpret_cast<const BYTE*>(d.cont);      // live crack image (byte-identical engine)
                const BYTE* prefix = reinterpret_cast<const BYTE*>(d.entry);
                for (DWORD i = d.stolenLen + d.prefixLen; i + d.tailLen <= tlen; ++i) {
                    if (std::memcmp(text + i, cont, d.tailLen) != 0) continue;
                    if (std::memcmp(text + i - d.stolenLen - d.prefixLen, prefix, d.prefixLen) != 0) continue;
                    DWORD n = d.prefixLen + d.stolenLen + d.tailLen;
                    BYTE* fn = static_cast<BYTE*>(VirtualAlloc(nullptr, n, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE));
                    if (fn) {
                        std::memcpy(fn, prefix, d.prefixLen);
                        std::memcpy(fn + d.prefixLen, text + i - d.stolenLen, d.stolenLen);
                        std::memcpy(fn + d.prefixLen + d.stolenLen, cont, d.tailLen);
                        result = fn;
                    }
                    break;
                }
            }
        }
    }
    if (buf) HeapFree(GetProcessHeap(), 0, buf);
    return result;
}


}  // namespace

void BindSlots(const ds2::Ini& ini, const char* baseDir) {
    if (!ini.Bool("BrokenWorld", "BindSlots", true)) return;
    auto base = reinterpret_cast<const BYTE*>(GetModuleHandleA(nullptr));
    auto nt = reinterpret_cast<const IMAGE_NT_HEADERS32*>(base + reinterpret_cast<const IMAGE_DOS_HEADER*>(base)->e_lfanew);
    if (nt->FileHeader.TimeDateStamp != ds2bind::kCrackTimestamp) {
        ds2::log().Write("SKIP Broken World: BindSlots - exe timestamp %08lX is not the known crack", nt->FileHeader.TimeDateStamp);
        return;
    }
    constexpr DWORD lo = 0x17fc000, hi = 0x1800000;        // the SecuROM slot + constant region of .rld
    DWORD old;
    if (!VirtualProtect(reinterpret_cast<void*>(lo), hi - lo, PAGE_EXECUTE_READWRITE, &old)) {
        ds2::log().Write("SKIP Broken World: BindSlots - VirtualProtect failed (%lu)", GetLastError());
        return;
    }
    int bound = 0, skipped = 0;
    DWORD firstSkip = 0;
    for (const ds2bind::Slot& s : ds2bind::kSlots) {
        DWORD cur = *reinterpret_cast<DWORD*>(s.slot);
        if (cur == s.stub || cur == s.target) { *reinterpret_cast<DWORD*>(s.slot) = s.target; ++bound; }
        else { ++skipped; if (!firstSkip) firstSkip = s.slot; }
    }
    int consts = 0, cskip = 0;
    for (const ds2bind::Const& c : ds2bind::kConsts) {
        DWORD cur = *reinterpret_cast<DWORD*>(c.slot);
        if (cur == 0 || cur == c.value) { *reinterpret_cast<DWORD*>(c.slot) = c.value; ++consts; }
        else ++cskip;
    }
    int devirt = 0, devirtSkip = 0, devirtFail = 0, devirtDone = 0, fromImage = 0, fromSteam = 0, copies = 0;
    for (const ds2bind::Devirt& d : ds2bind::kDevirt) {
        DWORD cur = *reinterpret_cast<DWORD*>(d.slot);
        bool stubOrTarget = cur == d.entry || (cur >= 0x1850000 && cur < 0x1876000);
        if (!stubOrTarget) { ++devirtDone; continue; }    // already a clean copy (e.g. the clean research exe) - leave it
        void* fn = BuildDevirtFromImage(d, &copies);
        if (fn) ++fromImage;
        else if ((fn = BuildDevirtFromSteam(d, baseDir)) != nullptr) ++fromSteam;
        if (fn) { *reinterpret_cast<DWORD*>(d.slot) = reinterpret_cast<DWORD>(fn); ++devirt; }
        else { *reinterpret_cast<DWORD*>(d.slot) = d.entry; ++devirtSkip; ++devirtFail; }   // original inline VM; FastCpuid covers speed
    }
    VirtualProtect(reinterpret_cast<void*>(lo), hi - lo, old, &old);
    FlushInstructionCache(GetCurrentProcess(), nullptr, 0);
    int devirtTotal = sizeof(ds2bind::kDevirt) / sizeof(ds2bind::kDevirt[0]);
    g_slotsBound = skipped * 4 < bound && devirtFail == 0;   // mostly bound and no hot program left on the VM
    char how[128] = "";
    if (fromImage) sprintf_s(how, " (rebuilt from %d intact copies of the function in this exe)", copies);
    else if (fromSteam) sprintf_s(how, " (rebuilt from the Steam v2.3 exe in %s)", baseDir);
    else if (devirtFail) sprintf_s(how, " (not rebuilt: this exe holds no intact copy of the function and no Steam v2.3 DungeonSiege2.exe was found%s - inline VM kept)",
                                   baseDir[0] ? " in the base game folder" : "; no base game folder either");
    ds2::log().Write("%s Broken World: bound %d/%d slots, %d/%d consts, devirt %d/%d%s%s (first skip @%08X)",
                     g_slotsBound ? "OK  " : "WARN", bound, bound + skipped, consts, consts + cskip, devirt + devirtDone,
                     devirtTotal, how, g_slotsBound ? "" : " - FastCpuid fallback", firstSkip);
}


}  // namespace bw
