#pragma once
// [Display] HdFeatures: the one switch over every HD feature. Each feature keeps its own setting (HdPortraits, HdMenuPanels, LoadingDragons,
// [Graphics] HDLighting), which decides while this one says custom.
#include "patch.h"
#include <cstring>

namespace ds2 {

enum class Hd { Off, Custom, On };

inline Hd ParseHd(const char* v) {
    if (!_stricmp(v, "off") || !std::strcmp(v, "0")) return Hd::Off;
    if (!_stricmp(v, "on") || !std::strcmp(v, "1")) return Hd::On;
    return Hd::Custom;
}
inline Hd ReadHd(const Ini& ini) {
    char v[16];
    ini.String("Display", "HdFeatures", "custom", v, sizeof(v));
    return ParseHd(v);
}
// Whether one feature is on, given its own setting.
inline bool HdOn(Hd all, bool own) { return all == Hd::Custom ? own : all == Hd::On; }

}  // namespace ds2
