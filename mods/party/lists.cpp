// The lists of members the party panel gives out: who is selected (orders, formations, "select all", spells), who stands near a teleporter, who is in the
// party (scripts, the shop, the drinks), who has a template (quests). Each of them walks the six places of the panel. Here they are asked a second time for
// the members without a place: the same code of the game, given a stand-in for the panel whose places hold those members.
#include "../common/plugin.h"
#include "party.h"
#include <algorithm>
#include <vector>

namespace party {
namespace {

constexpr int kPlaces = 6, kGoid = 0xC0;   // UIPartyManager: six pointers at its start; a place's member is a goid at +0xC0

struct StandIn {
    char* place[kPlaces] = {};
    char member[kPlaces][kGoid + 8] = {};
};
template <class Ask> void Rest(Ask ask) {
    const std::vector<DWORD> rest = WithoutPlace();
    for (size_t at = 0; at < rest.size(); at += kPlaces) {
        StandIn s;
        for (size_t i = 0; i < kPlaces && at + i < rest.size(); ++i) {
            s.place[i] = s.member[i];
            *reinterpret_cast<DWORD*>(s.member[i] + kGoid) = rest[at + i];
        }
        if (ask(&s)) return;
    }
}

using List = void(__fastcall*)(void* self, void*, void* list);
using ListIf = void(__fastcall*)(void* self, void*, void* list, int onlySelected);
using Near = void(__fastcall*)(void* self, void*, const void* pos, float range, void* list, int alive, int onlySelected);
using ByTemplate = DWORD(__fastcall*)(void* self, void*, const void* name);
ListIf g_selectedIds, g_selected, g_withSummonsBw;
List g_ids, g_members, g_withSummons;
Near g_near;
ByTemplate g_byTemplate;
void(__fastcall* g_append)(void* list, void*, const DWORD* goid);

void __fastcall SelectedIds(void* self, void*, void* list, int only) {
    g_selectedIds(self, nullptr, list, only);
    Rest([&](void* s) { return g_selectedIds(s, nullptr, list, only), false; });
}
void __fastcall Selected(void* self, void*, void* list, int only) {
    g_selected(self, nullptr, list, only);
    Rest([&](void* s) { return g_selected(s, nullptr, list, only), false; });
}
void __fastcall Ids(void* self, void*, void* list) {
    g_ids(self, nullptr, list);
    Rest([&](void* s) { return g_ids(s, nullptr, list), false; });
}
void __fastcall Members(void* self, void*, void* list) {
    g_members(self, nullptr, list);
    Rest([&](void* s) { return g_members(s, nullptr, list), false; });
}
// These two add the summoned creatures of everyone who is in the list by then, so our members go in before the call; afterwards the six come first again.
template <class Call> void First(void* list, Call call) {
    DWORD** at = static_cast<DWORD**>(list);
    const size_t had = at[1] - at[0], rest = WithoutPlace().size();
    for (const DWORD& id : WithoutPlace()) g_append(list, nullptr, &id);
    call();
    DWORD* const mine = at[0] + had;
    if (rest && mine + rest + kPlaces <= at[1]) std::rotate(mine, mine + rest, mine + rest + kPlaces);
}
void __fastcall WithSummons(void* self, void*, void* list) {
    First(list, [&] { g_withSummons(self, nullptr, list); });
}
void __fastcall WithSummonsBw(void* self, void*, void* list, int more) {
    First(list, [&] { g_withSummonsBw(self, nullptr, list, more); });
}
void __fastcall NearPos(void* self, void*, const void* pos, float range, void* list, int alive, int only) {
    g_near(self, nullptr, pos, range, list, alive, only);
    Rest([&](void* s) { return g_near(s, nullptr, pos, range, list, alive, only), false; });
}
DWORD __fastcall FromTemplate(void* self, void*, const void* name) {
    DWORD id = g_byTemplate(self, nullptr, name);
    if (GoOf(id)) return id;
    Rest([&](void* s) {
        const DWORD other = g_byTemplate(s, nullptr, name);
        return GoOf(other) ? id = other, true : false;
    });
    return id;
}

// Companions far below the level of a world are raised to it ("auto-level", offered on entering): the game goes over the six places.
using AutoLevel = void(__fastcall*)(void* self, void*, const void* name);
using RaiseOne = void(__fastcall*)(void* self, void*, const void* name, DWORD goid);
using Find = void*(__fastcall*)(void* go, void*);
using LevelOf = float(__fastcall*)(void* actor, void*, const char* skill);
AutoLevel g_autoLevel;
RaiseOne g_raiseOne;
Find g_actor;
LevelOf g_levelOf;
size_t g_worldLevel;   // UIPartyManager: the level to reach
void __fastcall RaiseAll(void* self, void*, const void* name) {
    const float level = *reinterpret_cast<float*>(static_cast<char*>(self) + g_worldLevel);
    for (const DWORD id : std::vector<DWORD>(WithoutPlace())) {
        void* go = GoOf(id);
        void* actor = go ? g_actor(go, nullptr) : nullptr;
        if (actor && g_levelOf(actor, nullptr, "uber") < level) g_raiseOne(self, nullptr, name, id);
    }
    g_autoLevel(self, nullptr, name);
}

}  // namespace

bool InstallLists(bool bw, DWORD append) {
#define LOOP "55 8B EC 51 51 56 57 8B F9 33 F6 8B 04 B7 85 C0 74 "
    auto by = [](const char* name) { return reinterpret_cast<DWORD>(GetProcAddress(GetModuleHandleA(nullptr), name)); };
    const BYTE usual[] = {0x55, 0x8B, 0xEC, 0x51, 0x51, 0x56}, other[] = {0x55, 0x8B, 0xEC, 0x51, 0x51, 0x53};
    struct Site { DWORD at; const BYTE* head; void* hook; void** original; const char* what; } sites[] = {
        {FindCode(LOOP "45 FF B0 C0 00 00 00"), usual, reinterpret_cast<void*>(SelectedIds), reinterpret_cast<void**>(&g_selectedIds), "party list: the selected"},
        {FindCode(LOOP "42 FF B0 C0 00 00 00"), usual, reinterpret_cast<void*>(Selected), reinterpret_cast<void**>(&g_selected), "party list: the selected (objects)"},
        {FindCode(LOOP "27 FF B0 C0 00 00 00"), usual, reinterpret_cast<void*>(Ids), reinterpret_cast<void**>(&g_ids), "party list: all"},
        {by("?GetPartyMembers@UIPartyManager@@QAEXAAUGopColl@@@Z"), usual, reinterpret_cast<void*>(Members), reinterpret_cast<void**>(&g_members), "party list: all (objects)"},
        {by(bw ? "?GetPartyMembersAndSummons@UIPartyManager@@QAEXAAUGoidColl@@_N@Z" : "?GetPartyMembersAndSummons@UIPartyManager@@QAEXAAUGoidColl@@@Z"), bw ? other : usual,
         bw ? reinterpret_cast<void*>(WithSummonsBw) : reinterpret_cast<void*>(WithSummons), bw ? reinterpret_cast<void**>(&g_withSummonsBw) : reinterpret_cast<void**>(&g_withSummons),
         "party list: all with their summons"},
        {by("?GetSelectedPartyMembersAtPos@UIPartyManager@@QAEXABUSiegePos@@MAAUGoidColl@@_N2@Z"), other, reinterpret_cast<void*>(NearPos), reinterpret_cast<void**>(&g_near), "party list: near a place"},
        {by("?GetPartyMemberFromTemplate@UIPartyManager@@QAEPBUGoid_@@ABV?$gpbstring@D@@@Z"), usual, reinterpret_cast<void*>(FromTemplate), reinterpret_cast<void**>(&g_byTemplate), "party list: by template"},
    };
    for (const Site& s : sites)
        if (!s.at || std::memcmp(reinterpret_cast<void*>(s.at), s.head, 6)) return ds2::log().Write("SKIP PartySize: '%s' was not found (different exe build?)", s.what), false;
    const BYTE raise[] = {0x55, 0x8B, 0xEC, 0x51, 0x56, 0x57};
    const DWORD all = FindCode("55 8B EC 51 56 57 8B F1 33 FF 8B 04 BE 85 C0 74 41 FF B0 C0 00 00 00");
    g_raiseOne = reinterpret_cast<RaiseOne>(by("?RSAutoLevel@UIPartyManager@@QAEXABV?$gpbstring@D@@PBUGoid_@@@Z"));
    g_actor = reinterpret_cast<Find>(by("?GetActor@Go@@QAEPAVGoActor@@XZ")), g_levelOf = reinterpret_cast<LevelOf>(by("?GetSkillLevel@GoActor@@QBEMPBD@Z"));
    if (!all || !g_raiseOne || !g_actor || !g_levelOf || std::memcmp(reinterpret_cast<void*>(all + 0x35), "\xD8\x9E", 2)) return ds2::log().Write("SKIP PartySize: 'raising the companions' was not found (different exe build?)"), false;
    g_worldLevel = *reinterpret_cast<DWORD*>(all + 0x37);
    g_append = reinterpret_cast<decltype(g_append)>(append);
    for (const Site& s : sites)
        if (!(*s.original = ds2::Detour(s.at, s.head, 6, s.hook, s.what))) return false;
    g_autoLevel = reinterpret_cast<AutoLevel>(ds2::Detour(all, raise, 6, reinterpret_cast<void*>(RaiseAll), "party list: raising the companions"));
    return g_autoLevel != nullptr;
}

}  // namespace party
