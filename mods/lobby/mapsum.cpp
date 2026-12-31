// See mapsum.h. What counts, below world/maps/<map>/: index/*.gas and, in every region, terrain_nodes/ and index/ (.gas and .lnc). The index files say which
// creatures and objects stand on which piece of ground; the game creates nothing that is not in them. The objects/ files themselves do not count: translations
// change the names in them (the Russian Broken World has 78 such files, with the same objects in them). Nor do texts, lights, decals, radar pictures and the
// editor's own files.
// Each archive's index has a CRC-32 of every file, so only the small lists of the ground pieces are read, not the map itself.
// Loose files (a mod's folder, a fix that patches a file when the game starts) are not looked at: only one of the players may have such a fix on.
#include "mapsum.h"
#include "../common/fastinflate.h"
#include <algorithm>
#include <cstring>
#include <map>
#include <set>

namespace mapsum {
namespace {

DWORD Crc(const void* data, size_t n, DWORD crc = 0) {
    static DWORD table[256];
    if (!table[1])
        for (DWORD i = 0; i < 256; ++i) {
            DWORD c = i;
            for (int k = 0; k < 8; ++k) c = c & 1 ? 0xEDB88320u ^ (c >> 1) : c >> 1;
            table[i] = c;
        }
    crc = ~crc;
    for (const BYTE* p = static_cast<const BYTE*>(data); n--; ++p) crc = table[(crc ^ *p) & 0xff] ^ (crc >> 8);
    return ~crc;
}

std::string Lower(std::string s) {
    for (char& c : s) c = c >= 'A' && c <= 'Z' ? static_cast<char>(c + 32) : c;
    return s;
}

bool Ends(const std::string& s, const char* tail) {
    const size_t n = std::strlen(tail);
    return s.size() >= n && s.compare(s.size() - n, n, tail) == 0;
}

WORD Fold(DWORD v) { return static_cast<WORD>(v ^ (v >> 16)); }

struct File {
    DWORD size = 0, crc = 0;
    size_t entry = 0;      // of the archive that wins
};

// One archive's index (DSg2Tank, tools/tank.py). Every read is checked against the index, so a damaged archive only yields fewer files.
class Archive {
public:
    bool Open(const std::wstring& path) {
        file_ = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr);
        BYTE head[0x68];
        LARGE_INTEGER size{};
        if (file_ == INVALID_HANDLE_VALUE || !GetFileSizeEx(file_, &size) || !Read(0, head, sizeof(head)) || std::memcmp(head, "DSg2Tank", 8)) return false;
        DWORD dirs, files, bytes;
        std::memcpy(&dirs, head + 0x0c, 4);
        std::memcpy(&files, head + 0x10, 4);
        std::memcpy(&bytes, head + 0x14, 4);
        std::memcpy(&data_, head + 0x18, 4);
        if (files <= dirs || bytes <= files - dirs || bytes > (64u << 20) || ULONGLONG(dirs) + bytes > ULONGLONG(size.QuadPart)) return false;
        index_.resize(bytes);
        fileSet_ = files - dirs;
        sum_ = Crc(head + 0x50, 8, Crc(head + 0x0c, 16));
        WORD built[4];                                           // SYSTEMTIME: year, month, day of the week, day
        std::memcpy(built, head + 0x58, sizeof(built));
        date_ = built[0] * 10000u + built[1] * 100u + built[3];
        return Read(dirs, index_.data(), bytes);
    }
    ~Archive() {
        if (file_ != INVALID_HANDLE_VALUE) CloseHandle(file_);
    }

    DWORD Root() const { return U32(4); }
    DWORD Sum() const { return sum_; }
    DWORD Date() const { return date_; }
    bool IsFile(DWORD at) const { return at >= fileSet_; }
    std::string Name(DWORD at) const {
        const DWORD o = at + (IsFile(at) ? 28 : 16);
        const DWORD len = U16(o);
        if (ULONGLONG(o) + 2 + len > index_.size()) return std::string();
        return Lower(std::string(reinterpret_cast<const char*>(&index_[o + 2]), len));
    }
    std::vector<DWORD> Children(DWORD dir) const {
        std::vector<DWORD> out;
        const DWORD count = U32(dir + 4), from = dir + Pad(18 + U16(dir + 16) + 1);
        if (IsFile(dir) || ULONGLONG(from) + 4ull * count > fileSet_) return out;
        for (DWORD i = 0; i < count; ++i) out.push_back(U32(from + 4 * i));
        return out;
    }
    DWORD Child(DWORD dir, const char* name) const {   // 0 = none (no entry can be at 0: the set starts with its count)
        if (!dir) return 0;
        for (DWORD c : Children(dir))
            if (!IsFile(c) && Name(c) == name) return c;
        return 0;
    }
    File Info(DWORD at) const {
        File f;
        f.size = U32(at + 4);
        f.crc = U32(at + 12);
        f.entry = at;
        return f;
    }
    bool Valid(DWORD at) const { return !(U16(at + 26) & 0x8000); }   // FILEFLAG_INVALID

    std::string Content(DWORD at) const {
        const DWORD size = U32(at + 4), format = U16(at + 24);
        const ULONGLONG base = ULONGLONG(data_) + U32(at + 8);
        std::string out;
        if (size > (4u << 20) || format > 1) return out;
        if (!format) {
            out.resize(size);
            return size && Read(base, &out[0], size) ? out : std::string();
        }
        const DWORD c = at + Pad(30 + U16(at + 28) + 1), chunk = U32(c + 4);
        ds2::Inflater inflater;
        for (DWORD e = c + 8; chunk && out.size() < size; e += 16) {
            const DWORD plain = U32(e), packed = U32(e + 4), extra = U32(e + 8), offset = U32(e + 12);
            if (!plain || plain > size - out.size() || packed > plain || extra > plain || (packed != plain && packed + extra > (4u << 20))) return std::string();
            std::vector<BYTE> raw(packed + (packed == plain ? 0 : extra) + 1);
            if (!Read(base + offset, raw.data(), raw.size() - 1)) return std::string();
            const size_t was = out.size();
            out.resize(was + plain);
            if (packed == plain) {
                std::memcpy(&out[was], raw.data(), plain);
            } else {   // the last `extra` bytes of a chunk stand uncompressed behind its stream
                const int n = inflater.All(reinterpret_cast<BYTE*>(&out[was]), plain, raw.data(), packed);
                if (n < 0 || static_cast<DWORD>(n) + extra < plain) return std::string();
                std::memcpy(&out[was + n], raw.data() + packed, plain - n);
            }
        }
        return out.size() == size ? out : std::string();
    }

private:
    static DWORD Pad(DWORD n) { return (n + 3) & ~3u; }
    DWORD U32(ULONGLONG at) const {
        DWORD v = 0;
        if (at + 4 <= index_.size()) std::memcpy(&v, &index_[static_cast<size_t>(at)], 4);
        return v;
    }
    WORD U16(ULONGLONG at) const {
        WORD v = 0;
        if (at + 2 <= index_.size()) std::memcpy(&v, &index_[static_cast<size_t>(at)], 2);
        return v;
    }
    bool Read(ULONGLONG at, void* to, size_t n) const {
        LARGE_INTEGER p;
        p.QuadPart = static_cast<LONGLONG>(at);
        DWORD got = 0;
        return SetFilePointerEx(file_, p, nullptr, FILE_BEGIN) && ReadFile(file_, to, static_cast<DWORD>(n), &got, nullptr) && got == n;
    }
    HANDLE file_ = INVALID_HANDLE_VALUE;
    DWORD data_ = 0, fileSet_ = 0, sum_ = 0, date_ = 0;
    std::vector<BYTE> index_;
};

// Calls fn(path below `dir`, entry) for every file below it.
template <class Fn>
void Walk(const Archive& a, DWORD dir, const std::string& path, const Fn& fn, int depth = 0) {
    if (depth > 12) return;
    for (DWORD c : a.Children(dir)) {
        const std::string p = path + a.Name(c);
        if (!a.IsFile(c)) Walk(a, c, p + "/", fn, depth + 1);
        else if (a.Valid(c)) fn(p, c);
    }
}

bool Counts(const std::string& p) {   // p: below world/maps/<map>/
    if (!Ends(p, ".gas") && !Ends(p, ".lnc")) return false;
    if (p.compare(0, 6, "index/") == 0) return true;
    if (p.compare(0, 8, "regions/") != 0) return false;
    const size_t region = p.find('/', 8);
    if (region == std::string::npos) return false;
    auto in = [&](const char* folder) { return p.compare(region + 1, std::strlen(folder), folder) == 0; };
    return in("terrain_nodes/") || (in("index/") && !Ends(p, "/scid_names.gas"));   // scid_names: the editor's
}

// "0xbeef0100 = t_xxx_flr_04x04-v0;" lines: the pieces' names.
void PieceNames(const std::string& text, std::set<std::string>* out) {
    for (size_t at = 0; at < text.size();) {
        size_t end = text.find('\n', at);
        if (end == std::string::npos) end = text.size();
        std::string line = text.substr(at, end - at);
        at = end + 1;
        const size_t remark = line.find("//");
        if (remark != std::string::npos) line.resize(remark);
        const size_t eq = line.find('='), semi = line.find(';');
        if (eq == std::string::npos || semi == std::string::npos || semi < eq) continue;
        const size_t a = line.find_first_not_of(" \t\"", eq + 1), b = line.find_last_not_of(" \t\"", semi - 1);
        if (a != std::string::npos && b != std::string::npos && b >= a) out->insert(Lower(line.substr(a, b - a + 1)));
    }
}

}  // namespace

bool Describe(const std::wstring& path, About* about) {
    Archive a;
    if (!a.Open(path)) return false;
    about->sum = a.Sum();
    about->date = a.Date();
    const DWORD world = a.Child(a.Root(), "world");
    about->kind = a.Child(world, "maps") ? 'm' : world ? 'd' : 'x';
    return true;
}

std::vector<std::string> Names(const std::vector<std::wstring>& archives) {
    std::set<std::string> names;
    for (const std::wstring& path : archives) {
        Archive a;
        if (!a.Open(path)) continue;
        const DWORD maps = a.Child(a.Child(a.Root(), "world"), "maps");
        if (!maps) continue;
        for (DWORD m : a.Children(maps))
            if (!a.IsFile(m)) names.insert(a.Name(m));
    }
    return {names.begin(), names.end()};
}

Sums Compute(const std::vector<std::wstring>& archives, const std::string& map) {
    Sums sums;
    const std::string wanted = Lower(map);
    std::map<std::string, File> files;    // of the map, the winner's
    std::set<std::string> pieces;
    for (const std::wstring& path : archives) {
        Archive a;
        if (!a.Open(path)) continue;
        const DWORD maps = a.Child(a.Child(a.Root(), "world"), "maps");
        if (!maps) continue;
        for (DWORD m : a.Children(maps)) {
            if (a.IsFile(m) || a.Name(m) != wanted) continue;
            sums.found = true;
            Walk(a, m, "", [&](const std::string& p, DWORD at) {
                if (Counts(p) && files.emplace(p, a.Info(at)).second && Ends(p, "/index/node_mesh_index.gas")) PieceNames(a.Content(at), &pieces);
            });
        }
    }
    if (!sums.found) return sums;
    DWORD world = 0;
    for (const auto& f : files) {
        const DWORD v[2] = {f.second.size, f.second.crc};
        world = Crc(v, sizeof(v), Crc(f.first.data(), f.first.size(), world));
    }
    std::map<std::string, File> ground;
    for (const std::wstring& path : archives) {
        Archive a;
        if (ground.size() == pieces.size() || !a.Open(path)) continue;
        const DWORD terrain = a.Child(a.Child(a.Root(), "art"), "terrain");
        if (!terrain) continue;
        std::map<std::string, File> here;   // the same name twice in one archive: the first path counts, on every PC alike
        Walk(a, terrain, "", [&](const std::string& p, DWORD at) {
            if (!Ends(p, ".sno")) return;
            const size_t slash = p.rfind('/');
            const std::string name = p.substr(slash + 1, p.size() - slash - 5);
            if (pieces.count(name)) here.emplace(name, a.Info(at));
        });
        ground.insert(here.begin(), here.end());
    }
    DWORD terrain = 0;
    for (const std::string& name : pieces) {
        const auto f = ground.find(name);
        const DWORD v[2] = {f == ground.end() ? 0 : f->second.size, f == ground.end() ? 0 : f->second.crc};
        terrain = Crc(v, sizeof(v), Crc(name.data(), name.size(), terrain));
    }
    sums.world = Fold(world);
    sums.terrain = Fold(terrain);
    sums.files = static_cast<int>(files.size());
    sums.pieces = static_cast<int>(pieces.size());
    sums.missing = static_cast<int>(pieces.size() - ground.size());
    return sums;
}

}  // namespace mapsum
