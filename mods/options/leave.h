#pragma once
#include <string>

namespace options {
// The buttons that close this game and start another (section "Do" of gen::kRows): the other of the two games. Two presses: the first one asks.
// `row` is an index into gen::kRows.
bool IsLeave(int row);
const char* LeaveGrey(int row);      // why the button does nothing (null = it works)
std::string LeaveText(int row);
std::string LeaveNote(int row);      // the line under the help
void DisarmLeave();                  // any other press takes the question back
bool PressLeave(int row);            // true = confirmed: the page saves its choices and calls Leave
bool Leave(int row);                 // starts the next game and closes this one; false = it could not
void InitLeave(const char* baseDir);

// Closes this game the ordinary way (the main menu's own Exit button) and starts `exe`; words: mods/common/nextgame.h.
bool CloseAndStart(const std::string& exe, const char* words);
std::string ExeOfThisGame();
bool ClickMainMenu(const char* button, bool only = false);   // what a click on one of the main menu's buttons does; only = say whether it could be done
bool InMainMenu();
}  // namespace options
