// See mmo.h.
#define _CRT_SECURE_NO_WARNINGS
#include "mmo.h"
#include "awake.h"
#include "character.h"
#include "chat.h"
#include "fair.h"
#include "companions.h"
#include "engine.h"
#include "ghost.h"
#include "people.h"
#include "realm.h"
#include "shared.h"
#include "storage.h"
#include "story.h"
#include "world.h"
#include "../common/d3dhub.h"
#include "../common/menubox.h"
#include <cmath>
#include <algorithm>
#include <cstring>

namespace mmo {
namespace {

enum Stage { Off, SigningIn, Choosing, Fetching, ToMenu, Loading, World, Leaving };
const char* const kStageName[] = {"off", "signing in", "choosing a character", "fetching the character", "to the menu", "loading", "in the world", "leaving"};
Stage g_stage = Off;
LONGLONG g_since;            // when the stage began
int g_step;                  // within a stage
bool g_failed;
std::string g_host;          // the world service
int g_port;
int g_saveMinutes;
std::vector<world::Msg> g_early;      // events and the clock which come before the world is loaded, and events during a defeat, a cutscene or a teleport
bool g_clock;                // the world's time of day instead of the game's own
std::string g_name;          // the party that is played (its hero's name)
uint32_t g_profile;

void Go(Stage s) {
    ds2::log().Write("mmo: %s -> %s (world state %d)", kStageName[g_stage], kStageName[s], eng::WorldState());
    g_stage = s;
    if (s == SigningIn || s == Off) g_early.clear();
    g_step = 0;
    g_since = eng::Ticks();
}
double InStage() { return eng::SecondsSince(g_since); }

// ---- the button -------------------------------------------------------------------------------------------------------------------
// The Multiplayer page is the interface "multiplayer_provider": three bars and a box that explains the one under the mouse. A fourth bar is cloned from the
// GameSpy bar; the four share the space of the three (bars of 46 to 48 units become 38 high).
constexpr const char* kPage = "multiplayer_provider";
constexpr const char* kTpl = "ui:interfaces:frontend:multiplayer_provider:multiplayer_provider:";
constexpr const char* kButton = "button_mmo";
constexpr const char* kDesc = "desc_gamespy";   // the box text of the GameSpy bar also shows ours (a clone of it draws both texts, one over the other)
constexpr const char* kAbout = "Beta: new, may go wrong. Tell us how it goes: dsii.uk/beta. Meet the players who are in the online world now, with a copy of a character from your GameSpy Vault or with a new one. The original stays as it is.";
void* g_page;                // the interface the button was made in
bool g_offer, g_four;        // the switch of Options > Revival; the page has four bars now
struct Bar { int bar[4], text[4]; } g_own[3];          // where the page's own three bars and their words are (left, top, right, bottom)

// Players with different FuBi digests cannot play ordinary multiplayer games together. Without functions of our own it is the game's own number (284095B4, one
// module, base game v2.3). 0x9a4fc9 gives {0x10, 0x10000, digest, modules}.
void LogDigest() {
    static bool told = false;
    uint32_t spec[5] = {};
    if (told) return;
    told = true;
    eng::At<void*(__cdecl*)(void*)>(0x9a4fc9)(spec);
    ds2::log().Write("mmo: FuBi sync digest %08X, %u module(s)", spec[2], spec[3]);
}

// The bars where they have to be: four with ours, or the page's own three as they were. A window that was made is not taken away again, only hidden: the page keeps it as long as it lives.
void Arrange(bool four) {
    static const char* const bars[] = {"button_network", "button_internet", "button_gamespy", kButton};
    void* const b = eng::Find(kButton, kPage);
    void* box = eng::Find("window_0", kPage);                            // what begins under the bars: the frame of the explaining text, in Broken World the text itself
    if (!box) box = eng::Find(kDesc, kPage);
    void* const first = eng::Find(bars[0], kPage);                       // stands in the same place either way, and moves with the page when the size of the screen changes
    const int l = eng::X(first), top = eng::Y(first), r = l + eng::W(first), dx = l - g_own[0].bar[0], dy = top - g_own[0].bar[1];
    const int pitch = std::min(g_own[0].bar[3] - g_own[0].bar[1] + 1, (eng::Y(box) - 3 - top) / 4), bar = pitch - 1;
    for (int i = 0; i < (four ? 4 : 3); ++i) {
        void* w = eng::Find(bars[i], kPage);
        void* t = eng::ChildOf(kPage, w);
        const int y = top + pitch * i;
        if (four) { eng::Rect(w, l, y, r, y + bar); eng::Rect(t, l, y + bar / 4, r, y + bar); continue; }
        const Bar& o = g_own[i];
        eng::Rect(w, o.bar[0] + dx, o.bar[1] + dy, o.bar[2] + dx, o.bar[3] + dy);
        eng::Rect(t, o.text[0] + dx, o.text[1] + dy, o.text[2] + dx, o.text[3] + dy);
    }
    eng::Visible(b, four);
    eng::Visible(eng::ChildOf(kPage, b), four);
    g_four = four;
    ds2::log().Write("mmo: button %s: bars of %d at %d, %d apart", four ? "made" : "taken away", bar, top, pitch);
}

void MakeButton() {
    void* page = eng::FindInterface(kPage);
    if (!page) { g_page = nullptr; return; }
    if (void* b = eng::Find(kButton, kPage)) {
        if (page == g_page && g_four != g_offer) Arrange(g_offer);
        g_page = page;
        return;
    }
    if (!g_offer) return;
    g_page = page;
    void* b = eng::Create(kPage, (std::string(kTpl) + "button_gamespy").c_str(), kButton);
    if (!b || !eng::ClearActions(b, eng::kMsgPress) || !eng::AddAction(b, eng::kMsgPress, "notify(mmo_open)")) {
        ds2::log().Write("FAIL mmo: the menu button could not be made (%p)", b);
        g_failed = true;
        return;
    }
    eng::AddAction(b, eng::kMsgRollOver, "notify(mmo_over)");      // after the GameSpy bar's own action, which lights the bar up and shows the GameSpy text
    eng::AddAction(b, eng::kMsgRollOff, "notify(mmo_off)");
    for (const char* n : {"button_network", "button_internet", "button_gamespy"}) eng::AddAction(eng::Find(n, kPage), eng::kMsgPress, "notify(mmo_other)");
    int i = 0;
    for (const char* n : {"button_network", "button_internet", "button_gamespy"}) {
        void* const w = eng::Find(n, kPage), *const t = eng::ChildOf(kPage, w);
        Bar& o = g_own[i++];
        for (auto [from, to] : {std::pair<void*, int*>{w, o.bar}, {t, o.text}}) {
            to[0] = eng::X(from), to[1] = eng::Y(from);
            to[2] = to[0] + eng::W(from), to[3] = to[1] + eng::H(from);
        }
    }
    eng::Text(eng::ChildOf(kPage, b), "MMO (Beta)");
    Arrange(true);
    LogDigest();
}

void Sound(const char* name) {
    static auto play = eng::Export<void(__thiscall*)(void*, const char*)>("?PlayFrontendSound@UIFrontend@@QAEXPBD@Z");
    if (play && eng::Frontend()) play(eng::Frontend(), name);
}

// DS2 Revival up to 1.6.4 can freeze an AMD card at the second visit in one session: its contact shadows copy the depth of a frame in which nothing was drawn (fixed in mods/postfx/post.cpp,
// WorldDone). A DS2Graphics that knows this has the line it logs then in its data, which is what is looked for, as no version number tells it in every build.
bool g_amd;
std::string g_settings;      // DS2Revival.ini
bool Freezes() {
    BYTE* base = reinterpret_cast<BYTE*>(GetModuleHandleA("DS2Graphics.asi"));
    if (!base || !g_amd) return false;
    char ao[16];
    ds2::Ini(g_settings.c_str()).String("Graphics", "SSAO", "on", ao, sizeof(ao));
    if (!_stricmp(ao, "off") || !std::strcmp(ao, "0")) return false;
    static const char kFixed[] = "a world frame with nothing drawn in it";
    const auto* nt = reinterpret_cast<IMAGE_NT_HEADERS*>(base + reinterpret_cast<IMAGE_DOS_HEADER*>(base)->e_lfanew);
    const IMAGE_SECTION_HEADER* sec = IMAGE_FIRST_SECTION(nt);
    for (int i = 0; i < nt->FileHeader.NumberOfSections; ++i, ++sec) {
        if (!(sec->Characteristics & IMAGE_SCN_CNT_INITIALIZED_DATA) || (sec->Characteristics & IMAGE_SCN_MEM_DISCARDABLE)) continue;
        const char* from = reinterpret_cast<const char*>(base + sec->VirtualAddress), *to = from + sec->Misc.VirtualSize;
        if (std::search(from, to, kFixed, kFixed + sizeof(kFixed) - 1) != to) return false;
    }
    return true;
}

void Open() {
    static auto go = eng::Export<void(__thiscall*)(void*)>("?TransitionToMPGamespy@UIFrontend@@QAEXXZ");
    if (g_failed) { eng::Message("Something went wrong in the online world. Start the game again to enter it."); return; }
    if (g_stage == Leaving) { eng::Message("Your character is still being saved. Try again in a moment."); return; }
    static bool told;
    if (!told && (told = true, Freezes())) {
        ds2::log().Write("mmo: this DS2Graphics can freeze an AMD card at the second visit; the player was told");
        eng::Message("With this DS2 Revival the game can freeze on AMD graphics cards at your second visit. Update it, or turn off Contact shadows on its Graphics page.");
        return;
    }
    if (g_stage == SigningIn) Go(Off);                             // the sign-in was closed before
    if (!go || g_stage != Off) return;
    Sound("frontend_main_menu_button");
    Go(SigningIn);
    character::EmptyLobby();
    storage::Use(true);
    go(eng::Frontend());
}

// A word at the first way in: what the player may expect, and that we would like to hear from them. It stands in front of the sign-in. Once per PC: the save folder remembers the number of
// the text, and another number shows it again to everybody.
constexpr int kWelcomeNo = 1;
constexpr wchar_t kWelcomeTitle[] = L"The MMO is an experiment";
constexpr wchar_t kWelcome[] =
    L"It is brand new, hardly tested, and made for fun. Things will go wrong, and progress may get lost.\n\n"
    L"You play with a copy, so your own characters stay as they are.\n\n"
    L"Please tell us how it goes, good or bad: dsii.uk/beta";
void Welcome() {
    static bool done;
    if (done || !eng::InterfaceVisible("gamespy_profile_signin")) return;
    done = true;
    const std::string file = character::Folder() + "welcome.txt";
    int seen = 0;
    if (FILE* f = std::fopen(file.c_str(), "r")) { if (std::fscanf(f, "%d", &seen) != 1) seen = 0; std::fclose(f); }
    if (seen >= kWelcomeNo) return;
    const bool shown = ds2::menubox::Show(kWelcomeTitle, kWelcome);
    ds2::log().Write(shown ? "mmo: welcome box shown" : "mmo: FAIL no welcome box here");
    if (!shown) return;
    if (FILE* f = std::fopen(file.c_str(), "w")) { std::fprintf(f, "%d\n", kWelcomeNo); std::fclose(f); }
}

bool Character(const char* m);
bool Exiting(const char* m);

bool Message(const char* m) {
    if (!std::strcmp(m, "mmo_open")) { Open(); return true; }
    if (!std::strcmp(m, "mmo_over") || !std::strcmp(m, "mmo_off")) {
        const bool over = m[5] == 'v';
        static std::string own;      // the GameSpy bar's text, put back when the mouse leaves our bar
        if (void* d = eng::Find(kDesc, kPage)) {
            if (own.empty()) own = eng::Utf8(static_cast<BYTE*>(d) + 0x1dc);
            eng::BoxText(kDesc, kPage, over ? kAbout : own);
            eng::Visible(d, over);
        }
        return true;
    }
    if (!std::strcmp(m, "mmo_other")) { if (g_stage == SigningIn) Go(Off); storage::Use(false); return true; }
    if (g_stage != Off) ds2::log().Detail("mmo: message %s", m);
    return g_stage == Choosing ? Character(m) : g_stage == World && Exiting(m);
}

// ---- the character ------------------------------------------------------------------------------------------------------------------
// The lobby object (slot 0xbcb3d0) owns the game's own Party Selection; the peer link (slot 0xbcb2c4) says whether the list of parties has arrived.
constexpr DWORD kLobby = 0xbcb3d0, kPeerLink = 0xbcb2c4, kShowParties = 0x4db326, kMultiplayer = 0xbcb30c, kMultiplayerMain = 0x4e23e6, kProfile = 0xbcb228, kSetActive = 0x40ff70,
                kGame = 0xbcb250, kLoadParty = 0x430cf8, kContinue = 0x430ce3, kGameSave = 0xbcb224, kSaveParty = 0x420b8e, kContinuePanel = 0x44b24f, kPartyBar = 0xbcb268;
constexpr const char* kParties = "profile_party_select";

bool VaultListed() {
    void* link = eng::Slot<void*>(kPeerLink);
    return link && (*reinterpret_cast<bool(__thiscall***)(void*)>(link))[8](link);
}
std::string Selected() {
    BYTE* lobby = eng::Slot<BYTE*>(kLobby);
    return lobby ? eng::Utf8(lobby + (eng::Bw() ? 0x58 : 0x44)) : "";
}

character::NewHero g_new;    // instead of a file: a hero that was just made (its name is empty otherwise)
bool g_making;               // the creation page was confirmed
bool g_respawn;              // the respawn place has been looked at
bool g_saveSoon;             // a new hero's first save, which gives it its place among the player's characters, and one that the player asks for do not wait for the next one
world::Bytes g_party;        // the party file the world is entered with
world::Hash g_from;          // what the service holds: the next save grows from it
world::Hash g_sent;          // the save the service is asked about now (zero: none)
world::Bytes g_sentData;
LONGLONG g_sentAt, g_lastSave, g_lastPlace;
unsigned g_signings;
character::Place g_place;
std::string g_lastRegion, g_shown, g_nowRegion;
LONGLONG g_nowSince;

// What the service tells the player: the chat line of the game.
std::string Plural(unsigned n, const char* one, const char* many) { return std::to_string(n) + " " + (n == 1 ? one : many); }
void ChatLine(world::In& in) {
    const unsigned channel = in.U8();
    in.U32();
    const std::string name = in.S8(), text = in.S16();
    if (!in.bad) chat::Show((channel ? "[World] " : "") + name + ": " + text, channel ? chat::kWorld : chat::kSpeech);
}
void Notice(world::In& in) {
    const unsigned kind = in.U8();
    const std::string text = in.S16();
    if (!in.bad) chat::Show(text, kind == 3 ? chat::kEvent : chat::kInfo);
}
// The bar of the party's portraits: a hero from multiplayer has a layout stored for it that leaves the frames of five companions open that are not there. The game builds
// the bar again, and hides the empty frames, when the number of members (+0x80) is another one than it remembers (0x4b32f6). Only for a fresh
// world: a character that comes back with its story keeps the layout that the player gave the bar.
bool g_freshWorld;
void PartyBar() {
    if (char* bar = eng::Slot<char*>(kPartyBar)) *reinterpret_cast<int*>(bar + 0x80) = -1;
}

bool g_greeted;
void RegionInfo(world::In& in) {
    in.S8();
    const std::string first = in.S8();
    in.U32();
    const unsigned flags = in.U8(), here = in.U16(), known = in.U16(), yours = in.U16();
    if (in.bad) return;
    if (!g_greeted) chat::Show("You are in the online world. Press Enter to talk to the players around you; /w in front of the text reaches everyone, /who lists the players.", chat::kInfo);
    g_greeted = true;
    if (flags & 1) chat::Show(g_shown + ": you are the first player to come here.", chat::kInfo);
    else if (flags & 2) chat::Show(g_shown + ": " + first + " was the first player here. You know " + std::to_string(yours) + " of the " + Plural(known, "place", "places") + " that players have found.", chat::kInfo);
    if (here > 1) chat::Show(Plural(here - 1, "other player is", "other players are") + " here.", chat::kInfo);
}

// Out of the lobby (also ends the GameSpy session: the world service has its own by now) or back to the page with the bars, and no longer on the way in.
void BackToPage() {
    if (void* mp = eng::Slot<void*>(kMultiplayer)) eng::At<void(__thiscall*)(void*)>(kMultiplayerMain)(mp);
}
void Abandon(const std::string& why) {
    ds2::log().Write("mmo: not entered: %s", why.c_str());
    const bool lobby = eng::WorldState() == eng::kWsLobby;
    world::Close();
    character::Private(false);
    Go(Off);
    if (lobby) BackToPage();
    eng::Message(why);
}

std::string g_news;          // to be told once the player is in the world
std::string g_menuNews;      // to be told once the main menu stands: in the first moments after a world its message box is not there yet, and using it is an exception
world::Hash g_refused;       // the save that the service did not take
bool g_trySent;              // entered with the save that was sent last and never answered
void PutParty(int why, const character::File& f) {
    character::DieAt("save");
    character::Sending(g_name, g_profile, g_from, f.hash);
    g_sent = f.hash;
    g_sentData = f.data;
    g_sentAt = eng::Ticks();
    ds2::log().Write("mmo: sending the character (%zu bytes, %s)", f.data.size(), why == 0 ? "on the way" : why == 1 ? "leaving" : "a save that had not arrived");
    world::Send(world::kPartyPut, world::Out().U8(why).S8(g_name).Raw(g_from.b, 32).Raw(f.hash.b, 32).U32(static_cast<uint32_t>(f.data.size())).Raw(f.data.data(), f.data.size()));
    character::DieAt("sent");
}
void Enter(const world::Hash& start, size_t size) { world::Send(world::kCharEnter, world::Out().S8(g_name).Raw(start.b, 32).U32(static_cast<uint32_t>(size))); }
void AskForParty() { world::Send(world::kPartyGet, world::Out().S8(g_name)); }

// Fetching. The service takes a save only from the party that has entered, so a save that never arrived enters first with what it grew from.
enum { Wait, UnsentEntered, UnsentSent, Asked, Entered, Ready };
void Fetch() {
    if (InStage() > 60) { Abandon("The online world did not answer in time."); return; }
    if (g_step == Wait && world::Now() == world::Online) {
        character::File unsent;
        world::Hash sent;
        if (!g_new.name.empty()) { g_from = world::Hash(); g_party.clear(); Enter(g_from, 0); g_step = Entered; }
        else if (character::Unsent(g_name, g_profile, unsent, g_from, sent)) { g_trySent = !sent.Zero(); Enter(g_trySent ? sent : g_from, 0); g_step = UnsentEntered; }
        else { AskForParty(); g_step = Asked; }
    }
    if (g_step == Ready) { Go(ToMenu); BackToPage(); }
}

void Ack(world::In& in) {
    const world::Hash h = in.H();
    const unsigned result = in.U8();
    in.U32();
    const std::string text = in.S16();
    if (in.bad || h != g_sent) return;
    ds2::log().Write("mmo: the service answered %u to the save: %s", result, text.c_str());
    character::DieAt("answer");
    if (result <= 1) {
        g_from = h;
        character::Accepted(g_name, g_profile, h);
    } else {
        g_refused = h;                                                  // the same file again would get the same answer
        if (result != 3 && !(g_stage == Fetching && result == 4)) character::Refused(g_name, g_sentData);
        const std::string news = result == 3 ? g_name + " was played somewhere else in the meantime. That newer save counts now. The one from here is kept as an older version." : g_name + " could not be saved in the online world: " + text;
        if (g_stage == Fetching && result == 4) { Abandon(text + " The last save of " + g_name + " is still on this PC and is sent at the next visit."); return; }
        if (g_stage == Fetching) g_news = news + (result == 3 ? "" : " The last complete save is used.");       // the lobby has no box for it: said in the world
        else if (g_stage == World && result != 3) chat::Show(news, chat::kInfo);
        else if (g_stage == Leaving) g_menuNews = news;
        else eng::Message(news);
    }
    g_sent = world::Hash();
    g_sentData.clear();
    if (g_stage == Fetching && g_step == UnsentSent) { AskForParty(); g_step = Asked; }
}

// The names in the list that this game has no template for: things of a mod. The service puts the list behind the party; none, if there is no more in the message.
void NotHere(world::In& in, std::vector<std::string>& out) {
    for (unsigned n = in.n ? in.U16() : 0; n && !in.bad; --n) {
        const std::string t = in.S8();
        if (!character::Has(t)) out.push_back(t);
    }
}
// A party that was played with a mod, in a game without it. The engine can neither make such a hero nor read on behind such an item: it would end the game.
bool FromAMod(world::In& in) {
    std::vector<std::string> names;
    NotHere(in, names);                                             // heroes and companions
    NotHere(in, names);                                             // what they carry
    if (names.empty()) return false;
    std::string list;
    for (size_t i = 0; i < names.size() && i < 2; ++i) list += (i ? ", " : "") + names[i];                  // the box has room for six lines of 30 letters
    if (names.size() > 2) list += " and " + std::to_string(names.size() - 2) + " more";
    Abandon(g_name + "'s party has something from a mod that this game does not have: " + list + ". To play it, put the mod back. Nothing was changed.");
    return true;
}

void Data(world::In& in) {
    const unsigned result = in.U8();
    const std::string name = in.S8();
    const world::Hash h = in.H();
    const uint32_t size = in.U32();
    const uint8_t* d = in.Take(size);
    if (g_stage != Fetching || g_step != Asked || name != g_name) return;
    if (result == 0 && d && world::Sha256(d, size) == h) {
        g_party.assign(d, d + size);
        g_from = h;
        if (FromAMod(in)) return;
    } else {
        Abandon(result == 2 ? "The last save of " + g_name + " cannot be read at the moment. Your other characters can still be played." : "The online world has no character named " + g_name + ".");
        return;
    }
    Enter(world::Sha256(g_party.data(), g_party.size()), g_party.size());
    g_step = Entered;
}

void Info(world::In& in) {
    const unsigned status = in.U8();
    character::Place p;
    p.known = in.U8() != 0;
    if (p.known) {
        p.map = in.S8(); p.region = in.S8();
        p.node[0] = in.U32();
        p.x = in.F32(); p.y = in.F32(); p.z = in.F32(); p.heading = in.F32();
        in.U32();
        p.known = !in.bad && p.node[0] && std::isfinite(p.x) && std::isfinite(p.y) && std::isfinite(p.z);
    }
    const std::string text = in.S16();
    ds2::log().Write("mmo: the service answered %u to %s, %s: %s", status, g_name.c_str(), p.known ? p.region.c_str() : "no place yet", text.c_str());
    if (g_stage != Fetching) return;
    if (g_step == UnsentEntered) {
        if (status == 3) { Abandon((text.empty() ? "The online world does not take this character." : text) + " The last save of " + g_name + " is still on this PC."); return; }
        character::File unsent;
        world::Hash sent;
        const bool have = character::Unsent(g_name, g_profile, unsent, g_from, sent);
        if (have && g_trySent) {                                            // did the last one that was sent arrive? then this one grew from it
            g_trySent = false;
            if (status != 0) { Enter(g_from, 0); return; }
            g_from = sent;
            if (unsent.hash == sent) { character::Accepted(g_name, g_profile, sent); AskForParty(); g_step = Asked; return; }
        }
        if (have) { PutParty(2, unsent); g_step = UnsentSent; }
        else { AskForParty(); g_step = Asked; }
        return;
    }
    if (g_step != Entered) return;
    if (status == 3) { Abandon(text.empty() ? "The online world does not take this character." : text); return; }
    if (g_new.name.empty() && status == 1) {                                // saved from somewhere else since it was downloaded
        Abandon(g_name + " was played somewhere else a moment ago. Try again.");
        return;
    }
    if (!g_new.name.empty() && status < 2) { Abandon("You have a character named " + g_name + " in the online world already."); return; }
    if (g_new.name.empty() ? !character::Begin(g_name, g_profile, g_party, g_from) : !character::BeginNew(g_name, g_profile)) { Abandon("The character could not be written to the save folder."); return; }
    character::StartAt(p);
    g_step = Ready;
}

// Every player's world is simulated on their own PC, so the story goes on in it as in single player: what has been said, done and opened is saved with the party and read again.
// A party without that (a copy from the GameSpy Vault, at its first visit) gets a fresh world, as when it hosts a new game: its own quests, things and teleporters are in the party.
void LoadCharacter() {
    character::Private(true);
    const bool story = g_new.name.empty() && character::HasStory(character::Current(g_name));
    eng::WStr name(g_name.c_str());
    eng::At<void(__thiscall*)(void*, const void*, int)>(kSetActive)(eng::Slot<void*>(kProfile), name.p(), 0);
    const bool ok = g_new.name.empty() ? eng::At<bool(__thiscall*)(void*, const wchar_t*)>(story ? kContinue : kLoadParty)(eng::Slot<void*>(kGame), *reinterpret_cast<const wchar_t* const*>(name.b)) : character::StartNew(g_new);
    const int next = story ? eng::kWsLoadingSave : eng::kWsLoadMap;
    g_freshWorld = !story;
    ds2::log().Write("mmo: loading %s, %s: %d, pending world state %d", g_name.c_str(), story ? "with its story" : "in a fresh world", ok, eng::PendingState());
    if (eng::PendingState() == next || eng::WorldState() == next) Go(Loading);
    else Abandon("The character could not be loaded.");
}

// The page with the bars -> its Back button -> the main menu -> the world. The menus' own way, so nothing of the lobby is left open.
bool g_loadNow;
void Menu() {
    const int ws = eng::WorldState();
    if (InStage() > 30) { Abandon("The game's menu did not answer."); return; }
    if (g_step == 0 && ws == eng::kWsProvider && eng::PendingState() <= 0 && InStage() > 0.3) { eng::Press("button_back", kPage); g_step = 1; }
    g_loadNow = ws == eng::kWsMainMenu && eng::PendingState() <= 0;
}
// The world is loaded from here, the engine's update of the world state, as its own Continue does it (0x422092 calls 0x7aac06 once per frame, before anything is drawn).
// From inside the frame's Present, where Tick runs, the load draws the party's portraits in the middle of a frame: after an earlier world in the same game the graphics
// driver then failed on a thread of its own (a null pointer, amdxn32.dll) and the game stood still for good.
// It also keeps the game running in the background, and moves the MMO on there while nothing is drawn (awake.cpp).
void Step();
void KeepAwake() { awake::Keep(g_stage == World && !g_failed, g_stage != Off && !g_failed); }
void* g_stateUpdate;
void __fastcall StateUpdate(void* self, void*) {
    KeepAwake();
    if (awake::Idle()) Step();
    if (g_loadNow) {
        g_loadNow = false;
        if (!g_failed && g_stage == ToMenu && !eng::Guarded(LoadCharacter, "loading the character")) g_failed = true;
    }
    reinterpret_cast<void(__fastcall*)(void*, void*)>(g_stateUpdate)(self, nullptr);
    KeepAwake();                                                    // the start of a single-player world takes the bit away
}

// ---- in the world -----------------------------------------------------------------------------------------------------------------
struct Hero {
    void *(__cdecl* server)(), *(__thiscall* screen)(void*), *(__thiscall* placement)(void*);
    const void *(__thiscall* position)(const void*), *(__thiscall* orientation)(const void*);
    bool Resolve() {
        server = eng::Export<decltype(server)>("?FUBI_GetClassSingleton@Server@@CAPAV1@XZ");
        screen = eng::Export<decltype(screen)>("?GetScreenHero@Server@@QAEPAVGo@@XZ");
        placement = eng::Export<decltype(placement)>("?GetPlacement@Go@@QAEPAVGoPlacement@@XZ");
        position = eng::Export<decltype(position)>("?GetPosition@GoPlacement@@QBEABUSiegePos@@XZ");
        orientation = eng::Export<decltype(orientation)>("?GetOrientation@GoPlacement@@QBEABUQuat@@XZ");
        return server && screen && placement && position && orientation;
    }
    void* Go() const { void* s = server(); return s ? screen(s) : nullptr; }
} g_hero;
void*(__cdecl* g_worldMap)();
const void*(__thiscall* g_mapName)(void*);
const void*(__thiscall* g_regionName)(void*, const void*);

bool Here(character::Place& p) {
    void* go = g_hero.Go();
    void* pl = go ? g_hero.placement(go) : nullptr;
    const BYTE* pos = pl ? static_cast<const BYTE*>(g_hero.position(pl)) : nullptr;
    const float* q = pl ? static_cast<const float*>(g_hero.orientation(pl)) : nullptr;
    void* map = g_worldMap();
    if (!pos || !q || !map) return false;
    std::memcpy(p.node, pos + 0x10, 8);
    std::memcpy(&p.x, pos, 4); std::memcpy(&p.y, pos + 4, 4); std::memcpy(&p.z, pos + 8, 4);
    p.heading = std::atan2(2 * (q[0] * q[2] + q[3] * q[1]), 1 - 2 * (q[0] * q[0] + q[1] * q[1]));
    const char* const* m = static_cast<const char* const*>(g_mapName(map));
    BYTE guid[0x20] = {};
    std::memcpy(guid, p.node, 8);
    const char* const* r = static_cast<const char* const*>(g_regionName(map, guid));
    p.map = m && *m ? *m : "";
    p.region = r && *r && std::strcmp(*r, "INVALID") ? *r : "";
    p.known = p.node[0] && !p.map.empty() && !p.region.empty();
    return p.known;
}

// The game's name of a region: its map has a location of the same name for most of them; for the rest the last named place the hero has passed.
// These have several named places and no name of their own; what the game calls them stands in its list of places as a remark (world_locations.gas).
const char* PlainName(const std::string& region) {
    static const char* const names[][2] = {
        {"a1_01_02_tutmedic", "The Morden Army Field Hospital"}, {"a1_01_03_tutcommand", "The Morden Army's Command Post"}, {"a1_02_02_jngfalls", "The Northern Greilyn Jungle"},
        {"a1_02_03_jngdark", "The Western Greilyn Jungle"}, {"a1_03_04_jngcliffs", "The Eastern Greilyn Jungle"}, {"a1_04_03_jngcav", "The Upper Kithraya Caverns"},
        {"a1_04_06_insectqueen", "The Lower Kithraya Caverns"}, {"a1_05_02_desroad", "The Azunite Desert"}, {"a1_06_01_descav", "An Azunite Cavern"},
        {"a1_06_05_desroadchasm", "The Cliffs of Azunai"}, {"a2_01_01x_sa_winecellar", "A Cellar Beneath the Aman'lu Tavern"}, {"a2_01_02_enchfarms", "The Aman'lu Hills"},
        {"a2_03_02_enchshrine", "Southern Vai'lutra Forest"}, {"a2_04_04_cultforest", "The Vai'kesh Forest"}, {"a2_05_01x_sa_cultcav5", "A Large Vai'kesh Cavern"},
        {"a2_05_03_snowruinforest", "The Garden of the Ancients"}, {"a2_07_03x_sa_snowcaveducts", "The Snowbrook Grotto"}, {"a3_03_04_mineshard", "The Upper Mines of Kaderak"}};
    for (const auto& n : names) if (region == n[0]) return n[1];
    return nullptr;
}
std::string ShownName(const std::string& region, bool& own) {               // own: the region has a name of its own
    if (const char* plain = PlainName(region)) { own = true; return plain; }
    BYTE* map = static_cast<BYTE*>(g_worldMap());
    eng::Str name(region.c_str());
    const unsigned id = eng::At<unsigned(__thiscall*)(void*, const void*)>(0x7a1661)(map, name.p());                  // WorldMap::GetWorldLocationId
    std::string s = eng::Utf8(eng::At<const void*(__thiscall*)(void*, unsigned)>(0x7a2066)(map, id));                  // GetWorldLocationScreenName, "" for an unknown one
    own = !s.empty();
    void* player = s.empty() ? eng::At<void*(__thiscall*)(void*)>(0x820f72)(g_hero.server()) : nullptr;                // Server::GetLocalHumanPlayer
    if (player) s = eng::Utf8(eng::At<const void*(__thiscall*)(void*)>(0x826d17)(player));                             // Player::GetWorldLocationScreenName
    return s.empty() ? region : s;
}

void SendPlace() {
    character::Place p;
    if (!Here(p)) return;
    g_place = p;
    world::Send(world::kPlace, world::Out().S8(p.map).S8(p.region).U32(p.node[0]).F32(p.x).F32(p.y).F32(p.z).F32(p.heading));
    if (p.region != g_nowRegion) { g_nowRegion = p.region; g_nowSince = eng::Ticks(); }
    if (p.region != g_lastRegion) {
        bool own = false;
        const std::string shown = ShownName(p.region, own);
        if (!own && eng::SecondsSince(g_nowSince) < 3.5) return;     // the game's name for where the player is follows a teleport some moments later
        g_lastRegion = p.region;
        g_shown = shown;
        world::Send(world::kRegion, world::Out().S8(p.map).S8(p.region).S8(g_shown));
        ds2::log().Write("mmo: in the region %s (%s)", p.region.c_str(), g_shown.c_str());
    }
}

// The game's own party save (what its autosave in multiplayer calls), into the OnlineWorld folder, then to the service.
void Save(int why) {
    g_lastSave = eng::Ticks();
    const LONGLONG t = eng::Ticks();
    const bool ok = eng::At<bool(__thiscall*)(void*, bool, bool)>(kSaveParty)(eng::Slot<void*>(kGameSave), true, false);       // true: with the story's world
    const double ms = eng::SecondsSince(t) * 1000;
    const character::File f = character::Current(g_name);
    ds2::log().Write("mmo: saved: %d, %zu bytes, %.0f ms", ok, f.data.size(), ms);
    static bool told;
    const bool whole = ok && f.ok && character::LooksWhole(f.data);
    if (!whole && !told && g_stage == World) chat::Show("The game could not save " + g_name + ". The last good save stays.", chat::kInfo);
    told = !whole;
    if (whole && f.hash != g_from && g_sent.Zero() && world::Now() == world::Online) PutParty(why, f);
}

bool g_told;                 // that the connection is gone for good
void InTheWorld() {
    const int ws = eng::WorldState();
    if (ws == eng::kWsMainMenu || ws == eng::kWsSpMainMenu) {
        shared::Stop();
        people::Stop();
        ghosts::Stop();
        character::Private(false);
        if (void* fe = eng::Frontend()) eng::At<void(__thiscall*)(void*)>(kContinuePanel)(fe);
        Go(Leaving);
        return;
    }
    if (world::Signings() != g_signings) {                           // a new connection of the same session: the service has to hear again who is here
        g_signings = world::Signings();
        g_lastRegion.clear();
    }
    if (ws == eng::kWsLoadMap || ws == eng::kWsLoadingSave) {            // the player had the last save loaded again: the same way in as from the menu, at the same place
        shared::Stop();
        people::Stop();
        ghosts::Stop();
        character::StartAt(g_place);
        Go(Loading);
        return;
    }
    if (ws != eng::kWsSpIngame) return;
    if (g_greeted && !g_early.empty()) {
        for (const world::Msg& m : g_early) { world::In in(m.data); if (m.type == world::kEvent) shared::Event(in, g_nowRegion); else if (m.type == world::kPerson) people::Person(in); else shared::Clock(in, g_clock); }
        g_early.clear();
    }
    if (world::Now() == world::Refused && !g_told) {
        g_told = true;
        ds2::log().Write("mmo: the connection is gone: %s", world::Why().c_str());
        eng::Message("You are no longer connected to the online world. " + world::Why() + "\n\n" + (g_from.Zero() ? g_name + " is saved on this PC: create it again at your next visit, and it comes back." : "Your character is saved on this PC and sent at your next visit."));
    }
    if (g_greeted && !g_news.empty()) { eng::Message(g_news); g_news.clear(); }
    story::Tick();
    companions::Tick();
    if (eng::SecondsSince(g_lastPlace) > 2) { g_lastPlace = eng::Ticks(); SendPlace(); }
    shared::Tick(g_nowRegion);
    people::Tick(g_nowRegion);
    if (!g_respawn && InStage() > 1) { g_respawn = true; character::SafeRespawn(); }
    const double since = eng::SecondsSince(g_lastSave), due = g_saveMinutes * 60.0;
    if ((g_saveSoon && since > 5) || (due > 0 && since > due)) {
        // Not in the middle of a conversation: the save would keep a story that is half told. A window that stays open for ever must not stop the saves, though.
        static bool waits;
        if (eng::InterfaceVisible("dialogue_box") && since < due + 300) {
            if (!waits) ds2::log().Write("mmo: somebody is talking, the save waits");
            waits = true;
        } else {
            waits = g_saveSoon = false;
            Save(0);
        }
    }
    if (!g_sent.Zero() && eng::SecondsSince(g_sentAt) > 30) g_sent = world::Hash();   // no answer: the next save tries again
}

// The save that the service does not have yet, once the answer to the one before is there. False: there is nothing left to send or to wait for.
bool SendRest(int why) {
    if (!g_sent.Zero()) return true;
    if (world::Now() != world::Online) return false;
    const character::File f = character::Current(g_name);
    if (!f.ok || !character::LooksWhole(f.data) || f.hash == g_from || f.hash == g_refused) return false;
    PutParty(why, f);
    return true;
}
// Leaving. The menu works meanwhile; without an answer the save stays here and is sent at the next visit.
void Leave() {
    if (SendRest(1) && InStage() < 20) return;
    if (!g_sent.Zero()) ds2::log().Write("mmo: no answer to the last save - it is sent at the next visit");
    g_sent = world::Hash();
    world::Close();
    Go(Off);
}

// The game's exit does not save a single player world and says so (0x493698, which also serves the multiplayer modes).
void Players(world::In& in) {
    std::vector<std::string> names;
    for (unsigned n = in.U16(); n && !in.bad; --n) { const std::string name = in.S8(), where = in.S8(); const unsigned level = in.U8(); names.push_back(name + " (" + (level ? "level " + std::to_string(level) + ", " : "") + where + ")"); }
    if (in.bad) return;
    std::string s = Plural(static_cast<unsigned>(names.size()), "player is", "players are") + " in the online world: ";
    for (size_t i = 0; i < names.size() && i < 20; ++i) s += (i ? ", " : "") + names[i];
    chat::Show(s + (names.size() > 20 ? " and more." : "."), chat::kInfo);
}
void Messages();
// 0x4d0295: the GameSpy session reports its end ("Progress: Disconnected.") while the game goes from the lobby into the world, where the line would stand.
void __fastcall Progress(void* self, void*, const void* text, int a) {
    if (g_stage < ToMenu) eng::At<void(__thiscall*)(void*, const void*, int)>(0x4cb6d9)(self, text, a);
}
void* g_askExit;
void __fastcall AskExit(void* self, void*) {
    if (g_stage != World) { reinterpret_cast<void(__fastcall*)(void*, void*)>(g_askExit)(self, nullptr); return; }
    eng::Ask("Leave the online world?\n\nYour character is saved, and you come back to this place.", "exit_game_yes", "exit_game_no");
}
bool Exiting(const char* m) {
    if (!std::strcmp(m, "save_game")) g_saveSoon = true;               // the player's own save in the game's menu is sent, too
    const bool windows = !std::strcmp(m, "exit_to_windows_yes");
    if (eng::WorldState() != eng::kWsSpIngame || (!windows && std::strcmp(m, "exit_game_yes"))) return false;
    SendPlace();
    Save(1);
    shared::Stop();
    people::Stop();
    ghosts::Stop();
    if (windows) for (const LONGLONG t = eng::Ticks(); SendRest(1) && eng::SecondsSince(t) < 3; Sleep(10)) Messages();   // else it is sent at the next visit
    return false;                                                                                                             // the game goes on with it
}

void Later(const world::Msg& m) {     // every message says everything about its event, so the newest is enough
    for (world::Msg& have : g_early)
        if (have.type == m.type && (m.type == world::kClock || (have.data.size() >= 4 && m.data.size() >= 4 && !std::memcmp(have.data.data(), m.data.data(), 4)))) { have = m; return; }
    if (g_early.size() < 100) g_early.push_back(m);
}

void Messages() {
    world::Msg m;
    while (world::Poll(m)) {
        world::In in(m.data);
        switch (m.type) {
        case world::kPartyAck: Ack(in); break;
        case world::kPartyData: Data(in); break;
        case world::kCharInfo: Info(in); break;
        case world::kChatLine: ChatLine(in); break;
        case world::kNotice: Notice(in); break;
        case world::kRegionInfo: RegionInfo(in); break;
        case world::kPlayers: Players(in); break;
        case world::kEvent: if (g_stage == World && g_early.empty() && eng::WorldState() == eng::kWsSpIngame) shared::Event(in, g_nowRegion); else Later(m); break;
        case world::kPerson: if (g_stage == World && g_early.empty() && eng::WorldState() == eng::kWsSpIngame) people::Person(in); else Later(m); break;
        case world::kClock: if (g_stage == World) shared::Clock(in, g_clock); else Later(m); break;
        default: break;
        }
    }
}

void Chosen(const std::string& name) {
    g_name = name;
    if (!character::Made(g_new) || g_new.name != name) g_new = character::NewHero();
    character::File unsent;
    world::Hash from, sent;
    if (!g_new.name.empty() && character::Unsent(name, g_profile, unsent, from, sent) && from.Zero()) {       // made at an earlier visit, played, and never arrived: that one comes back
        ds2::log().Write("mmo: %s was made before and is still here, %zu bytes", name.c_str(), unsent.data.size());
        g_new = character::NewHero();
    }
    ds2::log().Write("mmo: chosen: %s%s", name.c_str(), g_new.name.empty() ? "" : " (new)");
    g_making = false;
    g_news.clear();
    Go(Fetching);
}

bool Character(const char* m) {
    if (!std::strcmp(m, kParties) || !std::strcmp(m, "profile_party_select_ok")) {      // OK in the Party Selection
        const std::string name = Selected();
        if (name.empty()) return false;                                                  // the game says that a party has to be chosen
        Chosen(name);
        return true;
    }
    if (!std::strcmp(m, "create_character_ok") || !std::strcmp(m, "create_character_verify_ok")) g_making = true;           // the game checks the name and makes the hero
    if (g_making && !std::strcmp(m, "lobby_show_gamelist_tab")) {                                                        // and then shows its list of games
        character::NewHero made;
        if (character::Made(made)) Chosen(made.name);
    }
    if (!std::strcmp(m, "download_profile_party")) { eng::Message("Characters of the online world cannot be copied to this PC."); return true; }
    if (!std::strcmp(m, "cancel_profile_party")) { world::Close(); Go(Off); BackToPage(); return true; }
    return false;
}

void Choose() {
    if (eng::WorldState() != eng::kWsLobby) { world::Close(); Go(Off); return; }
    if (g_step == 0) {
        g_making = false;
        char ticket[25] = {};
        if (online::GpIdentity(g_profile, ticket)) { character::Owner(g_profile); world::Connect(g_host, g_port, g_profile, ticket); g_step = 1; }
        SecureZeroMemory(ticket, sizeof(ticket));
    }
    if (g_step == 1 && VaultListed() && InStage() > 0.5) {
        g_step = 2;
        if (!eng::InterfaceVisible(kParties)) eng::At<void(__thiscall*)(void*, void*)>(kShowParties)(eng::Slot<void*>(kLobby), nullptr);
        // The list opens on its first character; the one played last is the vault's "active" one (ds2_active_party, written by the service at every save).
        const void* vault = eng::Rd<void*>(eng::Slot<void*>(kPeerLink), 8);
        const int count = vault ? eng::Rd<int>(vault, 0x40) : 0, active = vault ? eng::Rd<int>(vault, 0x48) : 0;
        if (active > 0 && active < count) eng::At<void(__thiscall*)(void*, int)>(0x4d9be3)(eng::Slot<void*>(kLobby), active + 1);
    }
}

void MenuNews(int ws) {
    static LONGLONG since;
    if (g_menuNews.empty()) return;
    if (ws != eng::kWsMainMenu || !eng::InterfaceVisible("main_menu")) { since = 0; return; }
    if (!since) since = eng::Ticks();
    if (eng::SecondsSince(since) < 1) return;
    eng::Message(g_menuNews);
    g_menuNews.clear();
    since = 0;
}

// ---- every frame ------------------------------------------------------------------------------------------------------------------
void Tick() {
    if (!eng::Shell()) return;
    static bool hooked = eng::HookNotify();
    if (!hooked) { ds2::log().Write("FAIL mmo: the interface's messages were not found"); g_failed = true; return; }
    const int ws = eng::WorldState();
    storage::Use((g_stage >= SigningIn && g_stage <= ToMenu) || (storage::Mmo() && ws == eng::kWsLobby));          // the lobby stays the MMO's until the game has left it
    if (ws == eng::kWsProvider) MakeButton();
    MenuNews(ws);
    if (g_stage == Off) return;
    Messages();
    if (world::Now() == world::Refused && g_stage != Leaving) {
        if (g_stage == Choosing || g_stage == Fetching) { Abandon(world::Why()); return; }
    }
    switch (g_stage) {
    case SigningIn: if (ws == eng::kWsLobby) Go(Choosing); else if (ws != eng::kWsProvider) Go(Off); else Welcome(); break;
    case Choosing: Choose(); break;
    case Fetching: Fetch(); break;
    case ToMenu: Menu(); break;
    case Loading:
        if (ws == eng::kWsSpIngame) { Go(World); fair::Entered(); if (g_freshWorld) PartyBar(); g_told = false; character::StartAt(character::Place()); g_lastSave = eng::Ticks(); g_lastPlace = 0; g_signings = world::Signings(); g_lastRegion.clear(); g_greeted = false; g_saveSoon = !g_new.name.empty(); g_respawn = false; ghosts::Start(g_profile, g_name, g_host, g_port); }
        else if (InStage() > 5 && (ws == eng::kWsMainMenu || ws == eng::kWsSpMainMenu)) Abandon("The world could not be loaded.");
        break;
    case World: InTheWorld(); break;
    case Leaving: Leave(); break;
    default: break;
    }
}

// Something of ours failed. The world goes on without the others, the character is still saved on the way out (Exiting), and from the menu on the game is as without us:
// above all, its saves go to their usual folders again.
void AfterFailure() {
    const int ws = eng::WorldState();
    if (ws != eng::kWsLobby) storage::Use(false);
    if (ws != eng::kWsMainMenu && ws != eng::kWsSpMainMenu) return;
    g_stage = Off;
    character::Private(false);
    character::StartAt(character::Place());
    world::Close();
    ghosts::Stop();
}
// Test aid (DS2ONLINE_TEST=1): exceptions on threads that are not the game's own, such as the graphics driver's, which swallows them and then never lets go of its lock.
DWORD g_mainThread;
LONG CALLBACK Seen(EXCEPTION_POINTERS* p) {
    static LONG count = 0;
    const EXCEPTION_RECORD& r = *p->ExceptionRecord;
    if (r.ExceptionCode != 0xC0000005 || GetCurrentThreadId() == g_mainThread) return EXCEPTION_CONTINUE_SEARCH;
    auto module = [](const void* at) {
        HMODULE h = nullptr;
        char name[MAX_PATH] = "?";
        GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, static_cast<const char*>(at), &h);
        if (h) GetModuleFileNameA(h, name, MAX_PATH);
        const char* s = std::strrchr(name, '\\');
        char out[80];
        sprintf_s(out, "%.40s+%X", s ? s + 1 : name, static_cast<unsigned>(static_cast<const char*>(at) - reinterpret_cast<const char*>(h)));
        return std::string(out);
    };
    const std::string by = module(r.ExceptionAddress);
    if (by.find(".asi") != std::string::npos || by.find("DungeonSiege2") != std::string::npos || InterlockedIncrement(&count) > 20) return EXCEPTION_CONTINUE_SEARCH;   // the game's loading threads fill their memory this way
    const void* where = reinterpret_cast<const void*>(r.ExceptionInformation[1]);
    MEMORY_BASIC_INFORMATION m = {};
    VirtualQuery(where, &m, sizeof(m));
    ds2::log().Write("test: thread %u: exception at %s, %s %p (state %X, protect %X, type %X, base %p, size %X)", GetCurrentThreadId(), by.c_str(),
                     r.ExceptionInformation[0] ? "writing" : "reading", where, m.State, m.Protect, m.Type, m.AllocationBase, static_cast<unsigned>(m.RegionSize));
    return EXCEPTION_CONTINUE_SEARCH;
}

void Frame(IDirect3DDevice9* dev) {
    static bool asked;
    if (!asked) {
        asked = true;
        IDirect3D9* d3d = nullptr;
        D3DADAPTER_IDENTIFIER9 id = {};
        D3DDEVICE_CREATION_PARAMETERS cp = {};
        if (dev && SUCCEEDED(dev->GetDirect3D(&d3d)) && d3d) {
            if (SUCCEEDED(dev->GetCreationParameters(&cp)) && SUCCEEDED(d3d->GetAdapterIdentifier(cp.AdapterOrdinal, 0, &id))) g_amd = id.VendorId == 0x1002;
            d3d->Release();
        }
    }
    awake::Drawn(dev);
    Step();
}
void Step() {
    if (g_failed) { if (g_stage != Off && !eng::Guarded(AfterFailure, "after a failure")) g_stage = Off; return; }
    if (!eng::Guarded(Tick, kStageName[g_stage])) g_failed = true;
}

}  // namespace

bool Inside() { return g_stage != Off; }
bool InWorld() { return g_stage == World && !g_failed; }
void Offer(bool on) { g_offer = on; }

bool Install(HMODULE, const ds2::Ini& ini, const char* settings) {
    g_settings = settings;
    if (!eng::Resolve()) return false;
    g_worldMap = eng::Export<decltype(g_worldMap)>("?FUBI_GetClassSingleton@WorldMap@@CAPAV1@XZ");
    g_mapName = eng::Export<decltype(g_mapName)>("?GetMapName@WorldMap@@QBEABV?$gpbstring@D@@XZ");
    g_regionName = eng::Export<decltype(g_regionName)>("?GetRegionNameForNode@WorldMap@@QBEABV?$gpbstring@D@@ABVdatabase_guid@siege@@@Z");
    if (!g_hero.Resolve() || !g_worldMap || !g_mapName || !g_regionName) { ds2::log().Write("mmo: exports of the hero or the map are missing - off"); return false; }
    char v[128];
    ini.String("Online", "HubServer", "", v, sizeof(v));
    if (!v[0]) ds2::Ini(settings).String("Network", "Server", "use1.dsii.uk", v, sizeof(v));     // the default of mods/network, too
    g_host = v;
    g_port = ini.Int("Online", "HubPort", 47900);
    g_saveMinutes = ini.Int("World", "SaveMinutes", 5);
    g_clock = ini.Int("World", "Clock", 1) != 0;
    const ds2::d3dhub::Api* hub = ds2::d3dhub::Connect("DS2Online");
    if (!hub) { ds2::log().Write("mmo: no per-frame hook - off"); return false; }
    if (!storage::Install(g_host, g_port + 1)) { ds2::log().Write("mmo: the vault functions of the game are not the expected ones - off"); return false; }
    if (!character::Install()) { ds2::log().Write("mmo: the save functions of the game are not the expected ones - off"); return false; }
    const BYTE exit[] = {0x55, 0x8B, 0xEC, 0x83, 0xEC, 0x20};
    g_askExit = eng::Hook(0x493698, exit, sizeof(exit), reinterpret_cast<void*>(AskExit), "mmo: the exit question");
    const BYTE update[] = {0x55, 0x8B, 0xEC, 0x83, 0xEC, 0x20};
    if (!eng::Bw()) eng::Redirect(0x4d0295, 0x4cb6d9, reinterpret_cast<void*>(Progress), "mmo: no lobby progress in the world");
    g_stateUpdate = eng::Hook(0x7aac06, update, sizeof(update), reinterpret_cast<void*>(StateUpdate), "mmo: the update of the world state");
    if (!g_askExit || !g_stateUpdate) return false;
    if (!chat::Install()) return false;
    if (!fair::Install()) return false;
    people::Install();                                              // without them the world is as before
    awake::Install();                                               // without it the game stops in the background, as in single player
    eng::OnNotify(Message);
    ds2::d3dhub::Callbacks cb;
    cb.name = "DS2Online MMO";
    cb.priority = 410;
    cb.Frame = Frame;
    if (!(hub->Register(&cb) & ds2::d3dhub::kHavePresent)) { ds2::log().Write("mmo: the per-frame hook is not available - off"); return false; }
    if (GetEnvironmentVariableA("DS2ONLINE_TEST", nullptr, 0)) { g_mainThread = GetCurrentThreadId(); AddVectoredExceptionHandler(1, Seen); }
    ds2::log().Write("mmo: on: Multiplayer > MMO, world service %s:%d", g_host.c_str(), g_port);
    return true;
}

}  // namespace mmo
