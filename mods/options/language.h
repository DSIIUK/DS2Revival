#pragma once

namespace options {
enum class Lang { En, Pl };
void SetLanguage(Lang lang);
const char* T(const char* en);

}  // namespace options
