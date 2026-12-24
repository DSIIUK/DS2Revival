#include "../common/plugin.h"

namespace {

// --- Dynamic vertex upload reads past the end of the caller's array -------------------------------------------
// The Rapi object keeps a dynamic vertex buffer of 0x10000 vertices of 24 bytes (FVF XYZ|DIFFUSE|TEX1, created at
// Steam 0x50860c) and fills it through one routine (Steam 0x501a20; Broken World 0x50fcf0: this = Rapi, args = vertex
// count, out: first index, source pointer; nine callers: aspect sub-meshes, shadow/blur quads, particles). It rounds
// the count up to a multiple of 8 vertices, locks that many and copies N * 24 bytes from the source in 64-byte steps
// with SSE2 (movdqu/movntdq) or MMX (movq/movntq), the scalar `rep movsd` of count * 24 bytes only on CPUs without
// SSE. So on any current CPU every call with count % 8 != 0 reads up to 7 * 24 = 168 bytes (a 4-vertex quad: 96)
// BEYOND the end of the caller's array. The destination is fine (it was locked with the rounded size). The extra
// bytes are copied into vertices nobody draws, so the over-read is harmless unless the array ends within 168 bytes of
// the end of the committed memory around it - then the copy faults (an access violation inside the optimised copy loop).
// Fix: when the bytes after the array (up to the rounded size) are not readable, hand the original routine a private
// copy of the array padded with zeroes; everything else (the common case) is passed straight through.
using UploadFn = bool(__fastcall*)(void*, void*, int, int*, const void*);
UploadFn g_upload;
constexpr BYTE kUploadPrologue[] = {0x55, 0x8B, 0xEC, 0x83, 0xEC, 0x08, 0x53, 0x8B, 0xD9};   // push ebp; mov ebp,esp; sub esp,8; push ebx; mov ebx,ecx
// The SSE2 copy loop inside the routine (2 x prefetchnta, 4 x movdqu, first movntdq): found in both exes.
constexpr char kUploadLoop[] = "0F 18 86 80 00 00 00 0F 18 86 A0 00 00 00 F3 0F 6F 0E F3 0F 6F 56 10 F3 0F 6F 5E 20 F3 0F 6F 66 30 66 0F E7 0F";

// True when `bytes` bytes starting at `p` can be read. The regions found by VirtualQuery are remembered for a quarter of a second (eight
// of them: the arrays come from a handful of heap regions and the stack): the check is asked for thousands of arrays per second, and a
// VirtualQuery per call was 0.6-2% of the main thread in the profile (docs/analysis/main-thread-profile.md).
bool ReadableRange(const BYTE* p, size_t bytes) {
    struct Region {
        const BYTE *lo, *hi;
    };
    static Region cache[8];
    static unsigned next;
    static DWORD cacheTick;
    const DWORD now = GetTickCount();
    if (now - cacheTick >= 250) {
        std::memset(cache, 0, sizeof(cache));
        cacheTick = now;
    }
    for (const Region& r : cache)
        if (r.hi && p >= r.lo && p + bytes <= r.hi) return true;
    // VirtualQuery describes the pages from the one that holds the address upward: a query at p alone only covers addresses above p. Ask from
    // the start of the 64 KB block below p first; when that region reaches past the range, the whole block is remembered.
    MEMORY_BASIC_INFORMATION w;
    const BYTE* block = reinterpret_cast<const BYTE*>(reinterpret_cast<DWORD>(p) & ~0xFFFFu);
    if (VirtualQuery(block, &w, sizeof(w)) && w.State == MEM_COMMIT && !(w.Protect & (PAGE_NOACCESS | PAGE_GUARD)) &&
        static_cast<const BYTE*>(w.BaseAddress) + w.RegionSize >= p + bytes) {
        cache[next++ % 8] = {block, static_cast<const BYTE*>(w.BaseAddress) + w.RegionSize};
        return true;
    }
    const BYTE* lo = nullptr;
    while (bytes) {
        MEMORY_BASIC_INFORMATION m;
        if (!VirtualQuery(p, &m, sizeof(m)) || m.State != MEM_COMMIT || (m.Protect & (PAGE_NOACCESS | PAGE_GUARD))) return false;
        const BYTE* end = static_cast<const BYTE*>(m.BaseAddress) + m.RegionSize;
        if (!lo) lo = static_cast<const BYTE*>(m.BaseAddress);
        size_t got = static_cast<size_t>(end - p);
        if (got >= bytes) {
            cache[next++ % 8] = {lo, end};
            return true;
        }
        bytes -= got;
        p = end;
    }
    return true;
}

bool __fastcall SafeVertexUpload(void* self, void* edx, int count, int* first, const void* src) {
    if (count > 0 && (count & 7) && src) {
        size_t have = static_cast<size_t>(count) * 24;
        size_t padded = static_cast<size_t>((count + 7) & ~7) * 24;
        const BYTE* end = static_cast<const BYTE*>(src) + have;
        // the over-read is on the page of the last valid byte (always readable) unless it crosses into the next page
        if (((reinterpret_cast<DWORD>(end) - 1) >> 12) != ((reinterpret_cast<DWORD>(end) + (padded - have) - 1) >> 12) &&
            !ReadableRange(end, padded - have)) {
            BYTE stackBuf[2048];
            BYTE* buf = padded <= sizeof(stackBuf) ? stackBuf : static_cast<BYTE*>(VirtualAlloc(nullptr, padded, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE));
            if (buf) {
                std::memcpy(buf, src, have);
                std::memset(buf + have, 0, padded - have);
                bool ok = g_upload(self, edx, count, first, buf);
                if (buf != stackBuf) VirtualFree(buf, 0, MEM_RELEASE);
                return ok;
            }
        }
    }
    return g_upload(self, edx, count, first, src);
}

}  // namespace

void InstallSafeVertexUpload() {
    DWORD loop = ds2::FindUnique(kUploadLoop);
    if (!loop) {
        ds2::log().Write("SKIP vertex upload over-read: copy loop not found");
        return;
    }
    DWORD start = 0;
    for (DWORD a = loop - sizeof(kUploadPrologue); a + 0x200 > loop && !start; --a)
        if (std::memcmp(reinterpret_cast<void*>(a), kUploadPrologue, sizeof(kUploadPrologue)) == 0) start = a;
    if (!start) {
        ds2::log().Write("SKIP vertex upload over-read: routine start not found before %08lX", loop);
        return;
    }
    g_upload = static_cast<UploadFn>(ds2::Detour(start, kUploadPrologue, sizeof(kUploadPrologue),
                                                  reinterpret_cast<void*>(SafeVertexUpload), "vertex upload (no read past the source array)"));
}
