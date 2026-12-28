// Tells the player when an HD switch is turned on without DS2Revival-HD.zip, and how to install it (page.cpp shows the text).
#include "hdpack.h"
#include "../common/hdfeatures.h"
#include "language.h"
#include "storage.h"

namespace options {
namespace {

HdPack g_pack;
constexpr char kBoth[] = "DS2Revival-HD", kBw[] = "DS2Revival-HD-BW";

std::string Game() {   // the folder of DS2Revival.ini, DungeonSiege2.exe and Mods, for both games
    const std::string ini = g_ini;
    const size_t slash = ini.rfind('\\');
    return slash == std::string::npos ? std::string(".") : ini.substr(0, slash);
}
bool IsFile(const std::string& p) { const DWORD a = GetFileAttributesA(p.c_str()); return a != INVALID_FILE_ATTRIBUTES && !(a & FILE_ATTRIBUTE_DIRECTORY); }
bool IsDir(const std::string& p) { const DWORD a = GetFileAttributesA(p.c_str()); return a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_DIRECTORY); }
// The names in <game>\in that start like the pack ("DS2Revival-HD (1)" is what a browser or Explorer makes of a second copy).
std::vector<std::string> Named(const std::string& in, const char* pattern, bool folders) {
    std::vector<std::string> v;
    WIN32_FIND_DATAA f;
    const HANDLE h = FindFirstFileA((Game() + "\\" + in + pattern).c_str(), &f);
    if (h == INVALID_HANDLE_VALUE) return v;
    do
        if (((f.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0) == folders) v.push_back(in + f.cFileName);
    while (v.size() < 16 && FindNextFileA(h, &f));
    FindClose(h);
    return v;
}
bool Misplaced(std::string& where) {
    // The parts of the pack lie in this folder.
    auto holds = [&](const std::string& rel) {
        if (!IsDir(Game() + "\\" + rel + "\\" + kBoth + "\\art") && !IsDir(Game() + "\\" + rel + "\\" + kBw + "\\art")) return false;
        where = rel;
        return true;
    };
    for (const char* rel : {"Mods\\Mods", "scripts\\Mods", "scripts", "Broken World\\Mods", "Broken World\\scripts\\Mods"})
        if (holds(rel)) return true;
    for (const char* in : {"", "Mods\\"})   // extracted into a folder of its own ("Extract all" in Explorer)
        for (const std::string& dir : Named(in, "DS2Revival-HD*", true))
            if (holds(dir + "\\Mods") || holds(dir)) return true;
    if (IsDir(Game() + "\\" + kBoth + "\\art") || IsDir(Game() + "\\" + kBw + "\\art")) { where = "."; return true; }
    return false;
}

}  // namespace

const HdPack& CheckHdPack() {
    g_pack = HdPack{};
    const std::string mods = Game() + "\\Mods\\";
    const bool bw = ds2::ExeKind() == ds2::Exe::BrokenWorld;
    g_pack.panels = bw ? IsFile(mods + "DS2Revival-HD-BW\\art\\revival\\menus\\hall.bmp") : IsDir(mods + "DS2Revival-HD");   // (Dungeon Siege II has no painted panel of its own)
    // one picture of each part stands for all of them: they are always packed together
    g_pack.portraits = IsFile(mods + "DS2Revival-HD\\art\\revival\\portraits\\m_i_p-e-drevin.bmp") &&
                       (!bw || IsFile(mods + "DS2Revival-HD-BW\\art\\revival\\portraits\\m_i_p-e-drevin.bmp"));
    g_pack.dragons = IsFile(mods + "DS2Revival-HD\\art\\revival\\menus\\dragons.bmp");
    if (g_pack.All()) return g_pack;
    if (Misplaced(g_pack.where)) {
        g_pack.found = HdPack::Found::Folder;
    } else {
        for (const char* in : {"", "Mods\\"})
            for (const std::string& zip : Named(in, "DS2Revival-HD*.zip", false))
                if (g_pack.found == HdPack::Found::Nothing) { g_pack.found = HdPack::Found::Zip; g_pack.where = zip; }
    }
    return g_pack;
}
const HdPack& LastHdPack() { return g_pack; }

bool AsksForMissingHd(const std::string& ref, const std::string& value) {
    if (ref == "Display.HdFeatures") return value == "on" && !g_pack.All();
    if (ref == "Display.HdMenuPanels") return value == "1" && !g_pack.panels;
    if (ref == "Display.LoadingDragons") return value == "1" && !g_pack.dragons;
    if (ref == "Display.HdPortraits") return value == "1" && !g_pack.portraits;
    return ref == "Display.WideMenusBackdrop" && value == "painted" && !g_pack.panels;
}
const char* HdPackGrey(const std::string& ref) {
    return (ref == "Display.HdMenuPanels" && !g_pack.panels) || (ref == "Display.LoadingDragons" && !g_pack.dragons) ? T("DS2Revival-HD.zip is not installed. Press the button to see how to install it.") : nullptr;
}

const char* HdPanelsGrey(const std::string& ref, const std::string& all, const std::string& panels) {
    if (ref != "Display.WideMenus" && ref != "Display.NativeMenus" && ref != "Display.WideMenusBackdrop") return nullptr;
    if (!g_pack.panels || !ds2::HdOn(ds2::ParseHd(all.c_str()), panels == "1")) return nullptr;
    return T("The HD menu panels decide this while they are on. To choose it yourself, turn them off in the category HD features.");
}

std::vector<std::string> HdPackHelp() {
    const std::string copy = T("Open the ZIP and copy the Mods folder in it into the game folder, beside DungeonSiege2.exe.");
    const std::string close = std::string("1. ") + T("Close the game."), start = T("Start the game again.");
    if (g_pack.found == HdPack::Found::Folder) {
        const std::string there = g_pack.where == "." ? std::string(T("the game folder itself")) : g_pack.where;
        return {T("The HD pack is in the wrong folder."), "", std::string(T("Found in: ")) + there, "", close,
                std::string("2. ") + T("Move the DS2Revival-HD folders from there into the Mods folder beside DungeonSiege2.exe."),
                "3. " + start};
    }
    if (g_pack.found == HdPack::Found::Zip)
        return {T("The HD pack is not extracted yet."), "", std::string(T("Found: ")) + g_pack.where, "", close, "2. " + copy, "3. " + start};
    std::vector<std::string> v;
    if (g_pack.panels || g_pack.portraits || g_pack.dragons)
        v = {T("The installed HD pack is an older one or incomplete."), "",
             T(!g_pack.portraits ? "The companion and pet portraits are missing. Get the current DS2Revival-HD.zip:"
               : !g_pack.panels  ? "The menu panels are missing. Get the current DS2Revival-HD.zip:"
                                 : "The dragons of the loading screen are missing. Get the current DS2Revival-HD.zip:")};
    else
        v = {T("The HD pack is not installed."), "", T("The HD menu panels, the dragons of the loading screen and the regenerated companion and pet portraits are a separate download, DS2Revival-HD.zip.")};
    for (const std::string& s : {std::string(), std::string("1. ") + T("Download DS2Revival-HD.zip with the button below."), std::string("2. ") + T("Close the game."),
                                 "3. " + copy, "4. " + start, std::string(), std::string(T("When it is right, there is a folder Mods\\DS2Revival-HD beside DungeonSiege2.exe."))})
        v.push_back(s);
    return v;
}

}  // namespace options
