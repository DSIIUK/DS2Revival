// DS2Fixes: the Storage Vault (party stash) in pages ([Fixes] StashPages = 1..20, 1 = off).
//
// Stage 3a design (docs/handoff/vault-capacity.md, "Stage 3a"): only the SHOWN page's items are real items in the stash Go. Every other
// page is a LocalJournal string (`revival_vault_p<N>`, vault_store.h) holding the engine's own byte stream of the stash with that page's
// items, so the game never has more than one page of children to load into the stash (the 255 cap, stage 2a) and an uninstalled plugin
// leaves page 1 in the stash and the other pages in the journal, which vanilla keeps untouched (stage 2d). The stages 2b notes below
// describe the engine's own page records, which are now used only to migrate a stash saved by the 2-page build.
//
// Evidence: docs/handoff/vault-capacity.md (stage 1 and "Stage 2b"). In short:
//   - The engine already pages an inventory: GoInventory +0x20 = page count, +0x24 = current page, +0x3c = the page records (16 bytes
//     each); the page switch (called from UIPetManager::ShowNext/PreviousPetInventoryPage, 0x8032b3 in the Steam v2.3 exe) stores the
//     grid's items into the current page's record, empties the grid and fills it from the new page's record. The stash's save record
//     has no page-count fields, but every item that is on a page other than the shown one is written with its (page, rect) and read
//     back into that page's record, so pages survive a save and a reload with no change to the file format.
//   - So the whole feature is: raise +0x20 of the stash's inventory while its window is open, call the page switch when the player
//     asks for another page, and draw a page switcher on the window.
//   - The switcher is made at run time with the game's own UI calls (no .gas file is shipped, so the content id stays vanilla
//     compatible): UIShell::CreateUIWindow (the game itself calls it from a skrit with a template block's fuel address) makes the
//     windows from template blocks that already exist in Logic.ds2res (a bare button; the pet window's "Page N of M" text), the
//     textures are the pet window's page arrows (b_gui_ig_m_shop_page-lt/rt-*). A press is read from the UI shell's mouse state
//     once per frame (the created buttons carry no action of their own).
//
// Steam v2.3 and Broken World: the page switch is found by a byte signature (the same code in both exes, address operands masked);
// the string constructor / destructor are the two calls of the exported Config::FUBI_RENAME_GetString(char const*, char const*), and
// the save entry is the call of the exported GameSave::SaveAll (in Broken World that is a jump through a SecuROM slot, hooked at the
// jump). "Is the vault open" is UIShell::IsInterfaceVisible("party_stash"): Broken World's UIInventoryManager has a different layout,
// so the Steam exe's open flag at +0x34d is not used. Everything is read from the stash of the screen player (Server::GetScreenStash).
//
// Multiplayer (stage 3c): the feature is off in any multiplayer session (the exported IsMultiPlayer(), Steam 0x7c29a1, Broken World 0x7ed4d7;
// a hosting player alone in Party Mode counts). The server owns every player's stash Go, so a plugin on the joiner's machine would create and
// delete items behind the server's back (stage 2c). In such a session there are no arrows, no switch, no migration, no journal access and the
// save hook passes straight through; the game shows its own single page and the journal pages wait untouched until single player. It is decided
// again at every window open, every frame while the feature runs, and in the save hook, so a run can go single player -> multiplayer -> single player.
#include "../common/plugin.h"
#include "../common/d3dhub.h"
#include "vault_store.h"

#include <string>
#include <vector>

namespace {

using Singleton_t = void*(__cdecl*)();
using ThisPtr_t = void*(__thiscall*)(void* self);
using ThisInt_t = int(__thiscall*)(void* self);
using ThisBool_t = bool(__thiscall*)(void* self);
using Find_t = void*(__thiscall*)(void* shell, const char* name, const char* iface);
using Create_t = void*(__thiscall*)(void* shell, const char* iface, const char* templateAddress, const char* name);
using SetRect_t = void(__thiscall*)(void* win, int left, int right, int top, int bottom, bool relative);
using LoadTexture_t = bool(__thiscall*)(void* win, const char* name, bool keep);
using SetVisible_t = void(__thiscall*)(void* win, bool on);
using SetText_t = void(__thiscall*)(void* text, const void* gpbstring, bool resize);
using StrCtor_t = void*(__thiscall*)(void* self, const char* s);
using StrDtor_t = void(__fastcall*)(void* self);
using PageSwitch_t = void*(__thiscall*)(void* inventory, int page);
using Highlights_t = void(__thiscall*)(void* uiInventoryManager, void* grid);
using IfaceVisible_t = bool(__thiscall*)(void* shell, const void* gpbstring);
using WriterCtor_t = void*(__fastcall*)(void* stream);                 // the byte stream the party save writes into
using GoXfer_t = int(__thiscall*)(void* go, void* stream);            // writes (stream writing) or reads (stream reading) a Go's components
using FastThis_t = void*(__fastcall*)(void* self);                     // placer / grid clear: this in ecx, no stack arguments
using Free_t = void(__cdecl*)(void* p);                                // the engine heap's free
using ListItems_t = bool(__thiscall*)(void* inv, int location, void* coll);
using MarkDel_t = void(__thiscall*)(void* db, void* go);
using IsBook_t = bool(__thiscall*)(void* go);
using JournalSet_t = void(__thiscall*)(void* journal, const char* key, const void* gpbstring, bool persist);
using JournalGet_t = const void*(__thiscall*)(void* journal, const char* key);
using Commit_t = bool(__thiscall*)(void* db, int flush, int fast);       // GoDb's own pending-work commit (creations and deletions)

Singleton_t g_shell, g_uim, g_server, g_goDb, g_journal;
WriterCtor_t g_wctor;
GoXfer_t g_goXfer;
FastThis_t g_placer, g_gridClear;
Free_t g_free;
ListItems_t g_listItems;
MarkDel_t g_markDel;
IsBook_t g_isBook;
JournalSet_t g_jset;
JournalGet_t g_jget;
Commit_t g_commit;
DWORD g_streamVersion = 0;        // what the party writer sets (Steam 0x3e, Broken World 0x3f)
ThisPtr_t g_getScreenStash, g_getInventory, g_getGoid;
ThisInt_t g_mouseX, g_mouseY, g_getWidth, g_getHeight, g_getPosX, g_getPosY;
ThisBool_t g_lbutton, g_getVisible;
Find_t g_find;
Create_t g_create;
SetRect_t g_setRect;
LoadTexture_t g_loadTexture;
SetVisible_t g_setVisible;
SetText_t g_setText;
StrCtor_t g_strCtor;
StrDtor_t g_strDtor;
PageSwitch_t g_pageSwitch;
Highlights_t g_highlights;
IfaceVisible_t g_ifaceVisible;
using IsMulti_t = bool(__cdecl*)();
IsMulti_t g_isMulti;                  // ?IsMultiPlayer@@YA_NXZ: reads the Server singleton's first byte, false while there is no server
bool g_mpLogged = false;              // the "multiplayer session" line was written for this session
alignas(8) BYTE g_ifaceName[16];      // gpbstring "party_stash", made on the first frame (the game's allocator is up by then)
bool g_ifaceNameMade = false;

int g_pages = 1;                  // [Fixes] StashPages
bool g_failed = false;            // an exception in the per-frame code: the feature stays off for the rest of the run

// True while the game is in a multiplayer session. Stage 3c: nothing of the vault code runs then.
bool Multiplayer() {
    const bool mp = g_isMulti && g_isMulti();
    if (!mp) g_mpLogged = false;
    return mp;
}

// Written once per multiplayer session, when the vault window opens or a save is made in it.
void NoteMultiplayer() {
    if (g_mpLogged) return;
    g_mpLogged = true;
    ds2::log().Write("StashPages: multiplayer session, pages off (page 1 only)");
}

// Offsets read from the engine (docs/handoff/vault-capacity.md), the same in Steam v2.3 and Broken World (the page switch, which
// uses them, is the same code in both): GoInventory +0x20 page count, +0x24 current page, +0x3c / +0x40 page record vector (16 bytes per record), +0xd0 the gridbox.
constexpr int kInvPages = 0x20, kInvCurrent = 0x24, kInvRecBegin = 0x3c, kInvRecEnd = 0x40, kInvGrid = 0xd0;

// ---- signatures --------------------------------------------------------------------------------------------------
// The page switch, 0x8032b3 in the Steam v2.3 exe: the first 34 bytes (frame set-up, the shell global's +0xdd flag, the call of
// the record-vector growth). The UI shell global's address is masked.
const char kPageSwitchSig[] = "55 8B EC 83 EC 1C A1 ?? ?? ?? ?? 53 8B D9 05 DD 00 00 00 8A 08 C6 00 01 FF 73 20 88 4D FF 8B CB E8";
// gpbstring<char>::gpbstring(const char*) and its destructor (Steam 0x404829 / 0x4016c5, Broken World 0x401a15 / 0x401435): the calls at
// +12 and +38 of the exported Config::FUBI_RENAME_GetString(char const*, char const*) (Steam 0x40baf2, Broken World 0x4023a7), checked
// byte for byte at the start.
const BYTE kStrCtorHead[] = {0x55, 0x8B, 0xEC, 0x56, 0xFF, 0x75, 0x08, 0x8B, 0xF1, 0xC7, 0x06};
const BYTE kStrDtorHead[] = {0x56, 0x57, 0x8B, 0xF9, 0x8B, 0x07, 0xBE};

const char kPartyWriterSig[] = "55 8B EC 83 EC 68 57 8B F9 8D 4D B4 E8 ?? ?? ?? ?? 6A";
const char kGoXferSig[] = "55 8B EC 51 51 53 56 57 8B F1 80 8E C4 00 00 00 40 68 ?? ?? ?? ?? 8D 4D F8 C6 45 FF 01 E8";
const char kPlacerSig[] = "55 8B EC 51 53 56 8B F1 8B 4E 04 E8 ?? ?? ?? ?? 33 DB 84 C0 75 0C 8B 46 04 39 58 5C 0F 84";
const char kGridClearSig[] = "53 56 8B F1 8B 9E E4 AB 03 00 3B 9E E8 AB 03 00 57 74 35 8B 43 18";
const char kFreeSig[] = "8B 44 24 04 85 C0 74 06 50 E8 ?? ?? ?? ?? C3";
// GoDb's commit of pending work (Steam 0x7f7686, Broken World 0x822e8e): runs the queued deletions (what SMarkForDeletion only marks) and the
// queued creations. The engine itself calls it as Commit(1, 0) right after it clones a Go (GoDb::CloneLocalGo callers, the stash creation).
const char kCommitSig[] = "55 8B EC 51 33 C0 38 45 0C 56 8B F1 88 45 FF 74 1A E8 ?? ?? ?? ?? 84 C0 74 52 C6 45 FF 01 8B CE E8 ?? ?? ?? ?? 84 C0 75 F5 EB 41 53 50 E8";

// The first occurrence of an IDA-style pattern in the main exe's code section (ds2::FindUnique wants a single one).
DWORD FindFirst(const char* pattern) {
    BYTE bytes[64];
    bool any[64];
    size_t n = 0;
    for (const char* p = pattern; *p && n < sizeof(bytes);) {
        if (*p == ' ') { ++p; continue; }
        if (p[0] == '?') { any[n] = true, bytes[n++] = 0; p += p[1] == '?' ? 2 : 1; }
        else { any[n] = false, bytes[n++] = static_cast<BYTE>(std::strtoul(std::string(p, 2).c_str(), nullptr, 16)); p += 2; }
    }
    const BYTE* mod = reinterpret_cast<const BYTE*>(GetModuleHandleA(nullptr));
    const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS32*>(mod + reinterpret_cast<const IMAGE_DOS_HEADER*>(mod)->e_lfanew);
    const IMAGE_SECTION_HEADER* sec = IMAGE_FIRST_SECTION(nt);
    const BYTE* start = mod + sec->VirtualAddress;
    for (size_t i = 0; n && i + n <= sec->Misc.VirtualSize; ++i) {
        size_t k = 0;
        while (k < n && (any[k] || start[i + k] == bytes[k])) ++k;
        if (k == n) return reinterpret_cast<DWORD>(start + i);
    }
    return 0;
}

// The target of a rel32 CALL at `site`, or 0 when `site` holds no CALL.
DWORD CallTarget(DWORD site) {
    const BYTE* p = reinterpret_cast<const BYTE*>(site);
    if (p[0] != 0xE8) return 0;
    return site + 5 + *reinterpret_cast<const LONG*>(p + 1);
}

template <class T>
T Export(const char* name) { return reinterpret_cast<T>(GetProcAddress(GetModuleHandleA(nullptr), name)); }

// ---- the page switcher windows ----------------------------------------------------------------------------------
constexpr const char kIface[] = "party_stash";
// Template blocks of Logic.ds2res (the game's own fuel addresses): a bare 16x16 button (the teleporter's quick button, whose address
// the teleport skrit passes to CreateUIWindow) and the pet window's page text.
constexpr const char kButtonTemplate[] = "ui:interfaces:backend:teleport:quick_teleport";
constexpr const char kTextTemplate[] = "ui:interfaces:backend:pet_main_tab:pet_main_tab:text_current_page";

struct Layout {
    const char* probe;                           // a window that is visible only in this layout
    int leftX, textL, textR, rightX, y;          // arrow x positions, text span, top of the 16 px row
    const char* prev; const char* next; const char* text;
};
const Layout kLayouts[2] = {
    {"button_stash_close", 545, 565, 665, 670, 60, "vault_pg_prev", "vault_pg_next", "vault_pg_text"},                    // main_stash
    {"button_store_stash_close", 235, 255, 355, 360, 60, "vault_st_prev", "vault_st_next", "vault_st_text"},              // store_stash
};

struct Pager {
    void* prev = nullptr; void* next = nullptr; void* text = nullptr;
    int shownPage = -1, shownPages = -1;         // what the text says
    int prevTex = -1, nextTex = -1;              // 0 up, 1 over, 2 down, 3 disabled
};
Pager g_pager[2];
bool g_wasDown = false;
int g_pressed = 0;                               // 1 = left arrow, 2 = right arrow (where the press began)
int g_pressedLayout = 0;
bool g_logged = false;

const char* const kTexPrev[4] = {"b_gui_ig_m_shop_page-lt-up", "b_gui_ig_m_shop_page-lt-over", "b_gui_ig_m_shop_page-lt-down", "b_gui_ig_m_shop_page-lt-dis"};
const char* const kTexNext[4] = {"b_gui_ig_m_shop_page-rt-up", "b_gui_ig_m_shop_page-rt-over", "b_gui_ig_m_shop_page-rt-down", "b_gui_ig_m_shop_page-rt-dis"};

void* FindWin(void* shell, const char* name) { return g_find(shell, name, kIface); }
bool VisibleWin(void* shell, const char* name) {
    void* w = FindWin(shell, name);
    return w && g_getVisible(w);
}

// Make (or find) one button and place it.
void* EnsureButton(void* shell, const char* name, int x, int y, bool prev) {
    void* w = FindWin(shell, name);
    if (!w) {
        w = g_create(shell, kIface, kButtonTemplate, name);
        if (!w) return nullptr;
        g_setRect(w, x, x + 16, y, y + 16, false);
        g_loadTexture(w, (prev ? kTexPrev : kTexNext)[0], false);
    }
    return w;
}

bool EnsurePager(void* shell, int layout) {
    const Layout& L = kLayouts[layout];
    Pager& p = g_pager[layout];
    p.prev = EnsureButton(shell, L.prev, L.leftX, L.y, true);
    p.next = EnsureButton(shell, L.next, L.rightX, L.y, false);
    p.text = FindWin(shell, L.text);
    if (!p.text) {
        p.text = g_create(shell, kIface, kTextTemplate, L.text);
        if (p.text) g_setRect(p.text, L.textL, L.textR, L.y - 2, L.y + 18, false);
        p.shownPage = p.shownPages = -1;
    }
    return p.prev && p.next && p.text;
}

void SetPageText(void* text, int page, int pages) {
    char buf[48];
    sprintf_s(buf, "Page %d of %d", page + 1, pages);
    alignas(8) BYTE str[16] = {};
    g_strCtor(str, buf);
    g_setText(text, str, true);
    g_strDtor(str);
}

bool Inside(void* win, int mx, int my) {
    const int x = g_getPosX(win), y = g_getPosY(win), w = g_getWidth(win), h = g_getHeight(win);
    return mx >= x && my >= y && mx < x + w && my < y + h;
}

int RecordCount(char* inv) {
    return static_cast<int>((*reinterpret_cast<DWORD*>(inv + kInvRecEnd) - *reinterpret_cast<DWORD*>(inv + kInvRecBegin)) >> 4);
}

// ---- the page store -------------------------------------------------------------------------------------------------
constexpr int kMaxPages = 20;
constexpr int kLocMain = 16;                     // eInventoryLocation IL_MAIN
constexpr int kChildBudget = 250;                // children (items + spell-book contents) one loaded page may hold (the 255 cap, stage 2a)
constexpr char kTokenKey[] = "revival_vault_cur";

int g_cur = 0;                                   // the shown page, 0-based
bool g_busy = false;                             // a page switch is running
int g_step = 0;                                  // where a switch is (for the failure log)
bool g_keepStored = false;                       // the shown page could not be read back: its journal value stays, whatever is in the stash
char g_notice[96];                               // shown in place of "Page N of M" for a few seconds
DWORD g_noticeUntil = 0;
int g_storedPages = 0;                           // highest page number that has a journal value

void Notice(const char* text) {
    std::snprintf(g_notice, sizeof(g_notice), "%s", text);
    g_noticeUntil = GetTickCount() + 5000;
    for (Pager& q : g_pager) q.shownPage = -1;
}

std::string Key(int page) {                      // page: 0-based; the journal key is 1-based
    char k[40];
    std::snprintf(k, sizeof(k), "revival_vault_p%d", page + 1);
    return k;
}

std::string JGet(const char* key) {
    void* j = g_journal();
    const void* s = j ? g_jget(j, key) : nullptr;
    const char* d = s ? *static_cast<const char* const*>(s) : nullptr;
    return d ? std::string(d) : std::string();   // stops at the first NUL: the game appends one per save and load
}

void JSet(const char* key, const std::string& v) {   // persist = true: every difficulty section holds it; "" erases
    void* j = g_journal();
    if (!j) return;
    alignas(8) BYTE str[16] = {};
    g_strCtor(str, v.c_str());
    g_jset(j, key, str, true);
    g_strDtor(str);
}

void RefreshStoredPages() {
    g_storedPages = 0;
    for (int p = kMaxPages - 1; p >= 0; --p)
        if (!JGet(Key(p).c_str()).empty()) { g_storedPages = p + 1; break; }
}

std::vector<void*> Items(void* inv) {            // the GopColl's own buffer is not freed: a few bytes per call, nothing else owns it
    alignas(8) BYTE coll[64] = {};
    std::vector<void*> out;
    if (!g_listItems(inv, kLocMain, coll)) return out;
    void** first = *reinterpret_cast<void***>(coll);
    void** last = *reinterpret_cast<void***>(coll + 4);
    if (first && last >= first && last - first < 100000) out.assign(first, last);
    return out;
}

int CountChildren(void* inv) {
    int n = 0;
    for (void* it : Items(inv)) {
        ++n;
        if (g_isBook(it)) {
            void* bi = g_getInventory(it);
            if (bi) n += static_cast<int>(Items(bi).size());
        }
    }
    return n;
}

// Mark every item of the stash for deletion, spell-book contents before the book (stage 2d: deleting the container alone leaves its
// items alive).
DWORD GoidOf(void* go) { return reinterpret_cast<DWORD>(g_getGoid(go)); }

// SMarkForDeletion only marks; the game removes the Go (and takes it out of its owner's inventory) in a later commit. Run that commit now, so
// that the inventory, a read of the next page and a save made right afterwards see the deletions done (stage 3a measured 6 stale items otherwise).
void CommitDeletions() {
    if (g_commit && g_goDb) g_commit(g_goDb(), 1, 0);
}

void DeleteAllItems(void* inv, const std::vector<DWORD>* keepGoids = nullptr) {
    void* db = g_goDb();
    for (void* it : Items(inv)) {
        if (keepGoids) {
            const DWORD id = GoidOf(it);
            bool keep = false;
            for (DWORD k : *keepGoids) keep = keep || k == id;
            if (keep) continue;
        }
        if (g_isBook(it)) {
            void* bi = g_getInventory(it);
            if (bi) for (void* c : Items(bi)) g_markDel(db, c);
        }
        g_markDel(db, it);
    }
    CommitDeletions();
}

// The stash Go as the engine's byte stream (the writer the party save uses: a grid item is written with its cell, an item on another
// engine page with that page and its cell).
bool Serialize(void* stash, std::vector<unsigned char>& out) {
    alignas(8) BYTE w[0x40] = {};
    g_wctor(w);
    *reinterpret_cast<DWORD*>(w + 0x14) = g_streamVersion;
    const bool ok = (g_goXfer(stash, w) & 0xFF) != 0;
    BYTE* buf = *reinterpret_cast<BYTE**>(w);
    const DWORD pos = *reinterpret_cast<DWORD*>(w + 0xC);
    out.clear();
    if (ok && buf && pos && pos < (64u << 20)) out.assign(buf, buf + pos);
    if (buf) g_free(buf);
    return !out.empty();
}

// The same stream read back into the live stash: the items are created one by one (so each one is a root of its own, not a child of the
// stash, and the 255 cap does not apply) and queued with their cells; the placer then puts them on the grid.
bool g_readFaulted = false;
DWORD g_excAddr = 0;
int LogExc(EXCEPTION_POINTERS* e);
int VaultFilter(EXCEPTION_POINTERS* e);

bool ReadStream(void* stash, const BYTE* data, DWORD n) {
    alignas(8) BYTE r[0x20] = {};
    *reinterpret_cast<const BYTE**>(r) = data;
    *reinterpret_cast<DWORD*>(r + 4) = n;
    __try {
        return (g_goXfer(stash, r) & 0xFF) != 0;
    } __except (VaultFilter(GetExceptionInformation())) {
        g_readFaulted = true;
        return false;
    }
}

// Reading creates items, which looks things up in the game's resource data; after the window has been open for minutes that lookup can
// fault (measured: C0000005 at the .LQD lookup, Steam 0x63729B, only after minutes of inactivity). The first fault is survived: what the
// failed read created is deleted and the read is tried once more (the failed attempt has loaded what it needed).
bool Deserialize(void* stash, const std::vector<unsigned char>& blob, void* inv = nullptr) {
    g_readFaulted = false;
    bool ok = ReadStream(stash, blob.data(), static_cast<DWORD>(blob.size()));
    if (g_readFaulted && inv) {
        ds2::log().Write("StashPages: the read faulted; deleting what it made and reading again");
        DeleteAllItems(inv);
        g_readFaulted = false;
        ok = ReadStream(stash, blob.data(), static_cast<DWORD>(blob.size()));
        if (g_readFaulted) ds2::log().Write("FAIL StashPages: the second read faulted as well");
    }
    return ok && !g_readFaulted;
}

void ResetGrid(char* inv) {
    void* grid = *reinterpret_cast<void**>(inv + kInvGrid);
    if (grid) g_gridClear(grid);
}

void ClearRecords(char* inv) {
    BYTE* base = *reinterpret_cast<BYTE**>(inv + kInvRecBegin);
    for (int i = 0; i < RecordCount(inv); ++i) {
        BYTE* rec = base + 16 * i;
        *reinterpret_cast<DWORD*>(rec + 8) = *reinterpret_cast<DWORD*>(rec + 4);
    }
}

void Highlights(void* uim, char* inv) { g_highlights(uim, *reinterpret_cast<void**>(inv + kInvGrid)); }

// While another page than the first is shown the journal holds the token "<page>"; when it does not, the journal is not the one we
// wrote (another party was loaded since), and the stash in front of us is page 1 of that party.
void CheckToken() {
    if (g_cur == 0) return;
    char want[16];
    std::snprintf(want, sizeof(want), "%d", g_cur + 1);
    if (JGet(kTokenKey) == want) return;
    ds2::log().Write("StashPages: the journal does not know page %d (a different game was loaded); the stash is page 1", g_cur + 1);
    g_cur = 0;
    g_keepStored = false;
    for (Pager& q : g_pager) q.shownPage = -1;
}

// Move the stash from the shown page to `target` (0-based). Order of events, so that nothing is lost whatever happens in between:
//   1. the target's stored value is decoded (a damaged value refuses the switch before anything moves);
//   2. the shown page is serialised, encoded, checked by decoding it again;
//   3. its journal value is written (and read back) -- the items now exist twice, in the stash and in the journal;
//   4. only then the grid is emptied and the items are marked for deletion;
//   5. the target's items are read into the stash and placed; their journal value is erased last.
// The journal is saved in the same party file as the stash (docs/handoff/vault-capacity.md), so a saved file never holds an item twice.
bool SwitchPage(void* uim, char* inv, void* stash, int target) {
    if (g_busy || target < 0 || target >= kMaxPages) return false;
    g_busy = true;
    struct Done { ~Done() { g_busy = false; } } done;
    CheckToken();
    if (target == g_cur) return false;
    const std::string tv = JGet(Key(target).c_str());
    std::vector<unsigned char> tblob;
    if (!tv.empty() && !vault::Decode(tv.c_str(), tblob)) {
        ds2::log().Write("FAIL StashPages: page %d is stored but damaged (%u characters); staying on page %d", target + 1, static_cast<unsigned>(tv.size()), g_cur + 1);
        Notice("Page store damaged");
        return false;
    }
    if (!g_keepStored) {
        const std::vector<void*> items = Items(inv);
        std::string text;
        if (!items.empty()) {
            std::vector<unsigned char> blob, check;
            if (!Serialize(stash, blob)) {
                ds2::log().Write("FAIL StashPages: could not serialise page %d; staying", g_cur + 1);
                return false;
            }
            text = vault::Encode(blob.data(), blob.size());
            if (!vault::Decode(text.c_str(), check) || check != blob) {
                ds2::log().Write("FAIL StashPages: page %d did not survive its own encoding; staying", g_cur + 1);
                return false;
            }
        }
        JSet(Key(g_cur).c_str(), text);
        if (JGet(Key(g_cur).c_str()) != text) {
            ds2::log().Write("FAIL StashPages: the journal did not take page %d; staying", g_cur + 1);
            return false;
        }
        ds2::log().Detail("StashPages: page %d stored: %u items, %u characters", g_cur + 1, static_cast<unsigned>(items.size()), static_cast<unsigned>(text.size()));
    } else {
        ds2::log().Write("StashPages: page %d keeps its stored value (it could not be read back earlier)", g_cur + 1);
    }
    g_step = 1;
    ResetGrid(inv);
    g_step = 2;
    DeleteAllItems(inv);
    g_step = 3;
    g_keepStored = false;
    if (!tv.empty()) {
        const bool ok = Deserialize(stash, tblob, inv);
        g_step = 4;
        const size_t got = Items(inv).size();
        g_step = 5;
        if (g_placer) g_placer(inv);
        g_step = 6;
        if (!ok) {
            ds2::log().Write("FAIL StashPages: page %d did not load back; its stored value stays", target + 1);
            g_keepStored = true;
        } else {
            JSet(Key(target).c_str(), "");
        }
        ds2::log().Detail("StashPages: page %d loaded: %u items (reader said %d)", target + 1, static_cast<unsigned>(got), ok ? 1 : 0);
    }
    g_cur = target;
    char tok[16];
    std::snprintf(tok, sizeof(tok), "%d", target + 1);
    JSet(kTokenKey, target ? std::string(tok) : std::string());
    Highlights(uim, inv);
    RefreshStoredPages();
    for (Pager& q : g_pager) q.shownPage = -1;
    return true;
}

// Page 1 is the one that is written into the party file with the stash: the stash holds it alone, pages 2.. are in the journal strings
// saved beside it. So page 1 is the shown page whenever the window is closed (a save with the window open on another page is described
// at HookSaveCore).
void ShowFirstPage() {
    if (g_cur == 0 && !g_keepStored) return;
    void* uim = g_uim();
    void* server = g_server();
    if (!uim || !server) return;
    void* stash = g_getScreenStash(server);
    char* inv = stash ? static_cast<char*>(g_getInventory(stash)) : nullptr;
    if (!inv || !*reinterpret_cast<void**>(inv + kInvGrid)) return;
    ds2::log().Detail("StashPages: page %d -> 1 (window closed or game saved)", g_cur + 1);
    SwitchPage(uim, inv, stash, 0);
}

// True when a page record other than the first holds entries (a stash the 2-page build saved; a fresh stash has empty records).
bool HasExtraRecords(char* inv) {
    const BYTE* base = *reinterpret_cast<BYTE* const*>(inv + kInvRecBegin);
    for (int r = 1; base && r < RecordCount(inv); ++r) {
        const BYTE* rec = base + 16 * r;
        if (*reinterpret_cast<const DWORD*>(rec + 8) > *reinterpret_cast<const DWORD*>(rec + 4)) return true;
    }
    return false;
}

// A stash saved by the 2-page build (stage 2b) keeps page 2's items as real items in the engine's page records. Move every such page
// into the journal. Method: the whole stash is written once (page 1 on the grid, the others with their page numbers), then for each
// extra page the stash is emptied, the whole stream is read back, the engine switches to that page, everything off the page is
// deleted and the page is written alone; the last round leaves page 1 only.
bool Migrate(void* uim, char* inv, void* stash) {
    const int nrec = RecordCount(inv);
    int& pages = *reinterpret_cast<int*>(inv + kInvPages);
    if (pages < nrec) pages = nrec;
    if (*reinterpret_cast<int*>(inv + kInvCurrent) != 0) g_pageSwitch(inv, 0);
    std::vector<unsigned char> all;
    if (!Serialize(stash, all)) { ds2::log().Write("FAIL StashPages: migration could not write the stash; the pages stay in the engine's records"); return false; }
    const std::string allText = vault::Encode(all.data(), all.size());
    std::vector<unsigned char> check;
    if (!vault::Decode(allText.c_str(), check) || check != all) { ds2::log().Write("FAIL StashPages: migration stream failed its own check"); return false; }
    ds2::log().Write("StashPages: migrating %d engine pages into the journal (%u bytes in all, %d children)", nrec, static_cast<unsigned>(all.size()), CountChildren(inv));
    // one page after another; the page's own journal value is written only after the whole round worked
    std::vector<std::pair<int, std::string>> done;
    for (int r = 1; r < nrec; ++r) {
        BYTE* recs = *reinterpret_cast<BYTE**>(inv + kInvRecBegin);
        const BYTE* rec = recs + 16 * r;
        const BYTE* eb = *reinterpret_cast<BYTE* const*>(rec + 4);
        const BYTE* ee = *reinterpret_cast<BYTE* const*>(rec + 8);
        if (!eb || ee <= eb) continue;
        ResetGrid(inv);
        DeleteAllItems(inv);
        ClearRecords(inv);
        Deserialize(stash, all, inv);
        if (g_placer) g_placer(inv);
        g_pageSwitch(inv, r);
        recs = *reinterpret_cast<BYTE**>(inv + kInvRecBegin);
        rec = recs + 16 * r;
        eb = *reinterpret_cast<BYTE* const*>(rec + 4);
        ee = *reinterpret_cast<BYTE* const*>(rec + 8);
        std::vector<DWORD> keep;
        for (const BYTE* e = eb; e < ee; e += 0x2c) keep.push_back(*reinterpret_cast<const DWORD*>(e + 0x18));
        // the page's items are on the grid now; every other item is deleted (its goid is not an entry of this record)
        DeleteAllItems(inv, &keep);
        ClearRecords(inv);
        std::vector<unsigned char> blob;
        if (!Serialize(stash, blob)) { ds2::log().Write("FAIL StashPages: migration of page %d failed; stopping", r + 1); return false; }
        std::string text = vault::Encode(blob.data(), blob.size());
        ds2::log().Write("StashPages: engine page %d -> journal: %u items, %u bytes", r + 1, static_cast<unsigned>(keep.size()), static_cast<unsigned>(blob.size()));
        done.emplace_back(r, text);
    }
    // the journal first, then the stash is left with page 1 only
    for (auto& d : done) JSet(Key(d.first).c_str(), d.second);
    ResetGrid(inv);
    DeleteAllItems(inv);
    ClearRecords(inv);
    Deserialize(stash, all, inv);
    if (g_placer) g_placer(inv);
    if (*reinterpret_cast<int*>(inv + kInvCurrent) != 0) *reinterpret_cast<int*>(inv + kInvCurrent) = 0;
    // page 1's items are on the grid; the others sit in the records of the pages: delete them and drop the records
    std::vector<DWORD> keepNone;
    {
        BYTE* recs = *reinterpret_cast<BYTE**>(inv + kInvRecBegin);
        std::vector<DWORD> inRecords;
        for (int r = 1; r < RecordCount(inv); ++r) {
            const BYTE* rec = recs + 16 * r;
            const BYTE* eb = *reinterpret_cast<BYTE* const*>(rec + 4);
            const BYTE* ee = *reinterpret_cast<BYTE* const*>(rec + 8);
            for (const BYTE* e = eb; eb && e < ee; e += 0x2c) inRecords.push_back(*reinterpret_cast<const DWORD*>(e + 0x18));
        }
        void* db = g_goDb();
        for (void* it : Items(inv)) {
            const DWORD id = GoidOf(it);
            bool off = false;
            for (DWORD k : inRecords) off = off || k == id;
            if (!off) continue;
            if (g_isBook(it)) {
                void* bi = g_getInventory(it);
                if (bi) for (void* c : Items(bi)) g_markDel(db, c);
            }
            g_markDel(db, it);
        }
        CommitDeletions();
    }
    for (int r = 0; r < RecordCount(inv); ++r) {
        BYTE* rec = *reinterpret_cast<BYTE**>(inv + kInvRecBegin) + 16 * r;
        *reinterpret_cast<DWORD*>(rec + 8) = *reinterpret_cast<DWORD*>(rec + 4);
    }
    *reinterpret_cast<DWORD*>(inv + kInvRecEnd) = *reinterpret_cast<DWORD*>(inv + kInvRecBegin) + 16;   // one record, page 1
    pages = 1;
    g_cur = 0;
    Highlights(uim, inv);
    RefreshStoredPages();
    ds2::log().Write("StashPages: migration done: page 1 has %u items, %d pages are in the journal", static_cast<unsigned>(Items(inv).size()), g_storedPages);
    return true;
}

bool g_wasOpen = false;

// ---- where the work runs ----------------------------------------------------------------------------------------------------
// Everything that creates, deletes or moves Gos runs on the game's own thread BETWEEN frames, not in the render callback: stage 3a ran the
// page switch from IDirect3DDevice9::Present and the read of a stored page faulted after the window had been open for minutes (the engine's
// resource lookup under the item creation, docs/handoff/vault-capacity.md "Stage 3a"). The Present callback only polls (window open or
// closed, the mouse on the arrows) and posts a private message to the game window; a window procedure put in front of the game's handles it
// when the game's message pump delivers it (the way ds2dev runs its commands, WM_APP+0x1D5).
constexpr UINT kWmVault = WM_APP + 0x1D7;
HWND g_wnd = nullptr;
WNDPROC g_prevProc = nullptr;
DWORD g_mainThread = 0;                          // the thread of the render callback = the game's main thread
volatile LONG g_posted = 0;                      // a message is on its way
DWORD g_postedAt = 0;
bool g_reqOpened = false, g_reqClosed = false;
int g_reqTarget = -1;                            // a page change asked by an arrow press (0-based), -1 = none

bool GetStash(void*& uim, char*& inv, void*& stash) {
    uim = g_uim();
    void* server = g_server();
    if (!uim || !server) return false;
    stash = g_getScreenStash(server);
    inv = stash ? static_cast<char*>(g_getInventory(stash)) : nullptr;
    return inv && *reinterpret_cast<void**>(inv + kInvGrid);
}

// The tasks that follow the window opening: adopt a page a 3a save left in the stash, read back a page 1 an interrupted switch left in the
// journal, migrate the engine's own page records.
void OpenedTasks(void* uim, char* inv, void* stash) {
    CheckToken();
    // A save made with the window open on page N (stage 3a) left the token "N" and page N in the stash (page N's own journal value is empty).
    if (g_cur == 0) {
        const std::string tok = JGet(kTokenKey);
        const int t = std::atoi(tok.c_str());
        if (t >= 2 && t <= kMaxPages && JGet(Key(t - 1).c_str()).empty()) {
            g_cur = t - 1;
            ds2::log().Write("StashPages: the game was saved with page %d shown; the stash holds page %d", t, t);
            for (Pager& q : g_pager) q.shownPage = -1;
        }
    }
    // A journal value for page 1 while page 1 is the real stash means an earlier run ended in the middle of a switch (page 1 is only
    // ever stored while another page is shown, and its value is erased when it comes back). Read it back in rather than let the
    // next switch overwrite it.
    if (g_cur == 0) {
        const std::string p1 = JGet(Key(0).c_str());
        std::vector<unsigned char> blob;
        if (!p1.empty() && vault::Decode(p1.c_str(), blob)) {
            const size_t before = Items(inv).size();
            Deserialize(stash, blob, inv);
            if (g_placer) g_placer(inv);
            JSet(Key(0).c_str(), "");
            JSet(kTokenKey, "");
            Highlights(uim, inv);
            ds2::log().Write("StashPages: recovered page 1 from the journal (an earlier run ended during a page switch): %u items were in the stash, now %u",
                             static_cast<unsigned>(before), static_cast<unsigned>(Items(inv).size()));
        }
    }
    RefreshStoredPages();
    if (HasExtraRecords(inv)) Migrate(uim, inv, stash);
}

// Runs on the game's thread between frames (or, if the message never arrives, from the render callback after a timeout).
void RunRequests() {
    g_posted = 0;
    if (g_failed) return;
    const bool closed = g_reqClosed, opened = g_reqOpened;
    const int target = g_reqTarget;
    g_reqClosed = g_reqOpened = false;
    g_reqTarget = -1;
    if (Multiplayer()) return;               // a multiplayer session began while the work was on its way: do nothing
    void *uim = nullptr, *stash = nullptr;
    char* inv = nullptr;
    __try {
        if (closed) ShowFirstPage();
        if (!GetStash(uim, inv, stash)) return;
        if (opened) OpenedTasks(uim, inv, stash);
        if (target >= 0 && g_wasOpen) {
            const int from = g_cur;
            SwitchPage(uim, inv, stash, target);
            ds2::log().Detail("StashPages: page %d -> %d (arrow)", from + 1, g_cur + 1);
        }
    } __except (VaultFilter(GetExceptionInformation())) {
        g_failed = true;
        ds2::log().Write("FAIL StashPages: exception %08lX at %08lX in the page switcher (step %d), turned off for this run", GetExceptionCode(), g_excAddr, g_step);
    }
}

LRESULT CALLBACK VaultWndProc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == kWmVault) {
        RunRequests();
        return 0;
    }
    return CallWindowProcA(g_prevProc, h, msg, wp, lp);
}

// Ask for the work to be done between frames (the work is run directly when there is no usable window).
void Post() {
    if (g_posted) {
        // Lost message (a window procedure installed after ours that did not pass it on): do the work here after two seconds.
        if (GetTickCount() - g_postedAt > 2000) {
            ds2::log().Write("WARN StashPages: the posted message was not delivered in 2 s; running the work in the render callback");
            RunRequests();
        }
        return;
    }
    if (!g_wnd) { RunRequests(); return; }
    g_posted = 1;
    g_postedAt = GetTickCount();
    if (!PostMessageA(g_wnd, kWmVault, 0, 0)) { g_posted = 0; RunRequests(); }
}

void Tick() {
    void* uim = g_uim();
    void* shellNow = g_shell();
    if (!g_ifaceNameMade) {
        g_strCtor(g_ifaceName, kIface);   // kept for the whole run, never destroyed
        g_ifaceNameMade = true;
    }
    const bool open = uim && shellNow && g_ifaceVisible(shellNow, g_ifaceName);
    if (Multiplayer()) {
        // Multiplayer: the game's own single page. No requests, no arrows, no journal. A pager made in an earlier single-player session is hidden.
        g_reqOpened = g_reqClosed = false;
        g_reqTarget = -1;
        g_wasDown = false;
        g_pressed = 0;
        if (open) {
            NoteMultiplayer();
            if (!g_wasOpen)
                for (const Layout& L : kLayouts)
                    for (const char* n : {L.prev, L.next, L.text})
                        if (void* w = FindWin(shellNow, n)) g_setVisible(w, false);
        }
        g_wasOpen = open;
        return;
    }
    if (g_wasOpen && !open) { g_reqClosed = true; Post(); }
    const bool opened = open && !g_wasOpen;
    g_wasOpen = open;
    if (g_posted) {                       // work is waiting for the game's thread; poll nothing meanwhile
        if (opened) g_reqOpened = true;
        Post();                           // the timeout check
        return;
    }
    if (!open) { g_wasDown = false; g_pressed = 0; return; }
    void* shell = g_shell();
    void* server = g_server();
    if (!shell || !server) return;
    void* stash = g_getScreenStash(server);
    if (!stash) return;
    char* inv = static_cast<char*>(g_getInventory(stash));
    if (!inv || !*reinterpret_cast<void**>(inv + kInvGrid)) return;
    if (opened) { g_reqOpened = true; Post(); return; }

    // The game loads at most 255 children (items plus spell-book contents) into the stash from the save file, and page 1 is the page that
    // is saved there; the other pages are read from the journal one item at a time and have no limit. So only page 1 is watched.
    static int watch = 0;
    if (g_cur == 0 && (++watch % 45) == 0) {
        const int n = CountChildren(inv);
        if (n > kChildBudget) {
            Notice("Page 1 is full: move items to another page");
            ds2::log().Write("WARN StashPages: page 1 holds %d items with spell-book contents; the game loads at most 255 into the stash", n);
        }
    }

    // Pages: the setting, and every page the journal already holds (never hide stored items behind the count).
    int pages = g_pages;
    if (g_storedPages > pages) pages = g_storedPages;
    if (g_cur + 1 > pages) pages = g_cur + 1;
    if (pages > kMaxPages) pages = kMaxPages;
    const int cur = g_cur;

    const int layout = VisibleWin(shell, kLayouts[0].probe) ? 0 : VisibleWin(shell, kLayouts[1].probe) ? 1 : -1;
    if (layout < 0 || !EnsurePager(shell, layout)) return;
    Pager& p = g_pager[layout];
    for (int l = 0; l < 2; ++l) {
        Pager& q = g_pager[l];
        const bool on = l == layout;
        if (q.prev) g_setVisible(q.prev, on);
        if (q.next) g_setVisible(q.next, on);
        if (q.text) g_setVisible(q.text, on);
    }
    const bool noticeOn = g_noticeUntil && static_cast<LONG>(GetTickCount() - g_noticeUntil) < 0;
    if (g_noticeUntil && !noticeOn) { g_noticeUntil = 0; p.shownPage = -1; }
    if (p.shownPage != cur || p.shownPages != pages) {
        if (noticeOn) {
            alignas(8) BYTE str[16] = {};
            g_strCtor(str, g_notice);
            g_setText(p.text, str, true);
            g_strDtor(str);
        } else {
            SetPageText(p.text, cur, pages);
        }
        p.shownPage = cur;
        p.shownPages = pages;
    }

    // Hover / press, read from the UI shell's mouse state (layout coordinates).
    const int mx = g_mouseX(shell), my = g_mouseY(shell);
    const bool down = g_lbutton(shell);
    const bool canPrev = cur > 0, canNext = cur < pages - 1;
    const int over = Inside(p.prev, mx, my) ? 1 : Inside(p.next, mx, my) ? 2 : 0;
    int prevTex = !canPrev ? 3 : (over == 1 ? (down ? 2 : 1) : 0);
    int nextTex = !canNext ? 3 : (over == 2 ? (down ? 2 : 1) : 0);
    if (prevTex != p.prevTex) { g_loadTexture(p.prev, kTexPrev[prevTex], false); p.prevTex = prevTex; }
    if (nextTex != p.nextTex) { g_loadTexture(p.next, kTexNext[nextTex], false); p.nextTex = nextTex; }

    if (down && !g_wasDown) { g_pressed = over; g_pressedLayout = layout; }
    if (!down && g_wasDown) {
        if (g_pressed && g_pressed == over && g_pressedLayout == layout) {
            if ((g_pressed == 1 && canPrev) || (g_pressed == 2 && canNext)) {
                g_reqTarget = g_pressed == 1 ? cur - 1 : cur + 1;
                Post();
            }
        }
        g_pressed = 0;
    }
    g_wasDown = down;
    if (!g_logged) {
        g_logged = true;
        ds2::log().Write("StashPages: the stash window is open, %d pages (layout %s)", pages, layout ? "store_stash" : "main_stash");
    }
}


// The save entry shared by GameSave::SaveAll (the exported wrapper pushes two constants and calls it), the autosave and the party
// saves: thiscall with two stack arguments (callee pops 8).
// Steam 0x420b8e; Broken World 0x422fd9, a jump through the lazily bound SecuROM slot 0x17fe1fc (real code 0x18021f9).
using SaveCore_t = int*(__fastcall*)(void* self, void* edx, int a, int b);
SaveCore_t g_saveCore;
const BYTE kSaveAllHead[4] = {0x6A, 0x00, 0x6A, 0x01};   // GameSave::SaveAll: push 0, push 1, then the call of the save entry
const BYTE kSaveCoreHead[12] = {0x55, 0x8B, 0xEC, 0x51, 0x51, 0x53, 0x56, 0x8D, 0x45, 0xF8, 0x8B, 0xF1};
DWORD g_saveSlot = 0;                                      // Broken World: the slot the save entry jumps through
int* __fastcall SaveCoreThroughSlot(void* self, void* edx, int a, int b) {
    // Read every time: the slot holds the crack's resolver stub until the first call binds it (DS2BrokenWorld pre-binds it).
    return reinterpret_cast<SaveCore_t>(*reinterpret_cast<DWORD*>(g_saveSlot))(self, edx, a, b);
}

int LogExc(EXCEPTION_POINTERS* e) {
    g_excAddr = reinterpret_cast<DWORD>(e->ExceptionRecord->ExceptionAddress);
    // the return addresses of the frames above the fault (EBP chain), to see which engine path was running
    char chain[200] = {};
    const DWORD* fp = reinterpret_cast<const DWORD*>(e->ContextRecord->Ebp);
    for (int i = 0, n = 0; i < 12 && fp && !IsBadReadPtr(fp, 8) && n < 190; ++i, fp = reinterpret_cast<const DWORD*>(fp[0]))
        n += std::snprintf(chain + n, sizeof(chain) - n, " %08lX", fp[1]);
    ds2::log().Write("StashPages: fault %08lX at %08lX, eax %08lX, frames:%s", e->ExceptionRecord->ExceptionCode, g_excAddr, e->ContextRecord->Eax, chain);
    // the second argument of the faulting frame, if it is a short printable string (the resource the lookup was for)
    const DWORD* ef = reinterpret_cast<const DWORD*>(e->ContextRecord->Ebp);
    if (ef && !IsBadReadPtr(ef, 16)) {
        const char* a2 = reinterpret_cast<const char*>(ef[3]);
        if (a2 && !IsBadReadPtr(a2, 8) && !IsBadStringPtrA(a2, 160)) {
            char shown[130] = {};
            for (int i = 0; i < 128 && a2[i]; ++i) shown[i] = a2[i] >= 32 && a2[i] < 127 ? a2[i] : '?';
            ds2::log().Write("StashPages: fault frame argument 2 = \"%s\", argument 1 = %08lX", shown, ef[2]);
        }
    }
    return EXCEPTION_EXECUTE_HANDLER;
}

// The filter of every __try around an engine call. The engine fills the pages of its lazily loaded resource views itself (FileSys::DiyMap, a
// reserved range that is committed on the first access, docs/structs/filesys-tankfilemgr.md) from an exception handler further up the stack, so
// an access violation inside such a range is normal and must reach that handler. Catching it here made a page read fail whenever the resource
// it needed had been released since (after minutes of idle): the defect of stage 3a (Steam 0x63729B, the .LQD header read through the
// resource's view; the same view read in the texture loader at 0x516FB5 during a deletion). Everything else is caught and logged.
int VaultFilter(EXCEPTION_POINTERS* e) {
    const EXCEPTION_RECORD* r = e->ExceptionRecord;
    if (r->ExceptionCode == EXCEPTION_ACCESS_VIOLATION && r->NumberParameters >= 2) {
        MEMORY_BASIC_INFORMATION mbi = {};
        if (VirtualQuery(reinterpret_cast<const void*>(r->ExceptionInformation[1]), &mbi, sizeof(mbi)) &&
            (mbi.State == MEM_RESERVE || (mbi.State == MEM_COMMIT && (mbi.Protect & PAGE_NOACCESS)))) {
            static int shown = 0;
            if (shown < 5) {
                ++shown;
                ds2::log().Detail("StashPages: access violation at %08lX on a lazily filled view (code at %08lX), left to the engine's handler",
                                  static_cast<unsigned long>(r->ExceptionInformation[1]), reinterpret_cast<unsigned long>(r->ExceptionAddress));
            }
            return EXCEPTION_CONTINUE_SEARCH;
        }
    }
    return LogExc(e);
}

// Every save (SaveAll, the autosave, the party saves) goes through here. The stash must hold page 1 when the party file is written: the
// writer takes the stash's items as they are, and the journal strings of the other pages are written beside it. So with another page shown
// the stash is switched to page 1 first (the deletions of the page being left are committed in the switch, stage 3b), and shown again
// afterwards. If the save comes from another thread than the render callback's, or the switch fails, the stash is saved as it is: it then
// holds page N and the journal's token names it (OpenedTasks adopts it at the next open), nothing is lost.
int* __fastcall HookSaveCore(void* self, void* edx, int a, int b) {
    if (Multiplayer()) {                       // stage 3c: a multiplayer save is the game's own, the journal is not touched
        NoteMultiplayer();
        return g_saveCore(self, edx, a, b);
    }
    int back = -1;
    if (!g_failed && !g_busy && (g_cur != 0 || g_keepStored) && GetCurrentThreadId() == g_mainThread) {
        void *uim = nullptr, *stash = nullptr;
        char* inv = nullptr;
        __try {
            if (GetStash(uim, inv, stash)) {
                const int from = g_cur;
                ds2::log().Detail("StashPages: saving with page %d shown: page 1 goes back into the stash for the save", from + 1);
                if (SwitchPage(uim, inv, stash, 0) && g_cur == 0) back = from;
            }
        } __except (VaultFilter(GetExceptionInformation())) {
            ds2::log().Write("FAIL StashPages: exception %08lX at %08lX before a save (step %d); saving as it is", GetExceptionCode(), g_excAddr, g_step);
            back = -1;
        }
    } else if (!g_failed && g_cur != 0) {
        ds2::log().Write("WARN StashPages: saving with page %d shown from another thread; the stash holds that page, the token names it", g_cur + 1);
    }
    int* r = g_saveCore(self, edx, a, b);
    if (back > 0) {
        void *uim = nullptr, *stash = nullptr;
        char* inv = nullptr;
        __try {
            if (GetStash(uim, inv, stash)) SwitchPage(uim, inv, stash, back);
        } __except (VaultFilter(GetExceptionInformation())) {
            ds2::log().Write("FAIL StashPages: exception %08lX at %08lX returning to page %d after a save (step %d)", GetExceptionCode(), g_excAddr, back + 1, g_step);
        }
    }
    return r;
}

void OnFrame(IDirect3DDevice9* dev) {
    if (g_failed) return;
    static const bool inlineWork = GetEnvironmentVariableA("DS2_VAULT_INLINE", nullptr, 0) != 0;   // test only: do the work in this callback (the stage 3a way)
    if (!g_mainThread) g_mainThread = GetCurrentThreadId();
    if (!g_wnd && !inlineWork) {
        D3DDEVICE_CREATION_PARAMETERS cp = {};
        if (dev && SUCCEEDED(dev->GetCreationParameters(&cp)) && cp.hFocusWindow && IsWindow(cp.hFocusWindow)) {
            g_mainThread = GetCurrentThreadId();
            g_prevProc = reinterpret_cast<WNDPROC>(SetWindowLongPtrA(cp.hFocusWindow, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(VaultWndProc)));
            if (g_prevProc) {
                g_wnd = cp.hFocusWindow;
                ds2::log().Write("StashPages: page work runs between frames through the game window %p (thread %lu)", static_cast<void*>(g_wnd), g_mainThread);
            }
        }
    }
    __try {
        Tick();
    } __except (VaultFilter(GetExceptionInformation())) {
        g_failed = true;
        ds2::log().Write("FAIL StashPages: exception %08lX at %08lX in the page switcher (step %d), turned off for this run", GetExceptionCode(), g_excAddr, g_step);
    }
}

}  // namespace

void InstallVaultPages(const ds2::Ini& ini, ds2::Exe exe) {
    g_pages = ini.Int("Fixes", "StashPages", 9);
    if (g_pages <= 1) return;
    if (g_pages > kMaxPages) {
        ds2::log().Write("StashPages=%d: at most %d, using %d", g_pages, kMaxPages, kMaxPages);
        g_pages = kMaxPages;
    }
    if (exe != ds2::Exe::Steam23 && exe != ds2::Exe::BrokenWorld) {
        ds2::log().Write("SKIP StashPages: not Steam v2.3 or Broken World");
        return;
    }
    g_shell = Export<Singleton_t>("?FUBI_GetClassSingleton@UIShell@@CAPAV1@XZ");
    g_uim = Export<Singleton_t>("?FUBI_GetClassSingleton@UIInventoryManager@@CAPAV1@XZ");
    g_server = Export<Singleton_t>("?FUBI_GetClassSingleton@Server@@CAPAV1@XZ");
    g_getScreenStash = Export<ThisPtr_t>("?GetScreenStash@Server@@QAEPAVGo@@XZ");
    g_getInventory = Export<ThisPtr_t>("?GetInventory@Go@@QAEPAVGoInventory@@XZ");
    g_getGoid = Export<ThisPtr_t>("?GetGoid@Go@@QBEPBUGoid_@@XZ");
    g_goDb = Export<Singleton_t>("?FUBI_GetClassSingleton@GoDb@@CAPAV1@XZ");
    g_journal = Export<Singleton_t>("?FUBI_GetClassSingleton@LocalJournal@@SAPAV1@XZ");
    g_listItems = Export<ListItems_t>("?ListItems@GoInventory@@QBE_NW4eInventoryLocation@@AAUGopColl@@@Z");
    g_markDel = Export<MarkDel_t>("?SMarkForDeletion@GoDb@@QAEXPAVGo@@@Z");
    g_isBook = Export<IsBook_t>("?IsSpellBook@Go@@QBE_NXZ");
    g_jset = Export<JournalSet_t>("?SetString@LocalJournal@@QAEXPBDABV?$gpbstring@D@@_N@Z");
    g_jget = Export<JournalGet_t>("?GetString@LocalJournal@@QBEABV?$gpbstring@D@@PBD@Z");
    g_mouseX = Export<ThisInt_t>("?GetMouseX@UIShell@@QBEHXZ");
    g_mouseY = Export<ThisInt_t>("?GetMouseY@UIShell@@QBEHXZ");
    g_lbutton = Export<ThisBool_t>("?GetLButtonDown@UIShell@@QBE_NXZ");
    g_find = Export<Find_t>("?FindUIWindow@UIShell@@QAEPAVUIWindow@@PBD0@Z");
    g_create = Export<Create_t>("?CreateUIWindow@UIShell@@QAEPAVUIWindow@@PBD00@Z");
    g_getVisible = Export<ThisBool_t>("?GetVisible@UIWindow@@QBE_NXZ");
    g_getWidth = Export<ThisInt_t>("?GetWidth@UIWindow@@QBEHXZ");
    g_getHeight = Export<ThisInt_t>("?GetHeight@UIWindow@@QBEHXZ");
    g_getPosX = Export<ThisInt_t>("?GetPositionX@UIWindow@@QBEHXZ");
    g_getPosY = Export<ThisInt_t>("?GetPositionY@UIWindow@@QBEHXZ");
    g_setRect = Export<SetRect_t>("?FUBI_RENAME_SetRect@UIWindow@@QAEXHHHH_N@Z");
    g_loadTexture = Export<LoadTexture_t>("?FUBI_RENAME_LoadTexture@UIWindow@@QAE_NPBD_N@Z");
    g_setVisible = Export<SetVisible_t>("?FUBI_RENAME_SetVisible@UIWindow@@QAEX_N@Z");
    g_setText = Export<SetText_t>("?SetText@UIText@@AAEXABV?$gpbstring@D@@_N@Z");
    g_highlights = Export<Highlights_t>("?CalculateGridHighlights@UIInventoryManager@@QAEXPAVUIGridbox@@@Z");
    g_ifaceVisible = Export<IfaceVisible_t>("?IsInterfaceVisible@UIShell@@QAE_NABV?$gpbstring@D@@@Z");
    g_isMulti = Export<IsMulti_t>("?IsMultiPlayer@@YA_NXZ");
    const DWORD getString = reinterpret_cast<DWORD>(Export<void*>("?FUBI_RENAME_GetString@Config@@QBE?AV?$gpbstring@D@@PBD0@Z"));
    const DWORD saveAll = reinterpret_cast<DWORD>(Export<void*>("?SaveAll@GameSave@@QAE_NXZ"));
    if (!g_shell || !g_uim || !g_server || !g_getScreenStash || !g_getInventory || !g_mouseX || !g_mouseY || !g_lbutton || !g_find || !g_create ||
        !g_getVisible || !g_getWidth || !g_getHeight || !g_getPosX || !g_getPosY || !g_setRect || !g_loadTexture || !g_setVisible || !g_setText ||
        !g_highlights || !g_ifaceVisible || !getString || !saveAll || !g_getGoid || !g_goDb || !g_journal || !g_listItems || !g_markDel || !g_isBook ||
        !g_jset || !g_jget || !g_isMulti) {
        ds2::log().Write("SKIP StashPages: an engine export is missing");
        return;
    }
    const DWORD sw = ds2::FindUnique(kPageSwitchSig);
    const DWORD ctor = CallTarget(getString + 12), dtor = CallTarget(getString + 38);
    if (!sw || !ctor || !dtor || std::memcmp(reinterpret_cast<void*>(ctor), kStrCtorHead, sizeof(kStrCtorHead)) != 0 ||
        std::memcmp(reinterpret_cast<void*>(dtor), kStrDtorHead, sizeof(kStrDtorHead)) != 0) {
        ds2::log().Write("SKIP StashPages: page switch / string helpers not found (different exe build?)");
        return;
    }
    // The engine's byte stream of a Go (the party save writes the stash with it; "Stage 2d" of the handoff doc). All are found by their
    // first bytes (address operands masked): the stream constructor and the version the party writer sets are read from the party
    // writer itself (Steam 0x41f3af, Broken World 0x421829), the Go writer/reader is Steam 0x873bf6 / Broken World 0x7b66de, the pending-cell
    // placer 0x8007c8 / 0x82c0fd, the grid clear 0x77b690 / 0x78e700, the heap free 0x4f5e50 (three identical copies; the first one).
    const DWORD pw = ds2::FindUnique(kPartyWriterSig);
    const DWORD xf = ds2::FindUnique(kGoXferSig);
    const DWORD pl = ds2::FindUnique(kPlacerSig);
    const DWORD gc = ds2::FindUnique(kGridClearSig);
    const DWORD fr = FindFirst(kFreeSig);
    const DWORD cm = ds2::FindUnique(kCommitSig);
    const DWORD wc = pw ? CallTarget(pw + 12) : 0;
    if (!cm) {
        ds2::log().Write("SKIP StashPages: the engine's GoDb commit was not found");
        return;
    }
    if (!pw || !xf || !pl || !gc || !fr || !wc || reinterpret_cast<const BYTE*>(pw)[17] != 0x6A) {
        ds2::log().Write("SKIP StashPages: the engine's stream functions were not found (party writer %08lX, xfer %08lX, placer %08lX, grid clear %08lX, free %08lX)", pw, xf, pl, gc, fr);
        return;
    }
    g_streamVersion = reinterpret_cast<const BYTE*>(pw)[18];
    g_wctor = reinterpret_cast<WriterCtor_t>(wc);
    g_goXfer = reinterpret_cast<GoXfer_t>(xf);
    g_placer = reinterpret_cast<FastThis_t>(pl);
    g_gridClear = reinterpret_cast<FastThis_t>(gc);
    g_free = reinterpret_cast<Free_t>(fr);
    g_commit = reinterpret_cast<Commit_t>(cm);
    g_pageSwitch = reinterpret_cast<PageSwitch_t>(sw);
    g_strCtor = reinterpret_cast<StrCtor_t>(ctor);
    g_strDtor = reinterpret_cast<StrDtor_t>(dtor);
    const ds2::d3dhub::Api* hub = ds2::d3dhub::Connect("DS2Fixes");
    if (!hub) {
        ds2::log().Write("SKIP StashPages: no usable d3d hub");
        return;
    }
    const DWORD save = std::memcmp(reinterpret_cast<void*>(saveAll), kSaveAllHead, sizeof(kSaveAllHead)) == 0 ? CallTarget(saveAll + 4) : 0;
    const BYTE* sp = reinterpret_cast<const BYTE*>(save);
    if (sp && sp[0] == 0xFF && sp[1] == 0x25) {
        // Broken World: jmp [slot]. Replace the jump with one to the hook; the original is called through the slot.
        BYTE expect[6];
        std::memcpy(expect, sp, 6);
        g_saveSlot = *reinterpret_cast<const DWORD*>(sp + 2);
        if (!ds2::JmpReplace(save, expect, sizeof(expect), reinterpret_cast<void*>(HookSaveCore),
                             "StashPages (save entry, through its slot: page 1 is shown when saving)")) return;
        g_saveCore = SaveCoreThroughSlot;
    } else if (sp) {
        g_saveCore = static_cast<SaveCore_t>(ds2::Detour(save, kSaveCoreHead, sizeof(kSaveCoreHead), reinterpret_cast<void*>(HookSaveCore),
                                                         "StashPages (save entry: page 1 is shown when saving)"));
    }
    if (!g_saveCore) {
        ds2::log().Write("SKIP StashPages: the save entry was not found (different exe build?)");
        return;
    }
    ds2::d3dhub::Callbacks cb;
    cb.name = "DS2Fixes stash pages";
    cb.priority = 60;
    cb.Frame = OnFrame;
    hub->Register(&cb);
    ds2::log().Write("StashPages: %d pages (stream version %02lX, page switch %08lX, strings %08lX / %08lX, save entry %08lX%s)", g_pages, static_cast<unsigned long>(g_streamVersion), sw, ctor, dtor, save,
                     g_saveSlot ? " through its slot" : "");
}
