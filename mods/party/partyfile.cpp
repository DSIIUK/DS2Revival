#include "partyfile.h"
#include "../common/fastinflate.h"
#include <algorithm>
#include <cstdio>
#include <cstring>
#include <memory>

namespace partyfile {
namespace {

constexpr DWORD kBrokenWorldFormat = 0x3F;   // party_info.ds2 begins with the format: 0x3D, 0x3E base game, 0x3F Broken World
constexpr DWORD kNoStaticId = 0xFFFFFFFE;    // what the game itself writes for a member that is no object of the map
constexpr DWORD kVersion = 1;
constexpr char kPartyInfo[] = "party_info.ds2", kInnInfo[] = "disbanded_member_info.ds2";

DWORD Crc(const std::string& s) {
    static DWORD table[256];
    if (!table[255])
        for (DWORD i = 0; i < 256; ++i) {
            DWORD c = i;
            for (int k = 0; k < 8; ++k) c = c & 1 ? 0xEDB88320 ^ c >> 1 : c >> 1;
            table[i] = c;
        }
    DWORD c = ~0u;
    for (unsigned char b : s) c = table[(c ^ b) & 255] ^ c >> 8;
    return ~c;
}

struct In {
    const std::string& s;
    size_t at;
    bool bad = false;
    explicit In(const std::string& d, size_t start = 0) : s(d), at(start) {}
    bool Has(size_t n) { return bad = bad || at > s.size() || n > s.size() - at, !bad; }
    DWORD U32() { DWORD v = 0; if (Has(4)) std::memcpy(&v, s.data() + at, 4), at += 4; return v; }
    WORD U16() { WORD v = 0; if (Has(2)) std::memcpy(&v, s.data() + at, 2), at += 2; return v; }
    BYTE U8() { return Has(1) ? static_cast<BYTE>(s[at++]) : 0; }
    float F32() { const DWORD v = U32(); float f; std::memcpy(&f, &v, 4); return f; }
    std::string Bytes(size_t n) { if (!Has(n)) return std::string(); at += n; return s.substr(at - n, n); }
    std::string Str() { const DWORD n = U32(); return n > 4096 ? (bad = true, std::string()) : Bytes(n); }
    bool End() const { return !bad && at == s.size(); }
};
void Put32(std::string& s, DWORD v) { s.append(reinterpret_cast<const char*>(&v), 4); }
void Put16(std::string& s, WORD v) { s.append(reinterpret_cast<const char*>(&v), 2); }
void PutStr(std::string& s, const std::string& v) { Put32(s, static_cast<DWORD>(v.size())); s += v; }
void Poke32(std::string& s, size_t at, DWORD v) { std::memcpy(&s[at], &v, 4); }
void Pad4(std::string& s) { while (s.size() & 3) s.push_back(0); }
std::string Text(const std::string& s) { return s.c_str(); }   // without the NULs that old versions of the game pile up behind a text
std::string Name(const char* format, DWORD n) { char b[48]; sprintf_s(b, format, n); return b; }

bool SameName(const std::string& a, const std::string& b) { return !_stricmp(a.c_str(), b.c_str()); }

// party_info.ds2: where its count and its rows are.
struct Info {
    DWORD format = 0;
    size_t countAt = 0;
    struct Row { std::string bytes, name, cls; float level; };
    std::vector<Row> rows;
};
bool ReadInfo(const std::string& d, Info& out) {
    In r(d);
    out.format = r.U32();
    r.U32();
    r.Str(), r.Str(), r.Str(), r.U32(), r.U32();
    out.countAt = r.at;
    const DWORD n = r.U32();
    if (n > kMost) return false;
    for (DWORD i = 0; i < n && !r.bad; ++i) {
        const size_t from = r.at;
        Info::Row row;
        row.name = r.Str(), row.cls = r.Str(), row.level = r.F32();
        r.U32(), r.U32(), r.U32(), r.U32(), r.U8();
        if (!r.bad) row.bytes = d.substr(from, r.at - from);
        out.rows.push_back(row);
    }
    return r.End() && out.format >= 0x3D && out.format <= kBrokenWorldFormat;
}

// disbanded_member_info.ds2: the Inn's list. In the base game the row's place is the number in the file's name; Broken World stores that number.
struct Guest { std::string bytes, tpl; DWORD number; };
bool ReadInn(const std::string& d, bool brokenWorld, std::vector<Guest>& out) {
    In r(d);
    const DWORD n = r.U32();
    if (n > 4096) return false;
    for (DWORD i = 0; i < n && !r.bad; ++i) {
        const size_t from = r.at;
        Guest g;
        r.Str(), r.Str(), r.Str(), g.tpl = r.Str(), r.U8(), r.U32();
        g.number = brokenWorld ? r.U32() : i;
        if (!r.bad) g.bytes = d.substr(from, r.at - from);
        out.push_back(g);
    }
    return r.End();
}
std::string JoinInn(const std::vector<Guest>& rows, size_t n) {
    std::string s;
    Put32(s, static_cast<DWORD>(n));
    for (size_t i = 0; i < n; ++i) s += rows[i].bytes;
    return s;
}

Result Refuse(std::string* why, const char* text) {
    if (why) *why = text;
    return kRefused;
}

}  // namespace

Entry* File::Find(const std::string& name) {
    for (Entry& e : entries) if (SameName(e.name, name)) return &e;
    return nullptr;
}
void File::Remove(const std::string& name) {
    entries.erase(std::remove_if(entries.begin(), entries.end(), [&](const Entry& e) { return SameName(e.name, name); }), entries.end());
}

bool Read(const std::string& d, File& out) {
    if (d.size() < 0x340 || std::memcmp(d.data(), "DSg2Tank", 8)) return false;
    In h(d, 0x0C);
    const DWORD dirset = h.U32(), fileset = h.U32(), indexSize = h.U32(), dataAt = h.U32();
    if (dataAt < 0x324 || dataAt > dirset || dirset >= fileset || fileset >= d.size() || indexSize != d.size() - dirset) return false;
    if (In(d, dirset).U32() != 1) return false;   // folders: not a party file
    out.head = d.substr(0, dataAt);
    const auto unpack = std::make_unique<ds2::Inflater>();   // 20 KB of tables: not on the stack
    out.entries.clear();
    In t(d, fileset);
    const DWORD n = t.U32();
    if (n > 512) return false;
    std::vector<std::pair<DWORD, Entry>> found;
    for (DWORD i = 0; i < n; ++i) {
        const size_t o = fileset + t.U32();
        In e(d, o);
        Entry x;
        e.U32();
        const DWORD size = e.U32(), offset = e.U32(), crc = e.U32();
        const std::string time = e.Bytes(8);
        const WORD format = e.U16();
        e.U16();
        x.name = e.Bytes(e.U16());
        if (t.bad || e.bad || size > (64u << 20) || format > 1) return false;
        std::memcpy(x.time, time.data(), 8);
        const size_t base = static_cast<size_t>(dataAt) + offset;
        if (!format) {
            In b(d, base);
            x.data = b.Bytes(size);
            if (b.bad) return false;
        } else {
            e.at += 1;
            e.at += (4 - ((e.at - o) & 3)) & 3;
            const DWORD packed = e.U32();
            x.chunkSize = e.U32();
            if (e.bad || !x.chunkSize) return false;
            In b(d, base);
            x.stored = b.Bytes(packed);
            if (b.bad) return false;
            x.data.reserve(size);
            for (DWORD k = 0; k < size / x.chunkSize + (size % x.chunkSize != 0); ++k) {
                Chunk c;
                c.size = e.U32(), c.packed = e.U32(), c.extra = e.U32(), c.offset = e.U32();
                In s(x.stored, c.offset);
                if (e.bad || c.size > x.chunkSize || !s.Has(static_cast<size_t>(c.packed) + c.extra)) return false;
                if (c.size == c.packed) x.data.append(x.stored, c.offset, c.size);
                else {
                    std::string block(c.size, '\0');   // the last `extra` bytes of a block are stored as they are, after the packed ones
                    if (c.extra > c.size) return false;
                    const BYTE* in = reinterpret_cast<const BYTE*>(x.stored.data()) + c.offset;
                    const int got = unpack->All(reinterpret_cast<BYTE*>(&block[0]), c.size, in, c.packed);
                    if (got < 0 || static_cast<DWORD>(got) + c.extra != c.size) return false;
                    std::memcpy(&block[got], in + c.packed, c.extra);
                    x.data += block;
                }
                x.chunks.push_back(c);
            }
        }
        if (x.data.size() != size || Crc(x.data) != crc) return false;
        found.emplace_back(offset, x);
    }
    std::stable_sort(found.begin(), found.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
    for (auto& f : found) out.entries.push_back(std::move(f.second));
    return true;
}

std::string Write(const File& f) {
    std::string data, all;
    std::vector<DWORD> at;
    for (const Entry& e : f.entries) {
        at.push_back(static_cast<DWORD>(data.size()));
        data += e.chunks.empty() ? e.data : e.stored;
        Pad4(data);
        all += e.data;
    }
    data.append(16, '\0');
    std::vector<size_t> order(f.entries.size());
    for (size_t i = 0; i < order.size(); ++i) order[i] = i;
    std::sort(order.begin(), order.end(), [&](size_t a, size_t b) { return _stricmp(f.entries[a].name.c_str(), f.entries[b].name.c_str()) < 0; });
    const DWORD n = static_cast<DWORD>(order.size());
    std::string files, offsets;
    for (size_t i : order) {
        const Entry& e = f.entries[i];
        Put32(offsets, 4 + 4 * n + static_cast<DWORD>(files.size()));
        std::string x;
        Put32(x, 0), Put32(x, static_cast<DWORD>(e.data.size())), Put32(x, at[i]), Put32(x, Crc(e.data));
        x.append(reinterpret_cast<const char*>(e.time), 8);
        Put16(x, e.chunks.empty() ? 0 : 1), Put16(x, 0), Put16(x, static_cast<WORD>(e.name.size()));
        x += e.name;
        x.push_back(0);
        Pad4(x);
        if (!e.chunks.empty()) {
            Put32(x, static_cast<DWORD>(e.stored.size())), Put32(x, e.chunkSize);
            for (const Chunk& c : e.chunks) Put32(x, c.size), Put32(x, c.packed), Put32(x, c.extra), Put32(x, c.offset);
        }
        files += x;
    }
    // One folder, the root: count, its place, then parent, children, time, an empty name and where each child is.
    const DWORD dirSize = 8 + 20 + 4 * n + 16;
    std::string dir;
    Put32(dir, 1), Put32(dir, 8), Put32(dir, 0), Put32(dir, n);
    dir.append(12, '\0');
    for (DWORD i = 0; i < n; ++i) Put32(dir, dirSize + In(offsets, 4 * i).U32());
    dir.append(16, '\0');
    std::string index = dir;
    Put32(index, n);
    index += offsets + files;
    std::string out = f.head;
    const DWORD dirset = static_cast<DWORD>(out.size() + data.size());
    Poke32(out, 0x0C, dirset), Poke32(out, 0x10, dirset + dirSize), Poke32(out, 0x14, static_cast<DWORD>(index.size()));
    Poke32(out, 0x50, Crc(index)), Poke32(out, 0x54, Crc(all));
    return out + data + index;
}

bool HasMarker(const std::string& d) {
    if (d.size() < 0x340 || std::memcmp(d.data(), "DSg2Tank", 8)) return false;
    const DWORD fileset = In(d, 0x10).U32();
    return fileset < d.size() && d.find(kMarker, fileset) != std::string::npos;
}

int Members(const File& f) {
    int n = 0;
    while (n < 4096 && const_cast<File&>(f).Find(Name("member_%u.ds2", n))) ++n;
    return n;
}

int Guests(const File& f) {
    const Entry* e = const_cast<File&>(f).Find(kInnInfo);
    if (!e) return 0;
    In r(e->data);
    const DWORD n = r.U32();
    return r.bad ? -1 : static_cast<int>(n);
}

Result ToOriginal(File& f, int keep, Describe describe, std::string* why) {
    const int n = Members(f);
    f.Remove(kMarker);
    keep = keep < 1 ? 1 : keep > kStock ? kStock : keep;
    if (n <= keep) return kNothingToDo;
    if (n > kMost) return Refuse(why, "too many members");
    Entry* info = f.Find(kPartyInfo);
    Info party;
    if (!info || !ReadInfo(info->data, party) || static_cast<int>(party.rows.size()) != n) return Refuse(why, "the party's list does not fit its members");
    const bool brokenWorld = party.format == kBrokenWorldFormat;
    std::vector<Guest> inn;
    Entry* list = f.Find(kInnInfo);
    if (list && !ReadInn(list->data, brokenWorld, inn)) return Refuse(why, "the Inn's list could not be read");
    for (const Guest& g : inn)
        if (!f.Find(Name("disbanded_%u.ds2", g.number))) return Refuse(why, "the Inn's list does not fit its files");

    File out = f;
    std::string marker;
    Put32(marker, kVersion), Put32(marker, static_cast<DWORD>(n - keep));
    for (int i = keep; i < n; ++i) {
        const std::string from = Name("member_%u.ds2", i);
        Entry* e = out.Find(from);
        In r(e->data);
        const std::string tpl = r.Str();
        Guest g;
        std::string portrait;
        bool pet = false;
        g.tpl = tpl;
        if (r.bad || !describe(Text(tpl), portrait, pet)) return Refuse(why, "a member's template is not known");
        if (brokenWorld) {   // the game draws a number at random; any free one will do
            g.number = Crc(e->data) >> 1 | 1;
            while (out.Find(Name("disbanded_%u.ds2", g.number))) g.number = (g.number + 1) & 0x7FFFFFFF;
        } else {
            g.number = static_cast<DWORD>(inn.size());
            if (out.Find(Name("disbanded_%u.ds2", g.number))) return Refuse(why, "a file at the Inn is in the way");
        }
        const Info::Row& row = party.rows[i];
        PutStr(g.bytes, Text(row.cls)), PutStr(g.bytes, portrait), PutStr(g.bytes, Text(row.name)), PutStr(g.bytes, Text(tpl));
        g.bytes.push_back(pet ? 1 : 0);
        Put32(g.bytes, row.level > 0 && row.level < 10000 ? static_cast<DWORD>(row.level) : 0);
        if (brokenWorld) Put32(g.bytes, g.number);
        std::string d;
        PutStr(d, tpl), Put32(d, kNoStaticId), Put32(d, 0);   // object number 0: none (the game removes the object of that number if it has the same template)
        d.append(e->data, r.at, std::string::npos);
        e->name = Name("disbanded_%u.ds2", g.number);
        e->Set(d);
        Put32(marker, g.number), PutStr(marker, row.bytes);
        inn.push_back(g);
    }
    std::string six = info->data.substr(0, party.countAt);
    Put32(six, static_cast<DWORD>(keep));
    for (int i = 0; i < keep; ++i) six += party.rows[i].bytes;
    out.Find(kPartyInfo)->Set(six);
    if (!out.Find(kInnInfo)) out.entries.push_back(Entry()), out.entries.back().name = kInnInfo;
    out.Find(kInnInfo)->Set(JoinInn(inn, inn.size()));
    out.entries.push_back(Entry());
    out.entries.back().name = kMarker;
    out.entries.back().Set(marker);
    f = std::move(out);
    return kDone;
}

Result FromOriginal(File& f, std::string* why) {
    Entry* marker = f.Find(kMarker);
    if (!marker) return kNothingToDo;
    const std::string m = marker->data;
    f.Remove(kMarker);   // whatever happens below: without our file the members are ordinary guests at the Inn
    In r(m);
    if (r.U32() != kVersion) return Refuse(why, "written by a newer version");
    const DWORD extra = r.U32();
    int n = Members(f);
    Entry* info = f.Find(kPartyInfo);
    Entry* list = f.Find(kInnInfo);
    Info party;
    std::vector<Guest> inn;
    if (!info || !list || extra > kMost || !ReadInfo(info->data, party) || static_cast<int>(party.rows.size()) != n ||
        !ReadInn(list->data, party.format == kBrokenWorldFormat, inn) || inn.size() < extra)
        return Refuse(why, "the lists do not fit");
    const size_t stay = inn.size() - extra;
    File out = f;
    std::string rows;
    for (DWORD i = 0; i < extra; ++i) {
        const DWORD number = r.U32();
        rows += r.Str();
        const Guest& g = inn[stay + i];
        Entry* e = out.Find(Name("disbanded_%u.ds2", number));
        if (r.bad || !e || g.number != number) return Refuse(why, "the Inn's list was changed");
        In d(e->data);
        const std::string tpl = d.Str();
        d.U32(), d.U32();
        if (d.bad || Text(tpl) != Text(g.tpl)) return Refuse(why, "a guest is not who they were");
        std::string back;
        PutStr(back, tpl);
        back.append(e->data, d.at, std::string::npos);
        e->name = Name("member_%u.ds2", n++);
        e->Set(back);
    }
    if (!r.End()) return Refuse(why, "our own file is damaged");
    std::string all = info->data;
    Poke32(all, party.countAt, static_cast<DWORD>(n));
    out.Find(kPartyInfo)->Set(all + rows);
    out.Find(kInnInfo)->Set(JoinInn(inn, stay));
    f = std::move(out);
    return kDone;
}

}  // namespace partyfile
