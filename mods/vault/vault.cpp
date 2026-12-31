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

#include <algorithm>
#include <cctype>
#include <string>
#include <vector>

void SetJournalKeyTap(void (*tap)(const char* key));   // savestrings.cpp: told every journal key a load reads (the plugin cannot list the journal)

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
ThisBool_t g_itemActive;              // UIShell::GetItemActive: an item is attached to the cursor
ThisInt_t g_activeItemId;             // UIShell::GetActiveItemId: that item's goid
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
bool g_mpLoggedPack = false, g_mpLoggedRescue = false;   // the same for the pack pages and for the load-time rescue
alignas(8) BYTE g_ifaceName[16];      // gpbstring "party_stash", made on the first frame (the game's allocator is up by then)
bool g_ifaceNameMade = false;

int g_pages = 1;                  // [Fixes] StashPages
bool g_failed = false;            // an exception in the per-frame code: the feature stays off for the rest of the run

// True while the game is in a multiplayer session. Stage 3c: nothing of the vault code runs then.
bool Multiplayer() {
    const bool mp = g_isMulti && g_isMulti();
    if (!mp) g_mpLogged = g_mpLoggedPack = g_mpLoggedRescue = false;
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
    const IMAGE_SECTION_HEADER* sec = IMAGE_FIRST_SECTION(ds2::ExeHeaders());
    const BYTE* start = reinterpret_cast<const BYTE*>(GetModuleHandleA(nullptr)) + sec->VirtualAddress;
    const BYTE* first = nullptr;
    ds2::ForEachMatch(start, sec->Misc.VirtualSize, ds2::ParsePattern(pattern), [&](const BYTE* at) {
        first = at;
        return false;
    });
    return reinterpret_cast<DWORD>(first);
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
bool g_noticeArm = false;                        // a notice waits for the pager to be drawn: its 5 seconds start then, not when it was queued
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

// The goid of the item attached to the cursor (the player picked it up and has not dropped it yet), 0 when none. Measured: the held item is still
// a member of its owner's inventory (ListItems lists it, the grid still has its cell), the UI shell only keeps its window on the pointer.
DWORD HeldGoid() {
    void* shell = g_shell ? g_shell() : nullptr;
    if (!shell || !g_itemActive || !g_activeItemId || !g_itemActive(shell)) return 0;
    return static_cast<DWORD>(g_activeItemId(shell));
}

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
// The game's writer leaves out items whose template says can_save_in_inventory = false (quest items such as Drevin's Hammer, a companion's own revive
// spell): a saved game is not meant to hold them, the game makes a new one when it loads. A hero's page is not a saved game: without them a page
// change took such an item away until the next load (R54, up to v1.6.3-beta2). So the answer is yes for the items PackCapture lists in g_keepGui;
// the game's own saves ask while the list is empty and get the template's answer, and BarePages keeps them out of the saved pages.
std::vector<void*> g_keepGui;
ThisBool_t g_canSaveOrig;                        // GoGui::GetCanSaveInInventory; its only callers are in the inventory writer
bool __fastcall HookCanSave(void* gui, void*) {
    if (g_canSaveOrig(gui)) return true;
    for (void* k : g_keepGui) if (k == gui) return true;
    return false;
}

void InstallCanSave() {
    BYTE* f = reinterpret_cast<BYTE*>(Export<ThisBool_t>("?GetCanSaveInInventory@GoGui@@QBE_NXZ"));
    if (!f || f[0] != 0xF6 || f[1] != 0x05 || f[6] != 0x01) {      // test byte [the column's guard], 1
        ds2::log().Write("SKIP InventoryPages: items the game never saves stay out of the pages (GetCanSaveInInventory not recognised)");
        return;
    }
    BYTE head[7];
    std::memcpy(head, f, sizeof(head));
    g_canSaveOrig = reinterpret_cast<ThisBool_t>(ds2::Detour(reinterpret_cast<DWORD>(f), head, sizeof(head), reinterpret_cast<void*>(HookCanSave), "pages keep items the game never saves (GetCanSaveInInventory)"));
}

bool SerializeWith(GoXfer_t xfer, void* obj, std::vector<unsigned char>& out) {
    alignas(8) BYTE w[0x40] = {};
    g_wctor(w);
    *reinterpret_cast<DWORD*>(w + 0x14) = g_streamVersion;
    const bool ok = (xfer(obj, w) & 0xFF) != 0;
    BYTE* buf = *reinterpret_cast<BYTE**>(w);
    const DWORD pos = *reinterpret_cast<DWORD*>(w + 0xC);
    out.clear();
    if (ok && buf && pos && pos < (64u << 20)) out.assign(buf, buf + pos);
    if (buf) g_free(buf);
    return !out.empty();
}
bool Serialize(void* stash, std::vector<unsigned char>& out) { return SerializeWith(g_goXfer, stash, out); }

// The same stream read back into the live stash: the items are created one by one (so each one is a root of its own, not a child of the
// stash, and the 255 cap does not apply) and queued with their cells; the placer then puts them on the grid.
bool g_readFaulted = false;
DWORD g_excAddr = 0;
int LogExc(EXCEPTION_POINTERS* e);
int VaultFilter(EXCEPTION_POINTERS* e);

bool ReadStreamWith(GoXfer_t xfer, void* obj, const BYTE* data, DWORD n) {
    alignas(8) BYTE r[0x20] = {};
    *reinterpret_cast<const BYTE**>(r) = data;
    *reinterpret_cast<DWORD*>(r + 4) = n;
    __try {
        return (xfer(obj, r) & 0xFF) != 0;
    } __except (VaultFilter(GetExceptionInformation())) {
        g_readFaulted = true;
        return false;
    }
}
bool ReadStream(void* stash, const BYTE* data, DWORD n) { return ReadStreamWith(g_goXfer, stash, data, n); }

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

// The gridbox keeps its entries (one per item on the grid: cell rectangle ... goid at +0x18) in a vector at +0x3abe4 .. +0x3abe8, 0x2c bytes each
// (read from the clear function, Steam 0x77b690, which hands every entry's item window to the UI and frees the vector).
constexpr int kGridEntriesBegin = 0x3abe4, kGridEntriesEnd = 0x3abe8, kGridEntrySize = 0x2c, kGridEntryGoid = 0x18;

// Empty the grid of a page that is being switched away. The item the player holds on the cursor is not part of the page: the clear would hand its
// window back to the UI and the cursor would lose it, so its entry is taken out of the vector first (the item stays in its owner's inventory and on the
// cursor; the page switch leaves it alone and the player drops it on the page that is shown next).
void ResetGrid(char* inv) {
    void* grid = *reinterpret_cast<void**>(inv + kInvGrid);
    if (!grid) return;
    const DWORD held = HeldGoid();
    if (held) {
        BYTE*& b = *reinterpret_cast<BYTE**>(static_cast<char*>(grid) + kGridEntriesBegin);
        BYTE*& e = *reinterpret_cast<BYTE**>(static_cast<char*>(grid) + kGridEntriesEnd);
        for (BYTE* p = b; b && p + kGridEntrySize <= e; p += kGridEntrySize)
            if (*reinterpret_cast<DWORD*>(p + kGridEntryGoid) == held) {
                std::memmove(p, p + kGridEntrySize, static_cast<size_t>(e - p - kGridEntrySize));
                e -= kGridEntrySize;
                ds2::log().Detail("InventoryPages: the item on the cursor (goid %08lX) stays on the cursor through the page change", static_cast<unsigned long>(held));
                break;
            }
    }
    g_gridClear(grid);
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
void FitShownVaultPage(char* inv, void* stash, int target, const std::vector<unsigned char>& blob);   // below, after the pack layout code it uses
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
        if (ok) FitShownVaultPage(inv, stash, target, tblob);   // a page stored without cells (moved from the hero pages) gets them on the live grid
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

// ======================================================================================================================================
// Hero pack pages ([Fixes] InventoryPages = 1..20, 1 = off). docs/handoff/inventory-pages.md has the design and the evidence.
//
// The same idea as the vault's pages, for the carried items (the "pack": il_main items that are not worn) of a hero. The hero's GoInventory
// component writes and reads itself with the same xfer the party save uses (vtable slot 5 of the component, Steam 0x8083c6); the plugin calls
// it directly on the component, not on the whole Go, so a page switch never touches the hero's skills, life or equipment. The stream of a
// whole inventory holds worn items too, so the stream is cut apart: the item records are walked (the layout is the documented one,
// docs/formats/party.md "GoInventory character xfer"), those that are carried and not worn are kept as the page, the rest is dropped. The
// page keeps the engine's own item records (modifiers, reagents, names, spell-book contents, cells), as the vault's pages do. When a page
// is read back, the stream is the hero's LIVE header (grid origin, page fields, head, selected slot, skin tone, gold: so reading it changes
// none of them) followed by the page's records.
// ======================================================================================================================================
using GetEquip_t = int(__thiscall*)(void* inv, void* go);
using GetGo_t = void*(__thiscall*)(void* goid);
using GetName_t = void(__thiscall*)(void* common, void* gpbstringOut);
using GetTpl_t = const char*(__thiscall*)(void* go);
using GetMembers_t = int(__thiscall*)(void* player, void* gopColl);
GetEquip_t g_getEquipped;
GetGo_t g_getGo;
GetName_t g_getScreenName;
GetTpl_t g_getTpl;
ThisPtr_t g_getLocalPlayer;
ThisInt_t g_getColumns, g_getRows, g_getBoxW, g_getBoxH, g_getInvW, g_getInvH;
ThisPtr_t g_getGui;
GetMembers_t g_getPartyMembers;
ThisPtr_t g_getCommon, g_getActor, g_getSelChar;
ThisBool_t g_isHero;
Singleton_t g_upm;
int g_packPages = 1;                                // [Fixes] InventoryPages
DWORD g_pkStoredKey = 0;                            // the hero whose stored page count the pager has cached (0 = recount)

constexpr DWORD kEquipNone = 13;                    // eEquipSlot "none"
constexpr char kPackIface[] = "character_inventory";   // the single-hero inventory window (I)
alignas(8) BYTE g_packIfaceName[16];
bool g_packIfaceMade = false;

DWORD Crc32Of(const std::string& s) {
    DWORD c = 0xFFFFFFFFu;
    for (unsigned char b : s) {
        c ^= b;
        for (int k = 0; k < 8; ++k) c = (c >> 1) ^ (0xEDB88320u & (0u - (c & 1u)));
    }
    return ~c;
}

struct PackHero {
    DWORD key = 0;           // identity hash (HeroKey)
    DWORD goid = 0;          // this run's goid
    int cur = 0;             // the shown page, 0-based
    bool keep = false;       // the shown page could not be read back: its journal value stays
    bool adopted = false;    // PackOpened has looked at the journal for this hero in this run
    bool blocked = false;    // the journal and the pack disagree in a way that is not safe to resolve: no page switches for this hero
    bool warned = false;     // the over-the-limit warning was logged
};
std::vector<PackHero> g_pk;
PackHero& PkState(DWORD key) {
    for (PackHero& h : g_pk) if (h.key == key) return h;
    g_pk.emplace_back();
    g_pk.back().key = key;
    return g_pk.back();
}

// The identity of a hero across loads, reorders and disbanding: template name + screen name (see the design note: GoActor's saveId is 0
// in every sample and goids change at every load).
bool HeroKey(void* hero, DWORD& key) {
    if (!hero) return false;
    const char* tpl = g_getTpl(hero);
    std::string id = tpl ? tpl : "";
    if (void* com = g_getCommon(hero)) {
        alignas(8) BYTE s[16] = {};
        g_strCtor(s, "");
        g_getScreenName(com, s);
        const char* d = *reinterpret_cast<const char* const*>(s);
        if (d) id += std::string("|") + d;
        g_strDtor(s);
    }
    key = Crc32Of(id);
    return true;
}

// Who gets pack pages: the heroes and the hired companions (Drevin has a pack of his own: template "drevin", GoActor::GetIsHero false, measured), not
// the pets (templates "pet_*": the game pages a pet's pack itself).
bool PackOwner(void* go) {
    if (!go || !g_getActor) return false;
    void* actor = g_getActor(go);
    if (!actor) return false;
    if (g_isHero(actor)) return true;
    const char* tpl = g_getTpl(go);
    return tpl && *tpl && std::strncmp(tpl, "pet_", 4) != 0;
}

std::string PKey(DWORD key, int page) {                // page 0-based, journal key 1-based
    char k[48];
    std::snprintf(k, sizeof(k), "revival_pack_%08lx_p%d", static_cast<unsigned long>(key), page + 1);
    return k;
}
std::string PTok(DWORD key) {
    char k[48];
    std::snprintf(k, sizeof(k), "revival_pack_%08lx_cur", static_cast<unsigned long>(key));
    return k;
}

GoXfer_t CompXfer(void* inv) { return reinterpret_cast<GoXfer_t>((*reinterpret_cast<void***>(inv))[5]); }

std::vector<void*> AllPackItems(void* inv) {            // carried and not worn
    std::vector<void*> out;
    for (void* it : Items(inv))
        if (static_cast<DWORD>(g_getEquipped(inv, it)) == kEquipNone) out.push_back(it);
    return out;
}

// The carried item the player holds on the cursor, if it is one of this inventory's: a page switch leaves it alone (it is not written into the
// stored page, not deleted, and stays in the hero's inventory and on the cursor), so the player can drop it on the page that is shown next.
DWORD HeldCarried(void* inv) {
    const DWORD h = HeldGoid();
    if (!h) return 0;
    for (void* it : AllPackItems(inv))
        if (GoidOf(it) == h) return h;
    return 0;
}

std::vector<void*> PackItems(void* inv) {               // carried and not worn, without the item on the cursor
    std::vector<void*> out = AllPackItems(inv);
    const DWORD held = out.empty() ? 0 : HeldCarried(inv);
    if (held)
        for (size_t i = 0; i < out.size(); ++i)
            if (GoidOf(out[i]) == held) { out.erase(out.begin() + i); break; }
    return out;
}

void DeletePackItems(void* inv) {
    void* db = g_goDb();
    for (void* it : PackItems(inv)) {
        if (g_isBook(it)) {
            void* bi = g_getInventory(it);
            if (bi) for (void* c : Items(bi)) g_markDel(db, c);
        }
        g_markDel(db, it);
    }
    CommitDeletions();
}

// ---- walking the engine's inventory stream ----------------------------------------------------------------------------------------
struct Rd {
    const BYTE* p; size_t n; size_t i = 0; bool ok = true;
    Rd(const BYTE* d, size_t len) : p(d), n(len) {}
    BYTE u8() { if (i + 1 > n) { ok = false; return 0; } return p[i++]; }
    DWORD u32() { if (i + 4 > n) { ok = false; return 0; } DWORD v; std::memcpy(&v, p + i, 4); i += 4; return v; }
    void str() { const DWORD l = u32(); if (!ok || l > n - i) { ok = false; return; } i += l; }
};
struct InvHdr { bool grid = false; size_t sizeOff = 0; DWORD count = 0; };
struct PkItem { size_t b = 0, e = 0; DWORD loc = 0, slot = 0, kids = 0, goid = 0; bool zero = false; size_t cellOff = 0; int cellKind = 0; DWORD cl = 0, ct = 0; size_t tplB = 0, tplLen = 0; };   // cellKind 1 = has_item (left, top), 2 = page entry; cellOff = the has_item byte   // kids: this record + the records nested in it (what a load creates)

bool ParseHeader(Rd& r, bool skin, InvHdr& h, bool stash = false) {
    h.grid = r.u8() != 0;
    if (h.grid) { r.u32(); r.u32(); }
    if (!stash) {                                        // the stash's inventory does not write this block (vault-capacity.md section 2)
        r.u8(); r.u32(); r.u32(); r.str(); r.str();      // m_IsPackOnly, m_InventoryPages, m_currentInventoryPage, head, selected slot
        if (skin) r.str();                               // skin_tone_suffix (the hero's own inventory only)
    }
    r.u32();                                             // gold
    h.sizeOff = r.i;
    h.count = r.u32();
    return r.ok && h.count < 100000;
}

bool ParseItems(Rd& r, bool grid, DWORD count, int depth, std::vector<PkItem>* top, DWORD* kidsOut = nullptr) {
    if (depth > 3) return false;
    DWORD sum = 0;
    for (DWORD k = 0; k < count && r.ok; ++k) {
        PkItem it;
        it.b = r.i;
        if (!r.u8()) { it.zero = true; it.e = r.i; if (top) top->push_back(it); continue; }   // can_save_in_inventory = 0: nothing follows
        it.kids = 1;
        { const size_t t0 = r.i; r.str(); it.tplB = t0 + 4; it.tplLen = r.i - t0 - 4; }
        r.str(); it.goid = r.u32();                      // variation, goid
        it.loc = r.u32(); it.slot = r.u32();
        r.u32(); r.u32(); r.u32();                       // gold value, item level, potion amount
        if (r.u8()) {                                    // has_magic
            r.str(); r.str(); r.str(); r.str();
            const DWORD rc = r.u32();
            if (rc > 64) return false;
            for (DWORD q = 0; q < rc && r.ok; ++q) r.str();
        }
        r.str();                                         // custom name
        if (r.u8()) {                                    // save_spellbook: the book's own inventory, same layout
            InvHdr nh;
            DWORD nk = 0;
            if (!ParseHeader(r, false, nh) || !ParseItems(r, nh.grid, nh.count, depth + 1, nullptr, &nk)) return false;
            if (r.u8() != 0) return false;               // has_corpse
            it.kids += nk;
        }
        r.u32();                                         // selected_location
        if (grid) {
            it.cellOff = r.i;
            if (r.u8()) { it.cellKind = 1; it.cl = r.u32(); it.ct = r.u32(); }
            else if (r.u8()) { it.cellKind = 2; r.u32(); it.cl = r.u32(); it.ct = r.u32(); }
        }
        it.e = r.i;
        if (!r.ok) return false;
        sum += it.kids;
        if (top) top->push_back(it);
    }
    if (kidsOut) *kidsOut = sum;
    return r.ok;
}

// The whole stream must be understood to the last byte (has_corpse = 0 at its end), or nothing is paged.
bool ParsePackStream(const std::vector<unsigned char>& s, InvHdr& h, std::vector<PkItem>& items, bool stash = false) {
    for (int skin = stash ? 0 : 1; skin >= 0; --skin) {
        Rd r(s.data(), s.size());
        items.clear();
        if (ParseHeader(r, skin != 0, h, stash) && ParseItems(r, h.grid, h.count, 0, &items) && r.u8() == 0 && r.ok && r.i == s.size()) return true;
    }
    items.clear();
    return false;
}

// What a whole inventory stream holds: `total` = every record the load would create (carried + worn + stasis + spell-book contents; the engine's
// 255-children-per-root cap counts all of them), `packKids` = those that belong to the carried items (what a page switch removes).
struct PackInfo { DWORD total = 0, packKids = 0; bool unsaved = false; std::vector<unsigned char> bare; };   // unsaved: the page has items the game never saves; bare = the page without them

// The live header of the hero's inventory stream and the page made of its carried items: [grid flag u8][count u32][records].
bool PackCapture(void* inv, std::vector<unsigned char>& hdr, std::vector<unsigned char>& page, DWORD& kept, PackInfo* info = nullptr, bool stash = false) {
    std::vector<unsigned char> s;
    std::vector<DWORD> unsaved;                          // goids of the items the game would leave out
    if (g_canSaveOrig && !stash)
        for (void* it : PackItems(inv))
            if (void* gui = g_getGui(it))
                if (!g_canSaveOrig(gui)) { g_keepGui.push_back(gui); unsaved.push_back(GoidOf(it)); }
    const bool written = SerializeWith(CompXfer(inv), inv, s);
    g_keepGui.clear();
    if (!written) return false;
    InvHdr h;
    std::vector<PkItem> items;
    if (!ParsePackStream(s, h, items, stash)) {
        ds2::log().Write("FAIL %s: the %s's inventory stream (%u bytes) is not in the layout the pages understand; not %s", stash ? "StashPages" : "InventoryPages",
                         stash ? "stash" : "hero", static_cast<unsigned>(s.size()), stash ? "laying out the page" : "paging");
        return false;
    }
    hdr.assign(s.begin(), s.begin() + h.sizeOff);
    page.clear();
    page.push_back(h.grid ? 1 : 0);
    kept = 0;
    DWORD total = 0, packKids = 0;
    const DWORD held = HeldCarried(inv);                 // the item on the cursor is not part of the page (it counts as one of the hero's children)
    for (const PkItem& it : items) {
        total += it.kids;
        if (!it.zero && it.loc == 16 && it.slot == kEquipNone && !(held && it.goid == held)) { ++kept; packKids += it.kids; }
    }
    for (int b = 0; b < 4; ++b) page.push_back(static_cast<unsigned char>(kept >> (8 * b)));
    for (const PkItem& it : items)
        if (!it.zero && it.loc == 16 && it.slot == kEquipNone && !(held && it.goid == held)) page.insert(page.end(), s.begin() + it.b, s.begin() + it.e);
    if (info) {
        info->total = total;
        info->packKids = packKids;
        info->unsaved = !unsaved.empty();
        if (info->unsaved) {
            DWORD n = 0;
            info->bare.assign(page.begin(), page.begin() + 5);
            for (const PkItem& it : items) {
                if (it.zero || it.loc != 16 || it.slot != kEquipNone || (held && it.goid == held)) continue;
                if (std::find(unsaved.begin(), unsaved.end(), it.goid) != unsaved.end()) continue;
                ++n;
                info->bare.insert(info->bare.end(), s.begin() + it.b, s.begin() + it.e);
            }
            for (int b = 0; b < 4; ++b) info->bare[1 + b] = static_cast<unsigned char>(n >> (8 * b));
            if (!n) info->bare.clear();
        }
    }
    return true;
}

// Stored pages with items the game never saves: the journal has the whole page while the game runs, and the page without them while the game
// writes a save. The game makes a new one of these items at every load, so a saved one would be there twice.
DWORD g_mainThread = 0;                          // the thread of the render callback = the game's main thread
struct BarePage { std::string key, full, bare; bool swapped; };
std::vector<BarePage> g_bare;
void NoteBarePage(const std::string& key, const std::string& full, const PackInfo& info) {
    for (size_t i = 0; i < g_bare.size(); ++i)
        if (g_bare[i].key == key) { g_bare.erase(g_bare.begin() + i); break; }
    if (info.unsaved) g_bare.push_back({key, full, info.bare.empty() ? std::string() : vault::Encode(info.bare.data(), info.bare.size()), false});
}
void BarePages(bool saving) {
    if (GetCurrentThreadId() != g_mainThread) return;
    for (BarePage& b : g_bare) {
        if (saving) {
            b.swapped = JGet(b.key.c_str()) == b.full;
            if (b.swapped) JSet(b.key.c_str(), b.bare);
        } else if (b.swapped) {
            b.swapped = false;
            JSet(b.key.c_str(), b.full);
        }
    }
}

// The children a stored page ([grid flag][count][records]) will create when it is read.
bool PageKids(const std::vector<unsigned char>& page, DWORD& kids) {
    kids = 0;
    if (page.size() < 5) return false;
    Rd r(page.data() + 5, page.size() - 5);
    DWORD count;
    std::memcpy(&count, page.data() + 1, 4);
    std::vector<PkItem> items;
    if (count > 100000 || !ParseItems(r, page[0] != 0, count, 0, &items) || r.i != r.n) return false;
    for (const PkItem& it : items) kids += it.kids;
    return true;
}

constexpr DWORD kChildLimit = 250;                   // children (everything the hero's load creates) a hero may hold; the game's cap is 255
char g_pkNotice[48];
DWORD g_pkNoticeUntil = 0;
void PkNotice(const char* text) {
    std::snprintf(g_pkNotice, sizeof(g_pkNotice), "%s", text);
    g_pkNoticeUntil = GetTickCount() + 5000;
}

// Read a stored page ([grid flag][count][records]) into the hero's pack: the live header + the records, then the placer.
// The live grid's rectangle in layout pixels (the UIGridbox is a UIWindow).
bool GridRect(char* inv, int& l, int& t, int& r, int& b) {
    void* grid = *reinterpret_cast<void**>(inv + kInvGrid);
    if (!grid || !g_getPosX) return false;
    l = g_getPosX(grid); t = g_getPosY(grid);
    r = l + g_getWidth(grid); b = t + g_getHeight(grid);
    return r > l && b > t;
}

// A page made under a bigger grid (a mod's 24x27 pack) holds cells the live grid does not have; the game would clamp those items into the corner cell.
// Cells whose top-left lies outside the live grid are dropped from the records (has_item = 0, page_has_item = 0) so the placer puts the items on free cells.
std::vector<unsigned char> StripOutsideCells(const std::vector<unsigned char>& page, int gl, int gt, int gr, int gb, unsigned* stripped) {
    *stripped = 0;
    if (page.size() < 5 || !page[0]) return page;
    DWORD count;
    std::memcpy(&count, page.data() + 1, 4);
    Rd r(page.data() + 5, page.size() - 5);
    std::vector<PkItem> items;
    if (count > 100000 || !ParseItems(r, true, count, 0, &items) || r.i != r.n) return page;
    std::vector<unsigned char> out(page.begin(), page.begin() + 5);
    for (const PkItem& it : items) {
        const unsigned char* base = page.data() + 5;
        const int cl = static_cast<int>(it.cl), ct = static_cast<int>(it.ct);
        if (!it.zero && it.cellKind && (cl < gl || ct < gt || cl >= gr || ct >= gb)) {
            out.insert(out.end(), base + it.b, base + it.cellOff);
            out.push_back(0);
            out.push_back(0);
            ++*stripped;
        } else {
            out.insert(out.end(), base + it.b, base + it.e);
        }
    }
    return out;
}

bool PackReadOnce(char* inv, const std::vector<unsigned char>& hdr, const std::vector<unsigned char>& page) {
    std::vector<unsigned char> stream(hdr);
    stream.insert(stream.end(), page.begin() + 1, page.end());
    stream.push_back(0);                             // has_corpse
    g_readFaulted = false;
    bool ok = ReadStreamWith(CompXfer(inv), inv, stream.data(), static_cast<DWORD>(stream.size()));
    if (g_readFaulted) {
        ds2::log().Write("InventoryPages: the read faulted; deleting what it made and reading again");
        DeletePackItems(inv);
        g_readFaulted = false;
        ok = ReadStreamWith(CompXfer(inv), inv, stream.data(), static_cast<DWORD>(stream.size()));
    }
    ok = ok && !g_readFaulted;
    g_step = 13;
    if (g_placer) g_placer(inv);
    g_step = 14;
    return ok;
}

// A page holds only what fits the LIVE grid. The game draws an item only when it has a cell, and a cell-less, off-grid or overlapping one stays owned but
// invisible (or stacked into the corner), so nothing can be done with it. FitPack checks the carried items of the shown page against the live grid and
// fixes what does not fit: records whose cell is outside the grid, misaligned or overlapping get the first free spot of the item's inventory size, and
// what has no room is taken out of the pack as pages for the journal (each page sized to fit an empty grid). The page is captured again (the writer asks
// the live grid), the items are matched to the records in order (templates must agree), and the page is read back with the new cells.
struct FitResult {
    std::vector<std::vector<unsigned char>> spill;      // pages [grid flag][count][records] for what did not fit
    std::vector<unsigned char> hdr, orig;                // the live header and the page as it was (to undo)
    unsigned moved = 0, spilled = 0;
    bool changed = false;
};

bool PackReadOnce(char* inv, const std::vector<unsigned char>& hdr, const std::vector<unsigned char>& page);

void FitUndo(char* inv, const FitResult& fr) {
    ResetGrid(inv);
    DeletePackItems(inv);
    PackReadOnce(inv, fr.hdr, fr.orig);
}

bool FitPack(char* inv, FitResult& fr, bool stash = false) {   // stash: the same layout for the Storage Vault's grid (a page made without cells)
    fr = FitResult();
    if (!g_getColumns || !g_getRows || !g_getBoxW || !g_getBoxH || !g_getGui || !g_getInvW || !g_getInvH) return false;
    std::vector<unsigned char> h2, cap;
    DWORD kept = 0;
    if (!PackCapture(inv, h2, cap, kept, nullptr, stash) || cap.size() < 5 || !cap[0]) return false;
    Rd r(cap.data() + 5, cap.size() - 5);
    DWORD count;
    std::memcpy(&count, cap.data() + 1, 4);
    std::vector<PkItem> recs;
    if (count > 100000 || !ParseItems(r, true, count, 0, &recs) || r.i != r.n) return false;
    const std::vector<void*> its = PackItems(inv);
    if (its.size() != recs.size()) {
        ds2::log().Write("WARN InventoryPages: cannot check the page against the grid (%u items, %u records)", static_cast<unsigned>(its.size()), static_cast<unsigned>(recs.size()));
        return false;
    }
    int gl, gt, gr, gb;
    if (!GridRect(inv, gl, gt, gr, gb)) return false;
    void* grid = *reinterpret_cast<void**>(inv + kInvGrid);
    const int cols = g_getColumns(grid), rows = g_getRows(grid), bw = g_getBoxW(grid), bh = g_getBoxH(grid);
    if (cols <= 0 || rows <= 0 || cols > 200 || rows > 200 || bw <= 0 || bh <= 0) return false;
    const unsigned char* base = cap.data() + 5;
    std::vector<int> sw(recs.size()), sh(recs.size());
    for (size_t i = 0; i < recs.size(); ++i) {
        const char* tpl = g_getTpl(its[i]);
        const PkItem& pr = recs[i];
        if (!tpl || std::strlen(tpl) != pr.tplLen || std::memcmp(tpl, base + pr.tplB, pr.tplLen) != 0) {
            ds2::log().Write("WARN InventoryPages: cannot check the page against the grid (record %u is %.*s, the item is %s)", static_cast<unsigned>(i), static_cast<int>(pr.tplLen), base + pr.tplB, tpl ? tpl : "?");
            return false;
        }
        void* gui = g_getGui(its[i]);
        sw[i] = gui ? g_getInvW(gui) : 1;
        sh[i] = gui ? g_getInvH(gui) : 1;
        if (sw[i] < 1) sw[i] = 1;
        if (sh[i] < 1) sh[i] = 1;
    }
    auto fits = [&](const std::vector<char>& occ, int c, int rr, int w, int h) {
        if (c < 0 || rr < 0 || c + w > cols || rr + h > rows) return false;
        for (int y = rr; y < rr + h; ++y) for (int x = c; x < c + w; ++x) if (occ[static_cast<size_t>(y) * cols + x]) return false;
        return true;
    };
    auto mark = [&](std::vector<char>& occ, int c, int rr, int w, int h) {
        for (int y = rr; y < rr + h; ++y) for (int x = c; x < c + w; ++x) occ[static_cast<size_t>(y) * cols + x] = 1;
    };
    auto firstFit = [&](const std::vector<char>& occ, int w, int h, int& fc, int& fr2) {
        for (int y = 0; y + h <= rows; ++y) for (int x = 0; x + w <= cols; ++x) if (fits(occ, x, y, w, h)) { fc = x; fr2 = y; return true; }
        return false;
    };
    std::vector<char> occ(static_cast<size_t>(cols) * rows, 0);
    std::vector<int> cellC(recs.size(), -1), cellR(recs.size(), -1);   // -1 = needs a cell
    for (size_t i = 0; i < recs.size(); ++i) {                           // first the cells that are valid
        const PkItem& pr = recs[i];
        if (pr.cellKind != 1) continue;
        const int dl = static_cast<int>(pr.cl) - gl, dt = static_cast<int>(pr.ct) - gt;
        if (dl < 0 || dt < 0 || dl % bw || dt % bh) continue;
        const int c = dl / bw, rr = dt / bh;
        if (!fits(occ, c, rr, sw[i], sh[i])) continue;
        mark(occ, c, rr, sw[i], sh[i]);
        cellC[i] = c; cellR[i] = rr;
    }
    std::vector<size_t> spillIdx;
    for (size_t i = 0; i < recs.size(); ++i) {
        if (cellC[i] >= 0) continue;
        int fc, frr;
        if (firstFit(occ, sw[i], sh[i], fc, frr)) { mark(occ, fc, frr, sw[i], sh[i]); cellC[i] = fc; cellR[i] = frr; ++fr.moved; }
        else spillIdx.push_back(i);
    }
    if (!fr.moved && spillIdx.empty()) return true;                      // everything is where the grid has room for it
    auto rec = [&](std::vector<unsigned char>& out, size_t i, int c, int rr) {
        const PkItem& pr = recs[i];
        if (pr.cellKind == 1 && static_cast<int>(pr.cl) == gl + c * bw && static_cast<int>(pr.ct) == gt + rr * bh) { out.insert(out.end(), base + pr.b, base + pr.e); return; }
        out.insert(out.end(), base + pr.b, base + pr.cellOff);
        out.push_back(1);
        const DWORD left = static_cast<DWORD>(gl + c * bw), top = static_cast<DWORD>(gt + rr * bh);
        for (int b = 0; b < 4; ++b) out.push_back(static_cast<unsigned char>(left >> (8 * b)));
        for (int b = 0; b < 4; ++b) out.push_back(static_cast<unsigned char>(top >> (8 * b)));
    };
    std::vector<unsigned char> body, out(cap.begin(), cap.begin() + 1);
    DWORD keptN = 0;
    for (size_t i = 0; i < recs.size(); ++i)
        if (cellC[i] >= 0) { rec(body, i, cellC[i], cellR[i]); ++keptN; }
    for (int b = 0; b < 4; ++b) out.push_back(static_cast<unsigned char>(keptN >> (8 * b)));
    out.insert(out.end(), body.begin(), body.end());
    // what has no room: pages that each fit an empty grid
    std::vector<char> pocc;
    std::vector<unsigned char> pbody;
    DWORD pn = 0;
    auto closePage = [&]() {
        if (!pn) return;
        std::vector<unsigned char> raw(1, cap[0]);
        for (int b = 0; b < 4; ++b) raw.push_back(static_cast<unsigned char>(pn >> (8 * b)));
        raw.insert(raw.end(), pbody.begin(), pbody.end());
        fr.spill.push_back(raw);
        pbody.clear(); pn = 0;
    };
    for (size_t i : spillIdx) {
        if (pocc.empty()) pocc.assign(static_cast<size_t>(cols) * rows, 0);
        int fc, frr;
        if (!firstFit(pocc, sw[i], sh[i], fc, frr)) {
            closePage();
            pocc.assign(static_cast<size_t>(cols) * rows, 0);
            if (!firstFit(pocc, sw[i], sh[i], fc, frr)) { fc = 0; frr = 0; }   // bigger than the whole grid: alone on a page, the game will clamp it
        }
        if (fc + sw[i] <= cols && frr + sh[i] <= rows) mark(pocc, fc, frr, sw[i], sh[i]);
        rec(pbody, i, fc, frr);
        ++pn;
        ++fr.spilled;
    }
    closePage();
    fr.hdr = h2;
    fr.orig = cap;
    ResetGrid(inv);
    DeletePackItems(inv);
    if (!PackReadOnce(inv, h2, out)) {
        FitUndo(inv, fr);
        fr = FitResult();
        return false;
    }
    fr.changed = true;
    return true;
}

// The first free journal pages for `pages` (never `avoid`, the page that is shown after the change). False when there are not enough.
bool StoreSpill(DWORD key, const std::vector<std::vector<unsigned char>>& pages, int avoid, int* firstPage) {
    std::vector<int> freeIdx;
    for (int q = 0; q < kMaxPages; ++q)
        if (q != avoid && JGet(PKey(key, q).c_str()).empty()) freeIdx.push_back(q);
    if (freeIdx.size() < pages.size()) return false;
    for (size_t i = 0; i < pages.size(); ++i) {
        const std::string text = vault::Encode(pages[i].data(), pages[i].size());
        JSet(PKey(key, freeIdx[i]).c_str(), text);
        if (JGet(PKey(key, freeIdx[i]).c_str()) != text) {
            for (size_t k = 0; k <= i; ++k) JSet(PKey(key, freeIdx[k]).c_str(), "");
            return false;
        }
    }
    if (firstPage && !freeIdx.empty()) *firstPage = freeIdx[0];
    g_pkStoredKey = 0;
    return true;
}

// Read a stored page into the pack: cells outside the live grid are dropped, then FitPack lays the page out; what does not fit comes back in `fr.spill`.
bool PackReadPage(char* inv, const std::vector<unsigned char>& hdr, const std::vector<unsigned char>& pageIn, FitResult& fr) {
    std::vector<unsigned char> page = pageIn;
    int gl = 0, gt = 0, gr = 0, gb = 0;
    unsigned stripped = 0;
    if (GridRect(inv, gl, gt, gr, gb)) page = StripOutsideCells(pageIn, gl, gt, gr, gb, &stripped);
    bool ok = PackReadOnce(inv, hdr, page);
    fr = FitResult();
    if (ok && !FitPack(inv, fr)) ds2::log().Detail("InventoryPages: the page could not be checked against the grid");
    if (stripped || fr.moved || fr.spilled)
        ds2::log().Detail("InventoryPages: %u items had cells outside the live grid (%d,%d)-(%d,%d); %u items were given another cell, %u did not fit (%u pages)", stripped, gl, gt, gr, gb, fr.moved, fr.spilled, static_cast<unsigned>(fr.spill.size()));
    return ok;
}

bool PackSwitch(void* uim, void* hero, int target) {
    if (g_busy || target < 0 || target >= kMaxPages) return false;
    DWORD key;
    if (!HeroKey(hero, key)) return false;
    char* inv = static_cast<char*>(g_getInventory(hero));
    if (!inv || !*reinterpret_cast<void**>(inv + kInvGrid)) return false;
    g_busy = true;
    struct Done { ~Done() { g_busy = false; } } done;
    PackHero& st = PkState(key);
    st.goid = GoidOf(hero);
    if (st.blocked) {
        PkNotice("Pages locked");
        ds2::log().Write("InventoryPages: hero %08lx is locked (its journal and pack disagree); not switching", static_cast<unsigned long>(key));
        return false;
    }
    if (st.cur != 0) {                                   // the journal's token must say so (another party's load resets it)
        char want[16];
        std::snprintf(want, sizeof(want), "%d", st.cur + 1);
        if (JGet(PTok(key).c_str()) != want) {
            ds2::log().Write("InventoryPages: the journal does not know page %d of hero %08lx (a different game was loaded); the pack is page 1", st.cur + 1, static_cast<unsigned long>(key));
            st.cur = 0;
            st.keep = false;
        }
    }
    if (target == st.cur) return false;
    const std::string tv = JGet(PKey(key, target).c_str());
    std::vector<unsigned char> tblob;
    if (!tv.empty() && !vault::Decode(tv.c_str(), tblob)) {
        ds2::log().Write("FAIL InventoryPages: page %d of hero %08lx is stored but damaged; staying on page %d", target + 1, static_cast<unsigned long>(key), st.cur + 1);
        PkNotice("Page store damaged");
        return false;
    }
    std::vector<unsigned char> hdr, page;
    DWORD kept = 0;
    PackInfo info;
    if (!PackCapture(inv, hdr, page, kept, &info)) return false;
    if (!tblob.empty()) {
        DWORD tk = 0;
        if (tblob.size() < 5 || tblob[0] != page[0] || !PageKids(tblob, tk)) {
            ds2::log().Write("FAIL InventoryPages: stored page %d does not fit this hero's grid or is not readable; staying", target + 1);
            PkNotice("Page store damaged");
            return false;
        }
        if (info.total - info.packKids + tk > kChildLimit) {      // the game creates at most 255 children for a hero when it loads
            ds2::log().Write("WARN InventoryPages: page %d (%u items with book contents) would give the hero %u children (limit %u); not switching",
                             target + 1, tk, info.total - info.packKids + tk, kChildLimit);
            PkNotice("Page won't fit");
            return false;
        }
    }
    if (!st.keep) {
        std::string text;
        if (kept) {
            std::vector<unsigned char> check;
            text = vault::Encode(page.data(), page.size());
            if (!vault::Decode(text.c_str(), check) || check != page) {
                ds2::log().Write("FAIL InventoryPages: page %d did not survive its own encoding; staying", st.cur + 1);
                return false;
            }
        }
        JSet(PKey(key, st.cur).c_str(), text);
        if (JGet(PKey(key, st.cur).c_str()) != text) {
            ds2::log().Write("FAIL InventoryPages: the journal did not take page %d; staying", st.cur + 1);
            return false;
        }
        NoteBarePage(PKey(key, st.cur), text, info);
        ds2::log().Detail("InventoryPages: hero %08lx page %d stored: %u items, %u characters", static_cast<unsigned long>(key), st.cur + 1, kept, static_cast<unsigned>(text.size()));
    } else {
        ds2::log().Write("InventoryPages: page %d keeps its stored value (it could not be read back earlier)", st.cur + 1);
    }
    g_step = 11;
    ResetGrid(inv);
    DeletePackItems(inv);
    g_step = 12;
    st.keep = false;
    if (!tblob.empty()) {
        FitResult fr;
        const bool ok = PackReadPage(inv, hdr, tblob, fr);
        if (ok && !fr.spill.empty()) {
            int first = -1;
            if (!StoreSpill(key, fr.spill, target, &first)) {
                // No free journal page for what does not fit: the switch is refused and the page we came from is put back.
                ds2::log().Write("WARN InventoryPages: page %d has %u items that do not fit the grid and every journal page is taken; not switching", target + 1, fr.spilled);
                if (!st.keep) {
                    ResetGrid(inv);
                    DeletePackItems(inv);
                    FitResult back;
                    PackReadPage(inv, hdr, page, back);
                    if (!back.spill.empty()) FitUndo(inv, back);              // never drop anything: the old page as it was
                    JSet(PKey(key, st.cur).c_str(), "");
                } else {
                    FitUndo(inv, fr);
                }
                PkNotice("No free page for overflow");
                Highlights(uim, inv);
                g_pkStoredKey = 0;
                return false;
            }
            ds2::log().Write("InventoryPages: hero %08lx page %d: %u items did not fit the grid and were moved to journal page%s starting at page %d", static_cast<unsigned long>(key), target + 1, fr.spilled,
                             fr.spill.size() == 1 ? "" : "s", first + 1);
            PkNotice("Overflow moved to a page");
        }
        if (!ok) {
            ds2::log().Write("FAIL InventoryPages: page %d did not load back; its stored value stays", target + 1);
            st.keep = true;
        } else {
            JSet(PKey(key, target).c_str(), "");
        }
        ds2::log().Detail("InventoryPages: hero %08lx page %d loaded: %u carried items (reader said %d)", static_cast<unsigned long>(key), target + 1, static_cast<unsigned>(PackItems(inv).size()), ok ? 1 : 0);
    }
    st.cur = target;
    char tok[16];
    std::snprintf(tok, sizeof(tok), "%d", target + 1);
    JSet(PTok(key).c_str(), target ? std::string(tok) : std::string());
    Highlights(uim, inv);
    g_pkStoredKey = 0;
    return true;
}

// The first time a hero is looked at in a run: what the journal says about the pack in front of us.
//  - token "N" (N >= 2) and no stored page N: the game was saved with page N shown (hook bypassed, another thread, ...): the pack IS page N, and the journal's
//    page 1 is the real page 1, which must not be overwritten.
//  - a stored page 1 while the pack is page 1 (no token): an earlier run ended in the middle of a switch; the stored page is read back in (when it fits).
bool PackOpenedCore(void* uim, void* hero) {
    DWORD key;
    if (!HeroKey(hero, key)) return false;
    char* inv = static_cast<char*>(g_getInventory(hero));
    if (!inv || !*reinterpret_cast<void**>(inv + kInvGrid)) return false;
    PackHero& st = PkState(key);
    st.goid = GoidOf(hero);
    if (st.adopted) return false;
    st.adopted = true;
    const int t = std::atoi(JGet(PTok(key).c_str()).c_str());
    if (t >= 2 && t <= kMaxPages) {
        if (JGet(PKey(key, t - 1).c_str()).empty()) {
            st.cur = t - 1;
            ds2::log().Write("InventoryPages: hero %08lx was saved with page %d shown; the pack holds page %d", static_cast<unsigned long>(key), t, t);
        } else {
            st.blocked = true;
            ds2::log().Write("WARN InventoryPages: hero %08lx: the journal says page %d is shown but also holds a stored page %d; pages locked for this hero", static_cast<unsigned long>(key), t, t);
        }
        return true;
    }
    const std::string p1 = JGet(PKey(key, 0).c_str());
    if (p1.empty()) return true;
    std::vector<unsigned char> blob, hdr, page;
    DWORD kept = 0, pk = 0;
    PackInfo info;
    if (!vault::Decode(p1.c_str(), blob) || !PackCapture(inv, hdr, page, kept, &info) || blob.size() < 5 || blob[0] != page[0] || !PageKids(blob, pk)) {
        st.blocked = true;
        ds2::log().Write("WARN InventoryPages: hero %08lx has a stored page 1 that cannot be read back; pages locked for this hero (the stored value is kept)", static_cast<unsigned long>(key));
        return true;
    }
    if (info.total + pk > kChildLimit) {
        st.blocked = true;
        PkNotice("Page 1 stored, no room");
        ds2::log().Write("WARN InventoryPages: hero %08lx has a stored page 1 (an interrupted switch) but reading it would give %u children (limit %u); pages locked, the value is kept",
                         static_cast<unsigned long>(key), info.total + pk, kChildLimit);
        return true;
    }
    FitResult fr;
    bool ok = PackReadPage(inv, hdr, blob, fr);
    if (ok && !fr.spill.empty()) {
        int first = -1;
        if (!StoreSpill(key, fr.spill, 0, &first)) {
            FitUndo(inv, fr);
            PkNotice("No free page for overflow");
            ds2::log().Write("WARN InventoryPages: hero %08lx: the stored page 1 has items that do not fit the grid and every journal page is taken", static_cast<unsigned long>(key));
        }
    }
    if (ok) {
        JSet(PKey(key, 0).c_str(), "");
        JSet(PTok(key).c_str(), "");
        Highlights(uim, inv);
    } else {
        st.blocked = true;
    }
    ds2::log().Write("InventoryPages: hero %08lx: recovered stored page 1 (an earlier run ended during a page switch): %u items were carried, now %u (reader said %d)",
                     static_cast<unsigned long>(key), kept, static_cast<unsigned>(PackItems(inv).size()), ok ? 1 : 0);
    return true;
}

void* HeroOfGoid(DWORD goid) { return goid ? g_getGo(reinterpret_cast<void*>(goid)) : nullptr; }

// The first sight of a hero: the journal's word (PackOpenedCore), then the pack the game loaded is laid out on the live grid: items it left without a cell, on
// cells outside the grid or on top of each other get a free spot, and what does not fit goes to journal pages (never owned-but-not-drawn).
void PackOpened(void* uim, void* hero) {
    if (!PackOpenedCore(uim, hero)) return;
    DWORD key;
    if (!HeroKey(hero, key)) return;
    PackHero& st = PkState(key);
    char* inv = static_cast<char*>(g_getInventory(hero));
    if (st.blocked || !inv || !*reinterpret_cast<void**>(inv + kInvGrid)) return;
    FitResult fr;
    if (!FitPack(inv, fr) || !fr.changed) return;
    if (!fr.spill.empty()) {
        int first = -1;
        if (!StoreSpill(key, fr.spill, st.cur, &first)) {
            FitUndo(inv, fr);
            PkNotice("No free page for overflow");
            ds2::log().Write("WARN InventoryPages: hero %08lx: %u carried items do not fit the grid and every journal page is taken; they stay where the game put them", static_cast<unsigned long>(key), fr.spilled);
            return;
        }
        ds2::log().Write("InventoryPages: hero %08lx: %u carried items did not fit the grid (%u were given another cell); they are on journal page%s starting at page %d",
                         static_cast<unsigned long>(key), fr.spilled, fr.moved, fr.spill.size() == 1 ? "" : "s", first + 1);
        PkNotice("Overflow moved to a page");
    } else {
        ds2::log().Write("InventoryPages: hero %08lx: %u carried items were given another cell on the grid", static_cast<unsigned long>(key), fr.moved);
    }
    Highlights(uim, inv);
}

// Every hero that is on a page other than the first goes back to it (window closed, before a save); returns the (goid, page) list to restore.
struct PkBack { DWORD goid; int page; };
struct PkSaved { PkBack e[16]; int n = 0; };            // plain data: HookSaveCore has __try blocks and may not hold objects with destructors
void PackAllToFirst(PkSaved* back) {
    void* uim = g_uim();
    if (!uim) return;
    for (size_t i = 0; i < g_pk.size(); ++i) {
        const DWORD key = g_pk[i].key;
        if (g_pk[i].cur == 0 && !g_pk[i].keep) continue;
        void* hero = HeroOfGoid(g_pk[i].goid);
        DWORD k2;
        if (!hero || !HeroKey(hero, k2) || k2 != key) continue;
        const int from = g_pk[i].cur;
        ds2::log().Detail("InventoryPages: hero %08lx page %d -> 1", static_cast<unsigned long>(key), from + 1);
        if (PackSwitch(uim, hero, 0) && PkState(key).cur == 0 && back && back->n < 16) back->e[back->n++] = {PkState(key).goid, from};
    }
}
// Before a save: every hero this run has looked at must be able to load again. The game creates at most 255 children for a hero; the excess is lost
// or crashes the load (docs/handoff/vault-capacity.md stage 2a), and the plugin cannot drop items silently: it warns and tells the player.
void PackCheckOne(void* go, DWORD key) {
    char* inv = static_cast<char*>(g_getInventory(go));
    if (!inv) return;
    std::vector<unsigned char> hdr, page;
    DWORD kept;
    PackInfo info;
    if (!PackCapture(inv, hdr, page, kept, &info)) return;
    if (info.total > 255) {
        ds2::log().Write("WARN InventoryPages: %s %08lx is being saved with %u children (items, worn items and spell-book contents); the game loads at most 255 and the rest of the hero file will be misread. Move items to another page",
                         g_getTpl(go), static_cast<unsigned long>(key), info.total);
        PkNotice("Too many items to save");
    }
}
// Every member of the local player's party, and every hero seen earlier in the run that is not in it any more (a dismissed hero is saved too).
void PackCheckSave() {
    std::vector<void*> done;
    void* server = g_server();
    void* player = server && g_getLocalPlayer ? g_getLocalPlayer(server) : nullptr;
    if (player && g_getPartyMembers) {
        alignas(8) BYTE coll[64] = {};
        if (g_getPartyMembers(player, coll)) {
            void** first = *reinterpret_cast<void***>(coll);
            void** last = *reinterpret_cast<void***>(coll + 4);
            for (void** q = first; first && last >= first && last - first < 64 && q < last; ++q) {
                DWORD key = 0;
                HeroKey(*q, key);
                done.push_back(*q);
                PackCheckOne(*q, key);
            }
        }
    }
    for (size_t i = 0; i < g_pk.size(); ++i) {
        void* hero = HeroOfGoid(g_pk[i].goid);
        DWORD k2;
        if (!hero || !HeroKey(hero, k2) || k2 != g_pk[i].key) continue;
        bool seen = false;
        for (void* d : done) seen = seen || d == hero;
        if (!seen) PackCheckOne(hero, g_pk[i].key);
    }
}
void PackRestore(const PkSaved& back) {
    void* uim = g_uim();
    if (!uim) return;
    for (int i = 0; i < back.n; ++i)
        if (void* hero = HeroOfGoid(back.e[i].goid)) PackSwitch(uim, hero, back.e[i].page);
}

bool g_pkReqClosed = false, g_pkReqOpen = false, g_pkReqCount = false;
int g_pkReqTarget = -1;
DWORD g_pkReqGoid = 0;
bool g_pkWasOpen = false;
bool g_pkFailed = false;                            // an exception in the pack code: the pack pages stay off for the rest of the run (the vault is not affected)

void PackRequests() {
    const bool closed = g_pkReqClosed, open = g_pkReqOpen, count = g_pkReqCount;
    const int target = g_pkReqTarget;
    const DWORD goid = g_pkReqGoid;
    g_pkReqClosed = g_pkReqOpen = g_pkReqCount = false;
    g_pkReqTarget = -1;
    void* uim = g_uim();
    void* hero = HeroOfGoid(goid);
    if (open && uim && hero) PackOpened(uim, hero);
    if (closed) PackAllToFirst(nullptr);
    if (target >= 0 && g_pkWasOpen && uim && hero) {
        DWORD key;
        const int from = HeroKey(hero, key) ? PkState(key).cur : 0;
        PackSwitch(uim, hero, target);
        ds2::log().Detail("InventoryPages: page %d -> %d (arrow)", from + 1, HeroKey(hero, key) ? PkState(key).cur + 1 : 0);
    }
    if (count && hero) {                              // the watch: a hero over the limit is told so while the window is open
        char* inv = static_cast<char*>(g_getInventory(hero));
        DWORD key;
        std::vector<unsigned char> hdr, page;
        DWORD kept;
        PackInfo info;
        if (inv && HeroKey(hero, key) && PackCapture(inv, hdr, page, kept, &info) && info.total > kChildLimit) {
            PkNotice("Over 250 items");
            PackHero& st = PkState(key);
            if (!st.warned) {
                st.warned = true;
                ds2::log().Write("WARN InventoryPages: hero %08lx holds %u children (items, worn items, spell-book contents); the game loads at most 255 and the rest of the hero file is misread",
                                 static_cast<unsigned long>(key), info.total);
            }
        }
    }
}
void RunPackRequests() {
    __try {
        PackRequests();
    } __except (VaultFilter(GetExceptionInformation())) {
        g_pkFailed = true;
        ds2::log().Write("FAIL InventoryPages: exception %08lX at %08lX in the pack pages (step %d), turned off for this run", GetExceptionCode(), g_excAddr, g_step);
    }
}

// ======================================================================================================================================
// Load-time rescue ([Fixes] RescueOversizedHeroes, default on). docs/handoff/inventory-pages.md section 7.
//
// The game creates at most 255 children (items, worn items, spell-book contents) for one root while it loads it, and a hero is its own root
// (vault-capacity.md stage 2a). The hero's inventory xfer abandons the record list at the first item it cannot create and the hero file
// is then misread (a player's 284-item pack under an inventory mod crashed the game while it loaded the last played party at start-up).
// The hook sits on the GoInventory xfer entry (the vtable slot every component is read through; Steam 0x8083c6, Broken World 0x8343ea) and
// acts only when the xfer READS a hero's inventory (not a spell book's, not the stash's) whose record list holds more than 255 children:
// the surplus carried records (pack items, not worn, not stasis) are cut out of a copy of the stream, the original xfer reads the copy, and
// the cut records are kept as journal pages of that hero (pages 2.., the same text form as the pager's pages). The real stream's position
// is moved past the original record so the loader continues where it should. Page 1 keeps at most 250 minus what is worn.
// The journal is not necessarily live while the party is loaded (the start-up load), so the pages wait in plugin memory with the goid of the
// hero that was being created, and are written to the journal on the game's thread once that hero exists in the world and the journal is the
// party's. An entry whose hero is gone (a start-up load that was only for the hero list) is dropped; a newer entry for the same hero
// replaces an older one (the same file was loaded twice).
// ======================================================================================================================================
bool g_rescue = true;                                // [Fixes] RescueOversizedHeroes
bool g_resFailed = false;
using InvXfer_t = int(__fastcall*)(void* self, void* edx, void* stream);
InvXfer_t g_invXferOrig = nullptr;
CRITICAL_SECTION g_resCs;

struct Rescued {
    DWORD goid = 0;                                   // the hero that was being created
    DWORD born = 0;                                   // GetTickCount at the diversion
    std::vector<std::vector<unsigned char>> pages;    // each [grid flag][count][records]
    unsigned items = 0, kids = 0;
};
std::vector<Rescued> g_res;
volatile LONG g_resPending = 0;

constexpr DWORD kHeroCap = 255;                      // the game's limit
struct RescuePlan { unsigned char* buf = nullptr; DWORD len = 0, consumed = 0; };

// Everything the plan needs from the stream, nothing is changed in it. Runs inside the game's load.
bool PlanCore(void* self, BYTE* s, RescuePlan* plan) {
    void* go = *reinterpret_cast<void**>(static_cast<BYTE*>(self) + 4);
    if (!go || !g_getActor || !g_isHero) return false;
    void* actor = g_getActor(go);
    const bool hero = actor && PackOwner(go);
    const BYTE* data = *reinterpret_cast<BYTE**>(s);
    const DWORD size = *reinterpret_cast<DWORD*>(s + 4), pos = *reinterpret_cast<DWORD*>(s + 0xC);
    ds2::log().Detail("RescueOversizedHeroes: inventory read (%s) stream data %p size %u position %u", hero ? "hero" : "not a hero", static_cast<const void*>(data), size, pos);
    if (!hero) return false;
    if (Multiplayer()) {
        if (!g_mpLoggedRescue) { g_mpLoggedRescue = true; ds2::log().Write("RescueOversizedHeroes: multiplayer session, not active (the game's own loader)"); }
        return false;
    }
    if (!data || size == 0 || pos >= size || size > (64u << 20)) {
        ds2::log().Detail("RescueOversizedHeroes: the stream's size / position are not usable; the game's own reader runs");
        return false;
    }
    Rd r(data + pos, size - pos);
    InvHdr h;
    std::vector<PkItem> items;
    bool ok = false;
    for (int skin = 1; skin >= 0 && !ok; --skin) {         // the hero's own inventory carries a skin-tone string; fall back to the other layout if it does not parse
        r = Rd(data + pos, size - pos);
        items.clear();
        ok = ParseHeader(r, skin != 0, h) && ParseItems(r, h.grid, h.count, 0, &items) && r.u8() == 0 && r.ok;
    }
    if (!ok) {
        ds2::log().Detail("RescueOversizedHeroes: the hero's record list did not parse; the game's own reader runs");
        return false;
    }
    DWORD total = 0, packKids = 0;
    for (const PkItem& it : items) {
        total += it.kids;
        if (!it.zero && it.loc == 16 && it.slot == kEquipNone) packKids += it.kids;
    }
    ds2::log().Detail("RescueOversizedHeroes: the hero's record list holds %u children", total);
    if (total <= kHeroCap) return false;
    const DWORD base = total - packKids;                   // worn, stasis, equipped-book spells ...
    if (base >= kChildLimit) {
        ds2::log().Write("WARN RescueOversizedHeroes: a hero has %u children, %u of them worn or otherwise not carried; nothing can be diverted", total, base);
        return false;
    }
    const DWORD cap = kChildLimit - base;                  // children of carried items page 1 and every diverted page may hold
    std::vector<char> divert(items.size(), 0);
    DWORD used = 0, divItems = 0, divKids = 0;
    for (size_t i = 0; i < items.size(); ++i) {
        const PkItem& it = items[i];
        if (it.zero || it.loc != 16 || it.slot != kEquipNone) continue;
        if (used + it.kids <= cap && !divItems) used += it.kids;   // the first records that fit stay on page 1, everything after the first one that does not fit goes
        else { divert[i] = 1; ++divItems; divKids += it.kids; }
    }
    if (!divItems) return false;
    Rescued e;
    {
        std::vector<unsigned char> page;
        DWORD pk = 0, pn = 0;
        auto closePage = [&]() {
            if (!pn) return;
            std::vector<unsigned char> raw;
            raw.push_back(h.grid ? 1 : 0);
            for (int b = 0; b < 4; ++b) raw.push_back(static_cast<unsigned char>(pn >> (8 * b)));
            raw.insert(raw.end(), page.begin(), page.end());
            e.pages.push_back(raw);
            page.clear();
            pk = pn = 0;
        };
        for (size_t i = 0; i < items.size(); ++i) {
            if (!divert[i]) continue;
            if (pk + items[i].kids > cap) closePage();
            page.insert(page.end(), data + pos + items[i].b, data + pos + items[i].e);
            pk += items[i].kids;
            ++pn;
        }
        closePage();
    }
    if (e.pages.size() + 1 >= static_cast<size_t>(kMaxPages)) {
        ds2::log().Write("WARN RescueOversizedHeroes: the surplus (%u items) would need %u pages, more than the %d the journal scheme holds; not diverting", divItems, static_cast<unsigned>(e.pages.size()), kMaxPages - 1);
        return false;
    }
    // the copy for the original xfer: header, the new count, the records that stay, has_corpse = 0
    std::vector<unsigned char> out(data + pos, data + pos + h.sizeOff);
    const DWORD newCount = h.count - divItems;
    for (int b = 0; b < 4; ++b) out.push_back(static_cast<unsigned char>(newCount >> (8 * b)));
    for (size_t i = 0; i < items.size(); ++i)
        if (!divert[i]) out.insert(out.end(), data + pos + items[i].b, data + pos + items[i].e);
    out.push_back(0);
    plan->buf = static_cast<unsigned char*>(HeapAlloc(GetProcessHeap(), 0, out.size()));
    if (!plan->buf) return false;
    std::memcpy(plan->buf, out.data(), out.size());
    plan->len = static_cast<DWORD>(out.size());
    plan->consumed = static_cast<DWORD>(r.i);
    e.goid = GoidOf(go);
    e.born = GetTickCount();
    e.items = divItems;
    e.kids = divKids;
    DWORD key = 0;
    const bool haveKey = HeroKey(go, key);
    ds2::log().Write("RescueOversizedHeroes: a hero (%s, key %08lx) is being loaded with %u children (the game's limit is %u): %u carried items (%u children) go to %u journal page%s, page 1 keeps %u children",
                     g_getTpl(go), haveKey ? static_cast<unsigned long>(key) : 0ul, total, kHeroCap, divItems, divKids, static_cast<unsigned>(e.pages.size()), e.pages.size() == 1 ? "" : "s", total - divKids);
    EnterCriticalSection(&g_resCs);
    g_res.push_back(e);
    LeaveCriticalSection(&g_resCs);
    InterlockedExchange(&g_resPending, 1);
    return true;
}

bool GuardedPlan(void* self, BYTE* s, RescuePlan* plan) {
    __try {
        return PlanCore(self, s, plan);
    } __except (VaultFilter(GetExceptionInformation())) {     // the member's bytes are a lazily filled view: the engine's own handler commits those pages
        ds2::log().Write("FAIL RescueOversizedHeroes: exception %08lX at %08lX while reading the hero's record list; the game's own reader runs unchanged", GetExceptionCode(), g_excAddr);
        return false;
    }
}

int __fastcall HookInvXfer(void* self, void* edx, void* stream) {
    BYTE* s = static_cast<BYTE*>(stream);
    // the stream's write flag is the BYTE at +0x10 (the dword there holds more: reads show 0x007E4400)
    if (!g_rescue || g_resFailed || !s || *(s + 0x10) != 0) return g_invXferOrig(self, edx, stream);   // writing: untouched
    RescuePlan plan;
    if (!GuardedPlan(self, s, &plan)) return g_invXferOrig(self, edx, stream);
    alignas(8) BYTE sub[0x20];
    std::memcpy(sub, s, sizeof(sub));
    const DWORD oldPos = *reinterpret_cast<DWORD*>(s + 0xC);
    *reinterpret_cast<BYTE**>(sub) = plan.buf;
    *reinterpret_cast<DWORD*>(sub + 4) = plan.len;
    *reinterpret_cast<DWORD*>(sub + 0xC) = 0;
    const int r = g_invXferOrig(self, edx, sub);
    *reinterpret_cast<DWORD*>(s + 0xC) = oldPos + plan.consumed;       // the loader continues behind the original record
    HeapFree(GetProcessHeap(), 0, plan.buf);
    return r;
}

// Game thread: write the diverted pages of heroes that exist in the world into their journal. Returns true while entries are still waiting.
DWORD g_resHoldMs = 0;                               // test only (environment DS2_RESCUE_HOLD = seconds): the journal "refuses" the diverted pages for that long after the diversion

void MvNoteKey(DWORD key);                           // below: a hero that has pages in the journal (the move to the vault looks at it)
bool g_mvOn = false;                                // [Fixes] InventoryPages <= 1 and StashPages > 1 at start: the move to the vault is active
bool g_stashUsed = false, g_packUsed = false;       // that feature has run in this session: switched off since, it only hides its pager

// True while a diversion is waiting for the journal (hero not found yet, journal refused it, flush not possible). A save made then would write
// member_N without the diverted records while the journal does not hold them either, so HookSaveCore refuses it.
bool RescueHasPending() {
    EnterCriticalSection(&g_resCs);
    const bool any = !g_res.empty();
    LeaveCriticalSection(&g_resCs);
    return any;
}

bool RescueFlush() {
    InterlockedExchange(&g_resPending, 0);
    if (g_resHoldMs) {
        EnterCriticalSection(&g_resCs);
        bool hold = false;
        for (const Rescued& e : g_res) hold = hold || GetTickCount() - e.born < g_resHoldMs;
        LeaveCriticalSection(&g_resCs);
        if (hold) { InterlockedExchange(&g_resPending, 1); return true; }
    }
    std::vector<Rescued> mine;
    EnterCriticalSection(&g_resCs);
    mine.swap(g_res);
    LeaveCriticalSection(&g_resCs);
    if (mine.empty()) return false;
    void* server = g_server();
    ThisPtr_t screenHero = Export<ThisPtr_t>("?GetScreenHero@Server@@QAEPAVGo@@XZ");
    const bool inWorld = server && screenHero && screenHero(server);
    std::vector<Rescued> keep;
    std::vector<DWORD> done;                                         // keys written in this call: a newer entry replaces an older one
    for (size_t n = mine.size(); n-- > 0;) {                          // newest first
        Rescued& e = mine[n];
        void* hero = inWorld ? HeroOfGoid(e.goid) : nullptr;
        DWORD key = 0;
        void* actor = hero ? g_getActor(hero) : nullptr;
        const bool valid = hero && actor && PackOwner(hero) && HeroKey(hero, key);
        if (!valid) {
            if (inWorld && GetTickCount() - e.born > 8000) {
                ds2::log().Write("RescueOversizedHeroes: the hero a diversion of %u items belonged to (goid %08lx) is no longer in the game; the diversion is dropped (the file is unchanged)", e.items, static_cast<unsigned long>(e.goid));
            } else {
                keep.push_back(e);
            }
            continue;
        }
        bool dup = false;
        for (DWORD k : done) dup = dup || k == key;
        if (dup) continue;
        int p = 1;
        const int firstPage = [&]() { int q = 1; while (q < kMaxPages && !JGet(PKey(key, q).c_str()).empty()) ++q; return q; }();
        p = firstPage;
        bool ok = true;
        for (const auto& raw : e.pages) {
            const std::string text = vault::Encode(raw.data(), raw.size());
            bool present = false;                                     // the same diversion already written (an earlier try that failed half-way, or the same file loaded twice)
            for (int q = 1; q < kMaxPages && !present; ++q) present = JGet(PKey(key, q).c_str()) == text;
            if (present) continue;
            if (p >= kMaxPages) { ok = false; break; }
            while (p < kMaxPages && !JGet(PKey(key, p).c_str()).empty()) ++p;
            if (p >= kMaxPages) { ok = false; break; }
            JSet(PKey(key, p).c_str(), text);
            if (JGet(PKey(key, p).c_str()) != text) { ok = false; break; }
            ++p;
        }
        if (!ok) {
            ds2::log().Write("FAIL RescueOversizedHeroes: hero %08lx: the journal did not take the diverted pages; they stay in memory and the hero will not be saved with them", static_cast<unsigned long>(key));
            keep.push_back(e);
            continue;
        }
        done.push_back(key);
        g_pkStoredKey = 0;
        MvNoteKey(key);
        ds2::log().Write("RescueOversizedHeroes: hero %08lx: %u carried items (%u children) are in the journal as pages %d to %d; they appear in the pack pages (InventoryPages > 1)%s and are saved with the next save",
                         static_cast<unsigned long>(key), e.items, e.kids, firstPage + 1, p, g_mvOn ? ", or are moved to Storage Vault pages next (InventoryPages is 1)" : "");
    }
    if (!keep.empty()) {
        EnterCriticalSection(&g_resCs);
        g_res.insert(g_res.begin(), keep.begin(), keep.end());
        LeaveCriticalSection(&g_resCs);
        InterlockedExchange(&g_resPending, 1);
        return true;
    }
    return false;
}

void RunRescueFlush() {
    __try {
        RescueFlush();
    } __except (VaultFilter(GetExceptionInformation())) {
        g_resFailed = true;
        ds2::log().Write("FAIL RescueOversizedHeroes: exception %08lX at %08lX while writing the diverted pages (step %d), turned off for this run", GetExceptionCode(), g_excAddr, g_step);
    }
}

// ======================================================================================================================================
// Hero pages off, items on extra pages: they move to the Storage Vault ([Fixes] InventoryPages = 1 with StashPages > 1; single player).
// docs/handoff/inventory-pages.md section 11.
//
// A player who had hero pages (an earlier default of 9, or the rescue of an oversized hero) keeps the items of pages 2.. as journal strings
// (revival_pack_<hero>_p<N>). With the pages off nothing shows them. Each such page becomes one NEW vault page (revival_vault_p<N> after the
// last page in use). Both kinds of page hold the engine's own item records, so only the record's cell is changed: the pack's cell means
// nothing in the vault's grid, so it is cleared (has_item = 0, page_has_item = 0). The vault page is the stash's own stream: the live
// stash is written once and its bytes before the item count and after the records are kept, so the header the engine reads is the one it wrote.
// Order (the same discipline as the vault's own page switch): every destination page of a hero is written and read back first, then the
// source pages are erased, so a journal never holds an item twice at a point a save can see (the work runs on the game's thread in one call,
// a save from another thread is refused while it runs). A hero's pages that do not fit (the vault holds 20 pages) or cannot be read stay
// where they are, and the log says why. Heroes that are not in the party (a dismissed companion) are found by the keys the journal read at load
// (SetJournalKeyTap): the journal map cannot be listed.
// ======================================================================================================================================
bool g_mvFailed = false;                            // an exception in the move code: off for the rest of the run
volatile LONG g_mvRunning = 0;
bool g_mvPoll = false;                              // the render callback asks for a look
CRITICAL_SECTION g_mvCs;
std::vector<DWORD> g_mvKeys;                        // hero keys seen in a journal key the game read, or written this run
std::string g_mvStuck;                              // what could not move at the last attempt (not tried or logged again until it changes)
char g_mvNote[96];                                  // shown in the vault pager the next time the vault window opens
int g_mvRefused = 0;
int g_mvLogged = 0;

void MvNoteKey(DWORD key) {
    EnterCriticalSection(&g_mvCs);
    if (std::find(g_mvKeys.begin(), g_mvKeys.end(), key) == g_mvKeys.end()) g_mvKeys.push_back(key);
    LeaveCriticalSection(&g_mvCs);
}

// Every journal key a load reads (the hook is in savestrings.cpp): "revival_pack_<8 hex>_p<N>".
void MvTap(const char* k) {
    if (!k || std::strncmp(k, "revival_pack_", 13) != 0 || std::strlen(k) < 23 || k[21] != '_' || k[22] != 'p') return;
    char hex[9];
    std::memcpy(hex, k + 13, 8);
    hex[8] = 0;
    for (int i = 0; i < 8; ++i) if (!std::isxdigit(static_cast<unsigned char>(hex[i]))) return;
    MvNoteKey(static_cast<DWORD>(std::strtoul(hex, nullptr, 16)));
}

// Where the item list of a stash's Go stream sits: [prefix][grid u8 (+ left, top)][gold u32][count u32][records][has_corpse u8][rest]. The prefix
// is whatever the Go writer puts before the inventory (the region source, probably); the scan accepts the first start at which the whole record list parses.
struct StashLayout { size_t countOff = 0, itemsEnd = 0, start = 0; DWORD count = 0; bool grid = false; };
bool ParseStashStream(const std::vector<unsigned char>& s, StashLayout& L, std::vector<PkItem>* itemsOut = nullptr) {
    static const size_t kStarts[] = {4, 0, 1, 2, 3, 5, 6, 7, 8, 12, 16, 20, 24, 28, 32};
    for (size_t start : kStarts) {
        if (start >= s.size()) continue;
        Rd r(s.data() + start, s.size() - start);
        const BYTE g = r.u8();
        if (!r.ok || g > 1) continue;
        if (g) { r.u32(); r.u32(); }
        r.u32();                                         // gold
        const size_t co = r.i;
        const DWORD count = r.u32();
        if (!r.ok || count > 100000) continue;
        std::vector<PkItem> items;
        if (!ParseItems(r, g != 0, count, 0, &items) || !r.ok) continue;
        const size_t end = r.i;
        if (r.u8() != 0 || !r.ok) continue;              // has_corpse
        L.start = start;
        L.countOff = start + co;
        L.itemsEnd = start + end;
        L.count = count;
        if (itemsOut) *itemsOut = items;
        L.grid = g != 0;
        return true;
    }
    return false;
}

// The vault page for one stored pack page: the stash's own header, the page's records with their cells cleared, the stash's own rest.
bool BuildVaultPage(const std::vector<unsigned char>& T, const StashLayout& L, const std::vector<unsigned char>& pack, std::vector<unsigned char>& out, DWORD& items, DWORD& kids) {
    if (pack.size() < 5) return false;
    const bool srcGrid = pack[0] != 0;
    DWORD count;
    std::memcpy(&count, pack.data() + 1, 4);
    const unsigned char* base = pack.data() + 5;
    Rd r(base, pack.size() - 5);
    std::vector<PkItem> recs;
    if (count == 0 || count > 100000 || !ParseItems(r, srcGrid, count, 0, &recs) || r.i != r.n) return false;
    out.assign(T.begin(), T.begin() + L.countOff);
    for (int b = 0; b < 4; ++b) out.push_back(static_cast<unsigned char>(count >> (8 * b)));
    items = kids = 0;
    for (const PkItem& it : recs) {
        if (it.zero) { out.insert(out.end(), base + it.b, base + it.e); continue; }
        out.insert(out.end(), base + it.b, base + (srcGrid ? it.cellOff : it.e));
        if (L.grid) { out.push_back(0); out.push_back(0); }   // has_item = 0, page_has_item = 0: no cell
        ++items;
        kids += it.kids;
    }
    out.insert(out.end(), T.begin() + L.itemsEnd, T.end());
    StashLayout chk;
    if (!ParseStashStream(out, chk) || chk.count != count || chk.countOff != L.countOff || chk.grid != L.grid) return false;
    return true;
}

std::string ScreenNameOf(void* hero) {
    std::string out;
    void* com = hero && g_getCommon ? g_getCommon(hero) : nullptr;
    if (com && g_getScreenName) {
        alignas(8) BYTE s[16] = {};
        g_strCtor(s, "");
        g_getScreenName(com, s);
        const char* d = *reinterpret_cast<const char* const*>(s);
        if (d) out = d;
        g_strDtor(s);
    }
    return out;
}

int PartyHeroes(void** out, int max);

enum { kMvNone = 0, kMvDone = 1, kMvRetry = 2, kMvStuck = 3 };

struct MvPage { int idx = 0, dest = 0; std::string src, text; DWORD items = 0, kids = 0; };

// The heroes whose pages may be stored (the party in its order, the heroes the journal named at load, the heroes the pager saw), a signature of
// the stored pages that exist ("" = none; only lengths are compared, so it is cheap) with the vault's last page in use appended, and that last
// page (1-based; page 1 is the stash, every journal value above it counts, and so does the page the open window shows).
void MvLook(std::vector<DWORD>& keys, std::vector<std::pair<DWORD, std::string>>& party, std::string& sig, int& last) {
    void* heroes[8];
    const int nh = PartyHeroes(heroes, 8);
    for (int i = 0; i < nh; ++i) {
        DWORD k;
        if (HeroKey(heroes[i], k)) { party.emplace_back(k, ScreenNameOf(heroes[i])); keys.push_back(k); }
    }
    {
        EnterCriticalSection(&g_mvCs);
        const std::vector<DWORD> seen = g_mvKeys;
        LeaveCriticalSection(&g_mvCs);
        for (DWORD k : seen) if (std::find(keys.begin(), keys.end(), k) == keys.end()) keys.push_back(k);
    }
    for (const PackHero& h : g_pk) if (std::find(keys.begin(), keys.end(), h.key) == keys.end()) keys.push_back(h.key);
    sig.clear();
    for (DWORD k : keys)
        for (int p = 0; p < kMaxPages; ++p) {
            const std::string v = JGet(PKey(k, p).c_str());
            if (!v.empty()) { char b[48]; std::snprintf(b, sizeof(b), "%08lx:%d:%u;", static_cast<unsigned long>(k), p, static_cast<unsigned>(v.size())); sig += b; }
        }
    if (sig.empty()) return;
    last = 1;
    for (int p = kMaxPages - 1; p >= 1; --p)
        if (!JGet(Key(p).c_str()).empty()) { last = p + 1; break; }
    if (g_cur + 1 > last) last = g_cur + 1;
    char lb[24];
    std::snprintf(lb, sizeof(lb), "v%d", last);
    sig += lb;
}

// The move as the settings stand now: one of the two page features may have been switched while the game runs.
bool MvActive() { return g_mvOn && !g_mvFailed && g_pages > 1 && g_packPages <= 1; }

// The render callback's question, once a second: is there something to move that has not been tried (and the game is in a world)? Nothing is
// posted otherwise, so the game's window procedure is not woken for nothing.
bool MvWanted() {
    if (MvActive() && Multiplayer()) {   // multiplayer: nothing moves; say so once (the journal keys the loader read stay as they are)
        static bool said = false;
        if (!said) {
            EnterCriticalSection(&g_mvCs);
            const size_t n = g_mvKeys.size();
            LeaveCriticalSection(&g_mvCs);
            if (n) { said = true; ds2::log().Write("InventoryPages (off): multiplayer session, nothing is moved (%u hero page keys are stored and stay where they are)", static_cast<unsigned>(n)); }
        }
        return false;
    }
    if (!g_mvOn || g_mvFailed || Multiplayer() || !g_journal || !g_journal()) return false;
    std::vector<DWORD> keys;
    std::vector<std::pair<DWORD, std::string>> party;
    std::string sig;
    int last = 1;
    MvLook(keys, party, sig, last);
    if (sig.empty()) { g_mvStuck.clear(); return false; }
    if (sig == g_mvStuck) return false;
    void* server = g_server();
    ThisPtr_t screenHero = Export<ThisPtr_t>("?GetScreenHero@Server@@QAEPAVGo@@XZ");
    return server && screenHero && screenHero(server);
}

// One look at the journal, and the move when there is something to move. kMvNone = nothing stored; kMvDone = moved (what could be);
// kMvRetry = the game is not ready (try again); kMvStuck = pages that cannot move are all that is left.
int MvRun() {
    if (!g_mvOn || g_mvFailed || Multiplayer() || !g_journal || !g_journal()) return kMvNone;
    if (RescueHasPending()) return kMvRetry;
    std::vector<DWORD> keys;
    std::vector<std::pair<DWORD, std::string>> party;
    std::string sig;
    int last = 1;
    MvLook(keys, party, sig, last);
    if (sig.empty()) { g_mvStuck.clear(); return kMvNone; }
    if (sig == g_mvStuck) return kMvStuck;
    { static bool listed = false; if (!listed) { listed = true; for (const auto& m : party) ds2::log().Write("InventoryPages (off): party hero %s has the pack key %08lx", m.second.c_str(), static_cast<unsigned long>(m.first)); } }
    char lb[24];
    void* server = g_server();
    ThisPtr_t screenHero = Export<ThisPtr_t>("?GetScreenHero@Server@@QAEPAVGo@@XZ");
    void* stash = server && g_getScreenStash ? g_getScreenStash(server) : nullptr;
    char* inv = stash ? static_cast<char*>(g_getInventory(stash)) : nullptr;
    if (!server || !screenHero || !screenHero(server) || !stash || !inv || g_busy) return kMvRetry;
    std::vector<unsigned char> T;
    StashLayout L;
    if (!Serialize(stash, T) || !ParseStashStream(T, L) || L.count != Items(inv).size()) {
        if (g_mvLogged < 3) {
            ++g_mvLogged;
            char hx[200] = {};
            for (size_t i = 0; i < T.size() && i < 48; ++i) std::snprintf(hx + 2 * i, sizeof(hx) - 2 * i, "%02x", T[i]);
            ds2::log().Write("FAIL InventoryPages (off): the Storage Vault's stream is not in the layout the move understands (%u bytes, %u items listed, start of the stream %s); the items stay on the hero's extra pages",
                             static_cast<unsigned>(T.size()), static_cast<unsigned>(Items(inv).size()), hx);
        }
        g_mvStuck = sig;
        return kMvStuck;
    }
    ds2::log().Detail("InventoryPages (off): the stash's stream: %u bytes, inventory at %u, count at %u, %u items, grid %d", static_cast<unsigned>(T.size()),
                      static_cast<unsigned>(L.start), static_cast<unsigned>(L.countOff), L.count, L.grid ? 1 : 0);
    int next = last;                                                  // 0-based index of the first free vault page
    unsigned movedAll = 0;
    int firstAll = 0, lastAll = 0;
    bool leftover = false;
    for (DWORD key : keys) {
        std::vector<int> idxs;
        for (int p = 0; p < kMaxPages; ++p)
            if (!JGet(PKey(key, p).c_str()).empty()) idxs.push_back(p);
        if (idxs.empty()) continue;
        char kb[16];
        std::snprintf(kb, sizeof(kb), "%08lx", static_cast<unsigned long>(key));
        std::string name = std::string("hero ") + kb + " (not in the party)";
        for (const auto& pr : party) if (pr.first == key && !pr.second.empty()) name = pr.second;
        const int tok = std::atoi(JGet(PTok(key).c_str()).c_str());
        const bool tokPack = tok >= 2 && tok <= kMaxPages;               // the pack holds page `tok`; the journal's page 1 is the real page 1
        if (tokPack && std::find(idxs.begin(), idxs.end(), tok - 1) != idxs.end()) {
            ds2::log().Write("WARN InventoryPages (off): %s: the journal says page %d is the pack but also stores a page %d; the stored pages stay", name.c_str(), tok, tok);
            leftover = true;
            continue;
        }
        std::vector<MvPage> pages;
        unsigned notMoved = 0;
        const char* why = "";
        for (int idx : idxs) {
            if (idx == 0 && !tokPack) {
                ds2::log().Write("WARN InventoryPages (off): %s has a stored page 1 without a page token (an interrupted page switch); it stays", name.c_str());
                ++notMoved; why = "its stored page 1 is ambiguous"; continue;
            }
            MvPage pg;
            pg.idx = idx;
            pg.src = JGet(PKey(key, idx).c_str());
            std::vector<unsigned char> blob, vp;
            if (!vault::Decode(pg.src.c_str(), blob) || !BuildVaultPage(T, L, blob, vp, pg.items, pg.kids)) {
                ds2::log().Write("WARN InventoryPages (off): %s: stored page %d is damaged or not in the layout the move knows; it stays", name.c_str(), idx + 1);
                ++notMoved; why = "a page is damaged"; continue;
            }
            if (pg.kids > kChildBudget) {
                ds2::log().Write("WARN InventoryPages (off): %s: stored page %d holds %u items with spell-book contents (a vault page keeps %d); it stays", name.c_str(), idx + 1, pg.kids, kChildBudget);
                ++notMoved; why = "a page is over the vault page's limit"; continue;
            }
            if (next >= kMaxPages) {
                ++notMoved; why = "the Storage Vault has no free page (20 at most)"; continue;
            }
            std::vector<unsigned char> check;
            pg.text = vault::Encode(vp.data(), vp.size());
            if (!vault::Decode(pg.text.c_str(), check) || check != vp) { ++notMoved; why = "a page did not survive its own encoding"; continue; }
            pg.dest = next++;
            pages.push_back(pg);
        }
        if (notMoved) {
            leftover = true;
            ds2::log().Write("InventoryPages (off): %s: %u stored page%s stay on the hero's extra pages (%s)", name.c_str(), notMoved, notMoved == 1 ? "" : "s", why);
        }
        if (pages.empty()) continue;
        // phase 1: the destinations, each read back
        size_t written = 0;
        bool ok = true;
        for (; written < pages.size(); ++written) {
            JSet(Key(pages[written].dest).c_str(), pages[written].text);
            if (JGet(Key(pages[written].dest).c_str()) != pages[written].text) { ok = false; ++written; break; }
        }
        if (!ok) {
            for (size_t i = 0; i < written; ++i) JSet(Key(pages[i].dest).c_str(), "");
            ds2::log().Write("FAIL InventoryPages (off): %s: the journal did not take the vault pages; the items stay on the hero's extra pages", name.c_str());
            next = pages[0].dest;
            leftover = true;
            continue;
        }
        // phase 2: the sources
        bool erased = true;
        size_t gone = 0;
        for (; gone < pages.size(); ++gone) {
            JSet(PKey(key, pages[gone].idx).c_str(), "");
            if (!JGet(PKey(key, pages[gone].idx).c_str()).empty()) { erased = false; ++gone; break; }
        }
        if (!erased) {
            for (size_t i = 0; i < gone; ++i) JSet(PKey(key, pages[i].idx).c_str(), pages[i].src);
            for (const MvPage& pg : pages) JSet(Key(pg.dest).c_str(), "");
            ds2::log().Write("FAIL InventoryPages (off): %s: the hero's pages could not be erased; the move is undone, the items stay on the hero's extra pages", name.c_str());
            next = pages[0].dest;
            leftover = true;
            continue;
        }
        if (tokPack && notMoved == 0) JSet(PTok(key).c_str(), "");
        unsigned items = 0;
        for (const MvPage& pg : pages) items += pg.items;
        const int a = pages.front().dest + 1, b = pages.back().dest + 1;
        if (!firstAll) firstAll = a;
        lastAll = b;
        movedAll += items;
        if (a == b)
            ds2::log().Write("InventoryPages (off): %u items from %s's extra inventory pages moved to Storage Vault page %d", items, name.c_str(), a);
        else
            ds2::log().Write("InventoryPages (off): %u items from %s's extra inventory pages moved to Storage Vault pages %d-%d", items, name.c_str(), a, b);
    }
    RefreshStoredPages();
    g_pkStoredKey = 0;
    if (movedAll) {
        if (firstAll == lastAll) std::snprintf(g_mvNote, sizeof(g_mvNote), "Moved to Vault page %d", firstAll);   // short: the pager text is narrow; the count is in the log
        else std::snprintf(g_mvNote, sizeof(g_mvNote), "Moved to Vault pages %d-%d", firstAll, lastAll);
    }
    if (leftover) {
        // what is left, so the next look is quiet until something changes
        std::string rest;
        for (DWORD k : keys)
            for (int p = 0; p < kMaxPages; ++p) {
                const std::string v = JGet(PKey(k, p).c_str());
                if (!v.empty()) { char b[48]; std::snprintf(b, sizeof(b), "%08lx:%d:%u;", static_cast<unsigned long>(k), p, static_cast<unsigned>(v.size())); rest += b; }
            }
        std::snprintf(lb, sizeof(lb), "v%d", next > last ? next : last);
        g_mvStuck = rest + lb;
        return kMvStuck;
    }
    g_mvStuck.clear();
    return kMvDone;
}

DWORD g_mvHoldMs = 0, g_mvHoldT0 = 0;                   // test only (environment DS2_MOVE_HOLD = seconds): the move reports "game not ready" for that long after its first try

int MvGuarded() {
    if (g_mvHoldMs) {
        if (!g_mvHoldT0) g_mvHoldT0 = GetTickCount() - 1;   // -1: a tick of 0 would read as "not started"
        if (GetTickCount() - g_mvHoldT0 < g_mvHoldMs) return kMvRetry;
    }
    InterlockedExchange(&g_mvRunning, 1);
    int r = kMvNone;
    __try {
        r = MvRun();
    } __except (VaultFilter(GetExceptionInformation())) {
        g_mvFailed = true;
        ds2::log().Write("FAIL InventoryPages (off): exception %08lX at %08lX while moving the extra pages to the vault, turned off for this run (the journal is not touched half-way: every write is read back before the next)", GetExceptionCode(), g_excAddr);
    }
    InterlockedExchange(&g_mvRunning, 0);
    return r;
}

// A vault page whose records carry no cell (the move from the hero pages writes them so: the pack's cells mean nothing in the vault's grid) is laid
// out on the live grid after it is read: the game draws an item only when it has a cell (inventory-pages.md section 8b), so FitPack, with the stash's
// layout, gives every item the first free spot of its size. What does not fit goes to a free vault page of its own (never to a page that holds items).
// Pages the plugin stored itself have cells and are left alone.
void FitShownVaultPage(char* inv, void* stash, int target, const std::vector<unsigned char>& blob) {
    StashLayout L;
    std::vector<PkItem> recs;
    if (!ParseStashStream(blob, L, &recs) || !L.grid) return;
    bool cellless = false;
    for (const PkItem& it : recs) cellless = cellless || (!it.zero && it.cellKind == 0);
    if (!cellless) return;
    FitResult fr;
    if (!FitPack(inv, fr, true)) {
        ds2::log().Write("WARN StashPages: page %d has items without a cell and the page could not be laid out on the grid; they are in the stash but may not be drawn", target + 1);
        return;
    }
    ds2::log().Write("StashPages: page %d: %u items were given a cell on the vault grid, %u did not fit (%u overflow pages)", target + 1, fr.moved, fr.spilled, static_cast<unsigned>(fr.spill.size()));
    if (fr.spill.empty()) return;
    std::vector<unsigned char> T;
    StashLayout TL;
    const bool haveT = Serialize(stash, T) && ParseStashStream(T, TL);
    int top = 0;
    for (int p = kMaxPages - 1; p >= 1; --p)
        if (p != target && !JGet(Key(p).c_str()).empty()) { top = p; break; }
    std::vector<int> freeIdx;
    for (int q = top + 1; q < kMaxPages; ++q) if (q != target && JGet(Key(q).c_str()).empty()) freeIdx.push_back(q);
    for (int q = 1; q <= top; ++q) if (q != target && JGet(Key(q).c_str()).empty()) freeIdx.push_back(q);
    std::vector<std::string> texts;
    bool ok = haveT && freeIdx.size() >= fr.spill.size();
    for (size_t i = 0; ok && i < fr.spill.size(); ++i) {
        std::vector<unsigned char> vp;
        DWORD items = 0, kids = 0;
        ok = BuildVaultPage(T, TL, fr.spill[i], vp, items, kids);
        if (ok) texts.push_back(vault::Encode(vp.data(), vp.size()));
    }
    size_t written = 0;
    for (; ok && written < texts.size(); ++written) {
        JSet(Key(freeIdx[written]).c_str(), texts[written]);
        if (JGet(Key(freeIdx[written]).c_str()) != texts[written]) { ++written; ok = false; break; }
    }
    if (!ok) {
        for (size_t i = 0; i < written; ++i) JSet(Key(freeIdx[i]).c_str(), "");
        FitUndo(inv, fr);                                             // the page as it was: nothing is dropped
        Notice("No free page for overflow");
        ds2::log().Write("WARN StashPages: page %d: %u items do not fit the grid and no free vault page took them; they stay in the stash without a cell", target + 1, fr.spilled);
        return;
    }
    Notice("Overflow moved to a page");
    ds2::log().Write("StashPages: page %d: %u items that did not fit the grid are on vault page%s %d%s", target + 1, fr.spilled, texts.size() == 1 ? "" : "s", freeIdx[0] + 1,
                     texts.size() == 1 ? "" : " and the next ones");
    RefreshStoredPages();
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
    if (g_rescue && !g_resFailed && g_resPending && !Multiplayer()) RunRescueFlush();
    if (g_mvPoll) {
        g_mvPoll = false;
        if (MvActive() && !Multiplayer()) MvGuarded();
    }
    if (g_packPages > 1 && !g_pkFailed && !Multiplayer()) RunPackRequests();
    if (g_failed || g_pages <= 1) return;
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
    if (g_pages <= 1) {                   // switched off while the game runs (page 1 was shown): no requests, no arrows
        g_reqOpened = g_reqClosed = g_wasDown = false;
        g_reqTarget = -1;
        g_pressed = 0;
        if (open && !g_wasOpen)
            for (const Layout& L : kLayouts)
                for (const char* n : {L.prev, L.next, L.text})
                    if (void* w = FindWin(shellNow, n)) g_setVisible(w, false);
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
    if (opened) {
        if (g_mvNote[0]) { std::snprintf(g_notice, sizeof(g_notice), "%s", g_mvNote); g_noticeArm = true; g_noticeUntil = 0; g_mvNote[0] = 0; }   // items moved here from the hero pages (InventoryPages off)
        g_reqOpened = true;
        Post();
        return;
    }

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
    if (g_noticeArm) { g_noticeArm = false; g_noticeUntil = GetTickCount() + 5000; p.shownPage = -1; }   // the pager is drawn now (layout visible, buttons made)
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


// ---- the pagers: the single-hero inventory window (I) and every hero panel of Open All (V) --------------------------------------------------------
// One pager (two arrows and "Page N of M") per hero grid. Slot 0 is the I window (interface "character_inventory", the shown hero); slots 1..6 are the heroes of
// the party shown by V, in "multi_inventories" (or "mini_inventories", the compact panels the game uses for 4-6 heroes when WideInventories does not switch to
// full size). Each is anchored to its hero's live grid, so the panel-to-hero map needs no table: the hero's own grid says where its panel is.
// The windows are made with the interface's own name; a window made there is drawn under the interface's own parts, so the pager sits where nothing else is.
constexpr int kPkWidth = 142;                          // arrow (16), text (102), arrow (16) and 4 px between
constexpr int kPkSlots = 7;
constexpr int kPkIfaces = 3;
const char* const kPkIfaceName[kPkIfaces] = {"character_inventory", "multi_inventories", "mini_inventories"};
alignas(8) BYTE g_pkIfaceStr[kPkIfaces][16];
bool g_pkIfaceStrMade = false;
struct PkPager {
    void* prev = nullptr; void* next = nullptr; void* text = nullptr;
    int shownPage = -1, shownPages = -1, prevTex = -1, nextTex = -1;
    int ax = -9999, ay = -9999, aw = 0;              // where the three windows are now (and the pager's width)
    bool noticeShown = false;
    const char* iface = nullptr;                     // the interface the windows were made in
};
PkPager g_pkPagers[kPkSlots];
bool g_pkWasDown = false;
int g_pkPressed = 0, g_pkPressedSlot = -1;
int g_pkStored = 0;                                   // highest page number with a journal value, for g_pkStoredKey
bool g_pkLogged = false, g_pkLoggedV = false;

void PkName(char* out, size_t n, const char* what, int slot) { std::snprintf(out, n, "pack_pg_%s%d", what, slot); }

void* PkFindWin(void* shell, const char* iface, const char* what, int slot) {
    char nm[24];
    PkName(nm, sizeof(nm), what, slot);
    return g_find(shell, nm, iface);
}

// All three windows of a slot (made once per interface; a pager moved to another interface is made again there).
bool PkEnsure(void* shell, const char* iface, int slot, PkPager& p) {
    if (p.iface && std::strcmp(p.iface, iface) != 0) { p.prev = p.next = p.text = nullptr; }
    char nm[24];
    auto button = [&](const char* what, bool prev) -> void* {
        void* w = PkFindWin(shell, iface, what, slot);
        if (!w) {
            PkName(nm, sizeof(nm), what, slot);
            w = g_create(shell, iface, kButtonTemplate, nm);
            if (!w) return nullptr;
            p.ax = -9999;
            g_loadTexture(w, (prev ? kTexPrev : kTexNext)[0], false);
        }
        return w;
    };
    p.prev = button("prev", true);
    p.next = button("next", false);
    p.text = PkFindWin(shell, iface, "text", slot);
    if (!p.text) {
        PkName(nm, sizeof(nm), "text", slot);
        p.text = g_create(shell, iface, kTextTemplate, nm);
        p.ax = -9999;
        p.shownPage = p.shownPages = -1;
    }
    p.iface = iface;
    return p.prev && p.next && p.text;
}

void PkShowSlot(void* shell, int slot, bool on) {
    PkPager& p = g_pkPagers[slot];
    if (!p.iface) return;
    for (const char* what : {"prev", "next", "text"})
        if (void* w = PkFindWin(shell, p.iface, what, slot)) g_setVisible(w, on);
}
void PkShowAll(void* shell, bool on) { for (int s = 0; s < kPkSlots; ++s) PkShowSlot(shell, s, on); }

void* SelectedHero() {
    void* upm = g_upm ? g_upm() : nullptr;
    void* sel = upm && g_getSelChar ? g_getSelChar(upm) : nullptr;
    void* hero = sel ? HeroOfGoid(reinterpret_cast<DWORD>(sel)) : nullptr;
    if (!hero) {
        void* server = g_server();
        ThisPtr_t screenHero = Export<ThisPtr_t>("?GetScreenHero@Server@@QAEPAVGo@@XZ");
        hero = server && screenHero ? screenHero(server) : nullptr;
    }
    if (!hero) return nullptr;
    void* actor = g_getActor(hero);
    return actor && PackOwner(hero) ? hero : nullptr;
}

// One hero's pager in one interface. Returns false when nothing is shown for this hero (the caller hides the slot).
bool PagerFor(void* shell, void* uim, const char* iface, int slot, void* hero, bool down, bool watch) {
    (void)uim;
    DWORD key;
    if (!hero || !HeroKey(hero, key)) return false;
    char* inv = static_cast<char*>(g_getInventory(hero));
    if (!inv || !*reinterpret_cast<void**>(inv + kInvGrid)) return false;
    int gl, gt, gr, gb;
    if (!GridRect(inv, gl, gt, gr, gb)) return false;
    PackHero& st = PkState(key);
    st.goid = GoidOf(hero);
    if (!st.adopted) {                                    // read the journal's word about this hero's pack on the game's thread before showing anything
        if (!g_posted) { g_pkReqOpen = true; g_pkReqGoid = st.goid; Post(); }
        return false;
    }
    if (watch && !st.blocked) {                           // the 255-children watch (the I window's hero)
        g_pkReqCount = true;
        g_pkReqGoid = st.goid;
        Post();
    }
    if (g_pkStoredKey != key) {
        g_pkStoredKey = key;
        g_pkStored = 0;
        for (int p = kMaxPages - 1; p >= 0; --p)
            if (!JGet(PKey(key, p).c_str()).empty()) { g_pkStored = p + 1; break; }
    }
    int pages = g_packPages;
    if (g_pkStored > pages) pages = g_pkStored;
    if (st.cur + 1 > pages) pages = st.cur + 1;
    if (pages > kMaxPages) pages = kMaxPages;
    const int cur = st.cur;

    PkPager& p = g_pkPagers[slot];
    if (!PkEnsure(shell, iface, slot, p)) return false;
    {   // anchor to the live grid: below it when the layout has room, else beside the window's right edge, else the row above it; never over the grid
        const BYTE* sh = static_cast<const BYTE*>(shell);
        int layoutH = *reinterpret_cast<const int*>(sh + 0x7c);          // the interface layout's height (the same field wideinv.cpp reads)
        if (layoutH < 300 || layoutH > 4000) layoutH = 600;
        int layoutW = *reinterpret_cast<const int*>(sh + 0x78);
        if (layoutW < 400 || layoutW > 8000) layoutW = 800;
        const int gw = gr - gl;
        const int w = gw < kPkWidth ? (gw + 4 > 100 ? gw + 4 : 100) : kPkWidth;   // compact panels (0.6 scale) get a narrower pager
        const int textW = w - 40, rightOff = w - 16;
        int x0, y0;
        if (gb + 5 + 16 <= layoutH) { x0 = gl + (gw - w) / 2; y0 = gb + 5; }
        else if (gr + 8 + w <= layoutW) { x0 = gr + 8; y0 = gt; }
        else { x0 = gl + 12; y0 = gt - 30; }
        if (x0 < 0) x0 = 0;
        if (x0 != p.ax || y0 != p.ay || w != p.aw) {
            g_setRect(p.prev, x0, x0 + 16, y0, y0 + 16, false);
            g_setRect(p.next, x0 + rightOff, x0 + rightOff + 16, y0, y0 + 16, false);
            g_setRect(p.text, x0 + 20, x0 + 20 + textW, y0 - 2, y0 + 18, false);
            p.ax = x0; p.ay = y0; p.aw = w;
            ds2::log().Detail("InventoryPages: pager %d (%s) at (%d,%d) width %d for the grid (%d,%d)-(%d,%d) in a layout %dx%d", slot, iface, x0, y0, w, gl, gt, gr, gb, layoutW, layoutH);
        }
    }
    PkShowSlot(shell, slot, true);
    const bool noticeOn = g_pkNoticeUntil && static_cast<LONG>(GetTickCount() - g_pkNoticeUntil) < 0;
    if (noticeOn && !p.noticeShown) {
        alignas(8) BYTE str[16] = {};
        g_strCtor(str, g_pkNotice);
        g_setText(p.text, str, true);
        g_strDtor(str);
        p.noticeShown = true;
    } else if (!noticeOn && p.noticeShown) {
        p.noticeShown = false;
        p.shownPage = -1;
    }
    if (!noticeOn && (p.shownPage != cur || p.shownPages != pages)) {
        SetPageText(p.text, cur, pages);
        p.shownPage = cur;
        p.shownPages = pages;
    }
    const int mx = g_mouseX(shell), my = g_mouseY(shell);
    const bool canPrev = cur > 0, canNext = cur < pages - 1;
    const int over = Inside(p.prev, mx, my) ? 1 : Inside(p.next, mx, my) ? 2 : 0;
    const int prevTex = !canPrev ? 3 : (over == 1 ? (down ? 2 : 1) : 0);
    const int nextTex = !canNext ? 3 : (over == 2 ? (down ? 2 : 1) : 0);
    if (prevTex != p.prevTex) { g_loadTexture(p.prev, kTexPrev[prevTex], false); p.prevTex = prevTex; }
    if (nextTex != p.nextTex) { g_loadTexture(p.next, kTexNext[nextTex], false); p.nextTex = nextTex; }
    if (down && !g_pkWasDown && over) { g_pkPressed = over; g_pkPressedSlot = slot; }
    if (!down && g_pkWasDown && g_pkPressedSlot == slot && g_pkPressed && g_pkPressed == over &&
        ((g_pkPressed == 1 && canPrev) || (g_pkPressed == 2 && canNext))) {
        g_pkReqTarget = g_pkPressed == 1 ? cur - 1 : cur + 1;
        g_pkReqGoid = st.goid;
        Post();
    }
    return true;
}

// The party's heroes in the local player's party order.
int PartyHeroes(void** out, int max) {
    int n = 0;
    void* server = g_server();
    void* player = server && g_getLocalPlayer ? g_getLocalPlayer(server) : nullptr;
    if (!player || !g_getPartyMembers) return 0;
    alignas(8) BYTE coll[64] = {};
    if (!g_getPartyMembers(player, coll)) return 0;
    void** first = *reinterpret_cast<void***>(coll);
    void** last = *reinterpret_cast<void***>(coll + 4);
    for (void** q = first; first && last >= first && last - first < 64 && q < last && n < max; ++q) {
        if (PackOwner(*q)) out[n++] = *q;
    }
    return n;
}

void TickPack() {
    void* shell = g_shell();
    void* uim = g_uim();
    if (!shell || !uim) return;
    if (!g_pkIfaceStrMade) {
        for (int i = 0; i < kPkIfaces; ++i) g_strCtor(g_pkIfaceStr[i], kPkIfaceName[i]);
        g_pkIfaceStrMade = true;
    }
    const bool openI = g_ifaceVisible(shell, g_pkIfaceStr[0]);
    const bool openMulti = g_ifaceVisible(shell, g_pkIfaceStr[1]);
    const bool openMini = !openMulti && g_ifaceVisible(shell, g_pkIfaceStr[2]);
    const bool openV = openMulti || openMini;
    const bool open = openI || openV;
    if (g_packPages <= 1) {                               // switched off while the game runs (every hero was on page 1 then)
        g_pkReqClosed = g_pkReqOpen = g_pkReqCount = false;
        g_pkReqTarget = -1;
        g_pkWasOpen = g_pkWasDown = false;
        g_pkPressed = 0;
        if (open) PkShowAll(shell, false);
        return;
    }
    if (Multiplayer()) {                                  // stage 3c rule: nothing of the pages runs in multiplayer
        if (!g_mpLoggedPack) { g_mpLoggedPack = true; ds2::log().Write("InventoryPages: multiplayer session, pages off (page 1 only)"); }
        g_pkReqClosed = g_pkReqOpen = g_pkReqCount = false;
        g_pkReqTarget = -1;
        g_pkWasDown = false;
        g_pkPressed = 0;
        if (open && !g_pkWasOpen) PkShowAll(shell, false);
        g_pkWasOpen = open;
        return;
    }
    if (g_pkWasOpen && !open) { g_pkReqClosed = true; Post(); }
    g_pkWasOpen = open;
    if (g_posted) { Post(); return; }
    if (!open) { g_pkWasDown = false; g_pkPressed = 0; PkShowAll(shell, false); return; }
    const bool down = g_lbutton(shell);
    bool used[kPkSlots] = {};
    static int watch = 0;
    const bool doWatch = (++watch % 90) == 0;
    if (openI) {
        used[0] = PagerFor(shell, uim, kPkIfaceName[0], 0, SelectedHero(), down, doWatch);
        if (used[0] && !g_pkLogged) { g_pkLogged = true; ds2::log().Write("InventoryPages: the inventory window is open, %d pages", g_packPages); }
    }
    if (openV) {
        void* heroes[kPkSlots - 1];
        const int n = PartyHeroes(heroes, kPkSlots - 1);
        const char* iface = kPkIfaceName[openMulti ? 1 : 2];
        for (int i = 0; i < n; ++i) {
            void* grid = nullptr;
            char* inv = static_cast<char*>(g_getInventory(heroes[i]));
            if (inv) grid = *reinterpret_cast<void**>(inv + kInvGrid);
            if (!grid || !g_getVisible(grid)) continue;               // a hero without a panel on this screen
            used[1 + i] = PagerFor(shell, uim, iface, 1 + i, heroes[i], down, false);
        }
        if (!g_pkLoggedV) { g_pkLoggedV = true; ds2::log().Write("InventoryPages: Open All (%s) is open, %d heroes", iface, n); }
    }
    for (int s = 0; s < kPkSlots; ++s) if (!used[s]) PkShowSlot(shell, s, false);
    if (!down) { g_pkPressed = 0; g_pkPressedSlot = -1; }
    g_pkWasDown = down;
}

// Heroes diverted at load time wait for the journal: ask for the write every half second until it is done.
void RescueTick() {
    if (!g_resPending) return;
    static DWORD next = 0;
    const DWORD now = GetTickCount();
    if (static_cast<LONG>(now - next) < 0) return;
    next = now + 500;
    Post();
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
bool g_packBypassSave = false;      // test only (environment DS2_PACK_NOSAVEHOOK): the save does not return the heroes to page 1 (the token path of PackOpened)
void PackBeforeSave(PkSaved& back) {
    __try {
        PackAllToFirst(&back);
        PackCheckSave();
    } __except (VaultFilter(GetExceptionInformation())) {
        g_pkFailed = true;
        ds2::log().Write("FAIL InventoryPages: exception %08lX at %08lX before a save (step %d); saving as it is, pack pages off for this run", GetExceptionCode(), g_excAddr, g_step);
    }
}
void PackAfterSave(const PkSaved& back) {
    __try {
        PackRestore(back);
    } __except (VaultFilter(GetExceptionInformation())) {
        g_pkFailed = true;
        ds2::log().Write("FAIL InventoryPages: exception %08lX at %08lX returning to the shown pages after a save (step %d)", GetExceptionCode(), g_excAddr, g_step);
    }
}

int* __fastcall HookSaveCore(void* self, void* edx, int a, int b) {
    if (Multiplayer()) {                       // stage 3c: a multiplayer save is the game's own, the journal is not touched
        NoteMultiplayer();
        return g_saveCore(self, edx, a, b);
    }
    PkSaved packBack;
    if (g_rescue && RescueHasPending()) {
        // Never let a save drop rescued items: try the flush once more, and refuse the save while any diversion is still waiting.
        if (!g_resFailed && GetCurrentThreadId() == g_mainThread) RunRescueFlush();
        if (RescueHasPending()) {
            ds2::log().Write("WARN RescueOversizedHeroes: the save is refused: items diverted from an oversized hero are not in the journal yet (%s); the file on disk keeps its old content, the save is tried again later",
                             g_resFailed ? "the rescue failed" : GetCurrentThreadId() != g_mainThread ? "save from another thread" : "waiting for the hero or the journal");
            PkNotice("Save blocked: rescue pending");
            return nullptr;                                          // the save entry returns a bool in al: 0 = not saved
        }
    }
    if (MvActive()) {
        // Hero pages are off and some are still stored: they move to the vault before the save (a save never sees an item twice, and never
        // refuses for long: the items are safe on the hero's pages as well, so after three refusals the save goes ahead as it is).
        int mv = kMvNone;
        if (g_mvRunning) mv = kMvRetry;                              // the move is running on another thread's turn
        else if (GetCurrentThreadId() == g_mainThread) mv = MvGuarded();
        if (mv == kMvRetry && ++g_mvRefused <= 3) {
            ds2::log().Write("WARN InventoryPages (off): the save is refused: items on the hero's extra pages are not in the Storage Vault yet (%s); the file on disk keeps its old content, the save is tried again later (%d of 3)",
                             g_mvRunning ? "the move is running" : "the game is not ready", g_mvRefused);
            return nullptr;
        }
        if (mv != kMvRetry) g_mvRefused = 0;
    }
    if (g_packPages > 1 && !g_pkFailed && !g_busy && GetCurrentThreadId() == g_mainThread && !g_packBypassSave) PackBeforeSave(packBack);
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
    BarePages(true);
    int* r = g_saveCore(self, edx, a, b);
    BarePages(false);
    if (packBack.n) PackAfterSave(packBack);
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
    const bool stash = (g_pages > 1 || g_stashUsed) && !g_failed, pack = (g_packPages > 1 || g_packUsed) && !g_pkFailed;
    if (!stash && !pack && (!g_rescue || g_resFailed) && !MvActive()) return;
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
    if (stash) {
        g_stashUsed = true;
        __try {
            Tick();
        } __except (VaultFilter(GetExceptionInformation())) {
            g_failed = true;
            ds2::log().Write("FAIL StashPages: exception %08lX at %08lX in the page switcher (step %d), turned off for this run", GetExceptionCode(), g_excAddr, g_step);
        }
    }
    if (g_rescue && !g_resFailed) RescueTick();
    if (MvActive()) {                                   // hero pages are off: a look at the journal once a second, the move when pages are stored
        static DWORD next = 0;
        const DWORD now = GetTickCount();
        if (static_cast<LONG>(now - next) >= 0) {
            next = now + 1000;
            if (MvWanted()) {
                g_mvPoll = true;
                Post();
            }
        }
    }
    if (pack) {
        g_packUsed = true;
        __try {
            TickPack();
        } __except (VaultFilter(GetExceptionInformation())) {
            g_pkFailed = true;
            ds2::log().Write("FAIL InventoryPages: exception %08lX at %08lX in the pack pager (step %d), turned off for this run", GetExceptionCode(), g_excAddr, g_step);
        }
    }
}

}  // namespace

void InstallVaultPages(const ds2::Ini& ini, ds2::Exe exe) {
    g_pages = ini.Int("Fixes", "StashPages", 9);
    g_packPages = ini.Int("Fixes", "InventoryPages", 1);
    const bool packOff = g_packPages <= 1;             // a missing export below does not turn "pages on" into "pages off": only the setting counts for the move to the vault
    g_rescue = ini.Bool("Fixes", "RescueOversizedHeroes", true);
    if (g_pages <= 1 && g_packPages <= 1 && !g_rescue) return;
    if (g_pages > kMaxPages) {
        ds2::log().Write("StashPages=%d: at most %d, using %d", g_pages, kMaxPages, kMaxPages);
        g_pages = kMaxPages;
    }
    if (g_packPages > kMaxPages) {
        ds2::log().Write("InventoryPages=%d: at most %d, using %d", g_packPages, kMaxPages, kMaxPages);
        g_packPages = kMaxPages;
    }
    if (exe != ds2::Exe::Steam23 && exe != ds2::Exe::BrokenWorld) {
        ds2::log().Write("SKIP StashPages / InventoryPages: not Steam v2.3 or Broken World");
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
    g_getEquipped = Export<GetEquip_t>("?GetEquippedSlot@GoInventory@@QBE?AW4eEquipSlot@@PBVGo@@@Z");
    g_getGo = Export<GetGo_t>("?GetGo@Goid_@@ABEPAVGo@@XZ");
    g_getScreenName = Export<GetName_t>("?GetScreenName@GoCommon@@QBEXAAV?$gpbstring@D@@@Z");
    g_getTpl = Export<GetTpl_t>("?GetTemplateName@Go@@QBEPBDXZ");
    g_getCommon = Export<ThisPtr_t>("?GetCommon@Go@@QAEPAVGoCommon@@XZ");
    g_getActor = Export<ThisPtr_t>("?GetActor@Go@@QAEPAVGoActor@@XZ");
    g_isHero = Export<ThisBool_t>("?GetIsHero@GoActor@@QBE_NXZ");
    g_upm = Export<Singleton_t>("?FUBI_GetClassSingleton@UIPartyManager@@CAPAV1@XZ");
    g_getLocalPlayer = Export<ThisPtr_t>("?GetLocalHumanPlayer@Server@@QAEPAVPlayer@@XZ");
    g_getPartyMembers = Export<GetMembers_t>("?GetPartyMembers@Player@@QAEHAAUGopColl@@@Z");
    g_getColumns = Export<ThisInt_t>("?GetColumns@UIGridbox@@QBEHXZ");
    g_getRows = Export<ThisInt_t>("?GetRows@UIGridbox@@QBEHXZ");
    g_getBoxW = Export<ThisInt_t>("?GetBoxWidth@UIGridbox@@QBEHXZ");
    g_getBoxH = Export<ThisInt_t>("?GetBoxHeight@UIGridbox@@QBEHXZ");
    g_getInvW = Export<ThisInt_t>("?GetInventoryWidth@GoGui@@QBEHXZ");
    g_getInvH = Export<ThisInt_t>("?GetInventoryHeight@GoGui@@QBEHXZ");
    g_getGui = Export<ThisPtr_t>("?GetGui@Go@@QAEPAVGoGui@@XZ");
    g_getSelChar = Export<ThisPtr_t>("?GetSelectedCharacter@UIPartyManager@@QAEPBUGoid_@@XZ");
    g_itemActive = Export<ThisBool_t>("?GetItemActive@UIShell@@QAE_NXZ");
    g_activeItemId = Export<ThisInt_t>("?GetActiveItemId@UIShell@@QAEHXZ");
    const DWORD getString = reinterpret_cast<DWORD>(Export<void*>("?FUBI_RENAME_GetString@Config@@QBE?AV?$gpbstring@D@@PBD0@Z"));
    const DWORD saveAll = reinterpret_cast<DWORD>(Export<void*>("?SaveAll@GameSave@@QAE_NXZ"));
    if (!g_shell || !g_uim || !g_server || !g_getInventory || !g_mouseX || !g_mouseY || !g_lbutton || !g_find || !g_create ||
        !g_getVisible || !g_getWidth || !g_getHeight || !g_getPosX || !g_getPosY || !g_setRect || !g_loadTexture || !g_setVisible || !g_setText ||
        !g_highlights || !g_ifaceVisible || !getString || !saveAll || !g_getGoid || !g_goDb || !g_journal || !g_listItems || !g_markDel || !g_isBook ||
        !g_jset || !g_jget || !g_isMulti) {
        ds2::log().Write("SKIP StashPages / InventoryPages: an engine export is missing");
        return;
    }
    // The two features fail independently: a missing piece of one turns that one off and leaves the other running.
    if (g_pages > 1 && !g_getScreenStash) {
        ds2::log().Write("SKIP StashPages: an engine export is missing (Server::GetScreenStash)");
        g_pages = 1;
    }
    if (g_packPages > 1 && (!g_getEquipped || !g_getGo || !g_getScreenName || !g_getTpl || !g_getCommon || !g_getActor || !g_isHero || !g_upm || !g_getSelChar)) {
        ds2::log().Write("SKIP InventoryPages: an engine export is missing");
        g_packPages = 1;
    }
    if (g_rescue && (!g_getActor || !g_isHero || !g_getGo || !g_getTpl || !g_getCommon || !g_getScreenName)) {
        ds2::log().Write("SKIP RescueOversizedHeroes: an engine export is missing");
        g_rescue = false;
    }
    if (g_pages <= 1 && g_packPages <= 1 && !g_rescue) return;
    g_packBypassSave = GetEnvironmentVariableA("DS2_PACK_NOSAVEHOOK", nullptr, 0) != 0;
    const DWORD sw = ds2::FindUnique(kPageSwitchSig);
    const DWORD ctor = CallTarget(getString + 12), dtor = CallTarget(getString + 38);
    if (!ctor || !dtor || std::memcmp(reinterpret_cast<void*>(ctor), kStrCtorHead, sizeof(kStrCtorHead)) != 0 ||
        std::memcmp(reinterpret_cast<void*>(dtor), kStrDtorHead, sizeof(kStrDtorHead)) != 0) {
        ds2::log().Write("SKIP StashPages / InventoryPages: string helpers not found (different exe build?)");
        return;
    }
    if (!sw && g_pages > 1) {                                 // only the vault's migration uses the engine's page switch
        ds2::log().Write("SKIP StashPages: page switch not found (different exe build?)");
        g_pages = 1;
        if (g_packPages <= 1 && !g_rescue) return;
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
        ds2::log().Write("SKIP StashPages / InventoryPages: the engine's GoDb commit was not found");
        return;
    }
    if (!pw || !xf || !pl || !gc || !fr || !wc || reinterpret_cast<const BYTE*>(pw)[17] != 0x6A) {
        ds2::log().Write("SKIP StashPages / InventoryPages: the engine's stream functions were not found (party writer %08lX, xfer %08lX, placer %08lX, grid clear %08lX, free %08lX)", pw, xf, pl, gc, fr);
        return;
    }
    g_streamVersion = reinterpret_cast<const BYTE*>(pw)[18];
    g_wctor = reinterpret_cast<WriterCtor_t>(wc);
    g_goXfer = reinterpret_cast<GoXfer_t>(xf);
    g_placer = reinterpret_cast<FastThis_t>(pl);
    g_gridClear = reinterpret_cast<FastThis_t>(gc);
    g_free = reinterpret_cast<Free_t>(fr);
    g_commit = reinterpret_cast<Commit_t>(cm);
    InstallCanSave();
    g_pageSwitch = reinterpret_cast<PageSwitch_t>(sw);
    g_strCtor = reinterpret_cast<StrCtor_t>(ctor);
    g_strDtor = reinterpret_cast<StrDtor_t>(dtor);
    const ds2::d3dhub::Api* hub = ds2::d3dhub::Connect("DS2Fixes");
    if (!hub) {
        ds2::log().Write("SKIP StashPages / InventoryPages: no usable d3d hub");
        return;
    }
    const DWORD save = std::memcmp(reinterpret_cast<void*>(saveAll), kSaveAllHead, sizeof(kSaveAllHead)) == 0 ? CallTarget(saveAll + 4) : 0;
    const BYTE* sp = reinterpret_cast<const BYTE*>(save);
    if (sp && sp[0] == 0xFF && sp[1] == 0x25) {
        // Broken World: jmp [slot]. The protection also reads the first four of these six bytes as a number (at 0x470548: the way of a typed line that begins with '+', so with a jump
        // written over them "+version" ended the game, seen 2026-12-30). So only the upper half of the slot's address changes: the jump goes through a slot of ours with the same
        // lower half, and the original is called through the game's.
        g_saveSlot = *reinterpret_cast<const DWORD*>(sp + 2);
        const DWORD low = g_saveSlot & 0xFFFF;
        BYTE* const own = low <= 0xFFFC ? static_cast<BYTE*>(VirtualAlloc(nullptr, 0x10000, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE)) : nullptr;   // always at a multiple of 0x10000
        if (!own) return;
        *reinterpret_cast<void**>(own + low) = reinterpret_cast<void*>(HookSaveCore);
        const WORD theirs = static_cast<WORD>(g_saveSlot >> 16), ours = static_cast<WORD>(reinterpret_cast<DWORD>(own) >> 16);
        if (!ds2::PatchBytes(save + 4, reinterpret_cast<const BYTE*>(&theirs), reinterpret_cast<const BYTE*>(&ours), sizeof(ours),
                             "StashPages (save entry, through its slot: page 1 is shown when saving)")) return;
        g_saveCore = SaveCoreThroughSlot;
    } else if (sp) {
        g_saveCore = static_cast<SaveCore_t>(ds2::Detour(save, kSaveCoreHead, sizeof(kSaveCoreHead), reinterpret_cast<void*>(HookSaveCore),
                                                         "StashPages (save entry: page 1 is shown when saving)"));
    }
    if (!g_saveCore) {
        ds2::log().Write("SKIP StashPages / InventoryPages: the save entry was not found (different exe build?)");
        return;
    }
    if (g_rescue) {
        // The GoInventory xfer (the component vtable's slot 5): the first bytes with the address operands masked, Steam 0x8083c6 / Broken World 0x8343ea.
        static const char kInvXferSigSteam[] = "55 8B EC 81 EC FC 01 00 00 A1 ?? ?? ?? ?? 53 56 57 8B 7D 08 33 F6 80 7F 10 00 89 45 FC 8B D9 89 B5 ?? ?? ?? ?? 75 07 C6";
        static const char kInvXferSigBw[] = "55 8B EC 81 EC 48 02 00 00 A1 ?? ?? ?? ?? 53 56 57 8B 7D 08 33 F6 80 7F 10 00 89 45 FC 8B D9 89 B5 ?? ?? ?? ?? 75 07 C6";
        static const BYTE kHeadSteam[9] = {0x55, 0x8B, 0xEC, 0x81, 0xEC, 0xFC, 0x01, 0x00, 0x00};
        static const BYTE kHeadBw[9] = {0x55, 0x8B, 0xEC, 0x81, 0xEC, 0x48, 0x02, 0x00, 0x00};
        DWORD site = ds2::FindUnique(kInvXferSigSteam);
        const BYTE* head = kHeadSteam;
        if (!site) { site = ds2::FindUnique(kInvXferSigBw); head = kHeadBw; }
        InitializeCriticalSection(&g_resCs);
        { char hold[16] = {}; if (GetEnvironmentVariableA("DS2_RESCUE_HOLD", hold, sizeof(hold))) g_resHoldMs = static_cast<DWORD>(std::atoi(hold)) * 1000; }
        if (site) g_invXferOrig = reinterpret_cast<InvXfer_t>(ds2::Detour(site, head, 9, reinterpret_cast<void*>(HookInvXfer), "RescueOversizedHeroes (GoInventory xfer: a hero over 255 children is split)"));
        if (!g_invXferOrig) {
            ds2::log().Write("SKIP RescueOversizedHeroes: the GoInventory xfer was not found (different exe build?)");
            g_rescue = false;
            if (g_pages <= 1 && g_packPages <= 1) return;
        }
    }
    if (packOff && g_pages > 1) {
        // Hero pages are off while the vault has pages: items still on a hero's extra pages move to the vault (single player; the journal is only read, never listed).
        if (g_getTpl && g_getCommon && g_getScreenName && g_getActor && g_isHero && g_getLocalPlayer && g_getPartyMembers && g_getScreenStash) {
            InitializeCriticalSection(&g_mvCs);
            SetJournalKeyTap(MvTap);
            g_mvOn = true;
            { char hold[16] = {}; if (GetEnvironmentVariableA("DS2_MOVE_HOLD", hold, sizeof(hold))) g_mvHoldMs = static_cast<DWORD>(std::atoi(hold)) * 1000; if (g_mvHoldMs) ds2::log().Write("InventoryPages (off): test switch DS2_MOVE_HOLD = %lu s (the move reports not ready for that long)", g_mvHoldMs / 1000); }
        } else {
            ds2::log().Write("SKIP InventoryPages (off): an engine export is missing; items on a hero's extra pages are not moved to the Storage Vault");
        }
    }
    ds2::d3dhub::Callbacks cb;
    cb.name = "DS2Fixes stash pages";
    cb.priority = 60;
    cb.Frame = OnFrame;
    hub->Register(&cb);
    ds2::log().Write("InventoryPages: %d pages (hero pack)%s; RescueOversizedHeroes %s", g_packPages > 1 ? g_packPages : 1, g_mvOn ? ", extra pages move to the Storage Vault" : "", g_rescue ? "on" : "off");
    ds2::log().Write("StashPages: %d pages (stream version %02lX, page switch %08lX, strings %08lX / %08lX, save entry %08lX%s)", g_pages, static_cast<unsigned long>(g_streamVersion), sw, ctor, dtor, save,
                     g_saveSlot ? " through its slot" : "");
}

// [Fixes] StashPages / InventoryPages changed while the game runs. The counts are read at every frame and every page change, and the
// pager always covers the pages the journal holds, so a new count needs nothing else. Switching a feature off (1) is taken only while
// its windows show page 1 (closing a window goes back there): the pages beyond stay in the journal, as after a restart with 1, and the
// move of hero pages into the vault waits for the next start. -1 = at the next start.
int ApplyLivePages(bool stash, int n) {
    if (n < 1) n = 1;
    if (n > kMaxPages) n = kMaxPages;
    int& pages = stash ? g_pages : g_packPages;
    if (n == pages) return 1;
    if (n <= 1) {
        if (g_busy) return -1;
        if (stash && (g_cur != 0 || g_keepStored)) return -1;
        if (!stash)
            for (const PackHero& h : g_pk) {
                if (h.cur == 0 && !h.keep) continue;
                DWORD key;
                void* hero = HeroOfGoid(h.goid);
                if (hero && HeroKey(hero, key) && key == h.key) return -1;
            }
    }
    if (n > 1 && !g_saveCore) return -1;                             // nothing is hooked (both off at start, or the install failed)
    if (n > 1 && pages <= 1) {
        if (stash && (!g_getScreenStash || !g_pageSwitch || g_failed)) return -1;
        if (!stash && (!g_getEquipped || !g_getGo || !g_getScreenName || !g_getTpl || !g_getCommon || !g_getActor || !g_isHero || !g_upm || !g_getSelChar || g_pkFailed))
            return -1;
    }
    pages = n;
    if (stash && n <= 1) g_wasOpen = false;   // the next frame with the window open hides the arrows
    g_pkStoredKey = 0;
    for (Pager& q : g_pager) q.shownPage = -1;
    for (PkPager& q : g_pkPagers) q.shownPage = -1;
    ds2::log().Write("%s: changed live to %d", stash ? "StashPages" : "InventoryPages", n);
    return 1;
}

// [Fixes] RescueOversizedHeroes changed while the game runs (DS2ApplyLiveSetting): g_rescue is read at each hero load and each save.
// -1 when the inventory transfer hook was not put in at start-up (the setting was off, or the vault code was not installed).
int ApplyLiveRescue(const char* value) {
    const bool on = std::atoi(value) != 0;
    if (on && !g_invXferOrig) return -1;
    g_rescue = on;
    ds2::log().Write("RescueOversizedHeroes: changed live to %d", on ? 1 : 0);
    return 1;
}
