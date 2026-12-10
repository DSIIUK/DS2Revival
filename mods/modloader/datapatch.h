// Data patches for mods (DS2ModLoader): a mod folder with a recipe file "datapatch.txt" changes a few words of the game's OWN data
// files, built on the player's machine at every start. Nothing of the game's data is stored in the mod or the repository: the
// recipe names the file, the words to find and what to put there; the loader reads the file out of the installed archives
// (Maps\*.ds2map, Resources\*.ds2res, Broken World's x*.ds2map first), changes it in memory and writes the result into
// <Mods>\.cache\datapatch\<mod>\<ds2|bw>\, which it mounts above the game's files (datapatch.cpp, docs/analysis/bestiary-fix.md).
// The same recipe can also carry kill aliases for the Bestiary: "a kill of template A also counts for entry B".
#pragma once
#include <string>
#include <vector>

namespace datapatch {

// A player's choice for one "section|NAME|" line of a recipe (DS2Revival.ini [Bestiary]): it wins over the 1 or 0 written in the file.
// source: where the choice comes from, named in the log line of the section ("DS2Revival.ini", "FixAll").
struct SectionSwitch {
    std::string section;
    bool on;
    std::string source = "DS2Revival.ini";
};

// Applies <modDir>\datapatch.txt. Returns the folder to mount (ANSI, as the engine's PathFileMgr takes it; "" = nothing).
// exeDir: the running game's folder; baseDir: Broken World only, the main game's folder ("" otherwise).
// modsRoot: the Mods folder the mod lives in (the cache goes below it, or to %LOCALAPPDATA% when that cannot be written).
// switches: sections the player set in the settings file; a section not named keeps the file's own value.
// Never throws; a file whose edits do not all match is left alone and logged.
std::string Prepare(const std::wstring& modName, const std::wstring& modDir, const std::wstring& modsRoot,
                    const std::wstring& exeDir, const std::wstring& baseDir, bool brokenWorld,
                    const std::vector<SectionSwitch>& switches = std::vector<SectionSwitch>());

// Installs the kill aliases collected by Prepare (a hook on QuestManager::SAddToTeamKillCount / SAddToKillCount, found by their
// exported names). Safe to call without aliases.
void InstallKillAliases();

}  // namespace datapatch
