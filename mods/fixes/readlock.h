// Entering the game's lock as a reader (readlock.cpp; test/readlock_test.cpp runs it against writers).
#pragma once
#include <windows.h>

static DWORD g_readThroughSection;               // the game's way through the writers' critical section, for an announced reader

// ecx = the lock: +0 readers - 1, +4 announcements - 1. Changes no register but the flags, like the usual way through the game's function.
static __declspec(naked) void EnterRead() {
    __asm {
        push eax
        push ebx
        push edx
        push edi
        mov edi, ecx
    again:
        mov edx, edi
        and edx, 63
        cmp edx, 56
        ja join                                  // the counts lie in two cache lines: a locked access across them stops every core
        mov eax, [edi]
        or edx, -1
        lea ebx, [eax + 1]
        mov ecx, edx
        lock cmpxchg8b qword ptr [edi]           // still {eax, nobody announced}? then one reader more
        jz counted
    join:
        mov eax, [edi]
        cmp eax, -1
        je alone
        lea ebx, [eax + 1]
        lock cmpxchg dword ptr [edi], ebx        // still the same readers inside? then one more
        jnz again
    counted:
        mov ecx, edi
        pop edi
        pop edx
        pop ebx
        pop eax
        ret
    alone:                                       // nobody inside, a writer is announced
        mov ecx, edi
        pop edi
        pop edx
        pop ebx
        pop eax
        lock inc dword ptr [ecx + 4]
        jmp dword ptr [g_readThroughSection]
    }
}
