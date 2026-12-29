// [Fixes] FixImmobilize (both games): an enemy that Grasping Vines (or anything else that "immobilizes") holds stays where it is.
//
// The game roots an enemy by taking away its orders, setting its movement orders to "hold ground" and writing "Immobilized" over it
// (TryFreeze$ in world/global/skrits/k_inc_mind_utils.skrit); it may still strike what stands next to it. The orders to chase, to come back
// to its pack and to walk to its post respect "hold ground". The order to run away does not: an enemy that takes flight ran 3 to 9 m in six
// seconds in Dungeon Siege II and 13 to 15 m in Broken World, with the label over its head (measured, tools/vines.py).
// docs/roadmap/bug-fixes.md, R10.
//
// Fix: every walk of every character, whoever orders it, is planned by one function (Steam v2.3 0x957db5, Broken World 0x971ab7,
// "append a move to this character's plan"). For an enemy that is being held it answers "failed", as for a place without a way to it, unless
// the character already stands within the wanted range. Knock-backs and leaps do not pass here (they go on rails), and heroes, party members
// and pets are left alone: a player who is held can walk as before. Who resists the vines (many bosses) still does.
//
// In multiplayer the host's game plans the walks, so the host's setting counts.
#include "../common/plugin.h"

namespace {

constexpr char kAppendMove[] = "55 8B EC 81 EC ?? ?? 00 00 A1 ?? ?? ?? ?? 53 56 8B F1 57 FF 36 89 45 FC E8 ?? ?? ?? ?? 59 8D 8D ?? ?? ?? ?? E8 ?? ?? ?? ?? "
                               "8D 85 ?? ?? ?? ?? 50 8D 85 ?? ?? ?? ?? 8D 7E 08 50 8B CF E8 ?? ?? ?? ?? 83 BD ?? ?? ?? ?? 09";
constexpr int kHoldGround = 3, kFailed = 5;                              // eMovementOrders MO_HOLD, MCP::REQUEST_FAILED

using AppendMove_t = int(__thiscall*)(const void* plan, const void* place, float range, float shorter, bool backwards, DWORD target);   // the plan begins with the character's Goid
using Part_t = void*(__thiscall*)(const void*);
AppendMove_t g_appendMove;
Part_t g_goOf, g_mind, g_actor, g_placement, g_position;
int(__thiscall* g_orders)(const void*);
bool(__thiscall* g_state)(const void*, const char*);
bool(__thiscall* g_partyMember)(const void*);
float(__thiscall* g_distance)(const void*, const void*, const void*);
void*(__cdecl* g_query)();

bool Held(const void* go) {
    const void* const mind = g_mind(go);
    if (!mind || g_orders(mind) != kHoldGround || g_partyMember(go)) return false;
    const void* const actor = g_actor(go);
    return actor && g_state(actor, "freeze");
}

int __fastcall HookAppendMove(const void* plan, void*, const void* place, float range, float shorter, bool backwards, DWORD target) {
    const void* const go = g_goOf(*static_cast<const void* const*>(plan));
    if (go && Held(go)) {
        const void* const query = g_query();
        const void* const body = g_placement(go);
        if (!query || !body || g_distance(query, g_position(body), place) > range + 0.05f) return kFailed;
    }
    return g_appendMove(plan, place, range, shorter, backwards, target);
}

template <typename T> bool Find(T& out, const char* name) {
    out = reinterpret_cast<T>(GetProcAddress(GetModuleHandleA(nullptr), name));
    return out != nullptr;
}

}  // namespace

void InstallImmobilizeFix() {
    const DWORD at = ds2::FindUnique(kAppendMove);
    if (!at) { ds2::log().Write("SKIP FixImmobilize: the planner of walks was not found"); return; }
    if (!Find(g_goOf, "?GetGo@Goid_@@ABEPAVGo@@XZ") || !Find(g_mind, "?GetMind@Go@@QAEPAVGoMind@@XZ") || !Find(g_actor, "?GetActor@Go@@QAEPAVGoActor@@XZ") ||
        !Find(g_placement, "?GetPlacement@Go@@QAEPAVGoPlacement@@XZ") || !Find(g_position, "?GetPosition@GoPlacement@@QBEABUSiegePos@@XZ") ||
        !Find(g_orders, "?GetMovementOrders@GoMind@@QBE?AW4eMovementOrders@@XZ") || !Find(g_state, "?HasGenericState@GoActor@@QBE_NPBD@Z") ||
        !Find(g_partyMember, "?IsAnyHumanPartyMember@Go@@QBE_NXZ") || !Find(g_distance, "?Get2DDistance@AIQuery@@QAEMABUSiegePos@@0@Z") ||
        !Find(g_query, "?FUBI_GetClassSingleton@AIQuery@@CAPAV1@XZ")) {
        ds2::log().Write("SKIP FixImmobilize: a game function is missing");
        return;
    }
    BYTE start[9];                                                       // push ebp; mov ebp,esp; sub esp,SIZE (the size differs between the games)
    std::memcpy(start, reinterpret_cast<const void*>(at), sizeof(start));
    g_appendMove = reinterpret_cast<AppendMove_t>(ds2::Detour(at, start, sizeof(start), reinterpret_cast<void*>(HookAppendMove), "walks of an enemy that is held (FixImmobilize)"));
}
