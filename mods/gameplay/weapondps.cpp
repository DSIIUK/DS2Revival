// DS2Fixes: damage per second on weapon tooltips (opt-in, [Fixes] WeaponDps = 0 by default).
//
// Requested by a player: a weapon's tooltip shows "Damage: <min> to <max>" but not how fast the weapon hits. The game already has a
// "Damage Per Second: <min> to <max>" tooltip line, used for spells that do damage over time (Steam v2.3: the tooltip builder
// 0x7dc27e, GoGui's item tooltip, prints it when GoMagic::GetDoesDamagePerSecond is set); a melee or ranged weapon never gets it.
//
// What is shown, and the formula (all numbers are the game's own, nothing is invented):
//   line      = "Damage Per Second: <a> to <b>", put straight under the weapon's own "Damage:" line
//   attacks per second = 1 / reload_delay           (GoAttack::GetReloadDelay of the weapon, the [attack] reload_delay value of its
//                                                    template: 0.67 s for a one-handed sword, 0.9 s for a two-handed one, ...)
//   a = displayed minimum damage / reload_delay,  b = displayed maximum damage / reload_delay
// The minimum and maximum are read from the tooltip text the game just built (the two coloured numbers of its "Damage:" line), so the
// result always agrees with the damage line next to it: enchantments, the hero's skill and the comparison colours are already in them.
// It is a figure from the weapon's data: the real swing rate also depends on the animation and on speed bonuses the hero has, so it is
// a way to compare weapons of the same kind, not a measurement of a fight.
//
// How it works: the tooltip builder (Steam 0x7dc27e, Broken World 0x8081fe: thiscall(GoGui*, gpbstring* result, int compare), returns with ret 8)
// is found by its first bytes and wrapped. For a melee or ranged weapon (exports Go::IsMeleeWeapon / IsRangedWeapon) the line is inserted and the
// result string is rebuilt with the game's own wide-string append and destructor. Both are found from the builder: it starts by pointing its
// first string at the shared empty wide string (the destructor compares with the same address), and one of its calls goes to the
// "append formatted text" function, which calls the append. The Broken World append itself has no bytes to search for: the disc protection moved it.
// The label is English: the game's translated "Damage Per Second" text is not looked up.
//
// Multiplayer: only text on the local screen; nothing is sent and no content changes.
//
// [Fixes] WeaponDps = 0 (default, opt-in), 1 = the line is shown.
#include "../common/plugin.h"
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

namespace {

using Tooltip_t = void**(__fastcall*)(void* gui, void* edx, void** out, int compareTo);
using ThisBool_t = bool(__thiscall*)(const void*);
using GetAttack_t = void*(__thiscall*)(void*);
using ReloadDelay_t = float(__thiscall*)(const void*);
using WAppend_t = void*(__thiscall*)(void* self, const wchar_t* s, int len);
using StrDtor_t = void(__fastcall*)(void* self);

Tooltip_t g_orig;
ThisBool_t g_isMelee, g_isRanged;
GetAttack_t g_getAttack;
ReloadDelay_t g_reload;
WAppend_t g_wAppend;
void* g_emptyStr;
StrDtor_t g_strDtor;
long g_shown;

// the builder's first bytes: push ebp; mov ebp,esp; sub esp,88h; push ebx/esi/edi; mov edi,ecx ... mov dword [ebp-4],<empty string global>
constexpr char kPattern[] = "55 8B EC 81 EC 88 00 00 00 53 56 57 8B F9 8B 47 04 C7 45 FC ?? ?? ?? ??";
constexpr BYTE kPrologue[] = {0x55, 0x8B, 0xEC, 0x81, 0xEC, 0x88, 0x00, 0x00, 0x00};
constexpr DWORD kEmptyAt = 20;       // in the builder: the address of the shared empty wide string
constexpr DWORD kAppendfCallAt = 0x1CA;   // in the builder: call <append formatted text> (string*, const wchar_t* format, ...)
constexpr DWORD kAppendCallAt = 0x81;     // in that function: mov ecx,[ebp+8]; call <wide append(chars, count)> (Steam 0x40a963)
constexpr BYTE kAppendfStart[] = {0x55, 0x8B, 0xEC, 0x81, 0xEC, 0xDC, 0x0F, 0x00, 0x00};
constexpr BYTE kAppendfThis[] = {0x8B, 0x4D, 0x08};   // the three bytes before kAppendCallAt

// The target of the relative call at `at`, 0 when there is none.
DWORD CallTarget(DWORD at) {
    const BYTE* p = reinterpret_cast<const BYTE*>(at);
    return *p == 0xE8 ? at + 5 + *reinterpret_cast<const DWORD*>(p + 1) : 0;
}

// The wide string destructor: "push esi; push edi; mov edi,ecx; mov eax,[edi]; mov esi,<empty>; cmp eax,esi; ..." (Steam 0x4016fd). The narrow
// string has the same code with its own empty string, so the address is part of the pattern.
DWORD FindDtor(DWORD empty) {
    char pat[96];
    std::snprintf(pat, sizeof(pat), "56 57 8B F9 8B 07 BE %02X %02X %02X %02X 3B C6 74 26 83 C0 F4 8D 48 08", static_cast<unsigned>(empty & 255), static_cast<unsigned>(empty >> 8 & 255),
                  static_cast<unsigned>(empty >> 16 & 255), static_cast<unsigned>(empty >> 24));
    return ds2::FindUnique(pat);
}

DWORD FindAppend(DWORD builder) {
    const DWORD f = CallTarget(builder + kAppendfCallAt);
    if (!f || memcmp(reinterpret_cast<const void*>(f), kAppendfStart, sizeof(kAppendfStart)) != 0) return 0;
    if (memcmp(reinterpret_cast<const void*>(f + kAppendCallAt - sizeof(kAppendfThis)), kAppendfThis, sizeof(kAppendfThis)) != 0) return 0;
    return CallTarget(f + kAppendCallAt);
}

template <class T> T Export(const char* name) { return reinterpret_cast<T>(GetProcAddress(GetModuleHandleA(nullptr), name)); }

// One "<c:0xHEX>NUMBER</c>" at s: its end, the tag and the number; false if s is not one.
bool Coloured(const std::string& s, size_t at, size_t& end, std::string& tag, int& value) {
    if (s.compare(at, 5, "<c:0x") != 0) return false;
    size_t close = s.find('>', at);
    if (close == std::string::npos || close - at > 16) return false;
    size_t num = close + 1, done = num;
    while (done < s.size() && ((s[done] >= '0' && s[done] <= '9') || (done == num && s[done] == '-'))) ++done;
    if (done == num || s.compare(done, 4, "</c>") != 0) return false;
    tag = s.substr(at, close + 1 - at);
    value = std::atoi(s.c_str() + num);
    end = done + 4;
    return true;
}

// The first line with exactly two coloured numbers (the weapon's "Damage: a to b" line): its end (after the line break) and what it holds.
bool FindDamageLine(const std::string& t, size_t& lineEnd, std::string& tag1, int& lo, std::string& tag2, int& hi) {
    size_t pos = 0;
    while (pos < t.size()) {
        size_t e = t.find('\n', pos);
        const size_t stop = e == std::string::npos ? t.size() : e;
        int n = 0;
        size_t a = pos, end1 = 0, end2 = 0, start2 = 0;
        std::string tg[2];
        int val[2] = {};
        for (size_t i = pos; i < stop && n < 3; ++i) {
            size_t end;
            std::string tag;
            int v;
            if (Coloured(t, i, end, tag, v)) {
                if (n < 2) { tg[n] = tag; val[n] = v; (n ? end2 : end1) = end; if (n) start2 = i; }
                ++n;
                i = end - 1;
            }
        }
        if (n == 2 && end2 <= stop && end1 > a && start2 - end1 < 14) {
            lineEnd = e == std::string::npos ? t.size() : e + 1;
            tag1 = tg[0]; tag2 = tg[1]; lo = val[0]; hi = val[1];
            return true;
        }
        if (e == std::string::npos) break;
        pos = e + 1;
    }
    return false;
}

// For a weapon tooltip: where to insert (an index into the text) and what. False when nothing is to be added.
bool WithDps(const std::string& t, const void* go, size_t& pos, std::string& ins) {
    if (!g_isMelee(go) && !g_isRanged(go)) return false;
    void* attack = g_getAttack(const_cast<void*>(go));
    if (!attack) return false;
    const float delay = g_reload(attack);
    if (!(delay > 0.05f && delay < 30.0f)) return false;
    size_t lineEnd;
    std::string tag1, tag2;
    int lo, hi;
    if (!FindDamageLine(t, lineEnd, tag1, lo, tag2, hi)) return false;
    // Tenths as whole numbers: the game leaves the processor rounding towards zero, and "%.1f" then prints 5.97 as 5.9.
    const int a10 = static_cast<int>(lo / delay * 10.0f + 0.5f), b10 = static_cast<int>(hi / delay * 10.0f + 0.5f);
    char line[160];
    std::snprintf(line, sizeof(line), "Damage Per Second: %s%d.%d</c> to %s%d.%d</c>", tag1.c_str(), a10 / 10, a10 % 10, tag2.c_str(), b10 / 10, b10 % 10);
    pos = lineEnd;
    ins.clear();
    if (lineEnd == t.size() && (t.empty() || t.back() != '\n')) ins += '\n';   // the damage line was the last one
    ins += line;
    if (lineEnd != t.size()) ins += '\n';   // the game's lines end in a break; the last one has none
    return true;
}

// The tooltip text is a game wide string (gpbstring of 16-bit characters: its first dword points at the characters, the length
// is the dword 12 bytes before them). The parsing runs on a 1:1 narrowed copy so the indexes agree; the insertion goes into the real text.
bool Rewrite(void* gui, void** out) {
    const wchar_t* w = *reinterpret_cast<const wchar_t* const*>(out);
    if (!w || w == g_emptyStr) return false;
    void* go = *reinterpret_cast<void**>(static_cast<BYTE*>(gui) + 4);
    if (!go) return false;
    const size_t n = wcsnlen(w, 8192);
    if (n >= 8192) return false;   // longer than the cap: leave the game's text alone rather than cut its tail
    std::string narrow(n, '?');
    for (size_t i = 0; i < n; ++i) if (w[i] < 256) narrow[i] = static_cast<char>(w[i]);
    size_t pos = 0;
    std::string ins;
    if (!WithDps(narrow, go, pos, ins)) return false;
    std::wstring made(w, n);
    made.insert(pos, std::wstring(ins.begin(), ins.end()));
    void* fresh = g_emptyStr;
    g_wAppend(&fresh, made.c_str(), static_cast<int>(made.size()));
    g_strDtor(out);
    *out = fresh;
    return true;
}

bool RewriteGuarded(void* gui, void** out) {
    __try {
        return Rewrite(gui, out);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

void** __fastcall HookTooltip(void* gui, void* edx, void** out, int compareTo) {
    void** r = g_orig(gui, edx, out, compareTo);
    if (out && RewriteGuarded(gui, out)) {
        if (++g_shown == 1) ds2::log().Write("fixes: weapon tooltip gets a Damage Per Second line");
    }
    return r;
}

}  // namespace

void InstallWeaponDps() {
    const DWORD site = ds2::FindUnique(kPattern);
    g_isMelee = Export<ThisBool_t>("?IsMeleeWeapon@Go@@QBE_NXZ");
    g_isRanged = Export<ThisBool_t>("?IsRangedWeapon@Go@@QBE_NXZ");
    g_getAttack = Export<GetAttack_t>("?GetAttack@Go@@QAEPAVGoAttack@@XZ");
    g_reload = Export<ReloadDelay_t>("?GetReloadDelay@GoAttack@@QBEMXZ");
    const DWORD empty = site ? *reinterpret_cast<const DWORD*>(site + kEmptyAt) : 0;
    const DWORD dtor = empty ? FindDtor(empty) : 0;
    const DWORD append = site ? FindAppend(site) : 0;
    if (!site || !g_isMelee || !g_isRanged || !g_getAttack || !g_reload || !dtor || !append) {
        ds2::log().Write("SKIP WeaponDps: the tooltip builder or an engine function was not found (different exe build?)");
        return;
    }
    g_strDtor = reinterpret_cast<StrDtor_t>(dtor);
    g_wAppend = reinterpret_cast<WAppend_t>(append);
    g_emptyStr = reinterpret_cast<void*>(empty);
    g_orig = static_cast<Tooltip_t>(ds2::DetourOrChain(site, kPrologue, sizeof(kPrologue), reinterpret_cast<void*>(HookTooltip), "weapon tooltip (Damage Per Second)"));
    if (!g_orig) ds2::log().Write("SKIP WeaponDps: the tooltip builder could not be wrapped");
    else ds2::log().Write("fixes: WeaponDps on: weapon tooltips show Damage Per Second (damage / reload delay), builder at %08lX", static_cast<unsigned long>(site));
}
