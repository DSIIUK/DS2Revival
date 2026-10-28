// One hooked vtable slot, for every vtable the hooked objects turn up with.
//
// Each vtable keeps its own previous entry, so a hook always forwards to what that object's table had before us:
// a second device class (or a driver that copies its table) cannot make the first one's hook call the wrong
// function, and a table copied from one we already hooked (it holds our hook already) is not hooked again - its
// "previous entry" would be our own hook, and the two would call each other until the stack runs out.
#pragma once
#include <windows.h>
#include <psapi.h>   // (the K32 functions live in kernel32.lib)
#include <wchar.h>
#include "patch.h"

namespace ds2 {

// Is `code` inside one of our plugins (ds2*.asi)? Two plugins hooking the same slot sit on top of each other (each forwards to what it
// found there), so a slot that holds another plugin's hook is intact. Without this test each plugin's per-frame check saw the other's
// function in "its" slot, rewrote it (two VirtualProtect calls: 0.5-1.2% of the main thread, docs/analysis/main-thread-profile.md) and
// the other one did the same in the same frame. The module list is read when an address is not found, at most once a second.
inline bool PluginCode(const void* code) {
    struct Range {
        DWORD lo, hi;
    };
    static Range ranges[16];
    static int n = 0;
    static DWORD built = 0;
    const DWORD a = reinterpret_cast<DWORD>(code);
    for (int i = 0; i < n; ++i)
        if (a >= ranges[i].lo && a < ranges[i].hi) return true;
    const DWORD now = GetTickCount();
    if (built && now - built < 1000) return false;
    built = now;
    HMODULE mods[256];
    DWORD bytes = 0;
    if (!K32EnumProcessModules(GetCurrentProcess(), mods, sizeof(mods), &bytes)) return false;
    n = 0;
    for (DWORD i = 0; i < bytes / sizeof(HMODULE) && n < 16; ++i) {
        wchar_t name[64];
        MODULEINFO mi;
        if (!K32GetModuleBaseNameW(GetCurrentProcess(), mods[i], name, 64)) continue;
        size_t len = wcslen(name);
        if (len < 9 || _wcsnicmp(name, L"ds2", 3) != 0 || _wcsicmp(name + len - 4, L".asi") != 0) continue;
        if (!K32GetModuleInformation(GetCurrentProcess(), mods[i], &mi, sizeof(mi))) continue;
        ranges[n++] = {reinterpret_cast<DWORD>(mi.lpBaseOfDll), reinterpret_cast<DWORD>(mi.lpBaseOfDll) + mi.SizeOfImage};
    }
    for (int i = 0; i < n; ++i)
        if (a >= ranges[i].lo && a < ranges[i].hi) return true;
    return false;
}

class VtableHook {
public:
    VtableHook(int index, void* fn) : index_(index), fn_(fn) {}

    // Hooks obj's vtable unless this one is done already (A, B, then A again is still done once). A table we hooked whose slot has been
    // rewritten since (the native Direct3D 9 on current AMD drivers rewrites a new device's table for its first frames) gets our function
    // put back, keeping the predecessor recorded at the first install. What the slot holds decides:
    //  - our function: nothing to do (the steady state: no system call);
    //  - code that is not one of our plugins' (the driver's original, after a rewrite): put ours back;
    //  - another of our plugins' hook: left alone when it is above us (it forwards to ours or to what ours forwarded to), but put back
    //    when it is exactly the predecessor we recorded: the slot was rewritten to the original, the plugin that checked first installed
    //    itself, and its predecessor (us) was dropped from the top of the chain: with "leave plugin code alone" alone, whichever of two
    //    plugins checked second would be out of the chain for good.
    // DS2_HOOKSTATS=1 logs, every 300 checks, how often each hook ran and was put back (the test of this rule).
    void Install(void* obj) {
        void** vtbl = *static_cast<void***>(obj);
        if (const Entry* e = Find(vtbl)) {
            void* now = vtbl[index_];
            if (now != fn_ && (!PluginCode(now) || now == e->orig)) {
                DWORD old;
                if (VirtualProtect(&vtbl[index_], sizeof(void*), PAGE_READWRITE, &old)) {
                    vtbl[index_] = fn_;
                    VirtualProtect(&vtbl[index_], sizeof(void*), old, &old);
                    ++rewrites_;
                }
            }
            if (Stats() && ++checks_ % 300 == 0)
                log().Write("hookstat: slot %d ran %lu times, put back %lu times, %s", index_, calls_, rewrites_, vtbl[index_] == fn_ ? "on top" : "below another hook");
            return;
        }
        if (n_ == kMax) return;                                  // never happens with D3D9; leave it unhooked
        if (vtbl[index_] == fn_) {                               // a copy of a table we hooked: same predecessor
            if (n_ == 0) return;
            entries_[n_++] = {vtbl, entries_[n_ - 1].orig};
            return;
        }
        DWORD old;
        if (!VirtualProtect(&vtbl[index_], sizeof(void*), PAGE_READWRITE, &old)) return;
        entries_[n_++] = {vtbl, vtbl[index_]};
        vtbl[index_] = fn_;
        VirtualProtect(&vtbl[index_], sizeof(void*), old, &old);
    }

    // The entry obj's vtable had before our hook. Only called from the hook, so obj's table is one of ours;
    // the fallback (the last table hooked) covers an object whose table pointer was swapped after the call.
    template <class F>
    F Original(void* obj) const {
        ++calls_;
        const Entry* e = Find(*static_cast<void***>(obj));
        return reinterpret_cast<F>(e ? e->orig : entries_[n_ - 1].orig);
    }

    bool Installed() const { return n_ > 0; }

private:
    struct Entry {
        void** vtbl;
        void* orig;
    };
    static constexpr int kMax = 16;

    const Entry* Find(void** vtbl) const {
        for (int i = 0; i < n_; ++i)
            if (entries_[i].vtbl == vtbl) return &entries_[i];
        return nullptr;
    }

    static bool Stats() {
        static const bool on = GetEnvironmentVariableA("DS2_HOOKSTATS", nullptr, 0) != 0;
        return on;
    }

    int index_;
    void* fn_;
    mutable unsigned long calls_ = 0;
    unsigned long rewrites_ = 0, checks_ = 0;
    Entry entries_[kMax] = {};
    int n_ = 0;
};

}  // namespace ds2
