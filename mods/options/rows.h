#pragma once
#include "settings_table.h"
#include <string>
#include <vector>

namespace options {
// ---- the page --------------------------------------------------------------------------------------------------------------------
// The rows come from mods/options/settings_table.h, which tools/gen_revivalui_table.py makes from DS2Revival.ini and the settings overlay
// (every setting of the file that has a control; the generator's EXCLUDE lists the ones that have not, with the reason). The page shows
// one category at a time (selector at the top), kSlots rows at a time (page buttons under the rows), and the explanation of one row
// (the ini's own comment) in four lines at the bottom: the row the pad's focus is on, else the row last pressed.
namespace gen = revivalui_gen;
struct Choice { std::string text, value; };
struct Row {
    const gen::Row* g = nullptr;
    std::string ref;                // "Section.Key"
    int mod = -1;                   // a mod of the Mods folder (modrows.cpp), no setting: 0, 1, ...
    std::vector<Choice> choices;    // switch: On / Off; choice: the list; number: the slider's positions (optional: "Default" first)
    int cur = 0;                    // the shown choice / slider position
    bool offGrid = false;           // a number whose file value is between two positions: shown as it is, kept until the slider moves
    std::string saved;              // ini value at load / after OK
    std::string shown;              // the value the plugins were given last: a live row's choice is tried out before OK writes it (page.cpp, TryOut)
    bool tried = false;             // ... and one of them took such a value
    bool neededRestart = false;     // NeedsRestart when the page was opened
    std::string pending;            // chosen, not written yet (valid when changed)
    bool changed = false;
    bool typedMode = false;         // Display.MaxFps only: the row is on its "Custom" button and a number box sits beside the button
    std::string customText;         // ... and this is what the box holds (digits; empty = the row keeps a named value such as refresh-2)
};
extern std::vector<Row> g_rows;
// Four lines of at most kHelpChars characters, cut at spaces; a text that does not fit ends with "...".
constexpr size_t kHelpChars = 60;
bool SameValue(const char* a, const char* b);
void InitRows();
Row* FindRow(const char* ref);
bool IsHeroCat(int cat);
bool IsBetaCat(int cat);              // "Beta features": the marked rows of every category
bool IsFeedback(int row);             // its button that opens dsii.uk/beta
void LogBeta();                       // the beta features that are on, for reports
bool CatShown(int cat);                  // every category but "Hero editor" is always there; that one only with RevivalUI.DeveloperTools
const char* GreyReason(int row);
std::vector<int> CatRows(int cat, bool all = false);
bool InThisGame(int row);          // false for a base-game row on Broken World's page: it is not shown there, and nothing on that page changes it
bool IsFpsRef(const Row& r);
bool IsFpsCustom(const Row& r);
std::string EffectiveValue(const Row& r);
std::string SavedValue(const Row& r);           // the file's value, else the default
bool TriedOut(const Row& r);                    // a choice of this row takes effect at once (OK keeps it, Cancel takes it back)
std::string CustomBoxFor(const std::string& value);
std::string ShownNow(const Row& r);
void LoadRowValue(Row& r);
void NearestPosition(Row& r, const std::string& text);   // a number row: put the slider on the position nearest to text; offGrid when text is between two
std::string NumberBoxText(const Row& r);                  // what the number box beside the slider holds for the row now ("Default" for an optional row left at its default)
const char* UnitWord(const char* unit);                   // the short unit shown after the box ("s", "m", "deg"; empty for a plain number)
std::vector<std::string> Wrap(const std::string& text, size_t maxLines, bool narrowThird = false, size_t limit = kHelpChars);
// As if the player had picked this value on the page (unsaved until OK). False = the row has no such value; nothing changes then.
bool StageValue(Row& r, const std::string& value);
int DefaultIndex(int row);
std::string DefaultShown(int row);
std::string WithGameValue(const Row& r, const std::string& text);   // "Default" -> the game's own number, for an optional row

}  // namespace options
