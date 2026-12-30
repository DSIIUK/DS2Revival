// The hero being played in single player, for the hero editor (herowindow.cpp): what they are now, every item the game knows, and changing them with the
// game's own functions. The game's own menu saves the hero, so no byte of a save file is written here.
// Nothing is changed before Apply. Apply first copies the folder with the saves, and remembers what it changes: Undo puts exactly that back while the game
// runs. GoBack swaps the save of a hero for one of those copies; it needs the main menu, so in a game it waits until the player gets there.
// A changed hero carries a mark, which the site reads: such heroes are not on its leaderboards.
#pragma once
#include <string>
#include <vector>

namespace options::hero {

enum ValueId { kLevel, kExtra, kMelee, kRanged, kCombat, kNature, kStrength, kDexterity, kIntelligence, kValues };
struct ValueDef { const char *label, *skill, *help; };   // skill: the engine's word (null = the points on top)
extern const ValueDef kValueDefs[kValues];

struct Member {
    const void* id = nullptr;       // Goid_*
    std::string name;
    int now[kValues] = {}, least[kValues] = {}, most[kValues] = {}, bonus[kValues] = {};   // bonus: what race, gear and powers add; the character sheet shows the sum
    int free = 0;                   // skill points that can be spent
};

enum Kind { kBody, kHelmet, kGloves, kBoots, kShield, kSword, kAxe, kMace, kHammer, kClub, kStaff, kCestus, kBow, kCrossbow, kAmulet, kRing, kCombatSpell, kNatureSpell,
            kSpellbook, kReagent, kRecipe, kHealth, kMana, kBoth, kKinds };
extern const char* const kKindText[kKinds];
enum Quality { kNormal, kUnique, kSet };
struct Item {
    std::string tpl, variant, name, find, icon, need;   // find: the name in small letters
    int kind = 0, level = 0;
    int width = 1, height = 1;      // places in the pack
    Quality quality = kNormal;
    bool magic = false;             // it can carry enchantments, so it can be made plain or rare
};
// What the item asks of who wears it, one line each; ok = this member has it.
struct Need { std::string text; bool ok; };
std::vector<Need> Needs(const Item& item, const Member& who, const int* values);

enum Make { kPlain, kRare };
struct NewItem { int item; Make make; };
struct Change {                     // of one member
    int to[kValues] = {};
    bool takeBack = false;
    std::vector<NewItem> items;
};
struct Plan {
    int gold = 0;
    std::vector<Change> of;         // as Members()
};

const char* Refusal();              // why nobody can be changed here (null = a hero is there)
std::vector<Member> Members();      // the hero first
void* Portrait(const Member& m);    // the window that shows it now (null = none)
int Gold();
int MostGold();
const std::vector<Item>& Items();   // by name, then by level

struct Result { bool ok = false; std::string text; std::vector<std::string> left; };   // left: items there was no room for
Result Apply(const Plan& plan);
void TestItems(int first, int last);
bool CanUndo();
Result Undo();

struct Copy { std::string folder, hero, saved; bool now = false; };   // folder: when it was made; saved: when the hero in it was saved; now = that is the save as it is
std::vector<Copy> Copies();         // the newest first; in a game only those of the hero
Result GoBack(const Copy& copy);
std::string Waiting();              // the hero who goes back when the main menu is reached ("" = none)
void StopWaiting();

void Tick();

}  // namespace options::hero
