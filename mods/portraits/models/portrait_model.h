#pragma once
#include <cstdint>
#include <functional>
#include <string>

namespace portrait {
using Read = std::function<bool(const std::string& path, std::string& data)>;
// The caller provides 256 * 256 pixels. Inputs are resolved locally, through
// the active art layers. No game object or device state is accessed here.
bool Render(const char* icon, bool expansion, const Read& read, uint32_t* out);
}
