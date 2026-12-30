#pragma once
#include "../common/plugin.h"

namespace options {

template <class T> T Export(const char* name) { return reinterpret_cast<T>(GetProcAddress(GetModuleHandleA(nullptr), name)); }

// The engine's string object: made and freed by the engine's own helpers, which are the calls inside an exported function.
struct EngineText {
    using Ctor_t = void*(__thiscall*)(void*, const char*);
    using Dtor_t = void(__fastcall*)(void*);
    static DWORD Target(DWORD site) { const BYTE* p = reinterpret_cast<const BYTE*>(site); return p[0] == 0xE8 ? site + 5 + *reinterpret_cast<const LONG*>(p + 1) : 0; }
    static DWORD Helper(int at) {
        const DWORD f = reinterpret_cast<DWORD>(Export<void*>("?FUBI_RENAME_GetString@Config@@QBE?AV?$gpbstring@D@@PBD0@Z"));
        return f ? Target(f + at) : 0;
    }
    alignas(8) BYTE b[16] = {};
    bool ok;
    explicit EngineText(const char* s) {
        static const Ctor_t make = reinterpret_cast<Ctor_t>(Helper(12));
        ok = make && Helper(38);
        if (ok) make(b, s);
    }
    ~EngineText() { if (ok) Free(b); }
    EngineText(const EngineText&) = delete;
    EngineText& operator=(const EngineText&) = delete;
    static void Free(void* text) {
        static const Dtor_t drop = reinterpret_cast<Dtor_t>(Helper(38));
        if (drop) drop(text);
    }
};

}  // namespace options
