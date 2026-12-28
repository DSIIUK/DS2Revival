// large_mesh.cpp - draws indexed triangle lists that are too long for the game's dynamic index buffer.
//
// The renderer copies the indices of every mesh draw into a dynamic index buffer and refuses a request for more than 65536
// entries (Steam 0x502090). The draw is submitted all the same, without its indices, so a mesh section of more than 21845
// triangles is missing on screen. Raising the limit alone would not help: nothing shows that the buffer is larger than that.
// Fix: the three calls in the mesh path (Steam 0x543b0b, 0x543b2e, 0x543b4c: one per vertex size, 48 / 36 / 24 bytes) go
// through an adapter that hands a longer triangle list to the same engine routine in pieces of at most 65535 indices. Base
// vertex, vertex span, index values and triangle order stay as they are, so later pieces can use any vertex of the mesh.
// Everything else (other primitive types, lists that fit, malformed input) is passed on unchanged.
//
// Limits: indices stay 16 bits wide and the vertex limits are the same. The engine runs its material passes once per piece, so
// the order of passes across a blended or multi-pass mesh can differ from a single draw. Steam v2.3 only.
#include "../common/patch.h"

namespace {

// The engine's routines are __thiscall with five stack arguments; __fastcall with an unused edx has the same layout.
using DrawIndexed_t = void(__fastcall*)(void* rapi, void* edx, int primitive, int baseVertex, int vertexSpan, const WORD* indices,
                                        unsigned indexCount);

constexpr int kTriangleList = 4;                                        // D3DPT_TRIANGLELIST
constexpr unsigned kLockLimit = 65536;                                  // entries the engine accepts per request
constexpr unsigned kMaxPiece = kLockLimit - kLockLimit % 3;             // whole triangles only
static_assert(kMaxPiece == 65535, "a piece must be the longest whole triangle list that fits");

// The call group: where each call is, counted from the first one, and the routine it must lead to (relative to the image base).
struct MeshCall {
    DWORD offset, routine;
};
constexpr MeshCall kCalls[] = {
    {0x00, 0x105480},   // 48-byte vertices
    {0x23, 0x105150},   // 36-byte vertices
    {0x41, 0x104CA0},   // 24-byte vertices
};
constexpr size_t kCallCount = sizeof(kCalls) / sizeof(kCalls[0]);
constexpr size_t kCallSize = 5;   // E8 rel32
constexpr size_t kGroupSize = kCalls[kCallCount - 1].offset + kCallSize;

DrawIndexed_t g_draw[kCallCount];   // the engine's routines, set before the calls are redirected
volatile LONG g_splitLogged;

template <size_t Branch>
void __fastcall DrawInPieces(void* rapi, void* edx, int primitive, int baseVertex, int vertexSpan, const WORD* indices, unsigned indexCount) {
    const DrawIndexed_t draw = g_draw[Branch];
    const bool split = primitive == kTriangleList && indexCount > kMaxPiece && indexCount % 3 == 0 && indices && vertexSpan > 0;
    if (!split) {
        draw(rapi, edx, primitive, baseVertex, vertexSpan, indices, indexCount);
        return;
    }
    if (!g_splitLogged && !InterlockedExchange(&g_splitLogged, 1))   // once per run, before the draw
        ds2::log().Write("large meshes: first oversized draw: %u triangles (%u indices, %d vertices) in %u batches", indexCount / 3, indexCount,
                         vertexSpan, 1 + (indexCount - 1) / kMaxPiece);
    for (unsigned done = 0; done < indexCount;) {
        const unsigned left = indexCount - done;
        const unsigned piece = left < kMaxPiece ? left : kMaxPiece;
        draw(rapi, edx, primitive, baseVertex, vertexSpan, indices + done, piece);
        done += piece;
    }
}

// True when all three calls are at `at`, each leading to its own routine.
bool IsMeshCallGroup(const BYTE* at, DWORD imageBase) {
    for (const MeshCall& c : kCalls)
        if (at[c.offset] != 0xE8) return false;
    for (const MeshCall& c : kCalls) {
        LONG rel;
        std::memcpy(&rel, at + c.offset + 1, sizeof(rel));
        const DWORD next = reinterpret_cast<DWORD>(at) + c.offset + kCallSize;
        if (next + static_cast<DWORD>(rel) != imageBase + c.routine) return false;
    }
    return true;
}

// Searches the code section for the group; returns the number of matches.
// ds2::FindUnique does not fit here: it compares at most 64 bytes, and the group is longer.
int FindMeshCallGroup(DWORD imageBase, BYTE*& group) {
    const IMAGE_SECTION_HEADER* code = IMAGE_FIRST_SECTION(ds2::ExeHeaders());
    BYTE* start = reinterpret_cast<BYTE*>(imageBase + code->VirtualAddress);
    const size_t size = code->Misc.VirtualSize;
    int matches = 0;
    ds2::ForEachCall(start, size, imageBase + kCalls[0].routine, [&](DWORD site) {
        BYTE* at = reinterpret_cast<BYTE*>(site) - kCalls[0].offset;
        if (at < start || at + kGroupSize > start + size || !IsMeshCallGroup(at, imageBase)) return;
        group = at;
        ++matches;
    });
    return matches;
}

}  // namespace

void InstallLargeMesh(ds2::Exe exe) {
    if (exe != ds2::Exe::Steam23) {
        ds2::log().Detail("SKIP large meshes: Steam v2.3 only");
        return;
    }
    const DWORD imageBase = reinterpret_cast<DWORD>(GetModuleHandleA(nullptr));
    BYTE* group = nullptr;
    const int matches = FindMeshCallGroup(imageBase, group);
    if (matches != 1) {
        ds2::log().Write("SKIP large meshes: the three mesh draw calls were %s", matches ? "found more than once" : "not found (or already hooked)");
        return;
    }

    const DrawIndexed_t adapters[kCallCount] = {DrawInPieces<0>, DrawInPieces<1>, DrawInPieces<2>};
    // One guarded write covers the whole group, so either all three calls are redirected or none is. The bytes between the calls
    // are written back as they were read.
    BYTE before[kGroupSize], after[kGroupSize];
    std::memcpy(before, group, kGroupSize);
    std::memcpy(after, before, kGroupSize);
    for (size_t i = 0; i < kCallCount; ++i) {
        g_draw[i] = reinterpret_cast<DrawIndexed_t>(imageBase + kCalls[i].routine);
        const DWORD next = reinterpret_cast<DWORD>(group) + kCalls[i].offset + kCallSize;
        const DWORD rel = reinterpret_cast<DWORD>(adapters[i]) - next;
        std::memcpy(after + kCalls[i].offset + 1, &rel, sizeof(rel));
    }
    ds2::PatchBytes(reinterpret_cast<DWORD>(group), before, after, kGroupSize, "large meshes (triangle lists over 65535 indices in batches)");
}
