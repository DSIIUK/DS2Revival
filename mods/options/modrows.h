// The mods on the page: one row for each mod of the Mods folder, On or Off, in load order. The settings' rows are a fixed table (settings_table.h);
// these are made anew each time the page is opened and stand behind them in g_rows. DS2ModLoader knows the mods, writes load_order.txt and switches
// what can be switched while the game runs (mods/modloader/modloader.cpp, "the list of Options > Revival > Mods").
#pragma once
#include "rows.h"

namespace options {

bool IsModCat(int cat);                  // the category that starts with the list
void LoadMods();                         // asks the loader and makes the rows
const std::vector<int>& ModRows();       // their places in g_rows, in the order of the page
bool CanMove(int row, int by);           // by: -1 = up (loaded earlier), 1 = down
void MoveMod(int row, int by);
bool CanMoveAny();
const char* ModGrey(int row);            // why the row cannot be switched (null = it can)
std::string ModHelp(int row);
std::string ModNote(int row);            // when a change is seen: the last help line
const char* NoModsText();                // what stands in place of the rows when there are none
void SaveModRows();                      // OK
const std::string& ModsFolder();         // "" = the loader is not there
bool LastStartFailed();                  // this start is without the player's mods, because the one before did not get to the main menu
void TellLoaderArrived();                // the main menu is there

// The buttons "Start again" (1) and "Start without mods" (2) under the list: the first press asks, the second does it.
void DisarmRestart();
bool PressRestart(int which);            // true = confirmed
bool Restart(int which);                 // false = it could not be started
std::string RestartText(int which);
std::string RestartHelp();               // for the help lines: what the armed button does, why it cannot, or why the mods are left out

}  // namespace options
