#pragma once
#include <string>

namespace portrait {
// Read-only portrait inputs. A lower priority number wins, as at mount.
void AddArtLayer(const std::wstring& path, int priority, bool folder);
void RemoveArtLayer(const std::wstring& path, int priority);   // a mod was switched off while the game runs
void InitArtLayers(const std::wstring& exeDir, const std::wstring& base, bool expansion);
}  // namespace portrait
