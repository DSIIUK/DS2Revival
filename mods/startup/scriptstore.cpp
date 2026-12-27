// DS2Fixes: a compiled script is kept on disk, so that the next start does not compile it again.
//
// The game compiles every script from its text in every run (docs/analysis/loading-times.md). The engine was made for ready-compiled
// scripts too: SkritStructure's image (a 0x44-byte header and five sections: exports, globals, strings, states, byte code), a routine that
// writes one (Raw::Pack::Save, Steam v2.3 0x99397c) and one that reads it (Pack::Copy, 0x9936e0). Nothing in the retail game calls the first.
//
// The source loader (0x9744a9) hands the text to the compiler (Compiler::Compile, 0x97f3d8) and then moves the compiler's pack into the new
// script object. This file stands in front of that one call:
//   - known text: the stored image is read into the compiler's pack with the game's own routine, with the owner type the compiler found, and
//     the call reports success; the rest of the loader runs as always;
//   - unknown text: compiled as always; the result is written into an image with the game's own routine and kept.
//
// The images must be byte for byte what the compiler makes: the content spec that two computers compare when one joins the other's game has a
// CRC of the compiled component scripts. And the compiler's output does not depend on the text alone: a variable's record has 64 bits for the
// starting value, a 32-bit constant sets only the lower half, and the upper half keeps what the last floating point constant left there, often
// one of the script before. (Nothing reads that half.) So an entry also keeps those left-over values, as they were before and after its
// compile (Left below). While the game starts, which is when it makes the sum, an entry counts only if they fit, and the ones after it are put
// back, so the bytes are those of a start that compiles everything; later, and for the effects (effectscripts.cpp), any order will do.
// Tests: DS2_SCRIPTSTORE_CHECK=1 compiles every script and compares it with the stored one, =2 does it in the game's own order.
//
// What a stored image depends on, and what is compared before it is used:
//   - the script's name and text and the compile option (the key: a 128-bit hash of them);
//   - the files it includes: their names are resolved again through the engine's naming key and their contents hashed (once per run);
//   - the exe's function table (the engine's own digest of it, in the image header), the exe, the plugins in the process, and whether another
//     hook sits on the compiler (the file's salt). Any difference: the file is not used and written anew.
// A command typed or built at run time (a source that is neither a file nor a Fuel text) is always compiled and never kept.
//
// The file: <scripts>\cache\scripts-<exe time stamp>.bin, or %LOCALAPPDATA%\DS2Revival\cache if that cannot be written; written by a worker
// thread a few seconds after the last new script, under another name first; the images are packed (LZNT1). It can be deleted at any time. It holds scripts made from the
// player's own game files and is never part of a download.
#include "../common/plugin.h"
#include "../fixes/rel32.h"
#include <algorithm>
#include <cstring>
#include <string>
#include <unordered_map>
#include <vector>

namespace {

using fixes::Rel32Target;

struct Hash {
    DWORD w[4];
    bool operator==(const Hash& o) const { return !std::memcmp(w, o.w, sizeof(w)); }
};
struct HashOf {
    size_t operator()(const Hash& h) const { return h.w[0]; }
};

DWORD Rotl(DWORD v, int n) { return (v << n) | (v >> (32 - n)); }
DWORD Mix(DWORD h) {
    h ^= h >> 16, h *= 0x85ebca6b, h ^= h >> 13, h *= 0xc2b2ae35;
    return h ^ (h >> 16);
}
// MurmurHash3 x86_128 (Austin Appleby, public domain); `seed` chains several pieces.
Hash HashBytes(const void* data, size_t size, const Hash& seed = {}) {
    constexpr DWORD c1 = 0x239b961b, c2 = 0xab0e9789, c3 = 0x38b34ae5, c4 = 0xa1e38b93;
    DWORD a = seed.w[0], b = seed.w[1], c = seed.w[2], d = seed.w[3];
    const BYTE* p = static_cast<const BYTE*>(data);
    const size_t blocks = size / 16;
    for (size_t i = 0; i < blocks; ++i, p += 16) {
        DWORD k[4];
        std::memcpy(k, p, 16);
        a ^= Rotl(k[0] * c1, 15) * c2, a = (Rotl(a, 19) + b) * 5 + 0x561ccd1b;
        b ^= Rotl(k[1] * c2, 16) * c3, b = (Rotl(b, 17) + c) * 5 + 0x0bcaa747;
        c ^= Rotl(k[2] * c3, 17) * c4, c = (Rotl(c, 15) + d) * 5 + 0x96cd1c35;
        d ^= Rotl(k[3] * c4, 18) * c1, d = (Rotl(d, 13) + a) * 5 + 0x32ac3b17;
    }
    DWORD k[4] = {};
    std::memcpy(k, p, size & 15);
    d ^= Rotl(k[3] * c4, 18) * c1, c ^= Rotl(k[2] * c3, 17) * c4, b ^= Rotl(k[1] * c2, 16) * c3, a ^= Rotl(k[0] * c1, 15) * c2;
    const DWORD n = static_cast<DWORD>(size);
    a ^= n, b ^= n, c ^= n, d ^= n;
    a += b + c + d, b += a, c += a, d += a;
    a = Mix(a), b = Mix(b), c = Mix(c), d = Mix(d);
    a += b + c + d, b += a, c += a, d += a;
    return {{a, b, c, d}};
}

// ---- The engine --------------------------------------------------------------------------------------------------------------------------
struct ImageHeader {   // Skrit::Raw::Header
    DWORD product, magic, total, source, version, digest, offsets[5], sizes[5], owner;
};
static_assert(sizeof(ImageHeader) == 0x44, "Skrit::Raw::Header");
struct Text {   // gpstring
    const char* p;
};
constexpr DWORD kSourceState = 0x1C, kSourceFlag = 9;            // the script source: 0 = file, 1 = Fuel text; "all constants are floats"
constexpr DWORD kCompilerPack = 0xB8, kCompilerOwner = 0xEC;   // the compiler
constexpr DWORD kParserToken = 0x40, kParserResult = 0x60, kScanners = 0x7C, kScannerToken = 0x20;   // the 64-bit values of three parse nodes
struct Left {
    DWORD w[6];
    bool operator==(const Left& o) const { return !std::memcmp(w, o.w, sizeof(w)); }
};

using Compile_t = bool(__fastcall*)(BYTE* compiler, void* edx, const char* name, const char* text, DWORD size, const BYTE* source);
using PackSize_t = DWORD(__fastcall*)(void* pack, void* edx);
using PackSave_t = void(__fastcall*)(void* pack, void* edx, void* out, DWORD size);
using PackRead_t = void(__fastcall*)(void* pack, void* edx, const void* image);
using HeaderInit_t = void(__fastcall*)(ImageHeader* h, void* edx);
using Resolve_t = bool(__fastcall*)(void* key, void* edx, const char* name, Text* out);
using ScannerInit_t = void(__fastcall*)(void* scanner, void* edx, const char* name, const void* data, DWORD size, DWORD owned);
using TextFree_t = void(__fastcall*)(Text* text, void* edx);

Compile_t g_compile;
PackSize_t g_packSize;
PackSave_t g_packSave;
PackRead_t g_packRead;
HeaderInit_t g_headerInit;
Resolve_t g_resolve;
ScannerInit_t g_scannerInit;
TextFree_t g_textFree;
void** g_namingKey;
void** g_fileSystem;
const char* g_emptyText;

template <class T, class... A>
T Virtual(void* self, DWORD slot, A... args) {
    return reinterpret_cast<T(__thiscall*)(void*, A...)>((*reinterpret_cast<DWORD**>(self))[slot / 4])(self, args...);
}

// ---- The store ---------------------------------------------------------------------------------------------------------------------------
struct Include {
    std::string name;   // as the script writes it
    Hash content;       // of the resolved path and the file
};
struct Entry {
    Hash key;
    std::vector<Include> includes;
    Left before = {}, after = {};
    const BYTE* data = nullptr;   // the packed image, in the file's memory or an own block; never freed
    DWORD size = 0, packed = 0;   // of the image; of the data (the same: not packed)
    bool used = false;
    Entry* other = nullptr;   // the same script after another one (Broken World's weapon_enchant.skrit has two, in any start one of them)
};
constexpr int kMaxOther = 4;
void AddEntry(std::unordered_map<Hash, Entry*, HashOf>& to, Entry* e) {
    Entry*& first = to[e->key];
    e->other = first;
    first = e;
    int n = 1;
    for (Entry* i = e; i; i = i->other)
        if (n++ == kMaxOther) i->other = nullptr;   // (stays in memory: the writer may be reading it)
}
std::unordered_map<Hash, Entry*, HashOf> g_entries;
std::unordered_map<std::string, Hash> g_includeNow;   // name -> what it is in this run ({} = not there)
SRWLOCK g_lock = SRWLOCK_INIT;                        // g_entries' list for the writer; the loader itself runs under the engine's own lock
std::string g_path;
Hash g_salt;
ImageHeader g_header;
bool g_ready, g_off;
int g_check;
bool g_starting = true;   // the left-over values count (until the main menu)
DWORD g_anyOrderThread;   // the thread that compiles an effect's script
using Pack_t = LONG(WINAPI*)(USHORT format, const void* from, ULONG fromSize, void* to, ULONG toSize, ULONG chunk, ULONG* out, void* work);
using Unpack_t = LONG(WINAPI*)(USHORT format, void* to, ULONG toSize, const void* from, ULONG fromSize, ULONG* out);
Pack_t g_pack;
Unpack_t g_unpack;
std::vector<BYTE> g_packWork, g_image;   // used under the engine's lock
DWORD g_firstNew, g_lastNew;   // ticks; 0 = nothing to write
volatile LONG g_writing;
LARGE_INTEGER g_freq;
struct {
    unsigned stored = 0, compiled = 0, stale = 0, order = 0, differ = 0, leftOver = 0, same = 0;
    double storedMs = 0, compiledMs = 0;
} g_stats;

constexpr char kMagic[8] = {'D', 'S', '2', 'S', 'C', 'R', '0', '2'};
constexpr DWORD kMaxFile = 48u << 20, kMaxImage = 8u << 20;
constexpr USHORT kLznt1 = 2;
struct FileHeader {
    char magic[8];
    Hash salt;
    DWORD count, bytes;
    Hash content;
};
struct FileEntry {
    Hash key;
    Left before, after;
    DWORD size, packed, includes;
};

// Whole ticks, and only a difference becomes a fraction: the game's threads compute with 24 bits, and the time since the PC was switched on in
// that precision goes in steps of 0.06 s after a week (2 s on a Linux server that had run for months).
LONGLONG Now() {
    LARGE_INTEGER t;
    QueryPerformanceCounter(&t);
    return t.QuadPart;
}
double MsSince(LONGLONG t0) { return static_cast<double>(Now() - t0) * 1000.0 / static_cast<double>(g_freq.QuadPart); }

bool GoodImage(const BYTE* p, DWORD size) {
    ImageHeader h;
    if (size < sizeof(h)) return false;
    std::memcpy(&h, p, sizeof(h));
    if (h.product != g_header.product || h.magic != g_header.magic || h.version != g_header.version || h.digest != g_header.digest || h.total != size) return false;
    for (int i = 0; i < 5; ++i)
        if (h.sizes[i] && (h.offsets[i] < sizeof(h) || h.offsets[i] > size || h.sizes[i] > size - h.offsets[i])) return false;
    return true;
}

// Everything besides the scripts that the compiler's output depends on.
bool Salt(Hash& out) {
    const auto* nt = ds2::ExeHeaders();
    DWORD exe[] = {nt->FileHeader.TimeDateStamp, nt->OptionalHeader.SizeOfImage, nt->OptionalHeader.CheckSum, g_header.product, g_header.version, g_header.digest,
                   static_cast<DWORD>(*reinterpret_cast<const BYTE*>(g_compile))};
    out = HashBytes(exe, sizeof(exe));
    using Enum_t = BOOL(WINAPI*)(HANDLE, HMODULE*, DWORD, DWORD*);
    const auto enumModules = reinterpret_cast<Enum_t>(GetProcAddress(GetModuleHandleA("kernel32.dll"), "K32EnumProcessModules"));
    std::vector<HMODULE> modules(1024);
    DWORD got = 0;
    if (!enumModules || !enumModules(GetCurrentProcess(), modules.data(), static_cast<DWORD>(modules.size() * sizeof(HMODULE)), &got)) return false;
    modules.resize(std::min<size_t>(modules.size(), got / sizeof(HMODULE)));
    std::vector<std::string> plugins;
    for (HMODULE m : modules) {
        char path[MAX_PATH];
        const DWORD n = GetModuleFileNameA(m, path, MAX_PATH);
        if (n < 4 || n >= MAX_PATH || _stricmp(path + n - 4, ".asi")) continue;
        const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(m);
        const auto* h = reinterpret_cast<const IMAGE_NT_HEADERS32*>(reinterpret_cast<const BYTE*>(m) + dos->e_lfanew);
        const char* name = std::strrchr(path, '\\');
        char line[MAX_PATH + 32];
        std::snprintf(line, sizeof(line), "%s %08lx %08lx", name ? name : path, h->FileHeader.TimeDateStamp, h->OptionalHeader.SizeOfImage);
        _strlwr_s(line);
        plugins.push_back(line);
    }
    std::sort(plugins.begin(), plugins.end());
    for (const std::string& p : plugins) out = HashBytes(p.data(), p.size(), out);
    return true;
}

bool WritableDir(const std::string& dir) {
    CreateDirectoryA(dir.c_str(), nullptr);
    char probe[32];
    std::snprintf(probe, sizeof(probe), "\\probe%lu.tmp", GetCurrentProcessId());
    HANDLE f = CreateFileA((dir + probe).c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_TEMPORARY | FILE_FLAG_DELETE_ON_CLOSE, nullptr);
    if (f == INVALID_HANDLE_VALUE) return false;
    CloseHandle(f);
    return true;
}

std::string StorePath() {
    char dir[MAX_PATH];
    HMODULE self = nullptr;
    GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, reinterpret_cast<LPCSTR>(&StorePath), &self);
    const DWORD n = GetModuleFileNameA(self, dir, MAX_PATH);
    if (!n || n >= MAX_PATH) return std::string();
    std::string d(dir, static_cast<size_t>(std::strrchr(dir, '\\') - dir));
    d += "\\cache";
    if (!WritableDir(d)) {
        char local[MAX_PATH];
        const DWORD k = GetEnvironmentVariableA("LOCALAPPDATA", local, MAX_PATH);
        if (!k || k >= MAX_PATH) return std::string();
        d = std::string(local) + "\\DS2Revival";
        CreateDirectoryA(d.c_str(), nullptr);
        d += "\\cache";
        if (!WritableDir(d)) return std::string();
    }
    char name[48];
    std::snprintf(name, sizeof(name), "\\scripts-%08lx.bin", ds2::ExeTimestamp());
    return d + name;
}

// The whole file, if it fits this game, these plugins and its own check sum.
void ReadStore() {
    HANDLE f = CreateFileA(g_path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
    if (f == INVALID_HANDLE_VALUE) return;
    const DWORD size = GetFileSize(f, nullptr);
    BYTE* data = size > sizeof(FileHeader) && size <= kMaxFile ? static_cast<BYTE*>(VirtualAlloc(nullptr, size, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE)) : nullptr;
    DWORD got = 0;
    const bool read = data && ReadFile(f, data, size, &got, nullptr) && got == size;
    CloseHandle(f);
    FileHeader h = {};
    if (read) std::memcpy(&h, data, sizeof(h));
    bool good = read && !std::memcmp(h.magic, kMagic, sizeof(kMagic)) && h.salt == g_salt && h.bytes == size - sizeof(h) && HashBytes(data + sizeof(h), h.bytes) == h.content;
    const BYTE *p = data + sizeof(h), *end = data + size;
    for (DWORD i = 0; good && i < h.count; ++i) {
        FileEntry e;
        good = static_cast<size_t>(end - p) >= sizeof(e);
        if (!good) break;
        std::memcpy(&e, p, sizeof(e));
        p += sizeof(e);
        Entry* entry = new Entry;
        entry->key = e.key;
        for (DWORD k = 0; good && k < e.includes; ++k) {
            DWORD len = 0;
            good = static_cast<size_t>(end - p) >= sizeof(Hash) + 4;
            if (!good) break;
            Include inc;
            std::memcpy(&inc.content, p, sizeof(Hash));
            std::memcpy(&len, p + sizeof(Hash), 4);
            p += sizeof(Hash) + 4;
            good = len < 1024 && static_cast<size_t>(end - p) >= ((len + 3) & ~3u);
            if (!good) break;
            inc.name.assign(reinterpret_cast<const char*>(p), len);
            p += (len + 3) & ~3u;
            entry->includes.push_back(inc);
        }
        good = good && e.packed && e.packed <= e.size && e.size <= kMaxImage && static_cast<size_t>(end - p) >= ((e.packed + 3) & ~3u);
        if (!good) {
            delete entry;
            break;
        }
        entry->before = e.before, entry->after = e.after;
        entry->data = p, entry->size = e.size, entry->packed = e.packed;
        p += (e.packed + 3) & ~3u;
        AddEntry(g_entries, entry);
    }
    if (!good) {
        g_entries.clear();
        if (data) VirtualFree(data, 0, MEM_RELEASE);
        ds2::log().Detail("scripts: %s is from another version or damaged - scripts are compiled again", g_path.c_str());
    }
}

void Prepare() {
    g_ready = true;
    g_headerInit(&g_header, nullptr);
    if (!Salt(g_salt)) {
        g_off = true;
        return;
    }
    g_path = StorePath();
    if (g_path.empty()) {
        g_off = true;
        ds2::log().Write("scripts: no folder to keep compiled scripts in - they are compiled at every start");
        return;
    }
    const LONGLONG t0 = Now();
    ReadStore();
    if (!g_entries.empty()) ds2::log().Detail("scripts: %u ready-made scripts read in %.0f ms (%s)", static_cast<unsigned>(g_entries.size()), MsSince(t0), g_path.c_str());
}

// What an include is in this run: the path the engine's naming key gives it and the file's content.
const Hash& IncludeNow(const std::string& name) {
    const auto known = g_includeNow.find(name);
    if (known != g_includeNow.end()) return known->second;
    Hash h = {};
    Text path = {g_emptyText};
    void* fs = *g_fileSystem;
    if (*g_namingKey && fs && g_resolve(*g_namingKey, nullptr, name.c_str(), &path)) {
        DWORD file = 0, memory = 0;
        Virtual<void*>(fs, 0x0C, &file, path.p, 0);
        if (file) {
            Virtual<void*>(fs, 0x3C, &memory, file, 0, -1);
            if (memory) {
                const DWORD size = Virtual<DWORD>(fs, 0x2C, memory);
                const void* data = Virtual<const void*>(fs, 0x44, memory, 0);
                if (data) h = HashBytes(data, size, HashBytes(path.p, std::strlen(path.p)));
                Virtual<void>(fs, 0x14, memory);
            }
            Virtual<void>(fs, 0x18, file);
        }
    }
    g_textFree(&path, nullptr);
    return g_includeNow[name] = h;
}

bool Fresh(const Entry& e) {
    for (const Include& inc : e.includes)
        if (!(IncludeNow(inc.name) == inc.content)) return false;
    return true;
}

// ---- What a running compile includes ---------------------------------------------------------------------------------------------------------
struct Recording {
    bool on = false, plain = true;
    std::string pending;
    std::vector<Include> includes;
} g_rec;

bool __fastcall ResolveHook(void* key, void* edx, const char* name, Text* out) {
    const bool found = g_resolve(key, edx, name, out);
    if (g_rec.on) {
        if (!found || !g_rec.pending.empty()) g_rec.plain = false;   // found next to the including file, or an include that did not open
        g_rec.pending = found && name ? name : "";
    }
    return found;
}

void __fastcall ScannerInitHook(void* scanner, void* edx, const char* name, const void* data, DWORD size, DWORD owned) {
    if (g_rec.on) {
        if (g_rec.pending.empty()) g_rec.plain = false;
        else g_rec.includes.push_back({g_rec.pending, HashBytes(data, size, HashBytes(name, std::strlen(name)))});
        g_rec.pending.clear();
    }
    g_scannerInit(scanner, edx, name, data, size, owned);
}

Hash Key(const char* name, const char* text, DWORD size, BYTE option) {
    std::string n(name ? name : "");
    for (char& c : n)
        if (c >= 'A' && c <= 'Z') c += 'a' - 'A';
    n += '\0';
    n += static_cast<char>(option);
    return HashBytes(text, size, HashBytes(n.data(), n.size()));
}

BYTE* Token(BYTE* compiler) {   // the main scanner's token value (after a reset it is the only scanner)
    BYTE* head = *reinterpret_cast<BYTE**>(compiler + kScanners);
    BYTE* first = *reinterpret_cast<BYTE**>(head);
    return first == head ? nullptr : *reinterpret_cast<BYTE**>(first + 8) + kScannerToken;
}
Left GetLeft(BYTE* compiler) {
    Left v = {};
    if (const BYTE* t = Token(compiler)) std::memcpy(v.w, t, 8);
    std::memcpy(v.w + 2, compiler + kParserToken, 8);
    std::memcpy(v.w + 4, compiler + kParserResult, 8);
    return v;
}
void SetLeft(BYTE* compiler, const Left& v) {
    if (BYTE* t = Token(compiler)) std::memcpy(t, v.w, 8);
    std::memcpy(compiler + kParserToken, v.w + 2, 8);
    std::memcpy(compiler + kParserResult, v.w + 4, 8);
}

// The entry's image in `to`.
bool Unpack(const Entry& e, std::vector<BYTE>& to) {
    to.resize(e.size);
    ULONG got = e.size;
    if (e.packed == e.size) std::memcpy(to.data(), e.data, e.size);
    else if (!g_unpack || g_unpack(kLznt1, to.data(), e.size, e.data, e.packed, &got) < 0 || got != e.size) return false;
    return GoodImage(to.data(), e.size);
}

// The compiler's result as an image in g_image.
bool TakeImage(BYTE* compiler) {
    void* pack = *reinterpret_cast<void**>(compiler + kCompilerPack);
    const DWORD size = g_packSize(pack, nullptr);
    if (size < sizeof(ImageHeader) || size > kMaxImage) return false;
    g_image.assign(size, 0);   // zeros: the padding between the sections stays the same in every run
    g_packSave(pack, nullptr, g_image.data(), size);
    reinterpret_cast<ImageHeader*>(g_image.data())->owner = *reinterpret_cast<const DWORD*>(compiler + kCompilerOwner);
    return GoodImage(g_image.data(), size);
}

Entry* PackImage() {
    Entry* e = new Entry;
    e->size = e->packed = static_cast<DWORD>(g_image.size());
    const BYTE* from = g_image.data();
    std::vector<BYTE> small(g_image.size());
    ULONG n = 0;
    if (g_pack && g_unpack && g_pack(kLznt1, g_image.data(), e->size, small.data(), e->size - 1, 4096, &n, g_packWork.data()) >= 0 && n && n < e->size) from = small.data(), e->packed = n;
    BYTE* data = static_cast<BYTE*>(std::malloc(e->packed));
    if (!data) {
        delete e;
        return nullptr;
    }
    std::memcpy(data, from, e->packed);
    e->data = data;
    return e;
}

// Test runs. The upper halves of 32-bit starting values are the left-over described at the top: a difference there is counted apart.
void CompareImages(const char* name, const std::vector<BYTE>& was, std::vector<BYTE> now, bool sameLeft) {
    if (was == now) {
        ++g_stats.same;
        return;
    }
    const ImageHeader h = *reinterpret_cast<const ImageHeader*>(now.data());
    std::string where;
    unsigned n = 0;
    for (size_t i = 0; was.size() == now.size() && i < now.size(); ++i) {
        if (was[i] == now[i] || ++n > 12) continue;
        char b[32];
        std::snprintf(b, sizeof(b), " %x:%02x/%02x", static_cast<unsigned>(i), was[i], now[i]);
        where += b;
    }
    if (was.size() == now.size()) {
        for (DWORD at = h.offsets[1], end = at + h.sizes[1]; at + 0x14 <= end;) {   // id, flags, name, starting value (64 bits) [, description]
            DWORD v[2];
            std::memcpy(v, now.data() + at, 8);
            if (v[0] != 9 || (v[1] & 8)) std::memcpy(now.data() + at + 0x10, was.data() + at + 0x10, 4);   // not a (64-bit) float, or the name of a gas value
            at += v[1] & 1 ? 0x18 : 0x14;
        }
    }
    const bool leftOver = was == now;
    ++(leftOver ? g_stats.leftOver : g_stats.differ);
    ds2::log().Write("%s scripts: '%s': the stored image is not what the compiler makes%s: %u and %u bytes, %u differ:%s", leftOver ? "note" : "FAIL", name,
                     !leftOver ? "" : sameLeft ? " (only values nothing reads, same order)" : " (only values nothing reads, other order)", static_cast<unsigned>(was.size()), static_cast<unsigned>(now.size()), n,
                     where.c_str());
}

bool __fastcall CompileHook(BYTE* compiler, void* edx, const char* name, const char* text, DWORD size, const BYTE* source) {
    const DWORD state = source ? *reinterpret_cast<const DWORD*>(source + kSourceState) : 2;
    if (g_off || state > 1 || !text || !size) return g_compile(compiler, edx, name, text, size, source);
    const LONGLONG t0 = Now();
    if (!g_ready) {
        Prepare();
        if (g_off) return g_compile(compiler, edx, name, text, size, source);
    }
    const Hash key = Key(name, text, size, source[kSourceFlag]);
    const Left before = GetLeft(compiler);
    const bool anyOrder = g_anyOrderThread == GetCurrentThreadId();
    const auto it = g_entries.find(key);
    Entry* known = nullptr;
    bool stale = false;
    for (Entry* e = it == g_entries.end() ? nullptr : it->second; e; e = e->other) {   // the newest whose includes are this run's; best after the same script
        if (known && !(e->before == before)) continue;
        if (!Fresh(*e)) {
            stale = true;
            continue;
        }
        known = e;
        if (e->before == before) break;
    }
    if (!known && stale) ++g_stats.stale;
    const bool sameLeft = known && known->before == before;
    const bool first = !g_stats.stored && !g_stats.compiled;   // before the first script the values are unset memory in the game too
    if (known && !g_check && g_starting && !anyOrder && !sameLeft && !first) {
        known = nullptr;
        ++g_stats.order;
    }
    if (known && !Unpack(*known, g_image)) known = nullptr;
    if (known && !g_check) {
        Virtual<void>(compiler, 4);   // Reset, as the compiler begins
        g_packRead(*reinterpret_cast<void**>(compiler + kCompilerPack), nullptr, g_image.data());
        *reinterpret_cast<DWORD*>(compiler + kCompilerOwner) = reinterpret_cast<const ImageHeader*>(g_image.data())->owner;
        SetLeft(compiler, anyOrder ? before : known->after);
        known->used = true;
        ++g_stats.stored;
        g_stats.storedMs += MsSince(t0);
        return true;
    }
    std::vector<BYTE> was;
    if (known) was.swap(g_image);
    const Recording outer = g_rec;
    g_rec = Recording();
    g_rec.on = true;
    const bool ok = g_compile(compiler, edx, name, text, size, source);
    const Recording rec = g_rec;
    g_rec = outer;
    if (ok && rec.plain && rec.pending.empty() && TakeImage(compiler)) {
        if (known) {
            CompareImages(name, was, g_image, sameLeft);
        } else if (Entry* e = PackImage()) {
            e->key = key, e->includes = rec.includes, e->before = before, e->after = GetLeft(compiler), e->used = true;
            AcquireSRWLockExclusive(&g_lock);
            AddEntry(g_entries, e);
            ReleaseSRWLockExclusive(&g_lock);
            g_lastNew = GetTickCount() | 1;
            if (!g_firstNew) g_firstNew = g_lastNew;
        }
    }
    if (anyOrder) SetLeft(compiler, before);
    ++g_stats.compiled;
    g_stats.compiledMs += MsSince(t0);
    return ok;
}

// ---- Writing -----------------------------------------------------------------------------------------------------------------------------
DWORD WINAPI WriteStore(LPVOID param) {
    std::vector<Entry*>* list = static_cast<std::vector<Entry*>*>(param);
    const LONGLONG t0 = Now();
    std::string out(sizeof(FileHeader), '\0');
    size_t bytes = 0;
    for (const Entry* e : *list) bytes += e->packed + 128;
    out.reserve(bytes + sizeof(FileHeader));
    DWORD count = 0;
    for (const Entry* e : *list) {
        if (bytes > kMaxFile / 2 && !e->used) continue;   // many mods later: only what this run needed
        const FileEntry fe = {e->key, e->before, e->after, e->size, e->packed, static_cast<DWORD>(e->includes.size())};
        out.append(reinterpret_cast<const char*>(&fe), sizeof(fe));
        for (const Include& inc : e->includes) {
            const DWORD len = static_cast<DWORD>(inc.name.size());
            out.append(reinterpret_cast<const char*>(&inc.content), sizeof(Hash));
            out.append(reinterpret_cast<const char*>(&len), 4);
            out.append(inc.name);
            out.append((4 - (len & 3)) & 3, '\0');
        }
        out.append(reinterpret_cast<const char*>(e->data), e->packed);
        out.append((4 - (e->packed & 3)) & 3, '\0');
        ++count;
    }
    delete list;
    FileHeader h = {};
    std::memcpy(h.magic, kMagic, sizeof(kMagic));
    h.salt = g_salt, h.count = count, h.bytes = static_cast<DWORD>(out.size() - sizeof(h));
    h.content = HashBytes(out.data() + sizeof(h), h.bytes);
    std::memcpy(&out[0], &h, sizeof(h));
    char ext[24];
    std::snprintf(ext, sizeof(ext), ".%lu.tmp", GetCurrentProcessId());
    const std::string tmp = g_path + ext;
    DWORD put = 0;
    HANDLE f = CreateFileA(tmp.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    bool ok = f != INVALID_HANDLE_VALUE;
    if (ok) {
        ok = WriteFile(f, out.data(), static_cast<DWORD>(out.size()), &put, nullptr) && put == out.size();
        CloseHandle(f);
        ok = ok && MoveFileExA(tmp.c_str(), g_path.c_str(), MOVEFILE_REPLACE_EXISTING);
        if (!ok) DeleteFileA(tmp.c_str());
    }
    if (ok) ds2::log().Detail("scripts: %lu compiled scripts kept for the next start (%lu KB, %.0f ms on a worker thread)", count, static_cast<DWORD>(out.size() / 1024), MsSince(t0));
    else ds2::log().Write("scripts: the compiled scripts could not be written to %s (error %lu)", g_path.c_str(), GetLastError());
    InterlockedExchange(&g_writing, 0);
    return 0;
}

constexpr char kLoadPattern[] = "55 8B EC 83 EC 30 89 4D D0 C6 45 FF 01 C6 45 FE 01 8B 45 D0 83 78 1C 00";
constexpr char kIncludePattern[] = "55 8B EC 81 EC 5C 01 00 00 56 57 89 8D C4 FE FF FF 8B 45 08 FF 70 18";
constexpr char kPackSizePattern[] = "55 8B EC 83 EC 18 89 4D E8 C7 45 F4 44 00 00 00 8B 45 E8 83 C0 28";
constexpr char kPackSavePattern[] = "55 8B EC 83 EC 28 56 57 89 4D D8 8B 45 08 89 45 F0 8B 45 F0 89 45 F4";
constexpr char kPackReadPattern[] = "55 8B EC 83 EC 50 56 57 89 4D B0 8B 45 08 89 45 F4 8B 45 B0 83 C0 28";
constexpr char kResetPattern[] = "55 8B EC 81 EC CC 00 00 00 57 89 8D 34 FF FF FF 8B 8D 34 FF FF FF E8";
// offsets from the functions' starts, the same in both exes (the functions are byte for byte the same apart from addresses)
constexpr DWORD kCompileCall = 0xED;
constexpr DWORD kEmptyText = 0x47, kKeyTest = 0x4D, kResolveCall = 0x6B, kTextFreeCall = 0x25C, kFileSystem = 0x2BA, kScannerInitCall = 0x431;
constexpr DWORD kHeaderInitCall = 0x20;

BYTE At(DWORD a) { return *reinterpret_cast<const BYTE*>(a); }
DWORD Dword(DWORD a) { return *reinterpret_cast<const DWORD*>(a); }

}  // namespace

// Called once per frame by effectscripts.cpp (main thread).
void ScriptStoreFrame() {
    if (!g_firstNew || g_writing) return;
    const DWORD now = GetTickCount();
    if (now - g_lastNew < 3000 && now - g_firstNew < 20000) return;
    g_firstNew = 0;
    std::vector<Entry*>* list = new std::vector<Entry*>;
    AcquireSRWLockShared(&g_lock);
    for (const auto& e : g_entries) {
        const size_t from = list->size();
        for (Entry* v = e.second; v; v = v->other) list->push_back(v);
        std::reverse(list->begin() + from, list->end());   // the reader puts each one before the last: the newest is first again
    }
    ReleaseSRWLockShared(&g_lock);
    InterlockedExchange(&g_writing, 1);
    HANDLE t = CreateThread(nullptr, 0, WriteStore, list, 0, nullptr);
    if (t) {
        SetThreadPriority(t, THREAD_PRIORITY_BELOW_NORMAL);
        CloseHandle(t);
    } else {
        delete list;
        g_writing = 0;
    }
}

void LogScriptStore(const char* when) {
    if (!g_ready || g_off) return;
    ds2::log().Write("scripts: %s: %u ready-made (%.0f ms), %u compiled (%.0f ms)%s", when, g_stats.stored, g_stats.storedMs, g_stats.compiled, g_stats.compiledMs, g_stats.stale ? ", some because an included file changed" : "");
    if (g_stats.order) ds2::log().Detail("scripts: %u of them compiled again because another script came before them this time", g_stats.order);
    if (g_check) ds2::log().Write("scripts: check: %u stored scripts are what the compiler makes, %u except values nothing reads, %u are not", g_stats.same, g_stats.leftOver, g_stats.differ);
}

void ScriptStoreMenu() { g_starting = false; }
void ScriptStoreAnyOrder(bool on) { g_anyOrderThread = on ? GetCurrentThreadId() : 0; }
bool ScriptStoreGameOrder() { return g_check == 2; }

bool InstallScriptStore() {
    const DWORD load = ds2::FindUnique(kLoadPattern), include = ds2::FindUnique(kIncludePattern), size = ds2::FindUnique(kPackSizePattern), save = ds2::FindUnique(kPackSavePattern),
                read = ds2::FindUnique(kPackReadPattern), reset = ds2::FindUnique(kResetPattern);
    if (!load || !include || !size || !save || !read || !reset) {
        ds2::log().Write("SKIP FastStart (compiled scripts): the script loader was not found (different exe build?)");
        return false;
    }
    const DWORD calls[] = {load + kCompileCall, include + kResolveCall, include + kTextFreeCall, include + kScannerInitCall, save + kHeaderInitCall};
    bool fits = At(include + kKeyTest) == 0x83 && At(include + kKeyTest + 1) == 0x3D && At(include + kFileSystem) == 0xA1 && At(include + kEmptyText - 3) == 0xC7;
    for (const DWORD c : calls) fits = fits && At(c) == 0xE8;
    if (!fits) {
        ds2::log().Write("SKIP FastStart (compiled scripts): unexpected code at %08lX / %08lX (different exe build?)", load, include);
        return false;
    }
    QueryPerformanceFrequency(&g_freq);
    char env[8] = {};
    if (ds2::TestInstanceLog() && GetEnvironmentVariableA("DS2_SCRIPTSTORE_CHECK", env, sizeof(env)) == 1) g_check = env[0] == '2' ? 2 : 1;
    if (HMODULE nt = GetModuleHandleA("ntdll.dll")) {
        using Work_t = LONG(WINAPI*)(USHORT format, ULONG* pack, ULONG* unpack);
        const auto work = reinterpret_cast<Work_t>(GetProcAddress(nt, "RtlGetCompressionWorkSpaceSize"));
        ULONG packBytes = 0, unpackBytes = 0;
        if (work && work(kLznt1, &packBytes, &unpackBytes) >= 0) {
            g_packWork.resize(packBytes);
            g_pack = reinterpret_cast<Pack_t>(GetProcAddress(nt, "RtlCompressBuffer"));
            g_unpack = reinterpret_cast<Unpack_t>(GetProcAddress(nt, "RtlDecompressBuffer"));
        }
    }
    g_compile = reinterpret_cast<Compile_t>(Rel32Target(load + kCompileCall));
    g_packSize = reinterpret_cast<PackSize_t>(size);
    g_packSave = reinterpret_cast<PackSave_t>(save);
    g_packRead = reinterpret_cast<PackRead_t>(read);
    g_headerInit = reinterpret_cast<HeaderInit_t>(Rel32Target(save + kHeaderInitCall));
    g_resolve = reinterpret_cast<Resolve_t>(Rel32Target(include + kResolveCall));
    g_scannerInit = reinterpret_cast<ScannerInit_t>(Rel32Target(include + kScannerInitCall));
    g_textFree = reinterpret_cast<TextFree_t>(Rel32Target(include + kTextFreeCall));
    g_namingKey = reinterpret_cast<void**>(Dword(include + kKeyTest + 2));
    g_fileSystem = reinterpret_cast<void**>(Dword(include + kFileSystem + 1));
    g_emptyText = reinterpret_cast<const char*>(Dword(include + kEmptyText));
    if (!ds2::RedirectCall(include + kResolveCall, Rel32Target(include + kResolveCall), reinterpret_cast<DWORD>(ResolveHook), "FastStart (include name)")) return false;
    if (!ds2::RedirectCall(include + kScannerInitCall, Rel32Target(include + kScannerInitCall), reinterpret_cast<DWORD>(ScannerInitHook), "FastStart (include file)")) return false;
    return ds2::RedirectCall(load + kCompileCall, Rel32Target(load + kCompileCall), reinterpret_cast<DWORD>(CompileHook), "FastStart (script compiler)");
}
