// The Steam/BW DDS memory readers (0x516b00/0x524df0) use a block-compressed pitch even for RGB and
// unconditionally request a vertical flip. The surface readers (0x516a20/0x524d10) upload only DXT.
// Keep the original factory, validation, mapped file and destructor. Substitute methods on individual
// BGRA8 readers only. The game still chooses its own resident mip count and destination texture.
#include "linear_dds.h"
#include <d3d9.h>
#include <cstddef>
#include <cstring>

namespace linear_dds {
namespace {

struct PixelFormat {
    DWORD size, flags, fourCC, bits, red, green, blue, alpha;
};
struct Header {
    DWORD size, flags, height, width, pitch, depth, mips;
    DWORD reserved[11];
    PixelFormat format;
    DWORD caps, caps2, unused[3];
};
static_assert(sizeof(Header) == 124);

// Constructors at Steam 0x516980, BW 0x524c70. Slots 0..4 include destruction and format/dimension queries.
struct Reader {
    const DWORD* methods;
    DWORD file, mapping;
    const Header* header;
    DWORD format, width, height;
    const BYTE* cursor;
    DWORD remaining;
    const BYTE* pixels;
    DWORD level;
};
static_assert(sizeof(Reader) == 0x2c && offsetof(Reader, pixels) == 0x24);

using Factory = Reader* (__cdecl*)(DWORD, const void*, DWORD, DWORD);
using Convert = void* (__cdecl*)(void*, int, int, int, int, const void*, int, int, int, int, int, int, float);
Factory g_factory = nullptr;
Convert g_convert = nullptr;
DWORD g_methods[8] = {};
constexpr DWORD kMaxSide = 4096;
DWORD Half(DWORD n) { return n > 1 ? n / 2 : 1; }

enum class Route { Original, Linear, Reject };

// The ASI accepts tightly packed, power-of-two 2D A8R8G8B8. Each side saturates at 1 independently.
// Deliberately leave non-target formats (including 24-bit RGB and XRGB) to the game's implementation.
Route Inspect(const void* data, DWORD size) {
    if (!data || size < 128 || std::memcmp(data, "DDS ", 4)) return Route::Original;
    Header d;
    std::memcpy(&d, static_cast<const BYTE*>(data) + 4, sizeof d);
    const auto& p = d.format;
    if (p.flags != 0x41 || p.bits != 32 || p.red != 0xff0000 || p.green != 0xff00 ||
        p.blue != 0xff || p.alpha != 0xff000000) return Route::Original;
    if (d.size != sizeof d || p.size != sizeof p || p.fourCC || (d.flags & 0x1007) != 0x1007 ||
        (d.flags & 0x880000) || d.depth > 1 || d.caps2 || !(d.caps & 0x1000) ||
        !d.width || !d.height || d.width > kMaxSide || d.height > kMaxSide ||
        (d.width & (d.width - 1)) || (d.height & (d.height - 1)) ||
        ((d.flags & 8) && d.pitch != d.width * 4)) return Route::Reject;

    // A single surface commonly has a zero mip count and DDSD_MIPMAPCOUNT clear.
    if ((d.flags & 0x20000) ? !d.mips : d.mips > 1) return Route::Reject;
    DWORD levels = d.mips ? d.mips : 1;
    DWORD remaining = size - 128;
    for (;;) {
        const DWORD bytes = d.width * d.height * 4;  // sides bounded before multiplying
        if (bytes > remaining) return Route::Reject;
        remaining -= bytes;
        if (!--levels) break;
        if (d.width == 1 && d.height == 1) return Route::Reject;
        d.width = Half(d.width);
        d.height = Half(d.height);
    }
    return remaining ? Route::Reject : Route::Linear;
}

DWORD __fastcall MipCount(const Reader* r, void*) {
    const DWORD n = r->header->mips;
    return n ? n : 1;
}

bool Readable(const Reader* r) {
    return r && r->header && r->pixels && r->level < MipCount(r, nullptr) &&
           r->width && r->height && r->width <= kMaxSide && r->height <= kMaxSide &&
           r->pixels == r->cursor && r->width * r->height * 4 <= r->remaining;
}

void CopyRows(const Reader* r, void* dst, DWORD pitch) {
    const DWORD stride = r->width * 4;
    if (!pitch || pitch == stride) std::memcpy(dst, r->pixels, stride * r->height);
    else for (DWORD y = 0; y < r->height; ++y)
        std::memcpy(static_cast<BYTE*>(dst) + y * pitch, r->pixels + y * stride, stride);
}

// Return value means another level is available. A null destination skips one complete level.
bool Advance(Reader* r) {
    const DWORD bytes = r->width * r->height * 4;
    r->pixels += bytes;
    r->cursor = r->pixels;
    r->remaining -= bytes;
    r->width = Half(r->width);
    r->height = Half(r->height);
    return ++r->level < MipCount(r, nullptr);
}

bool __fastcall ReadMemory(Reader* r, void*, void* dst, int format, int pitch, int, int, float, int width, int height) {
    if (!Readable(r)) return false;
    if (dst) {
        if (width <= 0) width = r->width;
        if (height <= 0) height = r->height;
        const int bpp = format == 1 ? 4 : format == 5 ? 3 : 2;
        if (format < 1 || format > 5 || DWORD(width) > kMaxSide || DWORD(height) > kMaxSide ||
            pitch < 0 || pitch > 65536 || (pitch && pitch < width * bpp)) return false;
        if (format == 1 && DWORD(width) == r->width && DWORD(height) == r->height) {
            CopyRows(r, dst, pitch);
        } else {
            // Reuse the game's pitched converter for other supported output formats or dimensions.
            // BGRA rows in a DDS already use the orientation of the D3D texture.
            g_convert(dst, format, width, height, pitch, r->pixels, 1, r->width, r->height, r->width * 4, 0, 0, 1.f);
        }
    }
    return Advance(r);
}

bool __fastcall ReadSurface(Reader* r, void*, IDirect3DSurface9* dst) {
    if (!Readable(r)) return false;
    if (dst) {
        D3DSURFACE_DESC d{};
        D3DLOCKED_RECT lock{};
        if (FAILED(dst->GetDesc(&d)) || d.Width != r->width || d.Height != r->height ||
            (d.Format != D3DFMT_A8R8G8B8 && d.Format != D3DFMT_X8R8G8B8) || FAILED(dst->LockRect(&lock, nullptr, 0)))
            return false;
        const bool ok = lock.pBits && lock.Pitch >= int(r->width * 4) && lock.Pitch <= 65536;
        if (ok) CopyRows(r, lock.pBits, lock.Pitch);
        if (FAILED(dst->UnlockRect()) || !ok) return false;
    }
    return Advance(r);
}

Reader* __cdecl Open(DWORD name, const void* data, DWORD size, DWORD flags) {
    const auto route = Inspect(data, size);
    if (route == Route::Reject) {
        ds2::log().Write("DDS: rejected invalid or unsupported BGRA8 layout (%lu bytes)", size);
        return nullptr;
    }
    Reader* r = g_factory(name, data, size, flags);
    if (r && route == Route::Linear) {
        r->methods = g_methods;
        ds2::log().Detail("DDS: BGRA8 %lux%lu, %lu levels", r->width, r->height, MipCount(r, nullptr));
    }
    return r;
}

struct Sites {
    DWORD call, factory, ctor, table, memory, surface, convert;
};
constexpr Sites kSteam = {0x519076, 0x516fa0, 0x516980, 0xaa6610, 0x516b00, 0x516a20, 0x516430};
constexpr Sites kBw = {0x527366, 0x525290, 0x524c70, 0xba7e90, 0x524df0, 0x524d10, 0x524720};

bool Attach(const Sites& s) {
    // Factory dispatch, DDS constructor (vtable assignment), and pitched pixel conversion.
    if (ds2::FindUnique("50 56 57 53 E8 ?? ?? ?? ?? 83 C4 10 85 C0 75 ?? 8B 4D 14") != s.call - 4 ||
        ds2::FindUnique("55 8B EC 8B C1 8B 4D 08 33 D2 89 50 04 89 50 08 C7 00 ?? ?? ?? ?? 89 48 1C") != s.ctor ||
        ds2::FindUnique("55 8B EC 83 EC 14 53 56 57 8B 7D 0C 83 FF 01 75 07") != s.convert) return false;
    const DWORD* table;
    std::memcpy(&table, reinterpret_cast<const void*>(s.ctor + 18), sizeof table);
    if (DWORD(table) != s.table || table[6] != s.memory || table[7] != s.surface) return false;
    std::memcpy(g_methods, table, sizeof g_methods);
    g_methods[5] = DWORD(MipCount);
    g_methods[6] = DWORD(ReadMemory);
    g_methods[7] = DWORD(ReadSurface);
    g_factory = reinterpret_cast<Factory>(s.factory);
    g_convert = reinterpret_cast<Convert>(s.convert);
    return ds2::RedirectCall(s.call, s.factory, DWORD(Open), "DDS: uncompressed BGRA8 reader");
}

}  // namespace

bool Install(ds2::Exe exe) {
    if ((exe == ds2::Exe::Steam23 || exe == ds2::Exe::BrokenWorld) && Attach(exe == ds2::Exe::Steam23 ? kSteam : kBw))
        return true;
    ds2::log().Write("SKIP DDS: unsupported image reader, using the game's loader");
    return false;
}

}  // namespace linear_dds
