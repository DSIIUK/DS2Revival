// DS2Fixes: the content database is built without walking through its own index again and again ([Fixes] FastStart).
//
// At every start the game enters its 3,000 to 5,000 templates (items, actors) into a table with one index per column: a multimap from the value to
// the row. A new row gets each column's default first and then its own values, and every change takes the old entry out of the index
// (RemoveValue; one copy per type of column, Steam 0x9C7851, 0x9CE8DE, 0x9D2B08 and others): the game looks up all rows with the old value and
// walks through them from the first one until it meets the right row. That is the last one, because it has just been added, or none at all: every
// column of a new row is "taken out" once before it was ever entered, more than half of all calls. For a yes/no column that is thousands of steps
// for each item, 0.25 s of the start (0.4 s in Broken World) and more with every mod that adds items.
// Here the walk begins at the end, and there is none for a row that is not in the index: a set of its rows says so (Add is watched for that; the
// number of entries must agree, or the walk is made). The entry found is the same one: a row has one entry in the index of a column. DS2_INDEX_CHECK=1
// makes all walks to the end and compares.
#include "../common/plugin.h"
#include "../common/codesearch.h"
#include <algorithm>
#include <vector>

namespace {

// RemoveValue(const Key& key, int row), not optimised: last = upper_bound, first = lower_bound; if (first != last) for (it = first; it != last; ++it)
// if (it->second == row) { erase(it); break; }
constexpr char kRemove[] =
    "55 8B EC 83 EC 30 89 4D D0 8B 45 D0 83 C0 04 89 45 DC FF 75 08 8B 4D DC E8 ?? ?? ?? ?? 89 45 E4 8B 45 E4 89 45 EC FF 75 08 8B 4D DC E8 ?? ?? ?? ?? "
    "89 45 E0 8B 45 E0 89 45 E8 8B 45 E8 89 45 F8";
constexpr DWORD kSite = 0x60, kInc = 0x6B, kCompare = 0x8A, kRowOffset = 0x8F;
constexpr BYTE kSiteBytes[] = {0x8B, 0x45, 0xF8, 0x89, 0x45, 0xF4};   // it = first
constexpr BYTE kLoopBytes[] = {0xEB, 0x08, 0x8D, 0x4D, 0xF4, 0xE8};   // (behind them) jmp to the test; ++it
constexpr BYTE kCompareBytes[] = {0x8B, 0x45, 0xF4, 0x8B, 0x40};      // it->second
constexpr BYTE kCompareEnd[] = {0x3B, 0x45, 0x0C, 0x75};              // == row
constexpr BYTE kAddBytes[] = {0x55, 0x8B, 0xEC, 0x83, 0xEC};          // Add(const Key& key, int row)
constexpr BYTE kIncNil[] = {0x0F, 0xBE, 0x40};                       // operator++, +0xE: movsx eax, byte ptr [eax + nil]

struct Node {
    Node *left, *parent, *right;
};

struct Holder {              // the game's object: the methods (RemoveValue, behind it Add) and the multimap
    void** methods;
    DWORD compare;
    Node* head;
    int size;
};

// The rows in one index (a row is the address of the game's record): open addressing, at most half full.
class Rows {
public:
    int Count() const { return count_; }
    bool Has(DWORD row) const { return !table_.empty() && table_[Place(row)] == row; }
    void Clear() { table_.clear(), count_ = used_ = 0; }
    void Add(DWORD row) {
        if (used_ * 2 >= table_.size()) {
            std::vector<DWORD> old((std::max)(size_t{64}, static_cast<size_t>(count_) * 4 <= table_.size() ? table_.size() : table_.size() * 2));
            old.swap(table_);
            count_ = used_ = 0;
            for (DWORD r : old)
                if (r > kGone) Add(r);
        }
        DWORD& at = table_[Place(row)];
        if (at == row) return;
        at = row, ++count_, ++used_;
    }
    void Remove(DWORD row) {
        if (Has(row)) table_[Place(row)] = kGone, --count_;
    }

private:
    static constexpr DWORD kGone = 1;   // (0 = never used)
    size_t Place(DWORD row) const {     // where the row is, or the free place its search ends at
        const size_t mask = table_.size() - 1;
        size_t i = (row >> 4) * 2654435761u >> 8 & mask;
        while (table_[i] && table_[i] != row) i = (i + 1) & mask;
        return i;
    }
    std::vector<DWORD> table_;
    int count_ = 0;
    size_t used_ = 0;
};

struct Seen {                // what is known about one index
    const Holder* holder;
    Rows rows;
};

constexpr size_t kSlots = 1024;   // a few hundred indexes exist; a full table only means more walks
Seen g_seen[kSlots];
SRWLOCK g_lock = SRWLOCK_INIT;
bool g_checking;
struct { long calls, steps, notFound, skipped, different; } g_count;

Seen* Slot(const Holder* h) {
    size_t i = (reinterpret_cast<size_t>(h) >> 3) * 2654435761u >> 22;
    for (int tries = 0; tries < 32; ++tries, i = (i + 1) % kSlots) {
        if (g_seen[i].holder == h) return &g_seen[i];
        if (!g_seen[i].holder) {
            g_seen[i].holder = h;
            return &g_seen[i];
        }
    }
    return nullptr;
}

// Before the game's Add(key, row).
void __cdecl NoteAdd(const Holder* h, DWORD row) {
    AcquireSRWLockExclusive(&g_lock);
    if (Seen* s = Slot(h)) {
        if (!h->size) s->rows.Clear();   // a new index, or an emptied one
        s->rows.Add(row);
    }
    ReleaseSRWLockExclusive(&g_lock);
}

template <class T>
T At(const Node* n, int offset) { return *reinterpret_cast<const T*>(reinterpret_cast<const BYTE*>(n) + offset); }

Node* Before(Node* n, int nil) {
    const auto isNil = [nil](const Node* x) { return At<char>(x, nil) != 0; };
    if (isNil(n)) return n->right;               // the end: its right one is the last entry
    if (!isNil(n->left)) {
        for (n = n->left; !isNil(n->right); n = n->right) {}
        return n;
    }
    Node* up = n->parent;
    while (!isNil(up) && n == up->left) n = up, up = up->parent;
    return up;
}

// What the game's loop starts with: the entry of the row, or `last` (the loop ends at once), as if it had walked there.
Node* __cdecl Find(Node* first, Node* last, DWORD row, int rowOffset, int nil, const Holder* h) {
    Node* found = last;
    AcquireSRWLockExclusive(&g_lock);
    Seen* const s = Slot(h);
    const bool absent = s && s->rows.Count() == h->size && !s->rows.Has(row);
    ReleaseSRWLockExclusive(&g_lock);
    ++g_count.calls;
    if (absent) {
        ++g_count.skipped;
        if (!g_checking) return last;
    }
    for (Node* n = last; n != first;) {
        n = Before(n, nil);
        ++g_count.steps;
        if (At<DWORD>(n, rowOffset) == row) {
            found = n;
            break;
        }
    }
    if (found == last) {
        g_count.notFound += !absent;
        return last;
    }
    if (g_checking) {
        g_count.different += absent;
        for (Node* n = found; n != first;) {     // a second entry of the row before this one?
            n = Before(n, nil);
            g_count.different += At<DWORD>(n, rowOffset) == row;
        }
    }
    AcquireSRWLockExclusive(&g_lock);
    if (s) s->rows.Remove(row);   // the game takes it out now
    ReleaseSRWLockExclusive(&g_lock);
    return found;
}

// Where the address of the function stands in the game's data; nullptr if it does not or more than once.
void** MethodSlot(const BYTE* function) {
    const BYTE* base = reinterpret_cast<const BYTE*>(GetModuleHandleA(nullptr));
    const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS*>(base + reinterpret_cast<const IMAGE_DOS_HEADER*>(base)->e_lfanew);
    const IMAGE_SECTION_HEADER* sec = IMAGE_FIRST_SECTION(nt);
    void** found = nullptr;
    for (int i = 0; i < nt->FileHeader.NumberOfSections; ++i, ++sec) {
        if (std::memcmp(sec->Name, ".rdata", 7) != 0) continue;
        void** p = reinterpret_cast<void**>(const_cast<BYTE*>(base) + sec->VirtualAddress);
        for (void** end = p + sec->Misc.VirtualSize / 4 - 1; p < end; ++p)
            if (*p == function) {
                if (found) return nullptr;
                found = p;
            }
    }
    return found;
}

}  // namespace

void LogContentIndex() {
    if (g_count.calls)
        ds2::log().Detail("content index: %ld searches, %ld without a walk, %ld steps, %ld walks found nothing%s", g_count.calls, g_count.skipped, g_count.steps,
                          g_count.notFound, !g_checking ? "" : g_count.different ? ", CHECK: another entry than the game's" : ", checked: the same entries as the game");
}

void InstallContentIndex() {
    const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(GetModuleHandleA(nullptr));
    const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS*>(reinterpret_cast<const BYTE*>(dos) + dos->e_lfanew);
    g_checking = GetEnvironmentVariableA("DS2_INDEX_CHECK", nullptr, 0) != 0;
    static BYTE* code = static_cast<BYTE*>(VirtualAlloc(nullptr, 4096, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE));
    if (!code) return;
    BYTE* w = code;
    int copies = 0, done = 0;
    const auto rel32 = [&w](DWORD target) {
        const LONG to = static_cast<LONG>(target - (reinterpret_cast<DWORD>(w) + 4));
        std::memcpy(w, &to, 4);
        w += 4;
    };
    const auto put = [&w](std::initializer_list<BYTE> b) { for (BYTE x : b) *w++ = x; };
    ds2::ForEachMatch(reinterpret_cast<const BYTE*>(dos) + nt->OptionalHeader.BaseOfCode, nt->OptionalHeader.SizeOfCode, ds2::ParsePattern(kRemove), [&](const BYTE* at) {
        ++copies;
        LONG rel;
        std::memcpy(&rel, at + kInc + 1, 4);
        const BYTE* nil = at + kInc + 5 + rel + 0xE;
        if (std::memcmp(at + kSite + sizeof(kSiteBytes), kLoopBytes, sizeof(kLoopBytes)) != 0 || std::memcmp(at + kCompare, kCompareBytes, sizeof(kCompareBytes)) != 0 ||
            std::memcmp(at + kRowOffset + 1, kCompareEnd, sizeof(kCompareEnd)) != 0 || std::memcmp(nil, kIncNil, sizeof(kIncNil)) != 0 || w + 80 > code + 4096) return true;
        void** const slot = MethodSlot(at);          // RemoveValue in the table of methods; the next one is Add
        if (!slot || std::memcmp(slot[1], kAddBytes, sizeof(kAddBytes)) != 0) return true;
        BYTE* const add = w;
        put({0x51, 0xFF, 0x74, 0x24, 0x0C, 0x51, 0xE8});   // push ecx; push row; push ecx; call NoteAdd
        rel32(reinterpret_cast<DWORD>(&NoteAdd));
        put({0x83, 0xC4, 0x08, 0x59, 0xE9});               // add esp, 8; pop ecx; jmp Add
        rel32(reinterpret_cast<DWORD>(slot[1]));
        BYTE* const thunk = w;
        const DWORD site = reinterpret_cast<DWORD>(at) + kSite;
        put({0xFF, 0x75, 0xD0, 0x6A, nil[3], 0x6A, at[kRowOffset]});                        // push this; push nil; push rowOffset
        put({0xFF, 0x75, 0x0C, 0xFF, 0x75, 0xFC, 0xFF, 0x75, 0xF8, 0xE8});                  // push row, last, first; call Find
        rel32(reinterpret_cast<DWORD>(&Find));
        put({0x83, 0xC4, 0x18, 0x89, 0x45, 0xF4, 0xE9});                                    // add esp, 24; it = eax; jmp back
        rel32(site + sizeof(kSiteBytes));
        if (!ds2::JmpReplace(site, kSiteBytes, sizeof(kSiteBytes), thunk, "content index: search from the end")) return true;
        done += ds2::PatchPointer(reinterpret_cast<DWORD>(slot + 1), reinterpret_cast<DWORD>(slot[1]), add, "content index: rows entered");
        return true;
    });
    FlushInstructionCache(GetCurrentProcess(), code, 4096);
    if (done != copies || !copies) ds2::log().Write("%s content index: %d of %d copies changed", copies ? "WARN" : "SKIP", done, copies);
}
