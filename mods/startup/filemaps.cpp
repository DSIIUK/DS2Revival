// DS2Fixes: the game's file views are filled in larger pieces, and packed files are unpacked by a faster decoder ([Fixes] FastStart).
//
// The game reads its archives through views of its own (DiyFileMap): a file is a reserved block of memory with nothing in it. The first touch of
// a page is an access violation, the exception filter looks up the view and fills one piece (PageFault, Steam 0x69ae0c, Broken World 0x6ad0ad):
// 16 KB of a packed file, one single page of 4 KB of a file stored as it is. Every piece costs the exception, three calls that change the
// memory's protection and one file read.
//
// Here a fault also fills what follows, 64 KB at first and more the further the file has been read (256 KB at most), never past the pages that
// are there already. The pieces are read into a buffer of this thread and copied into the view when they are complete. The game's reader unpacks
// in place, with the packed bytes at the end of the target: doing that in pages the program can already see would show garbage to another thread
// that reads the same file. (The original has that risk within one piece: two threads that touch the same piece at once both fill it, the second
// one over what the first is reading. Here the second finds it filled.)
//
// ZLibReader::OnInflateProc (Steam 0x6485b7, Broken World 0x65a84f) unpacks one block, whole in memory: see ../common/fastinflate.h. Anything
// that decoder refuses goes to the game's own code, with its repeated tries and its message about a damaged file.
#include "../common/plugin.h"
#include "../common/fastinflate.h"

namespace {

struct Reader {   // the game's; only called
    virtual ~Reader() = 0;
    virtual bool Read(void* out, int size, int* bytesRead) = 0;
    virtual bool ReadLine(void* line) = 0;
    virtual bool Seek(int offset, int origin) = 0;
};

struct FileMap {   // 0x38 bytes
    enum { kNoVirtualAlloc = 2, kGuardPage = 4 };
    DWORD options, access;   // access: PAGE_READONLY or PAGE_READWRITE, what a filled page gets
    BYTE* base;
    DWORD size, chunk;
    Reader* reader;
    CRITICAL_SECTION lock;
    FileMap *next, *prev;
};
static_assert(sizeof(FileMap) == 0x38);

constexpr DWORD kFirst = 64 << 10, kMost = 256 << 10;
constexpr DWORD kOverrun = 4;   // bytes the game allows behind a file's end

using PageFault_t = bool(__thiscall*)(FileMap*, BYTE*);
using Inflate_t = int(__thiscall*)(void*, BYTE*, DWORD, const BYTE*, DWORD, const char**);
PageFault_t g_pageFault;
Inflate_t g_inflate;

volatile LONG g_faults, g_pieces, g_already, g_byGame, g_blocks, g_blocksByGame, g_readKB, g_unpackedKB;
volatile LONG g_mainTicks;   // of the performance counter, main thread only
DWORD g_mainThread;

struct Scratch {
    BYTE* buffer = nullptr;
    bool busy = false;
    ds2::Inflater* inflater = nullptr;
    ~Scratch() {
        if (buffer) VirtualFree(buffer, 0, MEM_RELEASE);
        delete inflater;
    }
};
thread_local Scratch t_scratch;

// Reads [offset, offset + size) into the buffer; false when the reader fails.
bool ReadPieces(FileMap* m, BYTE* to, DWORD offset, DWORD size) {
    return m->reader->Seek(static_cast<int>(offset), 0) && m->reader->Read(to, static_cast<int>(size), nullptr);
}

// 1 = filled, 0 = the page is there already, -1 = leave it to the game
int Fill(FileMap* m, BYTE* address) {
    const DWORD chunk = m->chunk;
    if (!chunk || (chunk & (chunk - 1)) || chunk % 4096 || chunk > kFirst || !m->reader || (m->options & (FileMap::kNoVirtualAlloc | FileMap::kGuardPage))) return -1;
    const DWORD offset = static_cast<DWORD>(address - m->base) & ~(chunk - 1);
    MEMORY_BASIC_INFORMATION at;
    if (!VirtualQuery(address, &at, sizeof(at))) return -1;
    if (at.State == MEM_COMMIT) return at.Protect == PAGE_READONLY || at.Protect == PAGE_READWRITE ? 0 : -1;   // another thread was faster
    if (!VirtualQuery(m->base + offset, &at, sizeof(at)) || at.State != MEM_RESERVE) return -1;
    DWORD size = m->size - offset, most = offset < kFirst ? kFirst : offset < kMost ? offset & ~(chunk - 1) : kMost;
    if (size > most) size = most;
    if (at.RegionSize < size) size = static_cast<DWORD>(at.RegionSize) & ~(chunk - 1);   // up to the next filled page
    if (!size) return -1;
    Scratch& s = t_scratch;
    if (s.busy) return -1;
    if (!s.buffer && !(s.buffer = static_cast<BYTE*>(VirtualAlloc(nullptr, kMost + 4096, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE)))) return -1;
    s.busy = true;
    const bool ok = ReadPieces(m, s.buffer, offset, size);
    s.busy = false;
    if (!ok) return -1;
    const DWORD room = size + (offset + size == m->size ? kOverrun : 0);
    BYTE* mem = m->base + offset;
    // One piece after the other: another thread that reads a page while it is being filled gets no fault and sees zeros. The game has that gap too, for as long
    // as it reads and unpacks a piece; here it is one copy of a piece, and the pieces behind it still fault and wait at the lock.
    for (DWORD done = 0; done < size; done += chunk) {
        const DWORD part = size - done < chunk ? size - done : chunk;
        if (!VirtualAlloc(mem + done, done + part == size ? room - done : part, MEM_COMMIT, PAGE_READWRITE)) return done ? 1 : -1;
        std::memcpy(mem + done, s.buffer + done, part);
    }
    DWORD old;
    if (m->access != PAGE_READWRITE) VirtualProtect(mem, room, m->access, &old);
    InterlockedExchangeAdd(&g_pieces, static_cast<LONG>((size + chunk - 1) / chunk));
    InterlockedExchangeAdd(&g_readKB, static_cast<LONG>(size >> 10));
    return 1;
}

bool __fastcall HookPageFault(FileMap* m, void*, BYTE* address) {
    LARGE_INTEGER t0, t1;
    QueryPerformanceCounter(&t0);
    EnterCriticalSection(&m->lock);
    const int r = Fill(m, address);
    const bool ok = r >= 0 || g_pageFault(m, address);
    LeaveCriticalSection(&m->lock);
    QueryPerformanceCounter(&t1);
    if (GetCurrentThreadId() == g_mainThread) g_mainTicks += static_cast<LONG>(t1.QuadPart - t0.QuadPart);
    InterlockedIncrement(r > 0 ? &g_faults : r == 0 ? &g_already : &g_byGame);
    return ok;
}

int __fastcall HookInflate(void* self, void*, BYTE* out, DWORD outSize, const BYTE* in, DWORD inSize, const char** error) {
    Scratch& s = t_scratch;
    if (!s.inflater) s.inflater = new ds2::Inflater;
    const int n = s.inflater->All(out, outSize, in, inSize);
    InterlockedIncrement(n >= 0 ? &g_blocks : &g_blocksByGame);
    if (n < 0) return g_inflate(self, out, outSize, s.inflater->Packed(in), inSize, error);   // (the packed data can lie at the end of `out`, and part of it is overwritten by now)
    InterlockedExchangeAdd(&g_unpackedKB, n >> 10);
    return n;
}

constexpr char kFaultPattern[] = "55 8B EC 83 EC 18 89 4D EC 8B 45 EC 8B 40 10 48 F7 D0 8B 4D EC 8B 55 08 2B 51 08 23 D0 89 55 F8";
constexpr BYTE kFaultPrologue[] = {0x55, 0x8B, 0xEC, 0x83, 0xEC, 0x18};
constexpr char kInflatePattern[] = "55 8B EC 51 51 89 4D F8 83 4D FC FF 8B 4D F8 83 C1 14 E8 ?? ?? ?? ?? 0F B6 C0 85 C0 74 2E 6A 00 FF 75 14";
constexpr BYTE kInflatePrologue[] = {0x55, 0x8B, 0xEC, 0x51, 0x51};

}  // namespace

void LogFileMaps(const char* when) {
    LARGE_INTEGER f;
    QueryPerformanceFrequency(&f);
    ds2::log().Write("files: %s: %ld faults filled %ld pieces (%ld KB), %ld found filled, %ld by the game; %ld blocks unpacked (%ld KB), %ld by the game; %.0f ms on the main thread",
                      when, g_faults, g_pieces, g_readKB, g_already, g_byGame, g_blocks, g_unpackedKB, g_blocksByGame, 1000.0 * g_mainTicks / f.QuadPart);
}

void InstallFileMaps() {
    g_mainThread = GetCurrentThreadId();
    const DWORD fault = ds2::FindUnique(kFaultPattern), inflate = ds2::FindUnique(kInflatePattern);
    if (!fault || !inflate) {
        ds2::log().Write("SKIP files: the game's file views were not found (%08lX %08lX)", fault, inflate);
        return;
    }
    g_pageFault = static_cast<PageFault_t>(ds2::Detour(fault, kFaultPrologue, sizeof(kFaultPrologue), reinterpret_cast<void*>(HookPageFault), "files: views filled in larger pieces"));
    g_inflate = static_cast<Inflate_t>(ds2::Detour(inflate, kInflatePrologue, sizeof(kInflatePrologue), reinterpret_cast<void*>(HookInflate), "files: unpacking"));
}
