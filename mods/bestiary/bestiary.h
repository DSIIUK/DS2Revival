#pragma once
#include "../datapatch/datapatch.h"
#include <utility>

namespace ds2 { class Ini; }

namespace bestiary {
using Aliases = std::vector<std::pair<std::string, std::string>>;

// False skips the bundled recipe. Other packs keep their own section defaults.
bool Settings(const ds2::Ini& ini, const std::wstring& name, const std::wstring& modDir, const std::string& label,
              std::vector<datapatch::SectionSwitch>& switches);
bool ParseDirective(const std::vector<std::string>& fields, Aliases& aliases);
void AddAliases(const Aliases& aliases);
void LoadPools(const std::vector<std::wstring>& paths, const std::string& who);

// Installs the kill aliases collected by datapatch::Prepare (a hook on QuestManager::SAddToTeamKillCount / SAddToKillCount, found by their
// exported names). Safe to call without aliases. tanks: the game's archives (for the boss lists).
void InstallKillAliases(const std::vector<std::wstring>& tanks);

// DS2ApplyLiveSetting for [Bestiary]: 1 = applied, -1 = a correction that edits the game's files changed (next start), 0 = not its section.
int ApplyLive(const char* section, const char* key);

}  // namespace bestiary
