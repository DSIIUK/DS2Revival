#pragma once
#include "../common/plugin.h"
#include <string>
#include <vector>
#include <utility>

namespace options {
// The plugin owns the path for the lifetime of the page.
extern const char* g_ini;
using Changes = std::vector<std::pair<std::pair<std::string, std::string>, std::string>>;
std::string GetSetting(const char* section, const char* key);
bool PutSettings(const Changes& changes);
void MarkRestart(const std::string& ref);
bool NeedsRestart(const std::string& ref);
bool NoEffectHere(const std::string& ref);   // the value was taken, but it cannot work on this PC
void SetNeedsRestart(const std::string& ref, bool needs);
int AskPlugins(const char* section, const char* key, const char* value);
// The engine fills its resource views from its own access-violation handler (the unhandled-exception filter), so a guard here must not take
// an access violation: it is passed on (a live apply that rebuilds the device runs d3dx code that faults on purpose, section 8 of the audit).
inline int PassAv(DWORD code) { return code == EXCEPTION_ACCESS_VIOLATION ? EXCEPTION_CONTINUE_SEARCH : EXCEPTION_EXECUTE_HANDLER; }

}  // namespace options
