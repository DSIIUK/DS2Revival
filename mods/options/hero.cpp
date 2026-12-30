#include "hero.h"
#include "leave.h"
#include "language.h"
#include "enginetext.h"
#include "../common/patch.h"
#include "../common/plugin.h"
#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>

namespace options::hero {

const ValueDef kValueDefs[kValues] = {
    {"Level", "uber", "A higher level brings its skill points along."},
    {"Extra skill points", nullptr, "Points on top of the one that comes with each level."},
    {"Melee", "melee", "Swords, axes, maces and other weapons for close combat."},
    {"Ranged", "ranged", "Bows, crossbows and thrown weapons."},
    {"Combat magic", "combat magic", "Spells of combat magic."},
    {"Nature magic", "nature magic", "Spells of nature magic."},
    {"Strength", "strength", "More health, more damage in close combat, and heavier armor can be worn."},
    {"Dexterity", "dexterity", "More damage with ranged weapons and a better chance to hit and to avoid hits."},
    {"Intelligence", "intelligence", "More mana and stronger spells."},
};
const char* const kKindText[kKinds] = {
    "Body armor", "Helmet", "Gloves", "Boots", "Shield", "Sword or dagger", "Axe", "Mace", "Hammer", "Club", "Staff", "Cestus", "Bow or thrown weapon", "Crossbow", "Amulet", "Ring",
    "Combat magic spell", "Nature magic spell", "Spellbook", "Reagent", "Recipe", "Health potion", "Mana potion", "Rejuvenation potion",
};

namespace {

constexpr const char* kMark = "dsr:edited";   // a value of the hero that the game saves with them (server/ds2master/plausibility.py reads it)
constexpr int kMainPack = 16;                 // eInventoryLocation: the pack's first page

struct Coll { void** first; void** last; };   // GopColl
struct {
    void*(__cdecl* server)(); void*(__cdecl* bits)(); void*(__cdecl* content)(); void*(__cdecl* skills)(); void*(__cdecl* manager)(); void*(__cdecl* config)();
    bool(__cdecl* single)(); unsigned(__stdcall* skillSize)();
    void*(__thiscall* hero)(void*); void*(__thiscall* party)(void*);
    const Coll*(__thiscall* children)(void*); void*(__thiscall* actor)(void*); void*(__thiscall* inventory)(void*); void*(__thiscall* common)(void*);
    const void*(__thiscall* goid)(void*);
    void(__thiscall* screenName)(void*, void*);
    int(__thiscall* gold)(void*); void(__thiscall* setGold)(void*, int); int(__thiscall* maxGold)(void*);
    int(__thiscall* bonus)(void*); void(__thiscall* setBonus)(void*, int);
    void*(__thiscall* skill)(void*, const char*); bool(__thiscall* setSkill)(void*, const char*, float, bool);
    float(__thiscall* natural)(void*); float(__thiscall* shown)(void*, const char*); float(__thiscall* maxSkill)(void*); float(__thiscall* maxLevel)(void*);
    void(__thiscall* refreshPoints)(void*, const void*); void(__thiscall* dirty)(void*, bool);
    int(__thiscall* freePoints)(void*, void*); const char* const*(__thiscall* slotSkill)(void*, int); void(__thiscall* clearSlot)(void*, int);
    void(__thiscall* activePower)(void*, const void*); void(__thiscall* inventoryChanged)(void*, bool);
    void*(__cdecl* shell)(); void*(__cdecl* portraits)(); int(__thiscall* portrait)(void*, const void*); void*(__thiscall* window)(void*, const char*, const char*); void(__thiscall* unpress)(void*); void(__thiscall* tick)(void*, bool);
    int(__thiscall* addItem)(void*, int, const void*); int(__thiscall* place)(void*, void*, int, bool); int(__thiscall* takeOut)(void*, void*, bool);
    void(__thiscall* setMark)(void*, const void*, const char*, const char*, bool, int); bool(__thiscall* mark)(void*, const void*, const char*, const char*, bool);
    void(__thiscall* setSlot)(void*, int, const void*); float(__thiscall* base)(void*);
    void*(__cdecl* items)(); const void*(__thiscall* itemTable)(void*);
    int(__thiscall* recordInt)(void*, const char*); bool(__thiscall* recordBool)(void*, const char*);
    void*(__thiscall* recordText)(void*, void*, const char*); void*(__thiscall* recordTemplate)(void*, void*, void*);
    void*(__thiscall* templateName)(void*, void*, const char*); void*(__thiscall* templateText)(void*, void*, const char*, const void*);
    bool(__thiscall* alive)(const void*); void*(__thiscall* goOf)(const void*); void(__thiscall* erase)(void*, void*); void*(__cdecl* goDb)();
} g;
bool Engine() {
    static const bool ok = [] {
        const struct { void* at; const char* name; } want[] = {
            {&g.server, "?FUBI_GetClassSingleton@Server@@CAPAV1@XZ"}, {&g.bits, "?FUBI_GetClassSingleton@GoBits@@SAPAV1@XZ"},
            {&g.content, "?FUBI_GetClassSingleton@ContentDb@@CAPAV1@XZ"}, {&g.skills, "?FUBI_GetClassSingleton@Skills@@CAPAV1@XZ"},
            {&g.manager, "?FUBI_GetClassSingleton@UISkillManager@@CAPAV1@XZ"}, {&g.config, "?FUBI_GetClassSingleton@Config@@CAPAV1@XZ"},
            {&g.single, "?IsSinglePlayer@@YA_NXZ"}, {&g.skillSize, "?FUBI_PodGetSize@Skill@@SAIXZ"},
            {&g.hero, "?GetScreenHero@Server@@QAEPAVGo@@XZ"}, {&g.party, "?GetScreenParty@Server@@QAEPAVGo@@XZ"},
            {&g.children, "?GetChildren@Go@@QBEABUGopColl@@XZ"}, {&g.actor, "?GetActor@Go@@QAEPAVGoActor@@XZ"},
            {&g.inventory, "?GetInventory@Go@@QAEPAVGoInventory@@XZ"}, {&g.common, "?GetCommon@Go@@QAEPAVGoCommon@@XZ"},
            {&g.goid, "?GetGoid@Go@@QBEPBUGoid_@@XZ"}, {&g.screenName, "?GetScreenName@GoCommon@@QBEXAAV?$gpbstring@D@@@Z"},
            {&g.gold, "?GetGold@GoInventory@@QBEHXZ"}, {&g.setGold, "?SSetGold@GoInventory@@QAEXH@Z"}, {&g.maxGold, "?GetMaxPartyGold@ContentDb@@QBEHXZ"},
            {&g.bonus, "?GetBonusSkillPoints@GoActor@@QBEHXZ"}, {&g.setBonus, "?SetBonusSkillPoints@GoActor@@QAEXH@Z"},
            {&g.skill, "?GetSkill@GoActor@@QBEPAVSkill@@PBD@Z"}, {&g.setSkill, "?SetSkillLevelBase@GoActor@@QAE_NPBDM_N@Z"},
            {&g.natural, "?GetNaturalLevel@Skill@@QBEMXZ"}, {&g.maxSkill, "?GetMaxLevel@Skill@@QBEMXZ"}, {&g.maxLevel, "?GetMaxLevelUber@Skills@@QBEMXZ"},
            {&g.refreshPoints, "?RSResetSkillPoints@UISkillManager@@QAEXPBUGoid_@@@Z"}, {&g.dirty, "?SetModifiersDirty@Go@@QAEX_N@Z"},
            {&g.slotSkill, "?GetQuickSlotSkill@GoActor@@QBEABV?$gpbstring@D@@H@Z"}, {&g.activePower, "?RSSetCurrentActiveSkill@GoActor@@QAEXABV?$gpbstring@D@@@Z"},
            {&g.inventoryChanged, "?SSetInventoryDirty@GoInventory@@QAEX_N@Z"},
            {&g.shell, "?FUBI_GetClassSingleton@UIShell@@CAPAV1@XZ"}, {&g.portraits, "?FUBI_GetClassSingleton@UIPartyManager@@CAPAV1@XZ"},
            {&g.portrait, "?GetCharacterPartyIndex@UIPartyManager@@QAEHPBUGoid_@@@Z"}, {&g.window, "?FindUIWindow@UIShell@@QAEPAVUIWindow@@PBD0@Z"},
            {&g.unpress, "?ResetButtonStatus@UIRadioButton@@QAEXXZ"}, {&g.tick, "?SetCheck@UIRadioButton@@QAEX_N@Z"},
            {&g.addItem, "?RSCreateAddItem@GoInventory@@QAEPAUCookie__@FuBi@@W4eInventoryLocation@@ABV?$gpbstring@D@@@Z"},
            {&g.place, "?RSSetLocation@GoInventory@@QAEPAUCookie__@FuBi@@PAVGo@@W4eInventoryLocation@@_N@Z"},
            {&g.takeOut, "?RSRemove@GoInventory@@QAEPAUCookie__@FuBi@@PAVGo@@_N@Z"},
            {&g.setMark, "?SSetGoBitBool@GoBits@@QAEXPBUGoid_@@PBD1_NW4eGoBitType@@@Z"},
            {&g.mark, "?GetGoBitBool@GoBits@@QBE_NPBUGoid_@@PBD1_N@Z"}, {&g.base, "?GetLevelNoBias@Skill@@QBEMXZ"}, {&g.shown, "?GetSkillLevel@GoActor@@QBEMPBD@Z"},
            {&g.items, "?FUBI_GetClassSingleton@PContentDb@@CAPAV1@XZ"}, {&g.itemTable, "?GetItemDb@PContentDb@@QAEPBVIFdtTable@FuBi@@XZ"},
            {&g.recordInt, "?GetInt@RecordWrapper@Skrit@@QBEHPBD@Z"}, {&g.recordBool, "?GetBool@RecordWrapper@Skrit@@QBE_NPBD@Z"},
            {&g.recordText, "?GetString@RecordWrapper@Skrit@@QBE?AV?$gpbstring@D@@PBD@Z"},
            {&g.recordTemplate, "?GetTemplateName@PContentDb@@QBE?AV?$gpbstring@D@@PAVRecordWrapper@Skrit@@@Z"},
            {&g.templateName, "?GetTemplateScreenName@ContentDb@@QBE?AV?$gpbstring@D@@PBD@Z"},
            {&g.templateText, "?GetTemplateString@ContentDb@@QAE?AV?$gpbstring@D@@PBDABV2@@Z"},
            {&g.alive, "?IsValid@Goid_@@ABE_NXZ"}, {&g.goOf, "?GetGo@Goid_@@ABEPAVGo@@XZ"},
            {&g.erase, "?SMarkForDeletion@GoDb@@QAEXPAVGo@@@Z"}, {&g.goDb, "?FUBI_GetClassSingleton@GoDb@@CAPAV1@XZ"},
        };
        for (const auto& w : want) {
            FARPROC p = GetProcAddress(GetModuleHandleA(nullptr), w.name);
            if (!p) { ds2::log().Write("SKIP hero editor: %s not found", w.name); return false; }
            *static_cast<FARPROC*>(w.at) = p;
        }
        // Two that are not exported. The points a character can spend: the call in the refresh of the skill page, after "mov ecx, the skill table; push the character".
        const BYTE* f = reinterpret_cast<const BYTE*>(Export<void*>("?ResetSkillPoints@UISkillManager@@QAEXXZ"));
        if (f && f[0x19] == 0x8B && f[0x1a] == 0x0D && f[0x20] == 0xFF && f[0x23] == 0xE8) g.freePoints = reinterpret_cast<int(__thiscall*)(void*, void*)>(EngineText::Target(reinterpret_cast<DWORD>(f) + 0x23));
        // Taking a power out of its slot: found by its shape and by the place of the slots, which the exported reader names (a jump to "lea ecx, [esi+place]").
        const BYTE* r = reinterpret_cast<const BYTE*>(g.slotSkill);
        if (r[4] == 0xE9) r += 9 + *reinterpret_cast<const LONG*>(r + 5);
        if (r[0x0f] == 0x8D && r[0x10] == 0x8E && *reinterpret_cast<const DWORD*>(r + 0x11) < 0x7c + 0x80) {
            const unsigned at = *reinterpret_cast<const DWORD*>(r + 0x11);
            char shape[320];
            std::snprintf(shape, sizeof(shape), "55 8B EC 51 56 57 8B F1 8D 45 08 50 8D 45 FC 8D BE %02X 00 00 00 50 8B CF E8 ? ? ? ? 8B 45 FC 3B 86 %02X 00 00 00 74 0C 50 8D 45 08 50 8B CF E8 ? ? ? ? 5F 5E C9 C2 04 00", at, at + 4);
            g.clearSlot = reinterpret_cast<void(__thiscall*)(void*, int)>(ds2::FindUnique(shape));
            // ... and putting one in: it empties the slot first ("push slot; call"), then looks for the slot in the same place.
            std::snprintf(shape, sizeof(shape), "55 8B EC 83 EC 18 53 8B 5D 0C 56 8B F1 57 8D BE ? 00 00 00 8B 07 83 78 F4 00 74 30 FF 75 08 E8 ? ? ? ? 6A FF 57 50 E8 ? ? ? ? 83 C4 0C 84 C0 74 18 6A FF 57 53 E8 ? ? ? ? 83 C4 0C 84 C0 75 08 53 8B CE E8 ? ? ? ? FF 75 08 8B CE E8 ? ? ? ? 8B 86 %02X 00 00 00", at + 4);
            g.setSlot = reinterpret_cast<void(__thiscall*)(void*, int, const void*)>(ds2::FindUnique(shape));
        }
        if (!g.freePoints || !g.clearSlot || !g.setSlot) { ds2::log().Write("SKIP hero editor: %s not found", g.freePoints ? "the power slots" : "the count of skill points"); return false; }
        return true;
    }();
    return ok;
}

int Whole(float v) { return static_cast<int>(std::floor(v + 0.0005f)); }
// An engine function that returns a text writes it where the first argument points.
template <class F> std::string Text(F call) {
    alignas(8) BYTE raw[16] = {};
    call(raw);
    const char* c = *reinterpret_cast<const char* const*>(raw);
    std::string s = c ? c : "";
    EngineText::Free(raw);
    return s;
}

// The online world (DS2Online.asi) runs as a single player game, but the others there play fair.
bool Alone() {
    HMODULE online = GetModuleHandleA("DS2Online.asi");
    auto in = online ? reinterpret_cast<int(__stdcall*)()>(GetProcAddress(online, "DS2InMmo")) : nullptr;
    return g.single() && !(in && in());
}
void* Hero() {
    if (InMainMenu() || !Engine() || !Alone()) return nullptr;
    void* server = g.server();
    return server ? g.hero(server) : nullptr;
}
std::string NameOf(void* go) {
    EngineText name("");
    void* common = g.common(go);
    if (!common || !name.ok) return "";
    g.screenName(common, name.b);
    const char* c = *reinterpret_cast<const char* const*>(name.b);
    return c ? c : "";
}
// The game keeps the skills of an actor one after the other: walked from the one it finds by name to both ends of the list.
template <class F> void EachSkill(void* actor, F f) {
    const BYTE* one = static_cast<const BYTE*>(g.skill(actor, "uber"));
    const unsigned size = g.skillSize();
    const BYTE* const* list = reinterpret_cast<const BYTE* const*>(static_cast<const BYTE*>(actor) + 0x18);
    if (!one || !size || list[0] > one || list[1] <= one || (one - list[0]) % size || (list[1] - list[0]) % size) return;
    for (const BYTE* s = list[0]; s < list[1]; s += size) f(*reinterpret_cast<const char* const*>(s), g.natural(const_cast<BYTE*>(s)), g.base(const_cast<BYTE*>(s)));
}
int FreePoints(void* go) { return g.freePoints(g.skills(), go); }   // the game's own count: level + extra points - what is spent (powers cost nothing)
constexpr const char* const kOwn[] = {"uber", "melee", "ranged", "combat magic", "nature magic", "strength", "dexterity", "intelligence", "spent skill points", "monster_level"};
bool Learned(const char* name) { return std::none_of(std::begin(kOwn), std::end(kOwn), [&](const char* own) { return !_stricmp(name, own); }); }   // skill points or a power
// The game itself has no way back. So: every skill and power to nothing, then the powers that are gone out of their slots.
void TakeBackPoints(void* go) {
    void* actor = g.actor(go);
    std::vector<std::string> names;
    EachSkill(actor, [&](const char* name, float natural, float) {
        if (natural > 0 && Learned(name)) names.push_back(name);
    });
    for (const std::string& n : names) {
        g.setSkill(actor, n.c_str(), 0, true);
        g.setSkill(actor, n.c_str(), 0, false);
    }
    for (int slot = 0; slot <= 4; ++slot) {
        const char* power = *g.slotSkill(actor, slot);
        if (!power || std::none_of(names.begin(), names.end(), [&](const std::string& n) { return !_stricmp(n.c_str(), power); })) continue;
        g.clearSlot(actor, slot);
        // As the inventory does when a power is taken out: its button is not pressed any more, none is the active one now, and the slots are drawn again.
        // The ring around the active one is the tick of that button; the inventory leaves it on the empty slot.
        const std::string button = "radio_button_power_" + std::to_string(slot) + "_" + std::to_string(g.portrait(g.portraits(), g.goid(go)));   // it counts from 1
        if (void* b = g.window(g.shell(), button.c_str(), nullptr)) { g.unpress(b); g.tick(b, false); }
    }
    EngineText none("");
    if (!names.empty() && none.ok) g.activePower(actor, none.b);
    g.inventoryChanged(g.inventory(go), true);
    ds2::log().Write("hero editor: %zu skill(s) and power(s) back to nothing", names.size());
}
void Changed(void* go) {   // life, damage and the skill page follow
    g.dirty(go, true);
    g.refreshPoints(g.manager(), g.goid(go));
}
// ---- the copy of the saves ------------------------------------------------------------------------------------------------------------------
// Where the game saves: its own answer (it knows user_path and save_path of the command line and the ini). The function is not exported; it is
// the call behind the only place that asks for "%save_path%" alone (the check of the free disk space).
std::string SavePath() {
    using Resolve_t = void*(__thiscall*)(void*, void*, const char*, unsigned);
    static const Resolve_t resolve = [] {
        const DWORD at = ds2::FindUnique("68 ? ? ? ? 8D 45 F4 50 E8 ? ? ? ? 8D 45 E0 50 8D 45 D8 50 8D 45 E8 50 FF 75 F4");
        const char* what = at ? *reinterpret_cast<const char* const*>(at + 1) : nullptr;
        return what && !std::strcmp(what, "%save_path%") ? reinterpret_cast<Resolve_t>(at + 14 + *reinterpret_cast<const LONG*>(at + 10)) : nullptr;
    }();
    void* config = g.config();
    if (!resolve || !config) return "";
    alignas(8) BYTE raw[16] = {};
    resolve(config, raw, "%save_path%", 0);
    const char* c = *reinterpret_cast<const char* const*>(raw);
    std::string path = c ? c : "";
    EngineText::Free(raw);
    while (!path.empty() && (path.back() == '\\' || path.back() == '/')) path.pop_back();
    return path;
}
bool CopyTree(const std::string& from, const std::string& to, int depth, int& files) {
    if (!CreateDirectoryA(to.c_str(), nullptr) && GetLastError() != ERROR_ALREADY_EXISTS) return false;
    WIN32_FIND_DATAA fd;
    const HANDLE h = FindFirstFileA((from + "\\*").c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) return false;
    bool ok = true;
    do {
        const std::string name = fd.cFileName;
        if (name == "." || name == "..") continue;
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) ok = depth <= 0 || CopyTree(from + "\\" + name, to + "\\" + name, depth - 1, files);
        else { ok = CopyFileA((from + "\\" + name).c_str(), (to + "\\" + name).c_str(), TRUE) != 0; ++files; }
    } while (ok && FindNextFileA(h, &fd));
    FindClose(h);
    return ok;
}
// Every file of `from`, and its size and time, as "path|size|time": a copy keeps the time.
void List(const std::string& from, const std::string& below, int depth, std::vector<std::string>& out) {
    WIN32_FIND_DATAA fd;
    const HANDLE h = FindFirstFileA((from + below + "\\*").c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) return;
    do {
        const std::string name = below + "\\" + fd.cFileName;
        if (!std::strcmp(fd.cFileName, ".") || !std::strcmp(fd.cFileName, "..")) continue;
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) { if (depth > 0) List(from, name, depth - 1, out); }
        else out.push_back(name + "|" + std::to_string(fd.nFileSizeLow) + "|" + std::to_string(fd.ftLastWriteTime.dwHighDateTime) + "," + std::to_string(fd.ftLastWriteTime.dwLowDateTime));
    } while (FindNextFileA(h, &fd));
    FindClose(h);
    std::sort(out.begin(), out.end());
}
// The last copy (they are named by date and time) still holds what is saved now.
constexpr const char *kCopies = "Before hero edits", *kRequest = "go back.txt";
std::vector<std::string> CopyFolders(const std::string& all) {
    std::vector<std::string> v;
    WIN32_FIND_DATAA fd;
    const HANDLE h = FindFirstFileA((all + "\\20*").c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) return v;
    do if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) v.push_back(fd.cFileName); while (FindNextFileA(h, &fd));
    FindClose(h);
    std::sort(v.rbegin(), v.rend());
    return v;
}
std::vector<std::string> Listed(const std::string& folder) {
    std::vector<std::string> v;
    List(folder, "", 2, v);
    return v;
}
// Before a change: the heroes as they were saved last. Not again when the last copy still holds just that.
bool CopySaves() {
    const std::string save = SavePath(), from = save + "\\SinglePlayer", all = save + "\\" + kCopies;
    const bool none = !save.empty() && GetFileAttributesA(from.c_str()) == INVALID_FILE_ATTRIBUTES;   // a new hero, never saved
    if (none) return true;
    const std::vector<std::string> had = save.empty() ? std::vector<std::string>() : CopyFolders(all);
    if (!had.empty() && Listed(from) == Listed(all + "\\" + had[0])) return true;
    SYSTEMTIME t;
    GetLocalTime(&t);
    char when[32];
    std::snprintf(when, sizeof(when), "%04d-%02d-%02d %02d-%02d-%02d", t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute, t.wSecond);
    int files = 0;
    if (!save.empty()) CreateDirectoryA(all.c_str(), nullptr);
    const bool ok = !save.empty() && CopyTree(from, all + "\\" + when, 2, files);
    if (ok) ds2::log().Write("hero editor: %d file(s) of %s copied to %s\\%s", files, from.c_str(), all.c_str(), when);
    else ds2::log().Write("FAIL hero editor: the saves in '%s' could not be copied (error %lu); nothing is changed", from.c_str(), GetLastError());
    return ok;
}
void RemoveTree(const std::string& folder, int depth) {   // only for a folder that was made here, or whose content is in a copy
    WIN32_FIND_DATAA fd;
    const HANDLE h = FindFirstFileA((folder + "\\*").c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) return;
    do {
        const std::string name = fd.cFileName;
        if (name == "." || name == "..") continue;
        if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) DeleteFileA((folder + "\\" + name).c_str());
        else if (depth > 0) RemoveTree(folder + "\\" + name, depth - 1);
    } while (FindNextFileA(h, &fd));
    FindClose(h);
    RemoveDirectoryA(folder.c_str());
}
// When a hero in that folder was saved: the time of its newest file, "2026-12-30 14:05" ("" = nothing is there).
std::string SavedAt(const std::string& folder) {
    FILETIME newest = {};
    WIN32_FIND_DATAA fd;
    const HANDLE h = FindFirstFileA((folder + "\\*.ds2party").c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) return "";
    do if (CompareFileTime(&fd.ftLastWriteTime, &newest) > 0) newest = fd.ftLastWriteTime; while (FindNextFileA(h, &fd));
    FindClose(h);
    SYSTEMTIME utc, t;
    if (!FileTimeToSystemTime(&newest, &utc) || !SystemTimeToTzSpecificLocalTime(nullptr, &utc, &t)) return "";
    char when[32];
    std::snprintf(when, sizeof(when), "%04d-%02d-%02d %02d:%02d", t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute);
    return when;
}
// Only in the main menu: nothing of the hero is in use there. What is saved now is copied first, so going back can itself be taken back.
bool Swap(const std::string& folder, const std::string& hero) {
    const std::string save = SavePath(), all = save + "\\" + kCopies, from = all + "\\" + folder + "\\" + hero, live = save + "\\SinglePlayer\\" + hero;
    if (save.empty() || folder.empty() || hero.empty() || SavedAt(from).empty() || !CopySaves()) { ds2::log().Write("FAIL hero editor: %s cannot go back to the copy '%s'", hero.c_str(), folder.c_str()); return false; }
    const std::string aside = all + "\\replaced " + std::to_string(GetTickCount());
    const bool was = GetFileAttributesA(live.c_str()) != INVALID_FILE_ATTRIBUTES;
    int files = 0;
    if (was && !MoveFileA(live.c_str(), aside.c_str())) { ds2::log().Write("FAIL hero editor: %s could not be moved (error %lu)", live.c_str(), GetLastError()); return false; }
    if (!CopyTree(from, live, 1, files)) {
        ds2::log().Write("FAIL hero editor: %s could not be copied back (error %lu); the save stays as it was", from.c_str(), GetLastError());
        RemoveTree(live, 1);
        if (was) MoveFileA(aside.c_str(), live.c_str());
        return false;
    }
    if (was) RemoveTree(aside, 1);
    ds2::log().Write("hero editor: %s is back as in the copy %s (%d file(s))", hero.c_str(), folder.c_str(), files);
    return true;
}
bool ReadRequest(std::string& folder, std::string& hero) {
    const std::string path = SavePath() + "\\" + kCopies + "\\" + kRequest;
    FILE* f = nullptr;
    char line[2][128] = {};
    if (fopen_s(&f, path.c_str(), "r") || !f) return false;
    for (auto& l : line) { if (!std::fgets(l, sizeof(l), f)) l[0] = 0; l[std::strcspn(l, "\r\n")] = 0; }
    std::fclose(f);
    folder = line[0];
    hero = line[1];
    return folder.find_first_of("\\/:") == std::string::npos && hero.find_first_of("\\/:") == std::string::npos && !folder.empty() && !hero.empty();
}
std::string g_waiting;              // the hero of the request

// ---- the items ------------------------------------------------------------------------------------------------------------------------------
struct Wrapped { void* table; void* owner; const void* of; };             // Skrit::RecordWrapper
struct Records { void* allocator; void** first; void** last; void** end; };   // the game's vector of its records (which it keeps: the table lives as long as the game)

int KindOf(int type, int part, int attack) {
    const int first = ds2::ExeKind() == ds2::Exe::BrokenWorld ? 10 : 9;   // eItemSpecificType: body armor; Broken World has one kind more before it
    switch (type) {
        case 0: return part >= first && part <= first + 4 ? kBody + part - first : -1;
        case 1: { static const int k[] = {-1, kAxe, kClub, kSword, kHammer, kMace, kStaff, kSword, kCestus, kBow, kCrossbow}; return attack > 0 && attack < static_cast<int>(std::size(k)) ? k[attack] : -1; }
        case 2: return kAmulet;
        case 3: return kRing;
        case 4: return part == first + 9 ? kCombatSpell : part == first + 10 ? kNatureSpell : -1;
        case 6: return part == first + 7 ? kHealth : part == first + 8 ? kMana : part == first + 11 ? kBoth : -1;
        case 7: return kSpellbook;
        case 8: return kReagent;
        case 9: return kRecipe;   // Broken World
        default: return -1;
    }
}

// ---- changing and taking back ---------------------------------------------------------------------------------------------------------------
struct SkillWas { std::string name; float natural, base; };
struct MemberWas {
    const void* id;
    std::vector<SkillWas> skills;
    int extra = -1;                 // -1 = not changed
    bool slots = false, marked = false;
    std::string slot[5];
};
struct Step { std::vector<MemberWas> of; int gold = 0; std::vector<const void*> items; std::string after; };
std::vector<Step> g_steps;

void* GoOf(const void* id) { return id && g.alive(id) ? g.goOf(id) : nullptr; }
void SetMark(void* go, bool on) { g.setMark(g.bits(), g.goid(go), "default", kMark, on, 1); }   // 1: saved with the character
bool Marked(void* go) { return g.mark(g.bits(), g.goid(go), "default", kMark, false); }
std::vector<void*> Party() {
    std::vector<void*> v;
    void* hero = Hero();
    if (!hero || !g.actor(hero) || !g.inventory(hero)) return v;
    v.push_back(hero);
    if (void* party = g.party(g.server()))
        for (void** m = g.children(party)->first; m != g.children(party)->last; ++m)
            if (*m != hero && g.actor(*m) && g.inventory(*m) && g.skill(g.actor(*m), "uber")) v.push_back(*m);
    return v;
}
// What the party has: nobody has gained anything between two times when this is the same.
std::string Standing() {
    std::string s = std::to_string(Gold());
    for (void* go : Party()) {
        double sum = 0;
        EachSkill(g.actor(go), [&](const char*, float natural, float) { sum += natural; });
        s += "/" + std::to_string(sum) + "," + std::to_string(g.children(go)->last - g.children(go)->first);
    }
    return s;
}
// The game makes the item itself, from the words its own chests use. That alone gives it to the character without a place in the pack, where nobody
// would ever see it: the place is a second step, and it says when there is no room. An item without a place is taken away again.
bool g_noRoom;   // why the last item was not made
const void* MakeItem(void* go, const Item& item, Make make) {
    const std::string words = "#" + item.tpl + (item.variant.empty() ? "" : ":" + item.variant) + (!item.magic ? "" : make == kRare ? "/-rare" : "/-no_mod");
    void* pack = g.inventory(go);
    const std::vector<void*> before(g.children(go)->first, g.children(go)->last);
    EngineText text(words.c_str());
    g_noRoom = false;
    if (!text.ok) return nullptr;
    g.addItem(pack, kMainPack, text.b);
    for (void** c = g.children(go)->first; c != g.children(go)->last; ++c) {
        if (std::find(before.begin(), before.end(), *c) != before.end()) continue;
        void* made = *c;
        const int placed = g.place(pack, made, kMainPack, true);   // -1 = done (a call that worked), anything else = why not
        ds2::log().Write("hero editor: %s for %s: %s%s", words.c_str(), NameOf(go).c_str(), NameOf(made).c_str(), placed == -1 ? "" : ", no room");
        if (placed == -1) return g.goid(made);
        g_noRoom = true;
        g.takeOut(pack, made, false);
        g.erase(g.goDb(), made);
        return nullptr;
    }
    ds2::log().Write("FAIL hero editor: the game made nothing from %s", words.c_str());
    return nullptr;
}

}  // namespace

const char* Refusal() {
    if (!Engine()) return T("The hero editor does not know this version of the game.");
    if (InMainMenu()) return T("Load a hero in single player first.");
    if (!Alone()) return T("Not in multiplayer: only in a single player game.");
    return Party().empty() ? T("Load a hero in single player first.") : nullptr;
}

std::vector<Member> Members() {
    std::vector<Member> v;
    for (void* go : Party()) {
        Member m;
        void* actor = g.actor(go);
        m.id = g.goid(go);
        m.name = NameOf(go);
        m.free = std::max(0, FreePoints(go));
        for (int i = 0; i < kValues; ++i) {
            if (i == kExtra) { m.now[i] = g.bonus(actor); m.most[i] = std::max(200, m.now[i]); continue; }
            void* skill = g.skill(actor, kValueDefs[i].skill);
            if (!skill) continue;   // (now, least and most stay 0: the window leaves it out)
            const float cap = g.maxSkill(skill);
            m.now[i] = Whole(g.natural(skill));
            if (i != kLevel) m.bonus[i] = Whole(g.shown(actor, kValueDefs[i].skill)) - m.now[i];
            m.least[i] = i == kLevel || i >= kStrength ? 1 : 0;
            m.most[i] = std::max(m.now[i], i == kLevel ? std::max(1, Whole(g.maxLevel(g.skills()))) : cap >= 1 && cap < 1000 ? Whole(cap) : 100);
            m.least[i] = std::min(m.least[i], m.now[i]);
        }
        v.push_back(std::move(m));
    }
    return v;
}
void* Portrait(const Member& m) {
    void* shell = g.shell();
    const int at = shell ? g.portrait(g.portraits(), m.id) : 0;   // it counts from 1
    return at > 0 ? g.window(shell, ("awp_itemslot_portrait_" + std::to_string(at)).c_str(), "character_awp") : nullptr;
}
int Gold() { void* hero = Hero(); return hero ? g.gold(g.inventory(hero)) : 0; }
int MostGold() { return g.maxGold(g.content()); }

const std::vector<Item>& Items() {
    static std::vector<Item> all;
    if (!all.empty() || !Engine()) return all;
    const DWORD t0 = GetTickCount();
    void* db = g.items();
    const void* table = db ? g.itemTable(db) : nullptr;
    if (!table) return all;
    Records found = {};   // (the script side's own Query wants a script as the owner of its answer; the table's does not)
    (*static_cast<void(__thiscall* const* const*)(const void*, const char*, Records*)>(table))[5](table, "(item_level >= 0) || (item_level < 0)", &found);
    EngineText none("");
    for (void** r = found.first; r != found.last; ++r) {
        Wrapped rec{nullptr, nullptr, *r};
        Item i;
        i.kind = KindOf(g.recordInt(&rec, "item_type"), g.recordInt(&rec, "item_specific_type"), g.recordInt(&rec, "item_attack_class"));
        i.tpl = Text([&](void* o) { g.recordTemplate(db, o, &rec); });
        i.name = Text([&](void* o) { g.templateName(g.content(), o, i.tpl.c_str()); });
        if (i.kind < 0 || i.tpl.empty() || i.name.empty()) continue;
        i.variant = Text([&](void* o) { g.recordText(&rec, o, "variant_name"); });
        i.icon = Text([&](void* o) { g.templateText(g.content(), o, (i.tpl + ":gui:inventory_icon").c_str(), none.b); });
        i.need = Text([&](void* o) { g.templateText(g.content(), o, (i.tpl + ":gui:equip_requirements").c_str(), none.b); });
        const auto places = [&](const char* side) { return std::clamp(std::atoi(Text([&](void* o) { g.templateText(g.content(), o, (i.tpl + side).c_str(), none.b); }).c_str()), 1, 8); };
        i.width = places(":gui:inventory_width");
        i.height = places(":gui:inventory_height");
        i.level = g.recordInt(&rec, "item_level");
        i.quality = g.recordBool(&rec, "allow_unique_mod") ? kUnique : g.recordBool(&rec, "allow_set_mod") ? kSet : kNormal;
        i.magic = i.quality == kNormal && g.recordBool(&rec, "allow_modifiers");
        i.find = i.name;
        CharLowerA(i.find.data());
        all.push_back(std::move(i));
    }
    std::sort(all.begin(), all.end(), [](const Item& a, const Item& b) { return a.find != b.find ? a.find < b.find : a.level != b.level ? a.level < b.level : a.tpl + a.variant < b.tpl + b.variant; });
    ds2::log().Write("hero editor: %zu items of %d in the game's list, %lu ms", all.size(), static_cast<int>(found.last - found.first), GetTickCount() - t0);
    return all;
}

// "melee:#item_level - 2.0,aegis:1": all of these; "|" between groups: one of them is enough. #item_level is the level of the item.
std::vector<Need> Needs(const Item& item, const Member&, const int* values) {
    std::vector<Need> v;
    size_t at = 0;
    const auto group = [&](const std::string& text) {
        Need n{"", true};
        for (size_t i = 0; i < text.size();) {
            const size_t end = std::min(text.find(',', i), text.size()), colon = text.find(':', i);
            if (colon >= end) break;
            const std::string skill = text.substr(text.find_first_not_of(' ', i), colon - text.find_first_not_of(' ', i));
            std::string sum = text.substr(colon + 1, end - colon - 1);
            double value = 0;
            const size_t level = sum.find("#item_level");
            if (level != std::string::npos) { value = item.level; sum = sum.substr(level + 11); }
            sum.erase(std::remove(sum.begin(), sum.end(), ' '), sum.end());
            value += std::atof(sum.c_str());
            for (int k = 0; k < kValues; ++k)
                if (kValueDefs[k].skill && !_stricmp(skill.c_str(), kValueDefs[k].skill) && value > 0) {   // (skills such as "aegis" are left out: they have no name to show here)
                    const int need = static_cast<int>(std::ceil(value - 0.0005));
                    n.text += (n.text.empty() ? "" : ", ") + std::string(T(kValueDefs[k].label)) + " " + std::to_string(need);
                    n.ok = n.ok && values[k] >= need;
                }
            i = end + 1;
        }
        if (!n.text.empty()) v.push_back(n);
    };
    while (at <= item.need.size()) {
        const size_t end = std::min(item.need.find('|', at), item.need.size());
        group(item.need.substr(at, end - at));
        at = end + 1;
    }
    return v;
}

Result Apply(const Plan& plan) {
    Result r;
    const std::vector<void*> party = Party();
    if (party.empty() || plan.of.size() != party.size()) { r.text = T("The party has changed. Nothing was done."); return r; }
    if (!CopySaves()) { r.text = T("Your saves could not be copied first, so nothing is changed. The log says why."); return r; }
    Step step;
    const std::vector<Member> members = Members();
    int count = 0;
    for (size_t k = 0; k < party.size(); ++k) {
        void *go = party[k], *actor = g.actor(go);
        const Change& c = plan.of[k];
        MemberWas was;
        was.id = g.goid(go);
        was.marked = Marked(go);
        const bool points = c.takeBack || c.to[kLevel] != members[k].now[kLevel] || c.to[kExtra] != members[k].now[kExtra];
        // What Undo needs: the values that change, and with the count of skill points also what they are spent on.
        EachSkill(actor, [&](const char* name, float natural, float base) {
            bool keep = points && Learned(name);
            for (int i = 0; i < kValues; ++i)
                if (kValueDefs[i].skill && !_stricmp(name, kValueDefs[i].skill)) keep = c.to[i] != members[k].now[i];
            if (keep) was.skills.push_back({name, natural, base});
        });
        if (points)
            for (int s = 0; s < 5; ++s) { was.slots = true; if (const char* power = *g.slotSkill(actor, s)) was.slot[s] = power; }
        bool changed = false;
        for (int i = 0; i < kValues; ++i) {
            if (c.to[i] == members[k].now[i]) continue;
            changed = true;
            bool ok = true;
            if (i == kExtra) { was.extra = members[k].now[i]; g.setBonus(actor, c.to[i]); }
            else ok = g.setSkill(actor, kValueDefs[i].skill, static_cast<float>(c.to[i]), true);
            ds2::log().Write("hero editor: %s of %s: %d -> %d%s", kValueDefs[i].label, members[k].name.c_str(), members[k].now[i], c.to[i], ok ? "" : " REFUSED");
        }
        if (c.takeBack) { TakeBackPoints(go); changed = true; }
        if (changed) Changed(go);
        for (const NewItem& n : c.items) {
            const Item& item = Items()[n.item];
            if (const void* made = MakeItem(go, item, n.make)) { step.items.push_back(made); changed = true; }
            else r.left.push_back(item.name);
        }
        if (changed) { step.of.push_back(std::move(was)); SetMark(go, true); ++count; }
    }
    if (plan.gold != Gold()) {
        step.gold = plan.gold - Gold();
        ds2::log().Write("hero editor: gold %d -> %d", Gold(), plan.gold);
        g.setGold(g.inventory(party[0]), plan.gold);
        ++count;
    }
    if (count) {   // the hero carries the mark for the whole party
        const void* hero = g.goid(party[0]);
        if (std::none_of(step.of.begin(), step.of.end(), [&](const MemberWas& w) { return w.id == hero; })) {
            MemberWas was;
            was.id = hero;
            was.marked = Marked(party[0]);
            step.of.push_back(was);
            SetMark(party[0], true);
        }
        step.after = Standing();
        g_steps.push_back(std::move(step));
    }
    r.ok = count > 0;
    r.text = T(r.left.empty() ? "Done. Save your game to keep it." : "No room in the pack:");
    return r;
}

// For the tests: the game makes the items [first, last) of the list one after the other for the hero, and each is taken away again at once.
void TestItems(int first, int last) {
    void* go = Hero();
    const std::vector<Item>& all = Items();
    int made = 0, none = 0, other = 0, full = 0;
    if (!go || Refusal()) return;
    for (int i = std::max(0, first); i < std::min<int>(last, static_cast<int>(all.size())); ++i) {
        const size_t had = g.children(go)->last - g.children(go)->first;
        const void* id = MakeItem(go, all[i], kPlain);
        void* item = id ? GoOf(id) : nullptr;
        if (!item) { ++(g_noRoom ? full : none); continue; }
        ++made;
        if (NameOf(item) != all[i].name) { ++other; ds2::log().Write("hero items: %s:%s is '%s', the list says '%s'", all[i].tpl.c_str(), all[i].variant.c_str(), NameOf(item).c_str(), all[i].name.c_str()); }
        g.takeOut(g.inventory(go), item, false);
        g.erase(g.goDb(), item);
        if (static_cast<size_t>(g.children(go)->last - g.children(go)->first) != had) ds2::log().Write("hero items: %s stays with the hero", all[i].tpl.c_str());
    }
    ds2::log().Write("hero items: %d to %d of %zu: %d made, %d too large for the pack, %d not made, %d with another name", first, last, all.size(), made, full, none, other);
}

bool CanUndo() { return !g_steps.empty() && Hero(); }
Result Undo() {
    Result r;
    if (!CanUndo()) return r;
    const Step step = std::move(g_steps.back());
    g_steps.pop_back();
    const bool played = Standing() != step.after;   // then the mark stays: something was won with the change
    const std::vector<void*> party = Party();
    int gone = 0;
    for (const void* id : step.items) {
        void* item = GoOf(id);
        void* owner = nullptr;
        for (void* go : party)
            if (item && std::find(g.children(go)->first, g.children(go)->last, item) != g.children(go)->last) owner = go;
        if (!owner) { ++gone; continue; }   // sold, dropped or given away: not ours to take any more
        ds2::log().Write("hero editor: undo: %s taken away", NameOf(item).c_str());
        g.takeOut(g.inventory(owner), item, false);
        g.erase(g.goDb(), item);
    }
    for (const MemberWas& w : step.of) {
        void* go = GoOf(w.id);
        if (!go || std::find(party.begin(), party.end(), go) == party.end()) continue;
        void* actor = g.actor(go);
        if (w.slots) TakeBackPoints(go);
        for (const SkillWas& s : w.skills) {
            g.setSkill(actor, s.name.c_str(), s.natural, true);
            g.setSkill(actor, s.name.c_str(), s.base, false);
        }
        if (w.extra >= 0) g.setBonus(actor, w.extra);
        for (int s = 0; w.slots && s < 5; ++s) {
            EngineText power(w.slot[s].c_str());
            if (!w.slot[s].empty() && power.ok) g.setSlot(actor, s, power.b);
        }
        if (!w.skills.empty() || w.extra >= 0) Changed(go);
        g.inventoryChanged(g.inventory(go), true);
        if (!w.marked && !played) SetMark(go, false);
        ds2::log().Write("hero editor: undo: %s has %zu value(s) back, %d free point(s)%s", NameOf(go).c_str(), w.skills.size(), FreePoints(go), w.marked || played ? "" : ", no mark");
    }
    if (step.gold && !party.empty()) g.setGold(g.inventory(party[0]), std::clamp(Gold() - step.gold, 0, MostGold()));
    r.ok = true;
    r.text = T(gone ? "Taken back, but for items that are not in the pack any more." : "Taken back: everything is as it was.");
    return r;
}

std::vector<Copy> Copies() {
    std::vector<Copy> v;
    const std::string save = Engine() ? SavePath() : "", all = save + "\\" + kCopies;
    if (save.empty()) return v;
    void* hero = Hero();
    const std::string only = hero ? NameOf(hero) : "";
    for (const std::string& folder : CopyFolders(all)) {
        WIN32_FIND_DATAA fd;
        const HANDLE h = FindFirstFileA((all + "\\" + folder + "\\*").c_str(), &fd);
        if (h == INVALID_HANDLE_VALUE) continue;
        do {
            Copy c{folder, fd.cFileName, ""};
            if (fd.cFileName[0] == '.' || !(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) || (!only.empty() && _stricmp(only.c_str(), fd.cFileName))) continue;
            const std::vector<std::string> files = Listed(all + "\\" + folder + "\\" + c.hero);
            c.saved = SavedAt(all + "\\" + folder + "\\" + c.hero);
            c.now = files == Listed(save + "\\SinglePlayer\\" + c.hero);
            // The same save lies in every copy that was made because of another hero: only one of them is shown.
            if (!c.saved.empty() && std::none_of(v.begin(), v.end(), [&](const Copy& o) { return o.hero == c.hero && o.saved == c.saved && files == Listed(all + "\\" + o.folder + "\\" + o.hero); })) v.push_back(c);
        } while (FindNextFileA(h, &fd));
        FindClose(h);
    }
    std::stable_sort(v.begin(), v.end(), [](const Copy& a, const Copy& b) { return a.saved > b.saved; });
    return v;
}
Result GoBack(const Copy& copy) {
    Result r;
    if (InMainMenu()) {
        r.ok = Swap(copy.folder, copy.hero);
        r.text = T(r.ok ? "Done: load the hero to see it." : "It could not be done; the save is as it was. The log says why.");
        return r;
    }
    const std::string path = SavePath() + "\\" + kCopies + "\\" + kRequest;
    FILE* f = nullptr;
    if (!fopen_s(&f, path.c_str(), "w") && f) {
        std::fprintf(f, "%s\n%s\n", copy.folder.c_str(), copy.hero.c_str());
        std::fclose(f);
        r.ok = true;
        g_waiting = copy.hero;
        ds2::log().Write("hero editor: %s goes back to the copy %s in the main menu", copy.hero.c_str(), copy.folder.c_str());
    }
    r.text = T(r.ok ? "Leave the game to the main menu now: it happens there." : "It could not be done; the save is as it was. The log says why.");
    return r;
}
std::string Waiting() { return g_waiting; }
void StopWaiting() {
    if (g_waiting.empty()) return;
    g_waiting.clear();
    DeleteFileA((SavePath() + "\\" + kCopies + "\\" + kRequest).c_str());
}

void Tick() {
    static bool menu;
    const bool now = InMainMenu();
    if (now == menu) return;
    menu = now;
    if (!now || !Engine()) return;
    g_steps.clear();   // the hero of these steps is gone
    std::string folder, hero;
    if (ReadRequest(folder, hero)) Swap(folder, hero);
    g_waiting = "x";
    StopWaiting();
}

}  // namespace options::hero
