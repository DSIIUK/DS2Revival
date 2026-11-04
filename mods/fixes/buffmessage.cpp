// DS2Fixes: "<name> cannot retain any more buffs / debuffs." is shown for the right character.
//
// The refusal itself is engine code, GoMagic::IsCastableOn (Steam v2.3 0x926908): a buff is refused when the TARGET of the cast
// (unless it already carries the spell's state, a renewal) holds GetMaxBuffs() applied buffs; the same for debuffs. The message that
// explains the refusal is printed by a data script, world/global/ui/commands.skrit, command_cast_single$ (Logic.ds2res in the
// Steam game, xLogic.ds2res in Broken World; lines 386-397): it tests the CASTER's GetNumAppliedBuffs() / GetNumAppliedDebuffs()
// against the caster's limits. So the message is missing when only the target is full, and shown (for a refusal that has another
// reason) when only the caster is full. First reported and fixed by "Dungeon Siege II Remastered" 0.5.1 by Amlidos; this is our own
// implementation from the analysis in docs/analysis/remastered-comparison.md, item 1.
//
// How it is fixed: the script text is corrected in memory when the engine compiles it. The compile entry that takes the source text
// (Steam 0x97f3d8, __thiscall(compiler, name, text, length, file), reached from the file loader 0x9744a9) is detoured. When the text
// holds the two caster-count comparisons of the script, the buffer handed on is a copy in which
//   - each comparison is replaced by a call to a new helper function (max_buffs_reached_on_target$ / max_debuffs_reached_on_target$),
//   - the two helpers (our own text, below) are inserted in front of command_cast_single$.
// Each helper asks the target, as the engine does: no Actor -> false (a cast at an item or a position must not read an Actor that is
// not there); the target already carries the spell's state (a renewal, which the engine allows at the limit) -> false; else its
// applied count >= its limit. The helpers use nested ifs on purpose: the script language does not promise that the right operand
// of && is skipped, and an Actor read on a Go without one would crash.
// Any other script is passed through untouched; no game file is changed and none of the game's script text is stored in the plugin
// beyond the two short comparisons used as search signatures.
//
// Multiplayer: the script only prints a message on the casting player's own screen; its text is not part of any content id
// (world/global/ui is not one of the six hashed paths and the script is not a template skrit component; docs/multiplayer/
// mod-compatibility.md; measured with tools/contentid.py, docs/roadmap/bug-fixes.md R32), and nothing in it changes what is sent.
// Players with and without the fix can join each other.
//
// [Fixes] FixMaxBuffsMessage = 1 (default), 0 = off.
#include "../common/plugin.h"
#include <cstring>
#include <string>
#include <string_view>

namespace {

// __thiscall(compiler), 4 stack args, callee pops 0x10: written as __fastcall with the unused edx.
using CompileText_t = int(__fastcall*)(void* self, void* edx, const char* name, const char* text, int length, void* file);
CompileText_t g_compileText;

// push ebp; mov ebp,esp; sub esp,28h  (the three whole instructions the detour moves)
constexpr BYTE kCompilePrologue[] = {0x55, 0x8B, 0xEC, 0x83, 0xEC, 0x28};
// the function's first 34 bytes: prologue, the virtual call through [this], and the "if (file) this[0xA1] = file[9]" test
constexpr char kCompilePattern[] =
    "55 8B EC 83 EC 28 89 4D D8 8B 45 D8 8B 00 8B 4D D8 FF 50 04 83 7D 14 00 74 0F 8B 45 D8 8B 4D 14 8A 49 09";

// The caster tests as the script spells them (single spaces, as in Logic.ds2res and xLogic.ds2res) ...
constexpr char kBuffTest[] = "attackerGo$.Actor.GetNumAppliedBuffs() >= attackerGo$.Actor.GetMaxBuffs()";
constexpr char kDebuffTest[] = "attackerGo$.Actor.GetNumAppliedDebuffs() >= attackerGo$.Actor.GetMaxDebuffs()";
// ... the start of the function they sit in (the helpers go in front of it) ...
constexpr char kFunctionHead[] = "bool command_cast_single$(";
// ... and what takes their place.
constexpr char kBuffCall[] = "max_buffs_reached_on_target$( targetGo$, spell$ )";
constexpr char kDebuffCall[] = "max_debuffs_reached_on_target$( targetGo$, spell$ )";
constexpr char kHelpers[] =
    "bool max_buffs_reached_on_target$( Go targetGo$, Go spell$ )\r\n"
    "{\r\n"
    "\tif ( !targetGo$.HasActor() )\r\n"
    "\t{\r\n"
    "\t\treturn false;\r\n"
    "\t}\r\n"
    "\tif ( targetGo$.Actor.HasGenericState( spell$.GetMagic().GetStateName() ) )\r\n"
    "\t{\r\n"
    "\t\treturn false;\r\n"
    "\t}\r\n"
    "\tif ( targetGo$.Actor.GetNumAppliedBuffs() >= targetGo$.Actor.GetMaxBuffs() )\r\n"
    "\t{\r\n"
    "\t\treturn true;\r\n"
    "\t}\r\n"
    "\treturn false;\r\n"
    "}\r\n"
    "\r\n"
    "bool max_debuffs_reached_on_target$( Go targetGo$, Go spell$ )\r\n"
    "{\r\n"
    "\tif ( !targetGo$.HasActor() )\r\n"
    "\t{\r\n"
    "\t\treturn false;\r\n"
    "\t}\r\n"
    "\tif ( targetGo$.Actor.HasGenericState( spell$.GetMagic().GetStateName() ) )\r\n"
    "\t{\r\n"
    "\t\treturn false;\r\n"
    "\t}\r\n"
    "\tif ( targetGo$.Actor.GetNumAppliedDebuffs() >= targetGo$.Actor.GetMaxDebuffs() )\r\n"
    "\t{\r\n"
    "\t\treturn true;\r\n"
    "\t}\r\n"
    "\treturn false;\r\n"
    "}\r\n"
    "\r\n";

bool FindOnce(const std::string& s, const char* what, size_t* at) {
    *at = s.find(what);
    return *at != std::string::npos && s.find(what, *at + 1) == std::string::npos;
}

// The patched copy, or empty when the text is not the script (or lacks one of the pieces, or has one twice: then nothing is changed).
std::string Patched(const char* text, int length) {
    if (!text || length < 1000 || length > (4 << 20)) return std::string();
    const std::string_view src(text, static_cast<size_t>(length));
    // cheap pre-test on the view, so only the one script is ever copied
    if (src.find(kBuffTest) == std::string_view::npos || src.find(kDebuffTest) == std::string_view::npos) return std::string();
    std::string out(src);
    size_t buff, debuff, head;
    if (!FindOnce(out, kBuffTest, &buff) || !FindOnce(out, kDebuffTest, &debuff) || !FindOnce(out, kFunctionHead, &head)) return std::string();
    if (head > buff || head > debuff) return std::string();   // the comparisons must sit after the function head (inside the function)
    // apply the edits from the end of the text towards its start, so the earlier offsets stay valid
    struct Edit {
        size_t at, len;
        const char* with;
    } edits[3] = {{buff, sizeof(kBuffTest) - 1, kBuffCall}, {debuff, sizeof(kDebuffTest) - 1, kDebuffCall}, {head, 0, kHelpers}};
    for (int i = 0; i < 3; ++i)
        for (int j = i + 1; j < 3; ++j)
            if (edits[j].at > edits[i].at) std::swap(edits[i], edits[j]);
    for (const Edit& e : edits) out.replace(e.at, e.len, e.with);
    return out;
}

std::string* g_patchedText;   // kept for the rest of the session: the compiler may still read the buffer after the call returns

int __fastcall CompileTextHook(void* self, void* edx, const char* name, const char* text, int length, void* file) {
    std::string patched = Patched(text, length);
    if (patched.empty()) return g_compileText(self, edx, name, text, length, file);
    g_patchedText = new std::string(std::move(patched));
    ds2::log().Write("scripts: the cast refusal message of '%s' now checks the target's buffs (%d -> %d bytes)",
                     name ? name : "?", length, static_cast<int>(g_patchedText->size()));
    int ok = g_compileText(self, edx, name, g_patchedText->c_str(), static_cast<int>(g_patchedText->size()), file);
    if (!ok) {
        // never leave the player without the game's own commands: compile the original text instead
        ds2::log().Write("FAIL scripts: the corrected '%s' did not compile - the original text is used", name ? name : "?");
        ok = g_compileText(self, edx, name, text, length, file);
    }
    return ok;
}

}  // namespace

void InstallMaxBuffsMessage() {
    const DWORD site = ds2::FindUnique(kCompilePattern);
    if (!site) {
        ds2::log().Write("SKIP FixMaxBuffsMessage: the script compile entry was not found (different exe build?)");
        return;
    }
    g_compileText = static_cast<CompileText_t>(ds2::Detour(site, kCompilePrologue, sizeof(kCompilePrologue),
                                                           reinterpret_cast<void*>(CompileTextHook),
                                                           "FixMaxBuffsMessage (script text compile)"));
    if (g_compileText) ds2::log().Detail("FixMaxBuffsMessage: script compile entry %08lX", site);
}
