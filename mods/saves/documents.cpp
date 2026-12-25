#include "../common/plugin.h"
#include <cwchar>

UINT GameTextCodepage();   // text.cpp: the code page the game converts its narrow text with

namespace {

// --- Gas Powered Games sign-up screen --------------------------------------------------------
// The first time Single Player is chosen, UIFrontend::TransitionToSP (Steam 0x44dd10) asks sub_449ff7 whether the
// game setting regrequest_sp exists; if not it stores it and shows the e-mail/postal-code newsletter form, whose
// service has long been gone. "No, Thanks" stores regrequest_sp = true and optout = true in the game's own settings
// file. Write those two lines before the game reads the file, when they are missing, so the form never appears.
// Broken World has the same check (under its copy protection) and its own file. The documents folder is read from
// the registry (calling the shell under the loader lock is not safe); test instances use DS2DEV_DOCS.
bool HasKey(const std::string& text, const char* key) {
    size_t n = std::strlen(key);
    for (size_t at = 0; at < text.size();) {
        size_t end = text.find('\n', at);
        if (end == std::string::npos) end = text.size();
        size_t k = text.find_first_not_of(" \t", at);
        if (k < end && text.compare(k, n, key) == 0 && k + n < end && (text[k + n] == ' ' || text[k + n] == '='))
            return true;
        at = end + 1;
    }
    return false;
}

void FixDocuments(wchar_t* path);   // saves section below

// My Documents as the shell stores it, read without calling the shell (this runs under the loader lock); test
// instances use DS2DEV_DOCS.
bool DocumentsFromRegistry(wchar_t* out) {
    if (GetEnvironmentVariableW(L"DS2DEV_DOCS", out, MAX_PATH)) return true;
    wchar_t raw[MAX_PATH] = {};
    DWORD size = sizeof(raw);
    return RegGetValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\User Shell Folders", L"Personal",
                        RRF_RT_REG_SZ | RRF_RT_REG_EXPAND_SZ | RRF_NOEXPAND, nullptr, raw, &size) == ERROR_SUCCESS &&
           ExpandEnvironmentStringsW(raw, out, MAX_PATH);
}

}  // namespace

void SkipSignUpForm(bool brokenWorld) {
    // Wide all the way: a documents path with characters outside the ANSI code page is handed to the game as an
    // ASCII junction (FixDocuments), and the ini is written where the game will look for it.
    wchar_t wdocs[MAX_PATH] = {};
    if (!DocumentsFromRegistry(wdocs)) {
        ds2::log().Write("SKIP sign-up form: documents folder not found");
        return;
    }
    FixDocuments(wdocs);
    char docs[MAX_PATH] = {};
    if (!WideCharToMultiByte(CP_ACP, 0, wdocs, -1, docs, MAX_PATH, nullptr, nullptr)) {
        ds2::log().Write("SKIP sign-up form: documents folder not found");
        return;
    }
    const char* folder = brokenWorld ? "Dungeon Siege 2 Broken World" : "Dungeon Siege 2";
    char dir[MAX_PATH], file[MAX_PATH];
    sprintf_s(dir, "%s\\My Games", docs);
    CreateDirectoryA(dir, nullptr);
    sprintf_s(dir, "%s\\My Games\\%s", docs, folder);
    CreateDirectoryA(dir, nullptr);
    sprintf_s(file, "%s\\%s.ini", dir, brokenWorld ? "DungeonSiege2BrokenWorld" : "DungeonSiege2");
    std::string text;
    if (FILE* f = nullptr; fopen_s(&f, file, "rb") == 0 && f) {
        char buf[4096];
        for (size_t got; (got = fread(buf, 1, sizeof(buf), f)) > 0;) text.append(buf, got);
        fclose(f);
    }
    std::string add;
    if (!HasKey(text, "regrequest_sp")) add += "regrequest_sp = true\r\n";
    if (!HasKey(text, "optout")) add += "optout = true\r\n";
    if (add.empty()) return;
    if (!text.empty() && text.back() != '\n') text += "\r\n";
    text += add;
    FILE* f = nullptr;
    if (fopen_s(&f, file, "wb") != 0 || !f) {
        ds2::log().Write("SKIP sign-up form: cannot write %s", file);
        return;
    }
    fwrite(text.data(), 1, text.size(), f);
    fclose(f);
    ds2::log().Detail("sign-up form: marked as answered in %s", file);
}

namespace {

// --- Saves: documents folder the game cannot use ----------------------------------------------------------------
// The game builds its "user_path" (settings, saves, logs, screenshots) from the My Documents folder: Config.cpp
// (Steam 0x625a4c) asks SHGetFolderPathA/W (through SHFOLDER.DLL, resolved with GetProcAddress, and SHELL32's
// SHGetFolderPathW import), appends "\My Games\Dungeon Siege 2" and creates it. Everything after that is narrow
// (ANSI) text, so a documents path with characters outside the Windows ANSI code page (a Cyrillic or Chinese user
// name on an English Windows) becomes '?' and cannot be created. The game then silently falls back to
// user_path = %exe_path% (its own install folder), so heroes and saves go there instead, and when that folder is
// not writable either (Program Files, Controlled Folder Access) it stops with "Unable to access or create a
// critical path that is required to operate". Seen in private test copies of the unmodified game: a Cyrillic/CJK
// documents folder stayed empty and the hero was saved in the game folder; a write-protected documents folder
// (ACL deny, the same ERROR_ACCESS_DENIED Controlled Folder Access returns) made the game use its install folder,
// and when that was protected too the critical path box appeared (docs/roadmap/bug-fixes.md, R5).
//
// Fix 1 (AsciiDocumentsPath): when the real documents path is not representable in the ANSI code page, hand the
// game an ASCII-only directory junction to it (%ProgramData%\DS2Revival\docs_<hash>, else %PUBLIC%, else the 8.3
// short name), so it reads and writes the real folder. Fix 2 (SaveFolderCheck): a few seconds after start, try to
// create <documents>\My Games\<game> and a temporary file; when that is refused say so, with the likely causes
// and the fix, instead of the game's silent fallback.
using ShGetFolderPathW_t = HRESULT(WINAPI*)(HWND, int, HANDLE, DWORD, LPWSTR);
using ShGetFolderPathA_t = HRESULT(WINAPI*)(HWND, int, HANDLE, DWORD, LPSTR);
using GetProcAddress_t = FARPROC(WINAPI*)(HMODULE, LPCSTR);
ShGetFolderPathW_t g_shellW;      // SHELL32 import as it was before us (ds2dev's redirect in a test copy)
ShGetFolderPathW_t g_shfolderW;   // what GetProcAddress(SHFOLDER, "SHGetFolderPathW") returned before us
ShGetFolderPathA_t g_shfolderA;
GetProcAddress_t g_getProcAddress;
bool g_asciiDocs = true;
wchar_t g_aliasFor[MAX_PATH], g_alias[MAX_PATH];   // cache: the real documents path and what the game gets for it

constexpr int kCsidlPersonal = 5;

// UTF-8 text for the log (the log's own %ls conversion stops at the first character the ANSI code page lacks).
std::string U8(const wchar_t* s) {
    char buf[MAX_PATH * 4];
    return WideCharToMultiByte(CP_UTF8, 0, s, -1, buf, sizeof(buf), nullptr, nullptr) > 0 ? buf : "?";
}

// True when `s` converts to the code page the game uses (the system's, or the text code page set by text.cpp) without a
// replacement or best-fit character. UTF-8 counts as safe only when the game really runs UTF-8.
bool AnsiSafe(const wchar_t* s) {
    UINT cp = GameTextCodepage();
    if (cp == CP_UTF8) return true;
    char buf[MAX_PATH * 3];
    BOOL used = FALSE;
    int n = WideCharToMultiByte(cp, WC_NO_BEST_FIT_CHARS, s, -1, buf, sizeof(buf), nullptr, &used);
    return n > 0 && !used;
}

DWORD Fnv(const wchar_t* s) {
    DWORD h = 2166136261u;
    for (; *s; ++s) h = (h ^ static_cast<DWORD>(towlower(*s))) * 16777619u;
    return h;
}

// Makes `dir` (an empty directory) a junction to `target`.
bool MakeJunction(const wchar_t* dir, const wchar_t* target) {
    std::wstring sub = L"\\??\\";
    sub += target;
    while (sub.size() > 4 && sub.back() == L'\\') sub.pop_back();
    std::wstring print = sub.substr(4);
    size_t subBytes = sub.size() * 2, printBytes = print.size() * 2;
    std::string buf(8 + 8 + subBytes + 2 + printBytes + 2, '\0');
    auto put16 = [&](size_t at, unsigned v) { buf[at] = static_cast<char>(v & 0xFF); buf[at + 1] = static_cast<char>(v >> 8); };
    DWORD tag = 0xA0000003;   // IO_REPARSE_TAG_MOUNT_POINT
    std::memcpy(&buf[0], &tag, 4);
    put16(4, static_cast<unsigned>(buf.size() - 8));   // ReparseDataLength
    put16(8, 0);                                       // SubstituteNameOffset
    put16(10, static_cast<unsigned>(subBytes));
    put16(12, static_cast<unsigned>(subBytes + 2));    // PrintNameOffset
    put16(14, static_cast<unsigned>(printBytes));
    std::memcpy(&buf[16], sub.c_str(), subBytes);
    std::memcpy(&buf[16 + subBytes + 2], print.c_str(), printBytes);
    HANDLE h = CreateFileW(dir, GENERIC_WRITE, 0, nullptr, OPEN_EXISTING,
                           FILE_FLAG_OPEN_REPARSE_POINT | FILE_FLAG_BACKUP_SEMANTICS, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    DWORD got = 0;
    BOOL ok = DeviceIoControl(h, 0x000900A4 /* FSCTL_SET_REPARSE_POINT */, &buf[0], static_cast<DWORD>(buf.size()),
                              nullptr, 0, &got, nullptr);
    CloseHandle(h);
    return ok != FALSE;
}

// An ASCII-only path that leads to the same folder as `real`; false when none could be made.
bool MakeAlias(const wchar_t* real, wchar_t* out) {
    wchar_t base[MAX_PATH];
    const wchar_t* vars[] = {L"ProgramData", L"PUBLIC"};
    for (const wchar_t* var : vars) {
        if (!GetEnvironmentVariableW(var, base, MAX_PATH) || !AnsiSafe(base)) continue;
        wchar_t dir[MAX_PATH];
        swprintf_s(dir, L"%ls\\DS2Revival", base);
        CreateDirectoryW(dir, nullptr);
        swprintf_s(out, MAX_PATH, L"%ls\\docs_%08lx", dir, Fnv(real));
        DWORD attr = GetFileAttributesW(out);
        if (attr != INVALID_FILE_ATTRIBUTES && (attr & FILE_ATTRIBUTE_REPARSE_POINT)) return true;   // made by an earlier start
        if (attr == INVALID_FILE_ATTRIBUTES && CreateDirectoryW(out, nullptr)) {
            if (MakeJunction(out, real)) return true;
            RemoveDirectoryW(out);
        }
    }
    wchar_t shortPath[MAX_PATH];
    if (GetShortPathNameW(real, shortPath, MAX_PATH) && AnsiSafe(shortPath)) {
        lstrcpynW(out, shortPath, MAX_PATH);
        return true;
    }
    return false;
}

// After a successful My Documents lookup: swap a path the game cannot use for one it can.
void FixDocuments(wchar_t* path) {
    if (!g_asciiDocs || !path[0] || AnsiSafe(path)) return;
    if (!g_aliasFor[0] || _wcsicmp(g_aliasFor, path) != 0) {
        wchar_t alias[MAX_PATH] = {};
        bool ok = MakeAlias(path, alias);
        ds2::log().Write(ok ? "saves: documents folder %s is not representable in the ANSI code page %u; the game gets %s instead"
                            : "saves: documents folder %s is not representable in the ANSI code page %u and no ASCII alias could be made",
                         U8(path).c_str(), GameTextCodepage(), U8(alias).c_str());
        lstrcpynW(g_aliasFor, path, MAX_PATH);
        lstrcpynW(g_alias, ok ? alias : path, MAX_PATH);
    }
    lstrcpynW(path, g_alias, MAX_PATH);
}

HRESULT WINAPI HookShellW(HWND w, int csidl, HANDLE token, DWORD flags, LPWSTR out) {
    HRESULT hr = g_shellW(w, csidl, token, flags, out);
    if (SUCCEEDED(hr) && out && (csidl & 0xFF) == kCsidlPersonal) FixDocuments(out);
    return hr;
}

HRESULT WINAPI HookShfolderW(HWND w, int csidl, HANDLE token, DWORD flags, LPWSTR out) {
    HRESULT hr = g_shfolderW(w, csidl, token, flags, out);
    if (SUCCEEDED(hr) && out && (csidl & 0xFF) == kCsidlPersonal) FixDocuments(out);
    return hr;
}

// The ANSI variant loses the characters before we could look: ask the wide one and convert what the game can use.
HRESULT WINAPI HookShfolderA(HWND w, int csidl, HANDLE token, DWORD flags, LPSTR out) {
    ShGetFolderPathW_t wide = g_shellW ? g_shellW : g_shfolderW;
    if ((csidl & 0xFF) == kCsidlPersonal && out && wide) {
        wchar_t path[MAX_PATH] = {};
        HRESULT hr = wide(w, csidl, token, flags, path);
        if (SUCCEEDED(hr)) {
            FixDocuments(path);
            WideCharToMultiByte(CP_ACP, 0, path, -1, out, MAX_PATH, nullptr, nullptr);
            return hr;
        }
    }
    return g_shfolderA(w, csidl, token, flags, out);
}

FARPROC WINAPI HookGetProcAddress(HMODULE module, LPCSTR name) {
    FARPROC p = g_getProcAddress(module, name);
    if (!p || IS_INTRESOURCE(name)) return p;
    if (lstrcmpA(name, "SHGetFolderPathW") == 0) {
        g_shfolderW = reinterpret_cast<ShGetFolderPathW_t>(p);
        return reinterpret_cast<FARPROC>(HookShfolderW);
    }
    if (lstrcmpA(name, "SHGetFolderPathA") == 0) {
        g_shfolderA = reinterpret_cast<ShGetFolderPathA_t>(p);
        return reinterpret_cast<FARPROC>(HookShfolderA);
    }
    return p;
}

// Can the game create its folders under My Documents? The test runs at start-up (file calls only, no shell: we are
// under the loader lock) and a refusal (Controlled Folder Access, another security program, folder permissions) is
// explained in words. When only the user_path folder itself cannot be made the game falls back to its install folder
// without a word; when the folder exists but its Save/Logs sub-folders cannot be made it stops with "Unable to access
// or create a critical path" within a fraction of a second, so the message is also shown right before the game's own
// error box (hook of DialogBoxIndirectParamA), on the game's own thread; else a few seconds after start.
struct SaveBlock {
    bool blocked = false;
    DWORD err = 0;
    wchar_t dir[MAX_PATH] = {};
    wchar_t docs[MAX_PATH] = {};
    bool bw = false;
    LONG shown = 0;
} g_block;

DWORD ProbeSaveFolder(const wchar_t* docs, bool brokenWorld, wchar_t* failed, const wchar_t** step);   // below

void ShowBlockedMessage() {
    if (!g_block.blocked || InterlockedExchange(&g_block.shown, 1)) return;
    {   // look once more: a refusal at start-up (a security program still scanning, a cloud folder still syncing) is often gone seconds later
        wchar_t failed[MAX_PATH];
        const wchar_t* step;
        if (g_block.docs[0] && ProbeSaveFolder(g_block.docs, g_block.bw, failed, &step) == 0) {
            ds2::log().Write("saves: the folder %s is writable now (it was refused at start-up with error %lu); no message shown", U8(g_block.dir).c_str(), g_block.err);
            return;
        }
    }
    wchar_t text[1800];
    swprintf_s(text,
               L"Dungeon Siege II cannot write to its save folder:\n\n%ls\n\nWindows answered %ls (error %lu). The usual cause is "
               L"Controlled folder access (Windows Security > Virus & threat protection > Ransomware protection), another security "
               L"program, or the folder's permissions.\n\nUntil that is fixed the game keeps its settings and saves in its own install "
               L"folder, or stops with \"Unable to access or create a critical path\". Saves made earlier in your Documents folder will "
               L"not be listed.\n\nFix: in Windows Security > Ransomware protection > Allow an app through Controlled folder access, add "
               L"DungeonSiege2.exe (Add an allowed app > Browse all apps), or allow the folder in your security program. Then start the "
               L"game again.",
               g_block.dir, g_block.err == ERROR_ACCESS_DENIED ? L"\"access denied\"" : L"an error", g_block.err);
    if (GetEnvironmentVariableA("DS2DEV_DOCS", nullptr, 0))   // test instance: never put a box on the desktop
        ds2::log().Write("saves: message box not shown in a test instance: %s", U8(text).c_str());
    else
        MessageBoxW(nullptr, text, L"Dungeon Siege II - saves blocked", MB_OK | MB_ICONWARNING | MB_TOPMOST);
}

using DialogBoxIndirectParamA_t = INT_PTR(WINAPI*)(HINSTANCE, LPCDLGTEMPLATEA, HWND, DLGPROC, LPARAM);
DialogBoxIndirectParamA_t g_dialogBox;

INT_PTR WINAPI HookDialogBox(HINSTANCE inst, LPCDLGTEMPLATEA tmpl, HWND parent, DLGPROC proc, LPARAM param) {
    ShowBlockedMessage();   // the game's error box follows (it is raised on the game's main thread, outside the loader lock)
    return g_dialogBox(inst, tmpl, parent, proc, param);
}

DWORD WINAPI ShowBlockedLater(LPVOID) {
    Sleep(4000);
    ShowBlockedMessage();
    return 0;
}

// The test: make My Games and the game's folder under My Documents and write a small file there. Returns 0 or the Windows error of the
// first step that failed; *step says which step ("create ..." / "write ...") and `failed` is the path of that step.
DWORD ProbeSaveFolder(const wchar_t* docs, bool brokenWorld, wchar_t* failed, const wchar_t** step) {
    auto make = [](const wchar_t* path) -> DWORD {
        return CreateDirectoryW(path, nullptr) || GetLastError() == ERROR_ALREADY_EXISTS ? 0 : GetLastError();
    };
    swprintf_s(failed, MAX_PATH, L"%ls\\My Games", docs);
    *step = L"create the folder";
    DWORD err = make(failed);   // keep the first refusal: the next level would only say "path not found"
    if (err) return err;
    swprintf_s(failed, MAX_PATH, L"%ls\\My Games\\%ls", docs, brokenWorld ? L"Dungeon Siege 2 Broken World" : L"Dungeon Siege 2");
    if ((err = make(failed)) != 0) return err;
    wchar_t probe[MAX_PATH];
    swprintf_s(probe, L"%ls\\ds2_write_test_%lu.tmp", failed, GetCurrentProcessId());
    *step = L"write a test file in the folder";
    HANDLE h = CreateFileW(probe, GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL | FILE_FLAG_DELETE_ON_CLOSE, nullptr);
    if (h == INVALID_HANDLE_VALUE) return GetLastError();
    DWORD wrote = 0;
    err = WriteFile(h, "x", 1, &wrote, nullptr) ? 0 : GetLastError();
    CloseHandle(h);
    return err;
}

void CheckSaveFolder(bool brokenWorld) {
    wchar_t docs[MAX_PATH] = {};
    if (!DocumentsFromRegistry(docs)) return;
    FixDocuments(docs);
    wchar_t dir[MAX_PATH];
    const wchar_t* step = L"";
    const DWORD err = ProbeSaveFolder(docs, brokenWorld, dir, &step);
    if (!err) {
        ds2::log().Detail("saves: %s is writable", U8(dir).c_str());
        return;
    }
    // (earlier versions printed the game's folder here even when the step that failed was the My Games level above it)
    ds2::log().Write("saves: cannot write to %s (error %lu, failed step: %ls)", U8(dir).c_str(), err, step);
    lstrcpynW(g_block.docs, docs, MAX_PATH);
    g_block.bw = brokenWorld;
    g_block.err = err;
    lstrcpynW(g_block.dir, dir, MAX_PATH);
    g_block.blocked = true;
    g_dialogBox = static_cast<DialogBoxIndirectParamA_t>(ds2::HookImport(
        "USER32.dll", "DialogBoxIndirectParamA", reinterpret_cast<void*>(HookDialogBox), "DialogBoxIndirectParamA (explain a blocked save folder first)"));
    CloseHandle(CreateThread(nullptr, 0, ShowBlockedLater, nullptr, 0, nullptr));
}

}  // namespace

void InstallSaveFolderFixes(bool asciiDocs, bool check, bool brokenWorld) {
    g_asciiDocs = asciiDocs;
    if (asciiDocs) {
        g_shellW = static_cast<ShGetFolderPathW_t>(ds2::HookImport("SHELL32.dll", "SHGetFolderPathW", reinterpret_cast<void*>(HookShellW),
                                                                  "SHGetFolderPathW (ASCII documents path)"));
        g_getProcAddress = static_cast<GetProcAddress_t>(ds2::HookImport("KERNEL32.dll", "GetProcAddress", reinterpret_cast<void*>(HookGetProcAddress),
                                                                         "GetProcAddress (SHFOLDER documents path)"));
    }
    if (check) CheckSaveFolder(brokenWorld);
}
