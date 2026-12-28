#pragma once
#include <string>

namespace options {
// The page's first category: ready-made sets of settings and the player's own (files in "DS2Revival presets" next to DS2Revival.ini).
// Choosing one fills in the page, and like any other choice it is tried out at once: OK keeps it, Cancel takes it back. The settings the player had are
// saved first, as the first of the own presets that is free, and the button that was pressed becomes "Undo" until the menu is closed or a setting is
// changed by hand. `row` is an index into gen::kRows of kind kAction.
const char* ActionGrey(int row);     // why the button does nothing (null = it works)
std::string ActionText(int row);     // the button: "Use", "In use", "Undo", "Load", "Save", "Replace?"
std::string ActionLead(int row);     // what stands before the row's help: where the player's own settings are now
std::string ActionNote(int row);     // the line under the help: what OK will do
bool PressAction(int row);           // true = it switched every HD feature on, so the page looks for the HD pack
void DisarmSave();                   // any other press: the "Replace?" question is withdrawn
void SettingChosen();                // a setting was changed by hand: there is nothing to undo any more
void PresetsKept();                  // OK: the presets made for the player stay
void PresetsDropped();               // Cancel: they go, the settings in them are the ones in force again
}  // namespace options
