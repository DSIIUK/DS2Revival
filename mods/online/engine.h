// What the parts of the MMO share: the exe's exported functions by decorated name, its strings, interface windows and world state, and the guard around
// engine calls. Everything runs on the game's main thread. Addresses are written as in the Steam exe (v2.3) everywhere; in Broken World each use looks up the
// same place of that exe (bw_table.h, made by tools/bwmap.py table).
#pragma once
#include "../common/plugin.h"
#include <cstdint>
#include <string>
#include <vector>

namespace eng {

template <class T> T Export(const char* name) { return reinterpret_cast<T>(GetProcAddress(GetModuleHandleA(nullptr), name)); }
bool Bw();                                   // this is Broken World
DWORD Va(DWORD steam);                       // where that is in the running exe; in Broken World 0 and a line in the log when nobody looked it up
template <class T> T Raw(DWORD va) { return reinterpret_cast<T>(static_cast<uintptr_t>(va)); }     // an address of the running exe
template <class T> T At(DWORD steam) { return Raw<T>(Va(steam)); }
template <class T> T& Slot(DWORD steam) { return *Raw<T*>(Va(steam)); }
// ds2::DetourOrChain and ds2::RedirectCall for both exes; `expect` is the start of the function in the Steam exe.
void* Hook(DWORD steam, const BYTE* expect, size_t len, void* hook, const char* what);
bool Redirect(DWORD site, DWORD target, void* hook, const char* what);
// A field of an object; 0 when there is no object.
template <class T> T Rd(const void* p, int off) {
    return p && !IsBadReadPtr(static_cast<const BYTE*>(p) + off, sizeof(T)) ? *reinterpret_cast<const T*>(static_cast<const BYTE*>(p) + off) : T{};
}

// World states (names: tools/ds2state.py). The slot holds WorldState*; +0x1c the current state, +0x24 the requested one.
enum : int { kWsMainMenu = 5, kWsLoadMap = 7, kWsLoadingMap = 8, kWsLoadingSave = 12, kWsGameEnded = 17, kWsMovie = 18, kWsTeleport = 19, kWsNis = 20, kWsSpMainMenu = 21, kWsSpIngame = 29,
              kWsProvider = 33, kWsInternet = 34, kWsLobby = 36, kWsMpIngame = 42 };
int WorldState();
int PendingState();
bool IsMulti();

// Whole ticks of the performance counter: a clock in fractions of a second breaks after days of uptime (the main thread computes with 24 bits).
LONGLONG Ticks();
double SecondsSince(LONGLONG t);          // of a tick value; small numbers only

// The exe's narrow and wide string (gpbstring): one pointer to counted text.
struct Str {
    alignas(8) BYTE b[16] = {};
    explicit Str(const char* s);
    ~Str();
    const void* p() const { return b; }
};
struct WStr {
    alignas(8) BYTE b[16] = {};
    explicit WStr(const char* utf8);
    ~WStr();
    const void* p() const { return b; }
};
std::string Utf8(const void* gpwstring);     // text of an engine wide string
std::string Ansi(const std::string& utf8);   // for file names: the game writes them in the system's code page

bool Resolve();                              // false: something is missing, nothing of this file may be used

// Interface windows.
void* Shell();
void* Frontend();
void* Find(const char* window, const char* iface);
void* FindInterface(const char* iface);
bool InterfaceVisible(const char* iface);
void HideInterface(const char* iface);
void ShowOnTop(const char* iface);
void ShowInterface(const char* iface);
void* Create(const char* iface, const char* templateAddress, const char* name);
void Visible(void* window, bool on);
bool IsVisible(void* window);
void Rect(void* window, int left, int top, int right, int bottom);
int X(void* window), Y(void* window), W(void* window), H(void* window);
void* ChildOf(const char* iface, void* parent);
void Text(void* textWindow, const std::string& s);                     // a "text" window
void BoxText(const char* window, const char* iface, const std::string& s);   // a "text_box" window
std::string GetText(const char* window, const char* iface);
bool ClearActions(void* window, int message);
bool AddAction(void* window, int message, const char* action);
void Press(const char* window, const char* iface);                     // what a click does
enum : int { kMsgPress = 9, kMsgRollOver = 11, kMsgRollOff = 12, kMsgEscape = 86 };

void Message(const std::string& text);                               // a box with OK, over the menu or in the game. The menu's has room for six lines of about 30 characters, and cuts off the first ones
void Ask(const std::string& text, const char* yes, const char* no);  // in the game: Yes and No with these events

// notify(...) messages of the interface: the first handler that returns true takes the message, the game does not see it.
using NotifyFn = bool (*)(const char* message);
void OnNotify(NotifyFn fn);
bool HookNotify();
void Notify(const char* message);

// Runs fn; an exception is written to the log with its place and returns false. Access violations on memory the engine fills lazily pass through.
bool Guarded(void (*fn)(), const char* what);
int Filter(EXCEPTION_POINTERS* ep);          // its filter, for guards of one's own

}  // namespace eng
