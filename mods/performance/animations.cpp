#include "../fixes/rel32.h"
#include <intrin.h>
#include <unordered_map>

namespace {

// --- Animation data of dormant objects is never released ---------------------------------------------------------------
// Every Go with a chore_dictionary gets a nema::Blender (Aspect+0x110) when it is created: GoBody's init (Steam 0x93185a)
// walks the dictionary and 0x538b50 builds one chore object per entry, each holding the key arrays of the animations it
// plays (nema::PRSKeys: 40 position + 32 rotation keys per bone, ~40 KB per animation). When the party leaves a region
// most of its Gos are deleted, but scripted/persistent ones (triggers, use points, levers, quest NPCs, guards: a few
// hundred per region) stay in the GoDb, outside every world frustum (Go+0x88 == 0). The engine already purges their
// meshes when they leave the frustum (Go::SetWorldFrustumMembership 0x8732c9 -> Aspect purge 0x5416b0) but nothing ever
// releases the Blender, so every region visited keeps ~7 MB of animation data for the rest of the session (63 regions
// of the campaign: +475 MB; the 2 GB address space runs out after about 70 first visits - measured with teleports).
// Fix: when a Go has been outside every frustum for DormantDelaySeconds, destroy its Blender with the engine's own
// destructor (Aspects without chore dictionary never have one, so an Aspect without Blender is a supported state);
// when the Go gets a frustum again, rebuild the chores with the same loop as 0x93185a and request the chore it was
// playing. Only ambient chores (default, walk, fidget) are released: a Go that was dying, fighting or opening is kept.
constexpr char kChoreLoop[] =
    "FF 75 ?? 8B 0D ?? ?? ?? ?? 8B 5E 04 E8 ?? ?? ?? ?? 8B CB 89 45 ?? E8 ?? ?? ?? ?? 8B 4D ?? 50 8B 45 ?? 83 C0 10 50 E8 ?? ?? ?? ?? 8D 4D ?? E8";
// nema::Aspect's chore builder (Steam 0x538b50): creates the Blender with its constructor when missing
constexpr char kEnsureChore[] = "55 8B EC 56 8B F1 8B 86 10 01 00 00 85 C0 75 23 68 AC 00 00 00 E8 ?? ?? ?? ?? 83 C4 04 85 C0 74 0A 56 8B C8 E8";   // Steam; the constructor call is the last byte
constexpr char kEnsureChoreBw[] = "55 8B EC 53 57 8B F9 8B 87 10 01 00 00 85 C0 75 23 68 AC 00 00 00 E8 ?? ?? ?? ?? 83 C4 04 85 C0 74 0A 57 8B C8 E8";   // Broken World: other registers
// GoAspect::GetAspectHandle (returns +0x3c) directly followed by GoAspect::GetAspectPtr (mov eax,[ecx+0x40])
constexpr char kGetAspectPtr[] = "8B 49 3C 8B 45 08 89 08 5D C2 04 00 8B 41 40 C3";
constexpr char kAspectDtorBlender[] = "8B BE 10 01 00 00 3B FB 74 ?? 8B CF E8 ?? ?? ?? ?? 57 E8 ?? ?? ?? ?? 83 C4 04";
constexpr char kSetMembership[] = "55 8B EC 83 EC 24 53 56 8B F1 83 7E 04 00 57 0F 84 ?? ?? ?? ?? 8B 5D 08 8D BE 88 00 00 00 39 1F 0F 84";
constexpr char kGoDelete[] = "55 8B EC 83 EC 38 53 56 57 8B 7D 08 8B 77 68 8B D9 8B 0D ?? ?? ?? ?? 85 C9 89 75 FC 74 06 57 E8";
constexpr char kPlayChore[] = "55 8B EC 56 6A 00 6A 00 6A 00 6A 00 6A 00 8B F1 E8 ?? ?? ?? ?? 8B 8E 10 01 00 00 85 C9 75 07 32 C0 5E 5D C2 14 00";
constexpr BYTE kBodyPrologue[] = {0x55, 0x8B, 0xEC, 0x83, 0xEC, 0x18, 0x53, 0x56, 0x57, 0x8B, 0xF1};
constexpr BYTE kMembershipPrologue[] = {0x55, 0x8B, 0xEC, 0x83, 0xEC, 0x24, 0x53, 0x56, 0x8B, 0xF1};

using EnsureChore_t = void*(__fastcall*)(void* aspect, void* edx, void* entry, int flag);
using GoFlag_t = int(__fastcall*)(void* go);
using IterNext_t = void(__fastcall*)(void* iterator);   // ++ on the dictionary's map iterator (a node pointer)
using PlayChore_t = char(__fastcall*)(void* aspect, void* edx, int chore, int stance, int a4, int a5, int a6);
using BlenderDtor_t = void(__fastcall*)(void* blender);
using BlenderCtor_t = void*(__fastcall*)(void* blender, void* edx, void* aspect);
using SetMembership_t = void(__fastcall*)(void* go, void* edx, DWORD mask);
using AspectLookup_t = void*(__fastcall*)(void* mgr, void* edx, DWORD handle);   // handle -> Aspect*, used by every consumer
using GoDelete_t = void*(__fastcall*)(void* godb, void* edx, void* go, int a2, int a3);   // __thiscall with three stack arguments (retn 0Ch)   // returns something the callers use (iterator after the removed Go)

DWORD g_handleMgrGlobal, g_bodyInit;
EnsureChore_t g_ensureChore;
GoFlag_t g_goFlag;
IterNext_t g_iterNext;
PlayChore_t g_playChore;
BlenderDtor_t g_blenderDtor;
BlenderCtor_t g_blenderCtor;
PlayChore_t g_playChoreOrig;   // trampoline of the hooked PlayChore
DWORD g_getAspectPtr;
SetMembership_t g_setMembership;
AspectLookup_t g_aspectLookup;
GoDelete_t g_goDelete;
DWORD g_dormantDelayMs = 10000;
bool g_dormantTimer;
bool g_dormantOn = true;     // [Fixes] DormantAnimations: off = nothing new is released; what is released is rebuilt as it is touched
bool g_dormantComplete;      // every hook went in

struct DormantGo {
    DWORD goid, handle, since;
    bool freed, hadChore;
    DWORD maskA, maskB;   // chore slots in use before the release (Blender+0x40 / +0x30), for the log
};
std::unordered_map<DWORD, DormantGo> g_dormant;   // by Go*
std::unordered_map<DWORD, DWORD> g_byHandle;       // Aspect handle -> Go* of the entries whose Blender is released
BYTE g_freedBits[1 << 17];                         // one bit per Aspect handle index: "Blender released", for the lookup hook
CRITICAL_SECTION g_dormantLock;
thread_local bool t_busy;                          // inside our own rebuild/release: the lookup hook must not recurse
thread_local void* t_deleting;                     // Go being deleted on this thread
DWORD g_mainThread;
void* g_mgrSeen;                                   // Aspect handle manager of the current world; changes when a world is unloaded
long long g_dormantOnDemand;
bool g_profile;                                      // [Fixes] DormantProfile=1: count the hot-path hook calls and their cycles
long long g_profCalls[3], g_profCycles[3], g_profLastCalls[3];   // lookup, GetAspectPtr, PlayChore
DWORD g_profLastTick;
long long g_rebuildWhy[16];
long long g_dormantFreed, g_dormantRebuilt, g_dormantDropped, g_dormantRebuildFailed, g_dormantNoChore, g_dormantReported;

template <class T>
T Field(const void* base, DWORD off) { return *reinterpret_cast<const T*>(static_cast<const BYTE*>(base) + off); }
template <class T>
T& FieldRef(void* base, DWORD off) { return *reinterpret_cast<T*>(static_cast<BYTE*>(base) + off); }

// The Aspect behind a handle, or null; checks the handle like the engine does (index in range, generation equal).
void* AspectOf(DWORD handle) {
    if (!handle) return nullptr;
    void* mgr = *reinterpret_cast<void**>(g_handleMgrGlobal);
    if (!mgr) return nullptr;
    BYTE* begin = Field<BYTE*>(mgr, 0x24);
    BYTE* end = Field<BYTE*>(mgr, 0x28);
    DWORD idx = handle & 0xFFFFFF;
    if (!begin || idx >= static_cast<DWORD>(end - begin) / 0x18) return nullptr;
    if (Field<DWORD>(begin + idx * 0x18, 8) != (handle >> 24)) return nullptr;
    return Field<void*>(begin + idx * 0x18, 0);
}

// The body component of a Go (its vtable's init slot is a jump thunk to GoBody's init), or null.
void* BodyComponent(void* go) {
    BYTE** comps = Field<BYTE**>(go, 0x9C);
    BYTE** compsEnd = Field<BYTE**>(go, 0xA0);
    for (BYTE** c = comps; c && c < compsEnd; ++c) {
        BYTE* comp = *c;
        if (!comp) continue;
        BYTE* vt = Field<BYTE*>(comp, 0);
        if (!vt) continue;
        BYTE* slot = Field<BYTE*>(vt, 0x18);
        if (slot && slot[0] == 0xE9 && fixes::Rel32Target(reinterpret_cast<DWORD>(slot)) == g_bodyInit && Field<void*>(comp, 4) == go) return comp;
    }
    return nullptr;
}

enum { kChoreDefault = 3, kChoreWalk = 4, kChoreFidget = 9 };

// Everything below reads engine memory that may belong to a deleted Go: guarded by SEH. Returns 1 = Blender released,
// 0 = not (yet) eligible, -1 = the Go is gone (forget it).
int TryReleaseBlender(void* go, DormantGo& d) {
    __try {
        if (Field<DWORD>(go, 0x68) != d.goid || Field<DWORD>(go, 0x88) != 0 || (Field<BYTE>(go, 0xC0) & 1)) return -1;
        void* ga = Field<void*>(go, 4);
        if (!ga || Field<DWORD>(ga, 0x3C) != d.handle) return -1;
        void* aspect = AspectOf(d.handle);
        if (!aspect || Field<DWORD>(aspect, 0xC) != d.goid) return -1;
        void* blender = Field<void*>(aspect, 0x110);
        if (!blender) return -1;
        int cur = Field<int>(aspect, 0xDC);
        if ((cur != kChoreDefault && cur != kChoreWalk && cur != kChoreFidget) || Field<int>(aspect, 0xF8) != cur || Field<BYTE>(aspect, 0x10C)) return 0;
        for (int i = 0; i < 15; ++i) {
            if (Field<void**>(blender, 0x40)[i]) d.maskA |= 1u << i;
            if (Field<void**>(blender, 0x30)[i]) d.maskB |= 1u << i;
        }
        d.hadChore = cur >= 0 && cur < 15 && (Field<void**>(blender, 0x40)[cur] || Field<void**>(blender, 0x30)[cur]);
        if (!d.maskA && !d.maskB) return -1;   // nothing to release
        // destroy the chores and construct an empty Blender in the same memory: Aspect+0x110 never becomes null, and the
        // result is what a Go without those chores has (consumers already cope with missing chores)
        g_blenderDtor(blender);
        g_blenderCtor(blender, nullptr, aspect);
        return 1;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return -1;
    }
}

// Rebuild what GoBody's init built (same loop as 0x93185a) and ask for the chore the Go was playing.
bool RebuildBlender(void* go, const DormantGo& d) {
    __try {
        if (Field<DWORD>(go, 0x68) != d.goid) { ++g_rebuildWhy[1]; return false; }
        void* ga = Field<void*>(go, 4);
        if (!ga || Field<DWORD>(ga, 0x3C) != d.handle) { ++g_rebuildWhy[2]; return false; }
        void* aspect = AspectOf(d.handle);
        if (!aspect) { ++g_rebuildWhy[3]; return false; }
        void* body = BodyComponent(go);
        if (!body || (Field<DWORD>(go, 0x68) & 0xC0000000) == 0x80000000) { ++g_rebuildWhy[5]; return false; }
        BYTE* dict = Field<BYTE*>(body, 0x14);
        if (!dict) { ++g_rebuildWhy[6]; return false; }
        BYTE* head = Field<BYTE*>(dict, 4);
        if (!head) { ++g_rebuildWhy[7]; return false; }
        int flag = g_goFlag(go);
        BYTE* n = Field<BYTE*>(head, 0);
        for (int guard = 0; n && n != head && guard < 64; ++guard) {   // std::map: advance with the engine's own iterator
            g_ensureChore(aspect, nullptr, n + 0x10, flag);
            g_iterNext(&n);
        }
        void* blender = Field<void*>(aspect, 0x110);
        int cur = Field<int>(aspect, 0xDC);
        bool has = blender && cur >= 0 && cur < 15 && (Field<void**>(blender, 0x40)[cur] || Field<void**>(blender, 0x30)[cur]);
        if (d.hadChore && !has) {   // had the current chore before, lost it: a real problem
            ++g_dormantNoChore;
            if (g_dormantNoChore <= 12) {
                DWORD ma = 0, mb = 0, dictMask = 0;
                for (int i = 0; blender && i < 15; ++i) {
                    if (Field<void**>(blender, 0x40)[i]) ma |= 1u << i;
                    if (Field<void**>(blender, 0x30)[i]) mb |= 1u << i;
                }
                BYTE* dn = Field<BYTE*>(head, 0);
                for (int guard = 0; dn && dn != head && guard < 64; ++guard) {
                    dictMask |= 1u << (Field<DWORD>(dn, 0x10) & 31);
                    g_iterNext(&dn);
                }
                ds2::log().Write("rebuild lost a chore: current %d, before A=%04lX B=%04lX, dictionary entries %08lX, now A=%04lX B=%04lX", cur, d.maskA, d.maskB, dictMask, ma, mb);
            }
        }
        if (blender) {
            g_playChore(aspect, nullptr, Field<int>(aspect, 0xDC), Field<int>(aspect, 0xE0), Field<int>(aspect, 0xE4), Field<int>(aspect, 0xEC), Field<int>(aspect, 0xE8));
            FieldRef<BYTE>(aspect, 0x10C) = 1;   // apply the request on the next update, whatever PlayChore decided about repeats
        }
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

void SetFreedBit(DWORD handle, bool on) {
    DWORD idx = handle & 0xFFFFFF;
    if (idx >= (1u << 20)) return;
    if (on) g_freedBits[idx >> 3] |= static_cast<BYTE>(1u << (idx & 7));
    else g_freedBits[idx >> 3] &= static_cast<BYTE>(~(1u << (idx & 7)));
}

// Caller holds g_dormantLock.
void ForgetLocked(std::unordered_map<DWORD, DormantGo>::iterator it) {
    if (it->second.freed) {
        SetFreedBit(it->second.handle, false);
        g_byHandle.erase(it->second.handle);
    }
    g_dormant.erase(it);
}

// A new world has a new handle manager: everything remembered belongs to the old one.
void CheckWorld() {
    void* mgr = *reinterpret_cast<void**>(g_handleMgrGlobal);
    if (mgr == g_mgrSeen) return;
    EnterCriticalSection(&g_dormantLock);
    if (g_mgrSeen) {
        ds2::log().Detail("dormant animations: new world (handle manager %p -> %p), forgetting %zu objects", g_mgrSeen, mgr, g_dormant.size());
        g_dormant.clear();
        g_byHandle.clear();
        std::memset(g_freedBits, 0, sizeof(g_freedBits));
    }
    g_mgrSeen = mgr;
    LeaveCriticalSection(&g_dormantLock);
}

// Still the same Go with the same Aspect? (guarded: the Go may be gone)
bool StillSameGo(void* go, const DormantGo& d) {
    __try {
        if (Field<DWORD>(go, 0x68) != d.goid) return false;
        void* ga = Field<void*>(go, 4);
        if (!ga || Field<DWORD>(ga, 0x3C) != d.handle) return false;
        void* aspect = AspectOf(d.handle);
        return aspect && Field<DWORD>(aspect, 0xC) == d.goid;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

void CALLBACK DormantTimer(HWND, UINT, UINT_PTR, DWORD) {
    DWORD now = GetTickCount();
    long long before = g_dormantFreed;
    CheckWorld();
    t_busy = true;
    EnterCriticalSection(&g_dormantLock);
    for (auto it = g_dormant.begin(); it != g_dormant.end();) {
        DormantGo& d = it->second;
        if (d.freed) {   // entries of deleted Gos are normally removed by the Go delete hook; this catches the rest
            if (!StillSameGo(reinterpret_cast<void*>(it->first), d)) {
                ++g_dormantDropped;
                auto dead = it++;
                ForgetLocked(dead);
            } else {
                ++it;
            }
            continue;
        }
        if (!g_dormantOn || now - d.since < g_dormantDelayMs) {
            ++it;
            continue;
        }
        int r = TryReleaseBlender(reinterpret_cast<void*>(it->first), d);
        if (r > 0) {
            d.freed = true;
            SetFreedBit(d.handle, true);
            g_byHandle[d.handle] = it->first;
            ++g_dormantFreed;
            ++it;
        } else if (r < 0) {
            ++g_dormantDropped;
            it = g_dormant.erase(it);
        } else {
            d.since = now;   // busy with a non-ambient chore: look again later
            ++it;
        }
    }
    LeaveCriticalSection(&g_dormantLock);
    t_busy = false;
    if (g_profile && now - g_profLastTick >= 10000) {
        const char* nm[3] = {"lookup 0x429389", "GetAspectPtr", "PlayChore"};
        for (int i = 0; i < 3; ++i) {
            long long dc = g_profCalls[i] - g_profLastCalls[i];
            double secs = g_profLastTick ? (now - g_profLastTick) / 1000.0 : 0;
            if (secs > 0 && dc) ds2::log().Detail("profile %s: %lld calls (%.0f/s), %.1f cycles per call in the hook (excluding the original)", nm[i], dc, dc / secs, double(g_profCycles[i]) / double(g_profCalls[i]));
            g_profLastCalls[i] = g_profCalls[i];
        }
        g_profLastTick = now;
    }
    if (g_dormantFreed != before || g_dormantRebuilt + g_dormantRebuildFailed + g_dormantOnDemand != g_dormantReported) {
        g_dormantReported = g_dormantRebuilt + g_dormantRebuildFailed + g_dormantOnDemand;
        ds2::log().Detail("dormant animations: %zu Gos currently released, %lld releases in total (%lld rebuilt on wake, %lld on demand, %lld rebuilds failed, %lld rebuilt WITHOUT a chore it had, %lld forgotten, %zu tracked; failure reasons %lld/%lld/%lld/%lld/%lld/%lld/%lld)",
                         g_byHandle.size(), g_dormantFreed, g_dormantRebuilt, g_dormantOnDemand, g_dormantRebuildFailed, g_dormantNoChore, g_dormantDropped, g_dormant.size(),
                         g_rebuildWhy[1], g_rebuildWhy[2], g_rebuildWhy[3], g_rebuildWhy[4], g_rebuildWhy[5], g_rebuildWhy[6], g_rebuildWhy[7]);
    }
}

void __fastcall HookSetMembership(void* go, void* edx, DWORD mask) {
    DWORD before = Field<DWORD>(go, 0x88);
    g_setMembership(go, edx, mask);
    DWORD after = Field<DWORD>(go, 0x88);
    if (!g_dormantTimer && IsGUIThread(FALSE) && SetTimer(nullptr, 0, 2000, DormantTimer)) {
        g_dormantTimer = true;
        g_mainThread = GetCurrentThreadId();
    }
    CheckWorld();
    if (g_dormantOn && before != 0 && after == 0 && go != t_deleting) {
        // dormant now: remember it if it has a Blender worth releasing
        DormantGo d = {};
        __try {
            void* ga = Field<void*>(go, 4);
            if (!ga || (Field<BYTE>(go, 0xC0) & 1)) return;
            d.goid = Field<DWORD>(go, 0x68);
            d.handle = Field<DWORD>(ga, 0x3C);
            void* aspect = AspectOf(d.handle);
            if (!aspect || !Field<void*>(aspect, 0x110)) return;
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            return;
        }
        d.since = GetTickCount();
        EnterCriticalSection(&g_dormantLock);
        g_dormant[reinterpret_cast<DWORD>(go)] = d;
        LeaveCriticalSection(&g_dormantLock);
    } else if (before == 0 && after != 0) {
        DormantGo d = {};
        bool known = false;
        EnterCriticalSection(&g_dormantLock);
        auto it = g_dormant.find(reinterpret_cast<DWORD>(go));
        if (it != g_dormant.end()) {
            d = it->second;
            known = true;
            ForgetLocked(it);
        }
        LeaveCriticalSection(&g_dormantLock);
        if (known && d.freed) {
            t_busy = true;
            if (RebuildBlender(go, d)) ++g_dormantRebuilt;
            else ++g_dormantRebuildFailed;
            t_busy = false;
        }
    }
}

inline bool IsReleased(DWORD handle);
// Something touches the Aspect of a Go whose chores were released (a script playing a chore, movement or magic code reading
// durations from the Blender, equipping, saving): give the chores back first, then let the Go sleep again after the delay.
// Entered from the Aspect lookup (0x429389), GoAspect::GetAspectPtr (its call sites are redirected) and PlayChore.
void OnDemand(DWORD handle) {
    if (!IsReleased(handle) || t_busy) return;
    if (GetCurrentThreadId() != g_mainThread) return;   // never rebuild from a loader thread
    DormantGo d = {};
    void* go = nullptr;
    EnterCriticalSection(&g_dormantLock);
    auto h = g_byHandle.find(handle);
    if (h != g_byHandle.end()) {
        go = reinterpret_cast<void*>(h->second);
        auto it = g_dormant.find(h->second);
        if (it != g_dormant.end()) {
            d = it->second;
            ForgetLocked(it);
        } else {
            g_byHandle.erase(h);
            SetFreedBit(handle, false);
            go = nullptr;
        }
    }
    LeaveCriticalSection(&g_dormantLock);
    if (!go) return;
    t_busy = true;
    bool ok = RebuildBlender(go, d);
    t_busy = false;
    if (ok) {
        ++g_dormantOnDemand;
        d.freed = false;
        d.since = GetTickCount();   // dormant again after the delay
        EnterCriticalSection(&g_dormantLock);
        g_dormant[reinterpret_cast<DWORD>(go)] = d;
        LeaveCriticalSection(&g_dormantLock);
    } else {
        ++g_dormantRebuildFailed;
    }
}

// Fast path of the three hooks: one bit test (no lock, no call) unless the Aspect belongs to a released Go.
inline bool IsReleased(DWORD handle) {
    DWORD idx = handle & 0xFFFFFF;
    return idx < (1u << 20) && (g_freedBits[idx >> 3] & (1u << (idx & 7)));
}

void* __fastcall HookAspectLookup(void* mgr, void* edx, DWORD handle) {
    void* aspect = g_aspectLookup(mgr, edx, handle);
    if (g_profile) {
        unsigned long long t = __rdtsc();
        if (aspect && IsReleased(handle)) OnDemand(handle);
        g_profCycles[0] += __rdtsc() - t;
        ++g_profCalls[0];
        return aspect;
    }
    if (aspect && IsReleased(handle)) OnDemand(handle);
    return aspect;
}

void* __fastcall HookGetAspectPtr(void* goAspect) {
    void* aspect = Field<void*>(goAspect, 0x40);
    if (g_profile) {
        unsigned long long t = __rdtsc();
        if (aspect && IsReleased(Field<DWORD>(goAspect, 0x3C))) OnDemand(Field<DWORD>(goAspect, 0x3C));
        g_profCycles[1] += __rdtsc() - t;
        ++g_profCalls[1];
        return aspect;
    }
    if (aspect && IsReleased(Field<DWORD>(goAspect, 0x3C))) OnDemand(Field<DWORD>(goAspect, 0x3C));
    return aspect;
}

char __fastcall HookPlayChore(void* aspect, void* edx, int chore, int stance, int a4, int a5, int a6) {
    if (g_profile) {
        unsigned long long t = __rdtsc();
        if (IsReleased(Field<DWORD>(aspect, 4))) OnDemand(Field<DWORD>(aspect, 4));
        g_profCycles[2] += __rdtsc() - t;
        ++g_profCalls[2];
    } else if (IsReleased(Field<DWORD>(aspect, 4))) {
        OnDemand(Field<DWORD>(aspect, 4));   // the Aspect's own handle
    }
    return g_playChoreOrig(aspect, edx, chore, stance, a4, a5, a6);
}

// A Go is being deleted: forget it first (its Aspect and Blender go with it), and do not remember the membership change
// the deletion itself makes (0x8732c9 is called with "none" from inside).
void* __fastcall HookGoDelete(void* godb, void* edx, void* go, int a2, int a3) {
    EnterCriticalSection(&g_dormantLock);
    auto it = g_dormant.find(reinterpret_cast<DWORD>(go));
    if (it != g_dormant.end()) ForgetLocked(it);
    LeaveCriticalSection(&g_dormantLock);
    void* prev = t_deleting;
    t_deleting = go;
    void* r = g_goDelete(godb, edx, go, a2, a3);
    t_deleting = prev;
    return r;
}

}  // namespace

void InstallDormantAnimations(const ds2::Ini& ini) {
    DWORD loop = ds2::FindUnique(kChoreLoop);
    DWORD dtor = ds2::FindUnique(kAspectDtorBlender);
    DWORD set = ds2::FindUnique(kSetMembership);
    if (!loop || !dtor || !set) {
        ds2::log().Write("SKIP dormant animations: code not found (loop %08lX, Aspect dtor %08lX, membership %08lX)", loop, dtor, set);
        return;
    }
    DWORD start = 0;
    for (DWORD a = loop - sizeof(kBodyPrologue); a + 0x100 > loop && !start; --a)
        if (std::memcmp(reinterpret_cast<void*>(a), kBodyPrologue, sizeof(kBodyPrologue)) == 0) start = a;
    if (!start) {
        ds2::log().Write("SKIP dormant animations: GoBody init not found before %08lX", loop);
        return;
    }
    g_bodyInit = start;
    g_handleMgrGlobal = *reinterpret_cast<const DWORD*>(loop + 5);
    g_goFlag = reinterpret_cast<GoFlag_t>(fixes::Rel32Target(loop + 22));
    DWORD ensure = ds2::FindUnique(kEnsureChore), ctorCall = ensure + 36;
    if (!ensure) {
        ensure = ds2::FindUnique(kEnsureChoreBw);
        ctorCall = ensure + 37;
    }
    if (!ensure || fixes::Rel32Target(loop + 38) != ensure) {
        ds2::log().Write("SKIP dormant animations: chore builder not found or not the one the body init calls (%08lX)", ensure);
        return;
    }
    g_ensureChore = reinterpret_cast<EnsureChore_t>(ensure);
    g_blenderCtor = reinterpret_cast<BlenderCtor_t>(fixes::Rel32Target(ctorCall));
    g_iterNext = reinterpret_cast<IterNext_t>(fixes::Rel32Target(loop + 46));
    g_blenderDtor = reinterpret_cast<BlenderDtor_t>(fixes::Rel32Target(dtor + 12));
    DWORD play = ds2::FindUnique(kPlayChore);
    if (!play) {
        ds2::log().Write("SKIP dormant animations: PlayChore not found");
        return;
    }
    g_playChore = reinterpret_cast<PlayChore_t>(play);   // replaced by the trampoline below once hooked
    g_dormantDelayMs = static_cast<DWORD>(ini.Int("Fixes", "DormantDelaySeconds", 10)) * 1000;
    g_profile = ini.Bool("Fixes", "DormantProfile", false);
    InitializeCriticalSection(&g_dormantLock);
    g_setMembership = static_cast<SetMembership_t>(ds2::Detour(set, kMembershipPrologue, sizeof(kMembershipPrologue),
                                                               reinterpret_cast<void*>(HookSetMembership), "dormant animations (release the Blender of Gos outside every frustum)"));
    if (g_setMembership) {
        static const BYTE lookupPrologue[] = {0x55, 0x8B, 0xEC, 0x51, 0x56, 0x8B, 0xF1};   // push ebp; mov ebp,esp; push ecx; push esi; mov esi,ecx
        g_aspectLookup = static_cast<AspectLookup_t>(ds2::Detour(fixes::Rel32Target(loop + 12), lookupPrologue, sizeof(lookupPrologue),
                                                                 reinterpret_cast<void*>(HookAspectLookup), "dormant animations (rebuild a released Blender on demand)"));
        DWORD del = ds2::FindUnique(kGoDelete);
        static const BYTE deletePrologue[] = {0x55, 0x8B, 0xEC, 0x83, 0xEC, 0x38, 0x53, 0x56, 0x57, 0x8B, 0x7D, 0x08};
        if (del)
            g_goDelete = static_cast<GoDelete_t>(ds2::Detour(del, deletePrologue, sizeof(deletePrologue),
                                                              reinterpret_cast<void*>(HookGoDelete), "dormant animations (forget deleted Gos)"));
        static const BYTE playPrologue[] = {0x55, 0x8B, 0xEC, 0x56, 0x6A, 0x00};   // push ebp; mov ebp,esp; push esi; push 0
        g_playChoreOrig = static_cast<PlayChore_t>(ds2::Detour(play, playPrologue, sizeof(playPrologue),
                                                               reinterpret_cast<void*>(HookPlayChore), "dormant animations (PlayChore rebuilds on demand)"));
        if (g_playChoreOrig) g_playChore = g_playChoreOrig;
        // GoAspect::GetAspectPtr is two instructions: redirect its call sites instead of detouring it
        DWORD gp = ds2::FindUnique(kGetAspectPtr);
        int patched = 0;
        if (gp) {
            g_getAspectPtr = gp + 12;
            auto nt = ds2::ExeHeaders();
            auto sec = IMAGE_FIRST_SECTION(nt);
            auto text = reinterpret_cast<BYTE*>(GetModuleHandleA(nullptr)) + sec->VirtualAddress;
            for (size_t i = 0; i + 5 <= sec->Misc.VirtualSize; ++i) {
                if (text[i] != 0xE8) continue;
                DWORD site = reinterpret_cast<DWORD>(text + i);
                if (fixes::Rel32Target(site) != g_getAspectPtr) continue;
                DWORD rel = reinterpret_cast<DWORD>(&HookGetAspectPtr) - (site + 5);
                if (ds2::live::Write(site + 1, &rel, 4)) ++patched;   // (stops the other threads when installed mid-game)
            }
            FlushInstructionCache(GetCurrentProcess(), text, sec->Misc.VirtualSize);
        }
        ds2::log().Detail("dormant animations: GetAspectPtr %08lX, %d call sites redirected", g_getAspectPtr, patched);
        g_dormantComplete = g_aspectLookup && g_goDelete && g_playChoreOrig && patched;
        if (!g_dormantComplete)
            ds2::log().Write("WARNING dormant animations: lookup hook %p, delete hook %p, PlayChore hook %p, %d GetAspectPtr sites - running without some safety hooks", g_aspectLookup, g_goDelete, g_playChoreOrig, patched);
    }
    if (g_setMembership)
        ds2::log().Detail("dormant animations: GoBody init %08lX, Aspect handle manager at %08lX, delay %lu ms", g_bodyInit, g_handleMgrGlobal, g_dormantDelayMs);
}

// For the profiler (profiler.cpp): how many Gos have their animation data released right now (main thread).
unsigned DormantReleasedGos() { return static_cast<unsigned>(g_byHandle.size()); }

// [Fixes] DormantAnimations changed while the game runs (main thread). The hooks are never taken out again: they rebuild what is
// released when something needs it.
int ApplyDormantAnimations(const ds2::Ini& ini, bool on) {
    static bool tried = false;
    if (on && !g_setMembership) {
        if (tried) return -1;
        tried = true;
        InstallDormantAnimations(ini);
    }
    g_dormantOn = on && g_dormantComplete;
    return !on || g_dormantComplete ? 1 : -1;
}

int ApplyDormantDelay(const char* value) {
    if (!g_setMembership) return 1;   // read from the settings file when the hooks go in
    const int n = std::atoi(value);
    g_dormantDelayMs = static_cast<DWORD>(n < 0 ? 0 : n) * 1000;
    ds2::log().Write("dormant animations: delay changed live to %lu ms", g_dormantDelayMs);
    return 1;
}
