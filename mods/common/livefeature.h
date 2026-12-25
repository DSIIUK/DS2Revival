// One setting whose patches can be switched while the game runs (Options > Revival applies at OK, without a restart).
//
//   ds2::LiveFeature g_levelUpRevive("Fixes", "LevelUpRevive", InstallLevelUpRevive);   // the plugin's file scope
//   g_levelUpRevive.Start(ini.Bool("Fixes", "LevelUpRevive", true));                    // DllMain: installs when on, as before
//   if (int r = ds2::LiveFeature::Apply(section, key, value)) return r;                 // DS2ApplyLiveSetting
//
// Off at start-up = nothing is touched until the setting is first turned on; then the install function runs, on the thread that pressed
// OK (the game's main thread). Off later = every hook leads to the game's own code again and the plain byte patches are undone.
// `changed` is for a feature that keeps state: called with false after it was switched off (drop the caches) and with true before it is
// switched on again. It must not free anything a call that is still running on another thread may use.
// A feature belongs here only when both directions are safe in the middle of a game. State that the game built with the hook in place
// and that needs the hook to be taken down again does not: gate the entry with a flag instead and keep the clean-up hooked.
#pragma once
#include "patch.h"

namespace ds2 {

class LiveFeature {
public:
    using Install_t = void (*)();
    using Changed_t = void (*)(bool on);

    LiveFeature(const char* section, const char* key, Install_t install, Changed_t changed = nullptr, int (*valueOf)(const char*) = nullptr)
        : section_(section), key_(key), install_(install), changed_(changed), valueOf_(valueOf) {
        next_ = First();
        First() = this;
    }

    void Start(bool on) { if (on) Set(true); }
    bool On() const { return on_; }

    // 1 = applied, -1 = it did not go in (the log says why): the value is used at the next start.
    int Set(bool on) {
        if (on == on_) return 1;
        if (on && !installed_) {
            std::vector<live::Change>* const outer = live::Recorder();
            live::Recorder() = &changes_;
            install_();
            live::Recorder() = outer;
            live::Open(changes_);
            if (changes_.empty()) return -1;
            installed_ = on_ = true;
            return 1;
        }
        if (on && changed_) changed_(true);
        for (size_t i = 0; i < changes_.size(); ++i)
            if (!Switch(changes_[i], on)) {
                while (i--) Switch(changes_[i], !on);   // all or nothing
                log().Write("live: [%s] %s could not be switched %s now", section_, key_, on ? "on" : "off");
                return -1;
            }
        on_ = on;
        if (!on && changed_) changed_(false);
        return 1;
    }

    // DS2ApplyLiveSetting: 0 = the key is not one of this plugin's features.
    static int Apply(const char* section, const char* key, const char* value) {
        for (LiveFeature* f = First(); f; f = f->next_) {
            if (_stricmp(section, f->section_) != 0 || _stricmp(key, f->key_) != 0) continue;
            live::Running() = true;
            const bool on = (f->valueOf_ ? f->valueOf_(value) : std::atoi(value)) != 0;
            const int r = f->Set(on);
            log().Write("live: [%s] %s=%s -> %s", section, key, value, r == 1 ? (on ? "on" : "off") : "at the next start");
            return r;
        }
        return 0;
    }

private:
    static LiveFeature*& First() { static LiveFeature* f = nullptr; return f; }

    static bool Switch(const live::Change& c, bool on) {
        if (!c.addr) {
            InterlockedExchangePointer(c.target, on ? c.onTarget : c.offTarget);
            return true;
        }
        const BYTE* now = on ? c.off : c.on;
        if (std::memcmp(reinterpret_cast<void*>(c.addr), now, c.len) != 0) return false;   // someone else patched over it
        return live::Write(c.addr, on ? c.on : c.off, c.len);
    }

    const char* section_;
    const char* key_;
    Install_t install_;
    Changed_t changed_;
    int (*valueOf_)(const char*);
    std::vector<live::Change> changes_;
    bool installed_ = false, on_ = false;
    LiveFeature* next_ = nullptr;
};

}  // namespace ds2
