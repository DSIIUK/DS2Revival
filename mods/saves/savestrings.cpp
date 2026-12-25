// DS2Fixes: save files that grow with every load (R34, docs/roadmap/bug-fixes.md).
//
// The game's persistence string reader (Steam 0x41705c, Broken World 0x4187bc; about 185 call sites in 71 functions) reads the stored size
// and, when loading, makes the destination string size + 1 characters long before it reads `size` bytes into it. The extra character
// stays in the string's length (the string's terminator is a separate byte after the length), so every string that comes out of a save
// is one NUL longer than it was written, and the writer stores that length: each load + save cycle adds one NUL to every string of
// the party file (measured in the unmodified game: +1 byte per string and cycle in party.ds2, member_N.ds2, the .ds2world and
// party_info.ds2). The premade Broken World heroes (made by the developers in 2006) carry up to 23 trailing NULs per journal key.
//
// Fix 1 (all callers): the instruction that computes the resize's length argument as size plus one (3 bytes) is replaced by a plain
// copy of size (and a nop), so the string is exactly `size` characters long. The buffer still ends in its terminator: the resize helper
// (Steam 0x4167ed) appends through the string's append-fill routine (0x415cc4), which sets the new length and then writes a 0 byte
// after the last character (checked in the disassembly; in game the strings read back at their stored length). Located by a byte
// signature of the surrounding code (the same bytes in the Steam and the Broken World exe); nothing is copied from the game.
// Files written from now on stay at their size; old files keep the NULs they already carry (they are read as they are and written back
// as they are: the growth stops, the file does not shrink).
//
// Fix 2 (the journal only): the journal's table of keys and values (the persistence function behind Steam 0x83278b) reads three strings
// per entry, labelled "db_name", "key" and "value". These are text by construction (difficulty names, quest keys, quest states: the six
// premade heroes and every scanned player party hold only printable text there plus the NULs of the bug), and the journal is where
// nearly all the accumulated padding sits (80,795 of the 165,642 journal bytes of premade Alanna), so after such a read the trailing NULs
// are cut off (only a string with one owner is touched and only its length word is lowered, so a shared key is left alone and the
// capacity and the terminator stay valid). The same journal routine also runs for the .ds2world file, which is cleaned the same way.
// Other callers are not cleaned: a string that is legitimately binary would lose its last byte (R34 survey: every
// labelled caller reads a name, template, map, bookmark, portrait or texture, but 71 call sites pass a label built elsewhere and were
// not classified one by one).
//
// [Fixes] FixSaveStringGrowth = 1 (default) | 0 = the game's own reader.
#include "../common/plugin.h"
#include <atomic>
#include <cstring>
#include <vector>

namespace {

// 55 8B EC 51 53 56 8B 75 0C 8B 06 8B 40 F4 57: the reader's first 15 bytes (the next instruction pushes the " - size" label in the
// Steam exe and is a jump into code the Broken World exe's protection moved elsewhere, so the pattern stops before it).
constexpr char kReaderEntry[] = "55 8B EC 51 53 56 8B 75 0C 8B 06 8B 40 F4 57";
// The mode test, the clearing call, then the code that builds the resize arguments: the size-plus-one instruction is 15 bytes in.
constexpr char kResizeSite[] = "80 7F 10 00 75 ?? 8B CE E8 ?? ?? ?? ?? 6A 00 8D 43 01 50 8B CE E8";
constexpr DWORD kLeaOffset = 15;
const BYTE kEntryPrologue[] = {0x55, 0x8B, 0xEC, 0x51, 0x53};   // the first five bytes of the reader (whole instructions)

// gpbstring: a pointer to the characters; the length is the dword 12 bytes before them, the reference count the dword 4 bytes
// before (0 = one owner; seen in the release routine). Only a string with one owner is edited.
struct GpbString {
    char* data;
};

using Reader_t = void(__fastcall*)(void* xfer, void* edx, const GpbString* label, GpbString* value);
Reader_t g_reader;
std::atomic<unsigned> g_stripped{0}, g_strippedBytes{0};
void (*g_keyTap)(const char* key) = nullptr;   // set by the Storage Vault code (SetJournalKeyTap): told every journal key a load reads
bool g_fixOn = false;                          // [Fixes] FixSaveStringGrowth: the journal strings lose their padding

bool IsJournalLabel(const GpbString* label) {
    if (!label || !label->data) return false;
    const char* s = label->data;
    return std::strcmp(s, "key") == 0 || std::strcmp(s, "value") == 0 || std::strcmp(s, "db_name") == 0;
}

void __fastcall HookReader(void* xfer, void* edx, const GpbString* label, GpbString* value) {
    g_reader(xfer, edx, label, value);
    // The xfer object's byte at +0x10 is 0 while loading (the reader itself tests it). Writing stores what is there.
    if (*(reinterpret_cast<const BYTE*>(xfer) + 0x10) != 0 || !value || !value->data || !IsJournalLabel(label)) return;
    if (g_keyTap && std::strcmp(label->data, "key") == 0) g_keyTap(value->data);
    if (!g_fixOn) return;
    DWORD* head = reinterpret_cast<DWORD*>(value->data);
    DWORD len = head[-3];
    if (head[-1] != 0 || len < 2 || len > (1u << 20)) return;
    DWORD keep = len;
    while (keep > 1 && value->data[keep - 1] == 0) --keep;   // never an empty result: an empty string has no padding to cut
    if (keep == len) return;
    head[-3] = keep;
    value->data[keep] = 0;
    unsigned n = ++g_stripped;
    g_strippedBytes += len - keep;
    if (n == 1 || n == 100 || n == 1000 || n == 10000 || n == 100000)
        ds2::log().Write("FixSaveStringGrowth: %u journal strings had trailing NULs cut so far (%u bytes)", n, g_strippedBytes.load());
}

}  // namespace

// The Storage Vault code asks to be told the journal keys a load reads (it cannot list the journal's map otherwise); the reader is then
// hooked even when FixSaveStringGrowth is 0 (the hook only forwards the keys in that case). Call before InstallSaveStringTap.
void SetJournalKeyTap(void (*tap)(const char* key)) { g_keyTap = tap; }

namespace {

// Looked up once: the patch and the detour both change bytes the two signatures hold.
bool FindReader(DWORD* entry, DWORD* site) {
    static DWORD s_entry, s_site;
    if (!s_entry) {
        const DWORD e = ds2::FindUnique(kReaderEntry), s = ds2::FindUnique(kResizeSite);
        if (e && s && s >= e && s - e <= 0x100) s_entry = e, s_site = s;
    }
    *entry = s_entry;
    *site = s_site;
    if (!s_entry) ds2::log().Write("SKIP FixSaveStringGrowth: the persistence string reader was not found (different exe build?)");
    return s_entry != 0;
}

// The hook stays in for the rest of the run, also with the setting off (the journal key tap needs it): it is not part of what is switched.
void HookReaderOnce() {
    DWORD entry, site;
    if (g_reader || !FindReader(&entry, &site)) return;
    std::vector<ds2::live::Change>* const recording = ds2::live::Recorder();
    ds2::live::Recorder() = nullptr;
    g_reader = static_cast<Reader_t>(ds2::DetourOrChain(entry, kEntryPrologue, sizeof(kEntryPrologue), reinterpret_cast<void*>(HookReader),
                                                        "FixSaveStringGrowth (journal strings lose old padding)"));
    ds2::live::Recorder() = recording;
    ds2::log().Detail("FixSaveStringGrowth: reader %08lX, resize length at %08lX", entry, site + kLeaOffset);
}

}  // namespace

// What [Fixes] FixSaveStringGrowth switches (fixes.cpp's LiveFeature): the byte patch and the journal clean-up.
void InstallSaveStringFix() {
    DWORD entry, site;
    if (!FindReader(&entry, &site)) return;
    static const BYTE plusOne[] = {0x8D, 0x43, 0x01};   // size + 1 into the length argument
    static const BYTE plain[] = {0x89, 0xD8, 0x90};     // size into it (padded with a nop)
    if (!ds2::PatchBytes(site + kLeaOffset, plusOne, plain, sizeof(plain), "FixSaveStringGrowth (strings read from a save keep their stored length)")) return;
    g_fixOn = true;
    HookReaderOnce();
}
void SwitchSaveStringFix(bool on) { g_fixOn = on; }
bool SaveStringFixWhole() { return g_reader != nullptr; }

// After InstallSaveStringFix: the reader is hooked for the key tap even when the fix is off.
void InstallSaveStringTap() {
    if (g_keyTap) HookReaderOnce();
}
