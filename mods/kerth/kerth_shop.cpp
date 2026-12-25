// Kerth's crossover shop (Broken World only): the "crossover unlock" items without a code.
//
// The F & K Society shopkeeper in the Dryad Outpost (template ds2x_x1_01_crossover_shop) sells ten items that the game hands out only
// for a code from Throne of Agony (the PSP game): entry N of world:global:code_psp_unlock_content. The game's own unlock
// (UIInventoryManager::AttemptItemUnlock -> the helper at 0x832c14) does, for each entry whose bit is in the code: if the journal flag
// "code_exchanged:N" is unset, set it (and "code_N") and call GoInventory::RSTicketCreateItemForShopkeep, which puts the item into the
// shopkeeper's inventory. This setting does the same, without the code, when a player starts shopping with Kerth: no game data file
// is touched, the flags are the game's own (so a save with them loads without the plugin, and a real code later says "already used"),
// and nothing runs while Kerth is not loaded (the hooks are on GoConversation::RSCreateAndLaunchTalkFlick and GoStore::RSAddShopper, which only run for an NPC that exists).
//
// Settings: [BrokenWorld] CrossoverShop = 0 (off, default) | 1 (the two armors: entries 3 and 7) | 2 (all ten entries).
// Multiplayer: RSAddShopper and the helper both run on the host (the unlock is skipped unless IsServerLocal()), so the journal flags
// that matter are the host's and the item is created once.
#include "kerth_shop.h"
#include "../common/livefeature.h"

namespace kerth {
namespace {

struct Entry {
    int index;
    const char* tmpl;   // item template at that index of code_psp_unlock_content (the game's own data name)
};
// Order and names as in world/global/crossover_content.gas (docs/analysis/crossover-codes.md).
constexpr Entry kEntries[] = {
    {0, "sd_1h_set_dws5_02_xover_ds2x"}, {1, "amulet_set_xo01_xover_ds2x"},   {2, "cb_me_unq_01_xover_ds2x"},
    {3, "amr_glv_ftr_mythril_unq_xover_ds2x"}, {4, "amulet_unq_02_xover_ds2x"}, {5, "hm_1h_sh_set_1hws4_01"},
    {6, "ax_1h_vc_unq_01_xover_ds2x"},   {7, "amr_hlm_nmg_01_xover_ds2x"},    {8, "st_ft_fs_unq_01_xover_ds2x"},
    {9, "sd_2h_hts_unq_01_xover_ds2x"},
};
constexpr const char kShopTemplate[] = "ds2x_x1_01_crossover_shop";

// Unwrapped Broken World exe 2.30.0.4277 (the only one in circulation): the helper and the string class are not exported.
constexpr DWORD kUnlockOne = 0x832c14;   // __thiscall(GoInventory* shop, const gpstring& templ, int index) -> al = newly unlocked
constexpr DWORD kStrCtor = 0x401a15;     // __thiscall gpstring(const char*), ret 4
constexpr DWORD kStrDtor = 0x401435;     // __thiscall ~gpstring()
constexpr BYTE kUnlockOneBytes[] = {0x55, 0x8B, 0xEC, 0x51, 0x53, 0x56, 0xFF, 0x75, 0x0C};
constexpr BYTE kStrCtorBytes[] = {0x55, 0x8B, 0xEC, 0x56, 0xFF, 0x75, 0x08, 0x8B, 0xF1};
constexpr BYTE kStrDtorBytes[] = {0x56, 0x57, 0x8B, 0xF9, 0x8B, 0x07};
constexpr BYTE kAddShopperBytes[] = {0x55, 0x8B, 0xEC, 0x83, 0xEC, 0x44, 0x89, 0x4D, 0xC0};   // prologue of RSAddShopper
constexpr BYTE kTalkBytes[] = {0x55, 0x8B, 0xEC, 0x83, 0xEC, 0x60, 0x89, 0x4D, 0xA8};      // prologue of RSCreateAndLaunchTalkFlick

using UnlockOne_t = BYTE(__fastcall*)(void* inv, void* edx, const void* templ, int index);
using StrCtor_t = void*(__fastcall*)(void* self, void* edx, const char* s);
using StrDtor_t = void(__fastcall*)(void* self, void* edx);
using IsServerLocal_t = bool(__cdecl*)();
using GetTemplateName_t = const char*(__fastcall*)(void* go, void* edx);
using AddShopper_t = void(__fastcall*)(void* store, void* edx, const void* goid);
using Talk_t = DWORD(__fastcall*)(void* conv, void* edx, const void* listener);

UnlockOne_t g_unlockOne;
StrCtor_t g_strCtor;
StrDtor_t g_strDtor;
IsServerLocal_t g_isServerLocal;
GetTemplateName_t g_getTemplateName;
AddShopper_t g_addShopper;
Talk_t g_talk;
unsigned g_mask;   // bit N = entry N is offered
int g_created;

// `comp` is a GoComponent (GoStore, GoConversation) of the NPC: +4 = the owning Go; Go +0x38 = its GoInventory (the inline getters).
void Unlock(void* comp) {
    void* go = comp ? *reinterpret_cast<void**>(static_cast<BYTE*>(comp) + 4) : nullptr;
    void* inv = go ? *reinterpret_cast<void**>(static_cast<BYTE*>(go) + 0x38) : nullptr;
    if (!inv || !g_isServerLocal()) return;
    const char* name = g_getTemplateName(go, nullptr);
    if (!name || std::strcmp(name, kShopTemplate) != 0) return;
    for (const Entry& e : kEntries) {
        if (!(g_mask & (1u << e.index))) continue;
        void* str = nullptr;   // the game's gpstring is one pointer
        g_strCtor(&str, nullptr, e.tmpl);
        const bool made = g_unlockOne(inv, nullptr, &str, e.index) != 0;
        g_strDtor(&str, nullptr);
        if (made) {
            ++g_created;
            ds2::log().Write("Kerth shop: entry %d (%s) unlocked without a code", e.index, e.tmpl);
        }
    }
}

// Talking to Kerth starts a talk flick (RSCreateAndLaunchTalkFlick): the items are in his inventory before the store window is
// built. (Doing it only when the window opens, in RSAddShopper, left the first view of the window empty: the grid was already built.)
DWORD __fastcall HookTalk(void* conv, void* edx, const void* listener) {
    Unlock(conv);
    return g_talk(conv, edx, listener);
}

// Starting to shop (RSAddShopper): covers any way into the store that does not start with the talk flick.
void __fastcall HookAddShopper(void* store, void* edx, const void* goid) {
    Unlock(store);
    g_addShopper(store, edx, goid);
}

void SetMask(int level) {   // level 0 = off, 1 = the two armors, 2 = all ten entries
    g_mask = level >= 2 ? 0x3FFu : level == 1 ? (1u << 3) | (1u << 7) : 0;
}

void Hook() {
    HMODULE exe = GetModuleHandleA(nullptr);
    g_isServerLocal = reinterpret_cast<IsServerLocal_t>(GetProcAddress(exe, "?IsServerLocal@@YA_NXZ"));
    g_getTemplateName = reinterpret_cast<GetTemplateName_t>(GetProcAddress(exe, "?GetTemplateName@Go@@QBEPBDXZ"));
    void* shopper = reinterpret_cast<void*>(GetProcAddress(exe, "?RSAddShopper@GoStore@@QAEXPBUGoid_@@@Z"));
    if (!g_isServerLocal || !g_getTemplateName || !shopper) {
        ds2::log().Write("SKIP Kerth shop: exported names not found");
        return;
    }
    if (std::memcmp(reinterpret_cast<void*>(kUnlockOne), kUnlockOneBytes, sizeof(kUnlockOneBytes)) != 0 ||
        std::memcmp(reinterpret_cast<void*>(kStrCtor), kStrCtorBytes, sizeof(kStrCtorBytes)) != 0 ||
        std::memcmp(reinterpret_cast<void*>(kStrDtor), kStrDtorBytes, sizeof(kStrDtorBytes)) != 0) {
        ds2::log().Write("SKIP Kerth shop: the unlock helper is not where this exe has it");
        return;
    }
    g_unlockOne = reinterpret_cast<UnlockOne_t>(kUnlockOne);
    g_strCtor = reinterpret_cast<StrCtor_t>(kStrCtor);
    g_strDtor = reinterpret_cast<StrDtor_t>(kStrDtor);
    g_addShopper = reinterpret_cast<AddShopper_t>(ds2::Detour(reinterpret_cast<DWORD>(shopper), kAddShopperBytes,
                                                              sizeof(kAddShopperBytes), reinterpret_cast<void*>(HookAddShopper),
                                                              "Kerth crossover shop: GoStore::RSAddShopper"));
    void* talk = reinterpret_cast<void*>(GetProcAddress(exe, "?RSCreateAndLaunchTalkFlick@GoConversation@@QAEPAUCookie__@FuBi@@PBUGoid_@@@Z"));
    if (talk)
        g_talk = reinterpret_cast<Talk_t>(ds2::Detour(reinterpret_cast<DWORD>(talk), kTalkBytes, sizeof(kTalkBytes),
                                                      reinterpret_cast<void*>(HookTalk), "Kerth crossover shop: GoConversation::RSCreateAndLaunchTalkFlick"));
    if (!g_addShopper && !g_talk) g_mask = 0;
}

ds2::LiveFeature g_shop("BrokenWorld", "CrossoverShop", Hook);

}  // namespace

void Install(int level) {
    SetMask(level);
    g_shop.Start(level > 0);
}

// The items are made when the player talks to Kerth; the ones already in the shop or bought stay.
int ApplyLive(const char* value) {
    SetMask(std::atoi(value));
    return ds2::LiveFeature::Apply("BrokenWorld", "CrossoverShop", value);
}

}  // namespace kerth
