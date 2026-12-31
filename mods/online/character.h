// The character's files on this PC while it is in the MMO (docs/mmo/design.md, "The character"). The game plays a copy in a save folder of its own,
// Save\OnlineWorld\<profile>\<name>, which no other mode reads or writes; the world service gets it from there. The folders of single player and ordinary multiplayer are not
// touched. <profile> is the GameSpy profile: two accounts on one PC may both have a party of one name.
#pragma once
#include "world.h"
#include <string>

namespace character {

bool Has(const std::string& tmpl);                // is there a template of this name in this game
bool Install();                                   // the hooks; false: not possible, nothing is installed

// The game's own save code works in the OnlineWorld folder while this is on, writes no world state into the party file and keeps its fingers off the player's
// settings for single player ("active party").
void Private(bool on);
void Owner(uint32_t profile);                     // whose files these are; before anything else
std::string Folder();                             // Save\OnlineWorld\, what belongs to no profile
void EmptyLobby();                                // before a sign-in: what the lobby has downloaded of the MMO's characters, which it does again

// Where the hero appears when the world is loaded next. Engine coordinates; an unknown node or no place at all means the first town.
struct Place { std::string map, region; uint32_t node[2] = {}; float x = 0, y = 0, z = 0, heading = 0; bool known = false; };
void StartAt(const Place& p);
// In the world: a defeated party comes back at the start group that the last town made the default one. A character that no town has seen yet would come back at
// the campaign's opening on the beach, with its film: the first town then.
void SafeRespawn();

// A hero that was just made on the game's own creation page and has no file yet: what the lobby keeps for the next game (UIMultiplayer).
struct NewHero { std::string name, model, stash, skin[2], head; };
bool Made(NewHero& h);                            // false: there is none
// At the main menu: gives the hero to the player and asks for the world, as single player's own "new game" does. It starts where the game's own multiplayer starts new heroes.
bool StartNew(const NewHero& h);

// Test aid (DS2ONLINE_TEST=1 and DS2ONLINE_DIE=<a file that holds the point's name>; tools/mmokill.py): the game ends at once, as if it had been killed, at one point of saving.
void DieAt(const char* point);

struct File { world::Bytes data; world::Hash hash; bool ok = false; };
File Current(const std::string& name);            // Save\OnlineWorld\<profile>\<name>: what the MMO played last
bool HasStory(const File& f);                     // with the state of the story's world, as single player saves it
bool LooksWhole(const world::Bytes& party);       // a cheap test of the container; the service checks the contents

// Puts a party file into the OnlineWorld folder; `from` is what the service holds (the file the next save grows from). Atomic; the file before it is kept.
bool Begin(const std::string& name, uint32_t profile, const world::Bytes& data, const world::Hash& from);
bool BeginNew(const std::string& name, uint32_t profile);       // no file yet: the first save grows from nothing
// The service has taken `hash`: it is what the next save grows from.
bool Accepted(const std::string& name, uint32_t profile, const world::Hash& hash);
// The service could not read this save and has not kept it: it stays on this PC as refused.1 (the newest) to refused.5, apart from the versions before.N.
void Refused(const std::string& name, const world::Bytes& data);
// Right before a save goes to the service: written down, so that a game that ends before the answer knows what the service may hold by then.
void Sending(const std::string& name, uint32_t profile, const world::Hash& from, const world::Hash& hash);
// A save that never reached the service (the game was killed, the connection was gone), what it grew from, and the last one that was sent without an answer (zero: none).
// False: there is none for this profile and party.
bool Unsent(const std::string& name, uint32_t profile, File& file, world::Hash& from, world::Hash& sent);

}  // namespace character
