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
}  // namespace
extern const BYTE kUploadPrologue[9];   // (also uploadcache.cpp)
const BYTE kUploadPrologue[9] = {0x55, 0x8B, 0xEC, 0x83, 0xEC, 0x08, 0x53, 0x8B, 0xD9};   // push ebp; mov ebp,esp; sub esp,8; push ebx; mov ebx,ecx
namespace {
// The SSE2 copy loop inside the routine (2 x prefetchnta, 4 x movdqu, first movntdq): found in both exes.
constexpr char kUploadLoop[] = "0F 18 86 80 00 00 00 0F 18 86 A0 00 00 00 F3 0F 6F 0E F3 0F 6F 56 10 F3 0F 6F 5E 20 F3 0F 6F 66 30 66 0F E7 0F";

// Can the page after the array be read? The range behind an array is at most 168 bytes and its first byte's neighbour is the array's own last one, so one byte, the last, decides.
// It is simply read (IsBadReadPtr reads it and catches the fault): right at this moment, and next to nothing when it works. Asking Windows for the region (VirtualQuery) was
// 0.6-2% of the main thread, and remembering its answers (until v1.6.4, for a quarter of a second) could call memory readable that had been given back meanwhile.
// Only a "no" is remembered, because a caught fault is expensive; at worst an array is copied that need not be.
bool Readable(const BYTE* last) {
    static volatile DWORD bad[64], since;   // by the page's number; 0 = none
    const DWORD page = reinterpret_cast<DWORD>(last) >> 12;
    if (bad[page & 63] == page) {
        if (GetTickCount() - since < 250) return false;
        for (auto& b : bad) b = 0;
    }
    if (!IsBadReadPtr(last, 1)) return true;
    bad[page & 63] = page;
    since = GetTickCount();
    return false;
}

bool __fastcall SafeVertexUpload(void* self, void* edx, int count, int* first, const void* src) {
    if (count > 0 && (count & 7) && src) {
        size_t have = static_cast<size_t>(count) * 24;
        size_t padded = static_cast<size_t>((count + 7) & ~7) * 24;
        const BYTE* end = static_cast<const BYTE*>(src) + have;
        // the over-read is on the page of the last valid byte (always readable) unless it crosses into the next page
        if (((reinterpret_cast<DWORD>(end) - 1) >> 12) != ((reinterpret_cast<DWORD>(end) + (padded - have) - 1) >> 12) &&
            !Readable(end + (padded - have) - 1)) {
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

// The start of the routine, 0 = not found. Two features hook it (this one and uploadcache.cpp), in either order: a jump at its start is one of ours.
DWORD FindUploadRoutine() {
    static DWORD found = 0;
    if (found) return found;
    const DWORD loop = ds2::FindUnique(kUploadLoop);
    if (!loop) return 0;
    for (DWORD a = loop - sizeof(kUploadPrologue); a + 0x200 > loop && !found; --a)
        if (std::memcmp(reinterpret_cast<void*>(a), kUploadPrologue, sizeof(kUploadPrologue)) == 0) found = a;
    return found;
}

void InstallSafeVertexUpload() {
    const DWORD start = FindUploadRoutine();
    if (!start) {
        ds2::log().Write("SKIP vertex upload over-read: the routine was not found");
        return;
    }
    g_upload = static_cast<UploadFn>(ds2::DetourOrChain(start, kUploadPrologue, sizeof(kUploadPrologue),
                                                         reinterpret_cast<void*>(SafeVertexUpload), "vertex upload (no read past the source array)"));
}
