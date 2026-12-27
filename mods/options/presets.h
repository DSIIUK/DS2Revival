#pragma once
#include <string>

namespace options {
// The page's first category: ready-made sets of settings and the player's own (files in "DS2Revival presets" next to DS2Revival.ini).
// Choosing one only fills in the page; OK applies it like any other change and Cancel drops it. `row` is an index into gen::kRows of kind kAction.
const char* ActionGrey(int row);     // why the button does nothing (null = it works)
std::string ActionText(int row);     // the button: "Use", "In use", "Load", "Save", "Replace?"
std::string ActionNote(int row);     // the line under the help: what OK will do
bool PressAction(int row);           // true = it switched every HD feature on, so the page looks for the HD pack
void DisarmSave();                   // any other press: the "Replace?" question is withdrawn
}  // namespace options
