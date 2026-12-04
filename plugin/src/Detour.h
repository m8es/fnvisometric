#pragma once
// Minimal inline detour for 32-bit x86 functions.
// We only relocate instructions we can decode with certainty (common MSVC
// prologues). If the target starts with anything else we refuse to hook and
// log the bytes, so a wrong address can never corrupt the game's code.

#include <cstdint>
#include <cstddef>

namespace fnviso
{
    struct Detour
    {
        std::uintptr_t target     = 0;
        void*          trampoline = nullptr;   // call this to run the original
        std::size_t    stolen     = 0;
        bool           installed  = false;
    };

    // Returns the length of the prologue instruction at p, or 0 if unknown.
    std::size_t PrologueInstrLength(const std::uint8_t* p);

    // Hooks target so it jumps to replacement. On success fills d.trampoline.
    bool InstallDetour(Detour& d, std::uintptr_t target, void* replacement, const char* name);

    // Hex dump of the first n bytes at address, for the log.
    void LogBytes(const char* label, std::uintptr_t address, std::size_t n);
}
