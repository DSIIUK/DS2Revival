// The mods of this game as Options > Revival > Mods shows them, and the start without mods.
#pragma once
#include <string>
#include <vector>

namespace manage {

struct Entry { std::wstring name; bool on; };   // a mod folder and its state in load_order.txt

// The folders of one Mods folder in load order: the lines of load_order.txt first, then the others by name.
std::vector<Entry> Order(const std::wstring& root, bool log);
// Writes load_order.txt: the comments at its top stay, every mod gets a line. False = the file could not be written.
bool WriteOrder(const std::wstring& root, const std::vector<Entry>& order);

// A part of DS2 Revival that comes as a mod folder. It has switches of its own, is always loaded and is not on the list.
bool Included(const std::wstring& name);

// Pictures, models, animations and sounds can be exchanged while the game runs; everything else is read once, as the game starts.
bool LiveFile(const std::string& path);
bool ChangesRules(const std::string& path);   // world\ and scripts: every player of a multiplayer game needs the same ones

struct Info { std::string title, version, author, about; };   // modinfo.ini [Mod] Title= Version= Author= About=
Info ReadInfo(const std::wstring& dir);

// Why the player's mods are left out at this start; "" = they are loaded.
//   "asked" the button in the game, "key" Ctrl held while the game starts, "failed" the last start with mods did not get to the main menu
// `folder`: the Mods folder of this exe (the note about the present start is kept in its .cache).
std::string LeftOut(const std::wstring& folder, bool bw);
void Starting(int mods);   // this start has that many mods of the player: noted until the main menu is there or the game ends in the ordinary way
void Arrived();            // ... it is
void HandedOver();         // this exe only starts Broken World: the note is again what it was before

}  // namespace manage
