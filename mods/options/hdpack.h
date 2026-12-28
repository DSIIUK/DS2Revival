#pragma once
#include <string>
#include <vector>

namespace options {
// What the running game finds of the optional DS2Revival-HD.zip. Looked up again by CheckHdPack(), nothing is searched beyond the game
// folder, its Mods folder and the few places a ZIP is usually extracted to by mistake.
struct HdPack {
    bool panels = false;      // the painted panels of this game are where the plugins read them
    bool portraits = false;   // ... and the regenerated portraits
    bool dragons = false;     // ... and the dragons of the loading screen
    bool All() const { return panels && portraits && dragons; }
    enum class Found { Nothing, Folder, Zip } found = Found::Nothing;   // the pack somewhere it does not work from
    std::string where;        // that place, from the game folder on
};
const HdPack& CheckHdPack();
const HdPack& LastHdPack();   // the result of the last check
// The setting asks for art of the pack that is not installed (value = the row's new value).
bool AsksForMissingHd(const std::string& ref, const std::string& value);
// The menu panels' and the dragons' row while they are not installed: why it has no effect. Null otherwise.
const char* HdPackGrey(const std::string& ref);
// The rows the painted menu panels decide for the player while they are on (display.cpp, MenuSettings): wide, at the monitor's resolution, painted.
const char* HdPanelsGrey(const std::string& ref, const std::string& all, const std::string& panels);
// What is wrong and how to install the pack, one paragraph per entry ("" = an empty line).
std::vector<std::string> HdPackHelp();
constexpr char kHdPackUrl[] = "https://git.dsii.uk/dsii/DS2Revival/releases";

}  // namespace options
