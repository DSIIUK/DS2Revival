#pragma once
#include "../datapatch/datapatch.h"
#include <utility>

namespace ds2 { class Ini; }

namespace bestiary {
using Aliases = std::vector<std::pair<std::string, std::string>>;

// False skips the bundled recipe. Other packs keep their own section defaults.
bool Settings(const ds2::Ini& ini, const std::wstring& name, const std::string& label,
              std::vector<datapatch::SectionSwitch>& switches);
bool ParseDirective(const std::vector<std::string>& fields, Aliases& aliases);
void AddAliases(const Aliases& aliases);
void LoadPools(const std::vector<std::wstring>& paths, const std::string& who);

// Installs the kill aliases collected by datapatch::Prepare (a hook on QuestManager::SAddToTeamKillCount / SAddToKillCount, found by their
// exported names). Safe to call without aliases.
void InstallKillAliases();

}  // namespace bestiary
