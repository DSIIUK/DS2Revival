// The staging area's screens are loaded before the game fills them (roadmap R44; docs/roadmap/bug-fixes.md).
//
// What the game does without this. JOIN GAME (sub_4d957f) and HOST GAME (sub_4d72f2) start the chat-room join and then only
// queue the eight staging screens (sub_4ea1c8 -> sub_4d3edd -> UIShell::MarkInterfaceForActivation). The queue is served by the
// interface update, which runs after the GameSpy update in every frame (sub_428e3d: sub_57000b, then sub_45a947 ->
// UIShell::Update -> sub_7488b0). The room join's answer raises event 0x21 (joiner, sub_4ebdca) or 0x20 (host, sub_4ec400),
// and those change the world state at once, which fills the map list "staging_map_list" (sub_4f0019).
// Normally the answer comes a frame later. But the chat socket's update (sub_5bcbd4) sends the JOIN and then receives in one
// call: when the thread is held up between the two for longer than the server needs to answer, the answer is handled in the
// same GameSpy update, the screens are not loaded yet and UIListbox::RemoveAllElements runs on a null pointer (0x76584a).
//
// What we do. Both event handlers first serve the queue with the game's own function, so the order is the normal one: load the
// screens, then change the state. With an empty queue (every normal join) nothing is done.
// Found by signature: Steam v2.3 0x4ebdca / 0x4ec400 / 0x7488b0, Broken World 0x4f9f54 / 0x4faaa4 / 0x74ddd0.
#include "../multiplayer/multiplayer.h"

namespace {

constexpr char kJoinedPattern[] =   // sub_4ebdca: event 0x21, the joiner is in the staging room (or was refused)
    "55 8B EC 56 8B F1 8B 0D ?? ?? ?? ?? E8 ?? ?? ?? ?? 8B 45 08 80 78 08 00 0F 85 ?? ?? ?? ?? 83 78 04 05";
constexpr char kHostedPattern[] =   // sub_4ec400: event 0x20, the host's room is open
    "55 8B EC 83 EC 10 53 D9 EE 56 51 51 DD 1C 24 8B D9 8B 0D ?? ?? ?? ?? 6A 25 E8";
constexpr char kServePattern[] =    // sub_7488b0: activates every queued interface and empties the queue
    "55 8B EC 51 53 56 57 8B F9 8B 5F 60 8B 77 5C 3B F3 74 17 33 C0 8A 46 04 6A 00 8B CF 50 56 E8";
constexpr char kShellPattern[] =    // sub_4d3edd: if the path is not empty, UIShell->MarkInterfaceForActivation(path, show)
    "39 58 F4 74 1D FF 75 F4 8B 0D ?? ?? ?? ?? 8D 45 F8 50 E8";
constexpr DWORD kShellOperand = 10;                      // the address in "mov ecx, [UIShell]" (Steam 0xbcb2d4)

constexpr DWORD kQueueFirst = 0x5c, kQueueLast = 0x60;   // UIShell::m_PendingActivations, elements of 8 bytes

using Event_t = void(__fastcall*)(void* self, void* edx, void* event);
using Serve_t = void(__fastcall*)(void* shell);
Event_t g_joined = nullptr, g_hosted = nullptr;
Serve_t g_serve = nullptr;
void** g_shell = nullptr;

void LoadQueuedScreens(const char* who) {
    BYTE* shell = static_cast<BYTE*>(*g_shell);
    if (!shell) return;
    const DWORD bytes = *reinterpret_cast<DWORD*>(shell + kQueueLast) - *reinterpret_cast<DWORD*>(shell + kQueueFirst);
    if (!bytes) return;
    ds2::log().Write("staging area: the server answered the %s before its screens were loaded; loading %lu now", who, bytes / 8);
    g_serve(shell);
}

void __fastcall HookJoined(void* self, void* edx, void* event) {
    LoadQueuedScreens("joiner");
    g_joined(self, edx, event);
}

void __fastcall HookHosted(void* self, void* edx, void* event) {
    LoadQueuedScreens("host");
    g_hosted(self, edx, event);
}

}  // namespace

namespace mp {

void InstallStagingScreens() {
    const DWORD joined = ds2::FindUnique(kJoinedPattern), hosted = ds2::FindUnique(kHostedPattern),
                serve = ds2::FindUnique(kServePattern), shell = ds2::FindUnique(kShellPattern);
    if (!joined || !hosted || !serve || !shell) {
        ds2::log().Write("SKIP staging area: load its screens before they are filled (signatures %08lX %08lX %08lX %08lX)", joined,
                         hosted, serve, shell);
        return;
    }
    g_serve = reinterpret_cast<Serve_t>(serve);
    g_shell = *reinterpret_cast<void***>(shell + kShellOperand);
    const BYTE joinedHead[] = {0x55, 0x8B, 0xEC, 0x56, 0x8B, 0xF1}, hostedHead[] = {0x55, 0x8B, 0xEC, 0x83, 0xEC, 0x10};
    g_joined = reinterpret_cast<Event_t>(ds2::Detour(joined, joinedHead, sizeof(joinedHead), reinterpret_cast<void*>(HookJoined),
                                                     "staging area: load its screens before they are filled (joiner)"));
    g_hosted = reinterpret_cast<Event_t>(ds2::Detour(hosted, hostedHead, sizeof(hostedHead), reinterpret_cast<void*>(HookHosted),
                                                     "staging area: load its screens before they are filled (host)"));
}

}  // namespace mp
