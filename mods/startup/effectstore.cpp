// DS2Fixes: a compiled effect is kept on disk, so that it is not compiled again ([Fixes] FastStart).
//
// The game's 12 effects (.fx: ground, water, glow, shadow blur) are texts. It hands each one to D3DXCreateEffect at every start and again for
// every loaded game, when the renderer reads its shaders anew. The water effect alone takes 0.25 to 0.3 s there, the other eleven 0.05 s.
//
// D3DXCreateEffect works in two steps, in the Steam game's d3dx9_29.dll and in the library inside Broken World's exe alike: the text becomes a
// compiled block (D3DXCreateEffectCompiler and CompileEffect), then the effect is made from the block. The function also takes such a block in
// place of the text (it begins with FE FF 09 01) and then goes straight to the second step. This file stands in front of the game's one call
// (in the effect loader, Steam v2.3 0x53241A, Broken World 0x53226A; the code around it is the same in both): it does the first step itself,
// once per text, and hands over the block.
//
// The first step knows nothing of the graphics card or its driver: a block depends on the text (as the other plugins have changed it, e.g.
// [Graphics] FinerWater) and on the library. Both are part of the key. Any failure: the game's own call with the text.
// Test: DS2_SCRIPTSTORE_CHECK=1 compiles every text and compares the block with the stored one.
//
// The file: scripts\cache\effects-<exe time stamp>.bin (store.h). It can be deleted at any time and is never part of a download.
#include "../common/plugin.h"
#include "../fixes/rel32.h"
#include "store.h"

#include <cstring>
#include <string>
#include <unordered_map>
#include <vector>

namespace {

using namespace startup;

struct Blob;   // ID3DXBuffer, ID3DXEffectCompiler: only their functions are used
template <int kSlot, class Fn> Fn Method(void* object) { return reinterpret_cast<Fn>((*static_cast<void***>(object))[kSlot]); }
void Release(void* object) {
    if (object) Method<2, ULONG(__stdcall*)(void*)>(object)(object);
}

using CreateEffect_t = HRESULT(__stdcall*)(void* device, const void* data, UINT size, const void* defines, void* include, DWORD flags, void* pool, void** effect, Blob** errors);
using CreateCompiler_t = HRESULT(__stdcall*)(const void* data, UINT size, const void* defines, void* include, DWORD flags, void** compiler, Blob** errors);
using CompileEffect_t = HRESULT(__stdcall*)(void* compiler, DWORD flags, Blob** block, Blob** errors);
constexpr int kCompileEffect = 0xEC / 4;
constexpr DWORD kBlockMark = 0xFEFF0901, kMaxBlock = 0x400000, kMaxFile = 0x2000000;
constexpr char kMagic[8] = {'D', 'S', '2', 'E', 'F', 'F', 'X', '1'};

CreateEffect_t g_createEffect;
CreateCompiler_t g_createCompiler;
std::unordered_map<Hash, std::vector<BYTE>, HashOf> g_blocks;
Hash g_library;   // the exe and the library's file
std::string g_path;
bool g_ready, g_check;
DWORD g_lastNew;   // tick; 0 = nothing to write
volatile LONG g_writing;
LONGLONG g_ticks;        // spent on effects since the last line in the log
unsigned g_made, g_compiled;

struct FileHeader {
    char magic[8];
    Hash library, content;
    DWORD count, bytes;
};

bool ReadAll(std::vector<BYTE>& to) {
    HANDLE f = CreateFileA(g_path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
    if (f == INVALID_HANDLE_VALUE) return false;
    const DWORD size = GetFileSize(f, nullptr);
    DWORD got = 0;
    bool ok = size > sizeof(FileHeader) && size <= kMaxFile;
    if (ok) {
        to.resize(size);
        ok = ReadFile(f, to.data(), size, &got, nullptr) && got == size;
    }
    CloseHandle(f);
    return ok;
}

void Prepare() {
    g_ready = true;
    char env[8];
    g_check = GetEnvironmentVariableA("DS2_SCRIPTSTORE_CHECK", env, sizeof(env)) != 0;
    g_path = CacheFile("effects");
    std::vector<BYTE> all;
    if (g_path.empty() || !ReadAll(all)) return;
    FileHeader h;
    std::memcpy(&h, all.data(), sizeof(h));
    bool good = !std::memcmp(h.magic, kMagic, sizeof(kMagic)) && h.library == g_library && h.bytes == all.size() - sizeof(h) && HashBytes(all.data() + sizeof(h), h.bytes) == h.content;
    size_t at = sizeof(h);
    for (DWORD i = 0; good && i < h.count; ++i) {
        Hash key;
        DWORD size = 0;
        good = all.size() - at >= sizeof(key) + 4;
        if (!good) break;
        std::memcpy(&key, &all[at], sizeof(key));
        std::memcpy(&size, &all[at + sizeof(key)], 4);
        at += sizeof(key) + 4;
        good = size >= 8 && size <= kMaxBlock && all.size() - at >= size;
        if (!good) break;
        g_blocks[key].assign(all.begin() + at, all.begin() + at + size);
        at += size;
    }
    if (!good) {
        g_blocks.clear();
        ds2::log().Detail("effects: %s is from another version or damaged - the effects are compiled again", g_path.c_str());
    }
}

bool Compile(const void* text, UINT size, std::vector<BYTE>& to) {
    void* compiler = nullptr;
    Blob *block = nullptr, *errors = nullptr;
    bool ok = SUCCEEDED(g_createCompiler(text, size, nullptr, nullptr, 0, &compiler, &errors)) && compiler;
    Release(errors), errors = nullptr;
    if (ok) {
        const CompileEffect_t compile = Method<kCompileEffect, CompileEffect_t>(compiler);
        ok = SUCCEEDED(compile(compiler, 0, &block, &errors)) && block;
    }
    Release(errors);
    if (ok) {
        const BYTE* p = Method<3, const BYTE*(__stdcall*)(void*)>(block)(block);
        const DWORD n = Method<4, DWORD(__stdcall*)(void*)>(block)(block);
        ok = p && n >= 8 && n <= kMaxBlock && *reinterpret_cast<const DWORD*>(p) == kBlockMark;
        if (ok) to.assign(p, p + n);
    }
    Release(block);
    Release(compiler);
    return ok;
}

// The compiler leaves the 1 to 3 bytes behind a name's end, up to the next multiple of four, as its memory had them: two compiles of one text
// differ there and nowhere else.
bool SameBlock(const std::vector<BYTE>& a, const std::vector<BYTE>& b) {
    if (a.size() != b.size()) return false;
    for (size_t i = 0; i < a.size(); ++i) {
        if (a[i] == b[i]) continue;
        bool filler = false;
        for (size_t q = i & ~3u, back = 0; !filler && q >= 4 && back < 256; ++back) {
            q -= 4;
            DWORD len;   // of a name with its closing zero, in front of it
            std::memcpy(&len, &a[q], 4);
            const size_t end = q + 4 + len;
            filler = len && len <= 1024 && end <= i && i < ((end + 3) & ~static_cast<size_t>(3)) && !a[end - 1] && !b[end - 1];
        }
        if (!filler) return false;
    }
    return true;
}

HRESULT Create(void* device, const void* data, UINT size, const void* defines, void* include, DWORD flags, void* pool, void** effect, Blob** errors) {
    if (!data || size < 4 || defines || include || flags || *static_cast<const DWORD*>(data) == kBlockMark) return g_createEffect(device, data, size, defines, include, flags, pool, effect, errors);
    if (!g_ready) Prepare();
    const Hash key = HashBytes(data, size, g_library);
    auto it = g_blocks.find(key);
    if (it == g_blocks.end() || g_check) {
        std::vector<BYTE> block;
        if (!Compile(data, size, block)) return g_createEffect(device, data, size, defines, include, flags, pool, effect, errors);
        if (it != g_blocks.end()) {
            const bool same = SameBlock(it->second, block);
            ds2::log().Write("%s effects: the stored block of a text of %u bytes is %s", same ? "OK" : "FAIL", size, same ? "what the compiler makes" : "NOT what the compiler makes");
        } else {
            g_lastNew = GetTickCount() | 1;
            ++g_compiled;
        }
        std::vector<BYTE>& kept = g_blocks[key];
        kept.swap(block);
        it = g_blocks.find(key);
    }
    const HRESULT hr = g_createEffect(device, it->second.data(), static_cast<UINT>(it->second.size()), nullptr, nullptr, flags, pool, effect, errors);
    if (SUCCEEDED(hr)) return hr;
    if (errors) Release(*errors), *errors = nullptr;
    return g_createEffect(device, data, size, defines, include, flags, pool, effect, errors);
}

LONGLONG Now() {
    LARGE_INTEGER t;
    QueryPerformanceCounter(&t);
    return t.QuadPart;
}

HRESULT __stdcall HookCreateEffect(void* device, const void* data, UINT size, const void* defines, void* include, DWORD flags, void* pool, void** effect, Blob** errors) {
    const LONGLONG t0 = Now();
    const HRESULT hr = Create(device, data, size, defines, include, flags, pool, effect, errors);
    g_ticks += Now() - t0;
    ++g_made;
    return hr;
}

DWORD WINAPI WriteStore(LPVOID param) {
    std::string* out = static_cast<std::string*>(param);
    FileHeader h;
    std::memcpy(&h, out->data(), sizeof(h));
    h.content = HashBytes(out->data() + sizeof(h), h.bytes);
    std::memcpy(&(*out)[0], &h, sizeof(h));
    char ext[24];
    std::snprintf(ext, sizeof(ext), ".%lu.tmp", GetCurrentProcessId());
    const std::string tmp = g_path + ext;
    DWORD put = 0;
    HANDLE f = CreateFileA(tmp.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (f != INVALID_HANDLE_VALUE) {
        const bool ok = WriteFile(f, out->data(), static_cast<DWORD>(out->size()), &put, nullptr) && put == out->size();
        CloseHandle(f);
        if (!ok || !MoveFileExA(tmp.c_str(), g_path.c_str(), MOVEFILE_REPLACE_EXISTING)) DeleteFileA(tmp.c_str());
        else ds2::log().Detail("effects: %lu compiled effects kept for the next start (%lu KB)", h.count, static_cast<DWORD>(out->size() / 1024));
    }
    delete out;
    InterlockedExchange(&g_writing, 0);
    return 0;
}

}  // namespace

// Called once per frame by effectscripts.cpp (main thread, the one that loads the effects; a loading screen is a frame too).
void EffectStoreFrame() {
    if (g_made) {
        LARGE_INTEGER f;
        QueryPerformanceFrequency(&f);
        ds2::log().Detail("effects: %u made in %.0f ms, %u of them compiled", g_made, static_cast<double>(g_ticks) * 1000.0 / static_cast<double>(f.QuadPart), g_compiled);
        g_made = g_compiled = 0;
        g_ticks = 0;
    }
    if (!g_lastNew || g_writing || static_cast<int>(GetTickCount() - g_lastNew) < 3000) return;
    g_lastNew = 0;
    if (g_path.empty()) return;
    std::string* out = new std::string(sizeof(FileHeader), '\0');
    FileHeader h = {};
    std::memcpy(h.magic, kMagic, sizeof(kMagic));
    h.library = g_library;
    for (const auto& b : g_blocks) {
        const DWORD size = static_cast<DWORD>(b.second.size());
        if (out->size() + size > kMaxFile / 2) break;
        out->append(reinterpret_cast<const char*>(&b.first), sizeof(Hash));
        out->append(reinterpret_cast<const char*>(&size), 4);
        out->append(reinterpret_cast<const char*>(b.second.data()), size);
        ++h.count;
    }
    h.bytes = static_cast<DWORD>(out->size() - sizeof(h));
    std::memcpy(&(*out)[0], &h, sizeof(h));
    InterlockedExchange(&g_writing, 1);
    HANDLE t = CreateThread(nullptr, 0, WriteStore, out, 0, nullptr);
    if (t) {
        CloseHandle(t);
    } else {
        delete out;
        g_writing = 0;
    }
}

void InstallEffectStore() {
    // push errors; ...; push &effect; mov ecx,length; push 0 (pool, flags, include, defines); push ecx; errors = 0; push text; push device; call
    constexpr char kPattern[] = "8D 55 B4 52 8B 55 08 8D 4B 04 51 8B 4D 0C 6A 00 6A 00 6A 00 6A 00 51 C7 45 B4 00 00 00 00 8B 80 C0 06 00 00 52 50 89 5D F4 E8";
    constexpr DWORD kCall = 41;
    const DWORD at = ds2::FindUnique(kPattern);
    if (!at) {
        ds2::log().Write("SKIP FastStart, effects: the game's effect loader was not found (different exe build?)");
        return;
    }
    const DWORD target = fixes::Rel32Target(at + kCall);
    const BYTE* t = reinterpret_cast<const BYTE*>(target);
    DWORD id[4] = {ds2::ExeTimestamp(), 0, 0, 0};
    static const BYTE kOwn[] = {0x8B, 0xFF, 0x55, 0x8B, 0xEC, 0x83, 0xEC, 0x10, 0x53, 0x33, 0xDB};                         // Broken World: the library is inside the exe
    static const BYTE kOwnCompile[] = {0x81, 0x38, 0x01, 0x09, 0xFF, 0xFE, 0x74, 0x58, 0x8B, 0x7D, 0x1C, 0x56, 0x8D, 0x45, 0xF0};   // cmp [text], FEFF0901h; je; ...
    constexpr DWORD kOwnCompileAt = 0x83, kOwnCompileCall = 0x9E;
    if (t[0] == 0xFF && t[1] == 0x25) {   // jmp [D3DXCreateEffect of d3dx9_29.dll]
        HMODULE lib = GetModuleHandleA("d3dx9_29.dll");
        g_createCompiler = lib ? reinterpret_cast<CreateCompiler_t>(GetProcAddress(lib, "D3DXCreateEffectCompiler")) : nullptr;
        if (g_createCompiler) {
            const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS32*>(reinterpret_cast<const BYTE*>(lib) + reinterpret_cast<const IMAGE_DOS_HEADER*>(lib)->e_lfanew);
            id[1] = nt->FileHeader.TimeDateStamp, id[2] = nt->OptionalHeader.SizeOfImage, id[3] = nt->OptionalHeader.CheckSum;
        }
    } else if (!std::memcmp(t, kOwn, sizeof(kOwn)) && !std::memcmp(t + kOwnCompileAt, kOwnCompile, sizeof(kOwnCompile)) && t[kOwnCompileCall] == 0xE8) {
        g_createCompiler = reinterpret_cast<CreateCompiler_t>(fixes::Rel32Target(target + kOwnCompileCall));
    }
    if (!g_createCompiler) {
        ds2::log().Write("SKIP FastStart, effects: the effect compiler was not found (%08lX)", target);
        return;
    }
    g_library = HashBytes(id, sizeof(id));
    g_createEffect = reinterpret_cast<CreateEffect_t>(target);
    ds2::RedirectCall(at + kCall, target, reinterpret_cast<DWORD>(HookCreateEffect), "FastStart (compiled effects)");
}
