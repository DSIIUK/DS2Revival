#include "parties.h"
#include "../common/patch.h"

namespace bw {

namespace {

// Broken World reads a party's party_info.ds2 only if its format version is 0x3d (DS2 retail), 0x3f (its own)
// or the value of a crack-relocated constant at 0x17ffac8 that the crack left at 0 (only reference: the check
// "cmp eax,[0x17ffac8]" at 0x1811c62). The Steam v2.3 base game saves format 0x3e (party writer sub_41724b),
// so every Steam-made party failed to convert or import ("Failed to transfer vaulted character file ...
// corrupted"). Fill the constant with 0x3e.
constexpr DWORD kBwPartyVersionCheck = 0x1811c57;
constexpr BYTE kBwPartyVersionCheckBytes[] = {0x83, 0xF8, 0x3D, 0x89, 0x87, 0x98, 0x00, 0x00, 0x00, 0x74, 0x2D,
                                             0x3B, 0x05, 0xC8, 0xFA, 0x7F, 0x01, 0x74, 0x25, 0x83, 0xF8, 0x3F};
constexpr DWORD kBwPartyVersionSlot = 0x17ffac8;
constexpr DWORD kSteamPartyVersion = 0x3e;

bool g_partyCheck = false;   // the check is where we know it: the constant may be written

// The constant is read at each party check, so it can be written at any time. BindSlots writes it at start-up whatever the setting says
// (it is one of the crack's constants), so off has to put the crack's 0 back.
bool SetSteamParties(bool on) {
    if (!g_partyCheck) return false;
    const DWORD now = *reinterpret_cast<const DWORD*>(kBwPartyVersionSlot), want = on ? kSteamPartyVersion : 0;
    if (now == want) return true;
    if (now != 0 && now != kSteamPartyVersion) return false;
    return ds2::PatchBytes(kBwPartyVersionSlot, &now, &want, sizeof(DWORD),
                           on ? "Broken World: accept party format 0x3e (Steam DS2 characters)"
                              : "Broken World: party format 0x3e not accepted (AcceptSteamParties=0)");
}

void AcceptSteamParties(const ds2::Ini& ini) {
    if (std::memcmp(reinterpret_cast<const void*>(kBwPartyVersionCheck), kBwPartyVersionCheckBytes,
                    sizeof(kBwPartyVersionCheckBytes)) != 0) {
        ds2::log().Write("SKIP Broken World: party format check not found (different exe?)");
        return;
    }
    g_partyCheck = true;
    SetSteamParties(ini.Bool("BrokenWorld", "AcceptSteamParties", true));
}

// After the format check, Broken World compares the party's content_crc (CRC of the game data it was saved
// with) against what it knows (check at 0x41495a = jmp [0x17feef8], __thiscall(crc) -> bool, in the protected
// section). Steam v2.3 parties carry the Steam data's CRC 0xD4EE6791, which a 2006 exe cannot know. Wrap the
// check: also accept the known editions (table below) and the CRCs in [BrokenWorld] AcceptContentCrcs (hex, comma
// separated).
// The slot is lazily bound: at start-up it holds a crack resolver stub (0x1871150 in the file) that, on the first
// call, writes the real function's address (0x181d35a) into the slot - over our wrapper - so only the first party
// read was ever wrapped. After every call the wrapper adopts whatever the slot now holds and puts itself back.
constexpr DWORD kBwContentCheckStub = 0x41495a;
constexpr BYTE kBwContentCheckStubBytes[] = {0xFF, 0x25, 0xF8, 0xEE, 0x7F, 0x01};
constexpr DWORD kBwContentCheckSlot = 0x17feef8;
using ContentCheck_t = bool(__fastcall*)(void* self, void* edx, DWORD crc);
ContentCheck_t g_bwContentCheck;
DWORD g_extraCrcs[8];
int g_extraCrcCount;

bool __fastcall BwContentCheck(void* self, void* edx, DWORD crc);

// --- Known editions ----------------------------------------------------------------------------------------
// A party's content_crc is the content id of the game it was saved with: the exe's PE header checksum plus three
// digests of the gas/skrit data (docs/multiplayer/mod-compatibility.md). The first four ids were measured by starting
// that setup in a private copy and reading the checksum and ContentSyncSpec (tools/contentid.py; docs/brokenworld.md,
// "Content ids of known editions"); the last four are constants in the games' own check:
//  - D4EE6791  Steam Dungeon Siege 2 v2.3 (exe checksum 0x007DCE33)
//  - D4EE4A9F  the same data with the "fixed files v3" GOG exe (checksum 0x007DB141; only the checksum differs)
//  - 790BFE9F  Broken World (every Broken World exe we have has checksum 0xCAA45D2B; disc data = 2018 download data)
//  - 75112728  Broken World with the 2018 repack's Resources\Widescreen Fix.ds2res (changes the world/contentdb digests)
//  - CA03370A DE60C4EB 1A300219 AB123ABC: built into the exes (Steam: the first three; Broken World: all four). Not
//    reproducible here (that needs retail data, which we do not have); AB123ABC is what the disc's premade heroes carry.
// All of them are accepted in single player, multiplayer and the vault (default [BrokenWorld] AcceptKnownEditions=1) and
// named in the log once. Any other id: single player accepts it (AcceptAnySaveSinglePlayer), multiplayer does not.
struct Edition {
    DWORD id;
    const char* name;   // completes "party made with ..."
};
constexpr Edition kEditions[] = {
    {0xD4EE6791, "Steam Dungeon Siege 2 v2.3"},
    {0xD4EE4A9F, "the GOG exe"},
    {0x790BFE9F, "Broken World"},
    {0x75112728, "the 2018 repack's Widescreen Fix"},
    {0xCA03370A, "an older Dungeon Siege 2 version (built-in id)"},
    {0xDE60C4EB, "an older Dungeon Siege 2 version (built-in id)"},
    {0x1A300219, "an older Dungeon Siege 2 version (built-in id)"},
    {0xAB123ABC, "a Broken World premade hero (built-in id)"},
};
bool g_acceptKnownEditions = true;
DWORD g_loggedCrcs[32];
int g_loggedCrcCount;

const Edition* FindEdition(DWORD crc) {
    for (const Edition& e : kEditions)
        if (e.id == crc) return &e;
    return nullptr;
}

// True the first time a CRC is logged (one line per CRC and run; the game checks every party file more than once).
bool FirstTime(DWORD crc) {
    for (int i = 0; i < g_loggedCrcCount; ++i)
        if (g_loggedCrcs[i] == crc) return false;
    if (g_loggedCrcCount < 32) g_loggedCrcs[g_loggedCrcCount++] = crc;
    return true;
}

// The game's own check accepted this CRC: name it in the log if it is a known edition.
void NoteKnown(DWORD crc) {
    if (const Edition* e = FindEdition(crc))
        if (FirstTime(crc)) ds2::log().Write("party content CRC %08lX: party made with %s", crc, e->name);
}

// The built-in table (when switched on) accepts this CRC.
bool AcceptEdition(DWORD crc) {
    if (!g_acceptKnownEditions) return false;
    const Edition* e = FindEdition(crc);
    if (!e) return false;
    if (FirstTime(crc)) ds2::log().Write("party content CRC %08lX accepted: party made with %s", crc, e->name);
    return true;
}

// [BrokenWorld] AcceptContentCrcs: the player's own additions.
bool AcceptExtraCrc(DWORD crc) {
    for (int i = 0; i < g_extraCrcCount; ++i)
        if (crc == g_extraCrcs[i]) {
            if (FirstTime(crc)) ds2::log().Write("party content CRC %08lX accepted (AcceptContentCrcs)", crc);
            return true;
        }
    return false;
}

void LoadSettings(const ds2::Ini& ini) {
    char list[256];
    ini.String("BrokenWorld", "AcceptContentCrcs", "", list, sizeof(list));
    char* ctx = nullptr;
    for (char* tok = strtok_s(list, ", ", &ctx); tok && g_extraCrcCount < 8; tok = strtok_s(nullptr, ", ", &ctx))
        g_extraCrcs[g_extraCrcCount++] = std::strtoul(tok, nullptr, 16);
    g_acceptKnownEditions = ini.Bool("BrokenWorld", "AcceptKnownEditions", true);
}

// --- Saves made with other game data: accepted in single player --------------------------------------------
// The content check is a list-visibility gate: a party made on other game data (retail DS2 data instead of the
// Steam v2.3 data, a data mod, another patch level) has another content CRC and silently disappears from the
// hero list. [BrokenWorld] AcceptAnySaveSinglePlayer (default on) accepts any CRC while playing single player
// (each unknown CRC is logged once); multiplayer keeps the known list, so the content check there is unchanged.
// "Single player" is read from the engine at the moment of the check, in this order:
//  - the Server object's first byte (IsMultiPlayer(): Server* at the pointer below) is set -> multiplayer;
//  - the WorldState (pointer below; +0x1c current, +0x24 pending eWorldState) is one of the ws_mp_* states
//    (33 mp_provider_select .. 44 mp_session_lost: provider/internet/LAN/match-maker pages, staging, MP hero
//    and map select, MP in-game) -> multiplayer. Pending counts too: the hero's party.ds2 is read while the
//    world loads the map, when current is a loading state and pending the target (tools/ds2state.py names).
//  - anything else (main menu, ws_sp_*, loading toward them) -> single player.
// The hero list is read before any Server exists, so the Server byte alone cannot tell the multiplayer hero page
// from the single player one; the WorldState does (SP hero page = ws_sp_character_select 23, MP = 39).
struct EngineState {
    DWORD worldStatePtr;   // address of the WorldState* global
    DWORD serverPtr;       // address of the Server* global
};
constexpr EngineState kBwEngine = {0xd015d8, 0xd01554};
constexpr EngineState kSteamEngine = {0xbcb21c, 0xbcb290};
constexpr int kFirstMpState = 33, kLastMpState = 44;
bool g_acceptAnySave;
bool g_checkHooked;       // the content check is hooked (live changes of the two Accept settings need it)
bool g_anySaveGuarded = true;   // GuardSteamParties ran (the Steam exe: only when AcceptAnySaveSinglePlayer was on at start-up)
EngineState g_engine;

bool InSinglePlayer() {
    bool single = true;
    __try {
        const BYTE* server = *reinterpret_cast<const BYTE* const*>(g_engine.serverPtr);
        if (server && *server) single = false;
        const BYTE* ws = *reinterpret_cast<const BYTE* const*>(g_engine.worldStatePtr);
        if (ws) {
            int cur = *reinterpret_cast<const int*>(ws + 0x1c), pend = *reinterpret_cast<const int*>(ws + 0x24);
            if ((cur >= kFirstMpState && cur <= kLastMpState) || (pend >= kFirstMpState && pend <= kLastMpState))
                single = false;
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        single = false;   // cannot tell: keep the strict check
    }
    return single;
}

// --- A party saved with other game data can name items this game does not have -----------------------------
// The party's content check runs inside the party.ds2 reader (Steam 0x41ee0e), right before it loads the members (member loader
// 0x4188bd, slots 0..5). A member file is one stream: the hero's own state, then every carried item as {flag byte 1, template
// name, four zero bytes, the item's own state}, with no length in front of an item's state; the game reads an item's state with
// the component list of its template. When that template does not exist (a data mod removed, another edition) the item is not
// made, its bytes stay unread, and every later read is out of step: the hero's AI component (0x852ead, orders by name) reads
// unrelated bytes as a string length (seen 0x01000000) and the stream read (0x408124, a memcpy that checks nothing against the
// stream size in read mode) runs off the end: access violation at 0x408184 (stack: member loader 0x4188bd -> GoDb::CreateFromTemplate
// 0x7f8685 -> 0x7f4551 -> component loop 0x873bf6 -> 0x852ead -> 0x41705c -> 0x408124). The same member data is parsed again when the
// world creates the hero (Continue, Next), so the crash is not only in the menu preview. The original never meets this: its content
// check hides every party of other data. Hypothesis (the stack is measured, the component order up to the AI one is not): the desync
// starts at the first item of the missing template.
// Fix (single player, parties accepted only through AcceptAnySaveSinglePlayer; g_foreignParty is set by the content check, the call
// that sits right before the member loads, and cleared by every other answer of it): the member state is searched for item records
// before the engine parses it, and a missing template stops the hero's creation (below). The party is then remembered by name:
// the party screen skips it, the main menu shows no 3D hero, and a request to load a world for it is dropped.
// Steam exe only: Broken World's own exe (2.30.0.4277) did not fault on the same kind of file (a Broken World hero with another
// content id and one item template renamed to a missing one: main menu and world load without an exception, tested 2026-11-03),
// and its party loader is protected code; nothing is hooked there.
bool g_foreignParty;
// The scan (below) runs only while a party's members are being made: inside the party load 0x420412 (g_loadDepth; the menu previews
// create the heroes there) and inside the world's party creation 0x82ccc1 (g_makeDepth, only when the party just loaded for real was
// foreign: g_pendingForeign). Outside these scopes every Go restored from a save or spawned from state passes untouched.
int g_loadDepth, g_makeDepth;
bool g_pendingForeign;

// True when an otherwise unknown content CRC is let through (single player and the setting on).
bool AcceptUnknownCrc(DWORD crc) {
    if (!g_acceptAnySave || !InSinglePlayer()) return false;
    if (FirstTime(crc)) ds2::log().Write("party content CRC %08lX: unknown game data, accepted in single player", crc);
    g_foreignParty = true;
    return true;
}

// Game functions used (Steam addresses; the prologues are checked before a hook goes in):
//  - party load 0x420412, __thiscall(GameSave*, gpwstring* partyName, bool preview) -> bool: the menus call it with preview=1 (the 3D
//    hero), the world load with preview=0; names the party for the logs and the verdicts;
//  - party.ds2 reader 0x41ee0e, __thiscall(const BYTE* data, int size, bool preview) -> bool: its data is the party's identity (a
//    checksum of the file; a party saved again is looked at afresh);
//  - WorldState::Request 0x7aadd6, __thiscall(eWorldState, double): 7 = load_map, 12 = loading_save_game.
// A party that cannot be made is never given to the world: after the creation fails inside the world load the engine goes on without a
// hero (measured with the reader returning failure: a default hero "Kendrick" in the world, and a later save would overwrite the
// party), so the request to load a world for a party on the list (Continue, Start; the name is GameSave+0x30 or the active party at
// UIFrontend helper+4) is dropped: the player stays in the menu, one log line says why. The party screen (0x449d1b) skips a party
// whose preview load reports failure (measured) but dereferences a null preview list when it reports success without a hero, so a
// party on the list answers "not loaded" to every preview load.
using LoadParty_t = int(__fastcall*)(void* self, void* edx, void* name, int preview);
using ReadParty_t = int(__fastcall*)(void* self, void* edx, const BYTE* data, int size, int preview);
using Request_t = int(__fastcall*)(void* self, void* edx, int state, double delay);
LoadParty_t g_loadParty;
ReadParty_t g_readParty;
Request_t g_request;
constexpr DWORD kSteamLoadParty = 0x420412, kSteamReadParty = 0x41ee0e, kSteamRequest = 0x7aadd6;
constexpr BYTE kLoadPartyBytes[] = {0x55, 0x8B, 0xEC, 0x56, 0x8B, 0xF1, 0x83, 0x3E, 0x00};   // push ebp; mov ebp,esp; push esi; mov esi,ecx; cmp [esi],0
constexpr BYTE kReadPartyBytes[] = {0x55, 0x8B, 0xEC, 0x83, 0xEC, 0x78, 0x8B, 0x45, 0x08};   // push ebp; mov ebp,esp; sub esp,0x78; mov eax,[ebp+8]
constexpr BYTE kRequestBytes[] = {0x55, 0x8B, 0xEC, 0x83, 0xEC, 0x14, 0x83, 0x65, 0xFC, 0x00};   // ...; sub esp,0x14; and [ebp-4],0
constexpr DWORD kSteamGameSave = 0xbcb224, kSteamFrontend = 0xbcb228;   // GameSave* (+0x30: party name), UIFrontend helper (+4: active party name)
constexpr int kWsLoadMap = 7, kWsLoadingSaveGame = 12;
using MakeParty_t = int*(__fastcall*)(void* self, void* edx, int arg);
MakeParty_t g_makeParty;
constexpr DWORD kSteamMakeParty = 0x82ccc1;   // Player party creation, __thiscall(Player*, char): makes the hero and members from the stored member data
constexpr BYTE kMakePartyBytes[] = {0x55, 0x8B, 0xEC, 0x81, 0xEC, 0x38, 0x01, 0x00, 0x00};   // push ebp; mov ebp,esp; sub esp,0x138

struct BrokenParty {
    char name[64];
    DWORD id;
};
char g_partyName[64];        // the party being loaded (set by the load, read by the reader and the member guard)
DWORD g_partyId;             // checksum of its party.ds2
BrokenParty g_broken[16];    // parties whose member could not be read in a preview (this run)
int g_brokenCount;

DWORD Checksum(const BYTE* data, int size) {
    DWORD h = 2166136261u;   // FNV-1a
    for (int i = 0; i < size; ++i) h = (h ^ data[i]) * 16777619u;
    return h ? h : 1;
}

int FindBroken(const char* name) {
    for (int i = 0; i < g_brokenCount; ++i)
        if (_stricmp(g_broken[i].name, name) == 0) return i;
    return -1;
}

void ForgetBroken(int i) {
    g_broken[i] = g_broken[--g_brokenCount];
}

// The text, as UTF-8, of a game wide string (the party names are gpwstring: the first word is the pointer to UTF-16 text)
// at `p`; "" when unreadable.
void StringAt(const void* p, char* out, size_t cap) {
    out[0] = 0;
    __try {
        const wchar_t* text = p ? *static_cast<const wchar_t* const*>(p) : nullptr;
        if (text && WideCharToMultiByte(CP_UTF8, 0, text, -1, out, static_cast<int>(cap), nullptr, nullptr) == 0) out[0] = 0;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        out[0] = 0;
    }
}

void ArmRequestGuard();

// Remember the party being loaded as one whose members cannot be read; true the first time.
bool MarkBroken() {
    if (FindBroken(g_partyName) >= 0 || g_brokenCount >= 16) return false;
    strcpy_s(g_broken[g_brokenCount].name, g_partyName);
    g_broken[g_brokenCount++].id = g_partyId;
    ArmRequestGuard();
    return true;
}

// GoDb::CreateFromTemplate 0x7f8685, __thiscall(GoCloneReq*, const char* template, Goid* zero, const BYTE* state, int stateLen) -> Goid;
// the member loader's preview and the world's party creation (0x82ccc1) both make the hero from the member file through it. The
// state is parsed inside (0x7f4551 -> component list 0x873bf6) after the engine has opened a "constructing" record (the GoDb's
// per-thread context at +0x2b8/+0x2bc, a name registration, a critical section): a fault in the middle leaves all of it open, so
// later creations return "invalid" and the party screen finds no preview (measured: the first preview after a caught fault is
// empty). The parse therefore must not be started on state it cannot finish. Before it, for a party of other game data, the state
// is searched for item records and each item's template is asked of ContentDb::DoesTemplateExist (0x7b735c). An item record is
// {flag byte 1, u32 length, template name, four zero bytes, ...} (member_0.ds2 of a Steam hero: ring_tutorial, amulet_tutorial,
// amr_bdy_merc ... each so); the name must be 3..47 identifier characters. A missing template -> the creation answers "invalid"
// (the sentinel the engine uses for a failed creation, 0xbe3144; the member loader then registers no preview).
using CreateFromTemplate_t = DWORD(__fastcall*)(void* self, void* edx, void* req, const char* tmpl, void* zero, const BYTE* state, int stateLen);
CreateFromTemplate_t g_createFromTemplate;
constexpr DWORD kSteamCreate = 0x7f8685, kSteamInvalidGoid = 0xbe3144, kSteamContentDb = 0xbcb220, kSteamDoesTemplateExist = 0x7b735c;
constexpr BYTE kCreateBytes[] = {0x55, 0x8B, 0xEC, 0x83, 0xEC, 0x54, 0xA1, 0x40, 0x8B, 0xBC, 0x00, 0x53};   // ...; sub esp,0x54; mov eax,[cookie]; push ebx
constexpr BYTE kDoesTemplateExistBytes[] = {0x55, 0x8B, 0xEC, 0x83, 0xEC, 0x10, 0x83, 0x65, 0xF8, 0x00};
DWORD g_invalidGoidAddr, g_contentDbAddr, g_doesTemplateExist;

bool TemplateExists(const char* name) {
    using Does_t = bool(__thiscall*)(void* self, const char* name);
    void* db = *reinterpret_cast<void**>(g_contentDbAddr);
    return db && reinterpret_cast<Does_t>(g_doesTemplateExist)(db, name);
}

// First item record in `state` whose template does not exist ("" -> none).
bool FindMissingItem(const BYTE* state, int n, char* missing, size_t cap) {
    __try {
        for (int i = 0; i + 9 <= n; ++i) {
            if (state[i] != 1) continue;
            DWORD len = *reinterpret_cast<const DWORD*>(state + i + 1);
            if (len < 3 || len > 47 || i + 5 + static_cast<int>(len) + 4 > n) continue;
            const BYTE* name = state + i + 5;
            bool ident = true;
            for (DWORD k = 0; k < len && ident; ++k)
                ident = (name[k] >= 'a' && name[k] <= 'z') || (name[k] >= 'A' && name[k] <= 'Z') || (name[k] >= '0' && name[k] <= '9') || name[k] == '_';
            if (!ident || *reinterpret_cast<const DWORD*>(name + len) != 0) continue;
            char tmpl[48];
            memcpy(tmpl, name, len);
            tmpl[len] = 0;
            if (!TemplateExists(tmpl)) {
                strcpy_s(missing, cap, tmpl);
                return true;
            }
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
    return false;
}

DWORD __fastcall GuardedCreate(void* self, void* edx, void* req, const char* tmpl, void* zero, const BYTE* state, int stateLen) {
    char missing[48];
    const bool scan = (g_loadDepth > 0 && g_foreignParty) || (g_makeDepth > 0 && g_pendingForeign);
    if (scan && state && stateLen > 0 && FindMissingItem(state, stateLen, missing, sizeof(missing))) {
        if (MarkBroken()) {
            ds2::log().Write("party \"%s\" (other game data): the item template \"%s\" of %s does not exist in this game: no 3D preview, "
                             "and the party will not be loaded (its saved state cannot be read past that item)", g_partyName, missing,
                             tmpl ? tmpl : "a member");
        }
        return *reinterpret_cast<DWORD*>(g_invalidGoidAddr);
    }
    return g_createFromTemplate(self, edx, req, tmpl, zero, state, stateLen);
}

int* __fastcall GuardedMakeParty(void* self, void* edx, int arg) {
    ++g_makeDepth;
    int* r = g_makeParty(self, edx, arg);
    --g_makeDepth;
    g_pendingForeign = false;
    return r;
}

int __fastcall GuardedLoadParty(void* self, void* edx, void* name, int preview) {
    StringAt(name, g_partyName, sizeof(g_partyName));
    g_foreignParty = false;
    ++g_loadDepth;
    int ok = g_loadParty(self, edx, name, preview);
    --g_loadDepth;
    g_pendingForeign = !preview && g_foreignParty;   // a real load: the world makes the hero from this party next
    g_foreignParty = false;
    // The party screen (0x449d1b) reads the first preview hero right after a successful preview load and dereferences a null one:
    // a party without a preview hero must report "not loaded" there (that screen then skips the 3D view and keeps the name).
    if (ok && preview && FindBroken(g_partyName) >= 0) return 0;
    return ok;
}

int __fastcall GuardedReadParty(void* self, void* edx, const BYTE* data, int size, int preview) {
    g_partyId = Checksum(data, size);
    g_foreignParty = false;
    int i = FindBroken(g_partyName);
    if (i >= 0 && g_broken[i].id != g_partyId) ForgetBroken(i);   // saved again since: look at it afresh
    return g_readParty(self, edx, data, size, preview);
}

// The game's own message box of the front end (what Continue shows for "You must have a party active in order to continue", 0x4103c6):
// manager = *(*0xbcb2d0 + 0x108); button list ctor 0x752850 (1 = one button, event "OK"); show 0x752300 (manager, buttons, "$MSG$..." text).
void ShowBlockedMessage() {
    static DWORD last = 0;
    DWORD now = GetTickCount();
    if (last && now - last < 1500) return;   // one request may come twice
    last = now;
    using StrCtor_t = void*(__fastcall*)(void* self, void* edx, const char* s);
    using StrDtor_t = void(__fastcall*)(void* self);
    using Buttons_t = void*(__fastcall*)(void* self, void* edx, int type, void* event, void* empty);
    using Show_t = void(__fastcall*)(void* mgr, void* edx, void* buttons, void* text, int zero);
    using VecDtor_t = void(__stdcall*)(void* array, int size, int count, void* dtor);
    constexpr DWORD kFrontend = 0xbcb2d0, kStrCtor = 0x404829, kStrDtor = 0x4016c5, kButtons = 0x752850, kShow = 0x752300, kVecDtor = 0x40f53a, kEmpty = 0xbbea78;
    void* manager = nullptr;
    __try {
        void* frontend = *reinterpret_cast<void**>(kFrontend);
        manager = frontend ? *reinterpret_cast<void**>(static_cast<BYTE*>(frontend) + 0x108) : nullptr;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
    if (!manager) return;
    char* ev = nullptr;
    char* text = nullptr;
    alignas(8) BYTE buttons[0x30] = {};
    reinterpret_cast<StrCtor_t>(kStrCtor)(&ev, nullptr, "OK");
    reinterpret_cast<Buttons_t>(kButtons)(buttons, nullptr, 1, &ev, reinterpret_cast<void*>(kEmpty));
    reinterpret_cast<StrDtor_t>(kStrDtor)(&ev);
    reinterpret_cast<StrCtor_t>(kStrCtor)(&text, nullptr, "$MSG$This hero was made with other game data and uses items this game does not have, so it cannot be loaded.");
    reinterpret_cast<Show_t>(kShow)(manager, nullptr, buttons, &text, 0);
    reinterpret_cast<StrDtor_t>(kStrDtor)(&text);
    reinterpret_cast<VecDtor_t>(kVecDtor)(buttons + 4, 4, 5, reinterpret_cast<void*>(kStrDtor));
}

int __fastcall GuardedRequest(void* self, void* edx, int state, double delay) {
    if ((state == kWsLoadMap || state == kWsLoadingSaveGame) && g_brokenCount) {
        char save[64], active[64];
        StringAt(reinterpret_cast<BYTE*>(*reinterpret_cast<void**>(kSteamGameSave)) + 0x30, save, sizeof(save));
        StringAt(reinterpret_cast<BYTE*>(*reinterpret_cast<void**>(kSteamFrontend)) + 4, active, sizeof(active));
        if (FindBroken(save) >= 0 || FindBroken(active) >= 0) {
            ds2::log().Write("party \"%s\" is not loaded: its members cannot be read (items of templates this game does not have, "
                             "party made with other game data); choose another party", FindBroken(save) >= 0 ? save : active);
            ShowBlockedMessage();
            return 0;
        }
    }
    return g_request(self, edx, state, delay);
}

// WorldState::Request is also detoured by DS2Multiplayer (the news banner), which loads after this plugin and takes the plain
// Detour. So the load stop is put in only when a party first turns out unreadable (long after every plugin has loaded), behind
// whatever detour is there: DetourOrChain.
void ArmRequestGuard() {
    static bool armed = false;
    if (armed) return;
    armed = true;
    g_request = static_cast<Request_t>(ds2::DetourOrChain(kSteamRequest, kRequestBytes, sizeof(kRequestBytes),
                                                          reinterpret_cast<void*>(GuardedRequest), "Steam: no world load for a party that cannot be read"));
}

template <class F>
F HookParty(DWORD site, const BYTE* expect, size_t len, void* hook, const char* what) {
    return static_cast<F>(ds2::Detour(site, expect, len, hook, what));
}

// Steam exe: the member guard, the party identity and the load stop.
void GuardSteamParties() {
    if (std::memcmp(reinterpret_cast<void*>(kSteamDoesTemplateExist), kDoesTemplateExistBytes, sizeof(kDoesTemplateExistBytes)) == 0) {
        g_invalidGoidAddr = kSteamInvalidGoid;
        g_contentDbAddr = kSteamContentDb;
        g_doesTemplateExist = kSteamDoesTemplateExist;
        g_createFromTemplate = HookParty<CreateFromTemplate_t>(kSteamCreate, kCreateBytes, sizeof(kCreateBytes),
                                                               reinterpret_cast<void*>(GuardedCreate), "Steam: no hero creation from a member file that names missing item templates");
    } else {
        ds2::log().Write("SKIP Steam: ContentDb::DoesTemplateExist not found (different exe?)");
    }
    g_makeParty = HookParty<MakeParty_t>(kSteamMakeParty, kMakePartyBytes, sizeof(kMakePartyBytes),
                                         reinterpret_cast<void*>(GuardedMakeParty), "Steam: party creation scope for the item check");
    g_loadParty = HookParty<LoadParty_t>(kSteamLoadParty, kLoadPartyBytes, sizeof(kLoadPartyBytes),
                                         reinterpret_cast<void*>(GuardedLoadParty), "Steam: party load names the party");
    g_readParty = HookParty<ReadParty_t>(kSteamReadParty, kReadPartyBytes, sizeof(kReadPartyBytes),
                                         reinterpret_cast<void*>(GuardedReadParty), "Steam: party.ds2 read identifies the party");
}

void RehookContentCheck() {
    auto slot = reinterpret_cast<DWORD*>(kBwContentCheckSlot);
    DWORD mine = reinterpret_cast<DWORD>(BwContentCheck), now = *slot;
    if (now == mine) return;
    g_bwContentCheck = reinterpret_cast<ContentCheck_t>(now);
    DWORD old;
    if (!VirtualProtect(slot, 4, PAGE_EXECUTE_READWRITE, &old)) return;
    InterlockedCompareExchange(reinterpret_cast<volatile LONG*>(slot), static_cast<LONG>(mine), static_cast<LONG>(now));
    VirtualProtect(slot, 4, old, &old);
}

bool __fastcall BwContentCheck(void* self, void* edx, DWORD crc) {
    g_foreignParty = false;
    bool known = g_bwContentCheck(self, edx, crc);
    RehookContentCheck();
    if (known) {
        NoteKnown(crc);
        return true;
    }
    if (AcceptEdition(crc) || AcceptExtraCrc(crc) || AcceptUnknownCrc(crc)) return true;
    ds2::log().Write("Broken World: party content CRC %08lX not accepted", crc);
    return false;
}

void AcceptSteamContentCrc(const ds2::Ini& ini) {
    LoadSettings(ini);
    g_acceptAnySave = ini.Bool("BrokenWorld", "AcceptAnySaveSinglePlayer", true);
    g_engine = kBwEngine;
    if (std::memcmp(reinterpret_cast<const void*>(kBwContentCheckStub), kBwContentCheckStubBytes,
                    sizeof(kBwContentCheckStubBytes)) != 0) {
        ds2::log().Write("SKIP Broken World: content CRC check stub not found (different exe?)");
        return;
    }
    DWORD orig = *reinterpret_cast<const DWORD*>(kBwContentCheckSlot);
    g_bwContentCheck = reinterpret_cast<ContentCheck_t>(orig);
    ds2::PatchPointer(kBwContentCheckSlot, orig, reinterpret_cast<void*>(BwContentCheck),
                      "Broken World: accept the known editions' content ids for imported parties");
    g_checkHooked = true;
}

// The Steam exe hides foreign-data parties the same way: its content check (0x4139d0, __stdcall(crc) -> bool,
// the content id or three constants at 0xbbeb58) gates the party_info.ds2 and party.ds2 readers (0x41c513,
// 0x41ee0e). Only matters when the Steam game itself runs ([BrokenWorld] Launch=off, Shift, no Broken World
// folder). Same setting, same single player test.
constexpr DWORD kSteamContentCheck = 0x4139d0;
constexpr BYTE kSteamContentCheckBytes[] = {0x55, 0x8B, 0xEC, 0x8B, 0x0D, 0x4C, 0xB2, 0xBC, 0x00};
using SteamContentCheck_t = bool(WINAPI*)(DWORD crc);   // the game returns a bool in AL only
SteamContentCheck_t g_steamContentCheck;

bool WINAPI SteamContentCheck(DWORD crc) {
    g_foreignParty = false;
    if (g_steamContentCheck(crc)) {
        NoteKnown(crc);
        return true;
    }
    return AcceptEdition(crc) || AcceptExtraCrc(crc) || AcceptUnknownCrc(crc);
}


}  // namespace

void AcceptAnySaveSteam(const ds2::Ini& ini) {
    LoadSettings(ini);
    g_acceptAnySave = ini.Bool("BrokenWorld", "AcceptAnySaveSinglePlayer", true);
    g_engine = kSteamEngine;
    if (!g_acceptKnownEditions && !g_extraCrcCount && !g_acceptAnySave) return;
    if (g_acceptAnySave) GuardSteamParties();
    g_anySaveGuarded = g_acceptAnySave;
    g_steamContentCheck = static_cast<SteamContentCheck_t>(
        ds2::Detour(kSteamContentCheck, kSteamContentCheckBytes, sizeof(kSteamContentCheckBytes),
                    reinterpret_cast<void*>(SteamContentCheck), "Steam: accept parties made with the known editions' data (single player: any data)"));
    g_checkHooked = g_steamContentCheck != nullptr;
}

void ImportSteamParties(const ds2::Ini& ini) {
    AcceptSteamParties(ini);        // a no-op after BindSlots (it already wrote 0x3e to the party-format slot)
    AcceptSteamContentCrc(ini);     // wraps the (now pre-bound) content-CRC slot
}

// A setting changed while the game runs (the in-game settings page, DS2RevivalUI.asi; docs/handoff/live-settings-audit.md).
// 1 = applied now, 0 = not a live setting of this plugin, -1 = a restart is needed (the check it drives was not hooked at start-up).
// Both flags are read at each party check.
int ApplySaveSetting(const char* section, const char* key, const char* value) {
    if (!section || !key || !value || _stricmp(section, "BrokenWorld") != 0) return 0;
    const bool on = std::atoi(value) != 0;
    if (!_stricmp(key, "AcceptKnownEditions")) {
        if (!g_checkHooked) return -1;
        g_acceptKnownEditions = on;
    } else if (!_stricmp(key, "AcceptAnySaveSinglePlayer")) {
        if (!g_checkHooked || (on && !g_anySaveGuarded)) return -1;
        g_acceptAnySave = on;
    } else if (!_stricmp(key, "AcceptSteamParties")) {   // Broken World only (brokenworld.cpp answers for the Steam exe)
        if (!SetSteamParties(on)) return -1;
    } else {
        return 0;
    }
    ds2::log().Write("brokenworld: %s changed live to %d", key, on ? 1 : 0);
    return 1;
}


}  // namespace bw
