#pragma once
#include "../common/plugin.h"

namespace bw {
void AcceptAnySaveSteam(const ds2::Ini& ini);
void ImportSteamParties(const ds2::Ini& ini);
int ApplySaveSetting(const char* section, const char* key, const char* value);
}  // namespace bw
