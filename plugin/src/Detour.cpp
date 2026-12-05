#include "Detour.h"

#include <Windows.h>
#include <cstring>
#include <cstdio>

#include "common/IDebugLog.h"

namespace fnviso
{
    std::size_t PrologueInstrLength(const std::uint8_t* p)
    {
        switch (p[0])
        {
        case 0x50: case 0x51: case 0x52: case 0x53:       // push reg
        case 0x55: case 0x56: case 0x57:
            return 1;
        case 0x6A:                                         // push imm8
            return 2;
        case 0x68:                                         // push imm32
        case 0xA1:                                         // mov eax, [moffs32]
        case 0xB8: case 0xB9: case 0xBA:                   // mov reg, imm32
            return 5;
        case 0x8B:                                         // mov r32, r/m32
        {
            // Full 32-bit ModRM decode (no relative operands exist in these forms).
            const std::uint8_t mod = p[1] >> 6, rm = p[1] & 0x07;
            if (mod == 3) return 2;                                   // reg, reg
            const bool sib = rm == 4;
            std::size_t len = 2 + (sib ? 1 : 0);
            if (mod == 1) len += 1;                                   // disp8
            else if (mod == 2) len += 4;                              // disp32
            else if (rm == 5) len += 4;                               // [disp32]
            else if (sib && (p[2] & 0x07) == 5) len += 4;             // [index*s + disp32]
            return len;                                               // e.g. 8B 54 24 08 = mov edx,[esp+8]
        }
        case 0x83:                                         // sub/and esp, imm8
            if (p[1] == 0xEC || p[1] == 0xE4) return 3;
            return 0;
        case 0x81:                                         // sub esp, imm32
            if (p[1] == 0xEC) return 6;
            return 0;
        case 0x64:                                         // mov eax, fs:[imm32]
            if (p[1] == 0xA1) return 6;
            return 0;
        default:
            return 0;
        }
    }

    void LogBytes(const char* label, std::uintptr_t address, std::size_t n)
    {
        char buf[3 * 32 + 1] = {};
        const auto* p = reinterpret_cast<const std::uint8_t*>(address);
        for (std::size_t i = 0; i < n && i < 32; ++i)
            std::snprintf(buf + i * 3, 4, "%02X ", p[i]);
        _MESSAGE("%s @ %08X: %s", label, static_cast<unsigned>(address), buf);
    }

    bool InstallDetour(Detour& d, std::uintptr_t target, void* replacement, const char* name)
    {
        const auto* code = reinterpret_cast<const std::uint8_t*>(target);
        std::size_t len = 0;
        // Someone hooked it already (Steam overlay, ReShade, ENB...): the function starts
        // with their jmp. Chain: our trampoline jumps where theirs went, so both hooks run.
        if (code[0] == 0xE9)
        {
            const std::uintptr_t dest = target + 5 + *reinterpret_cast<const std::int32_t*>(code + 1);
            auto* tramp = static_cast<std::uint8_t*>(
                VirtualAlloc(nullptr, 5, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE));
            if (!tramp)
                return false;
            tramp[0] = 0xE9;
            *reinterpret_cast<std::int32_t*>(tramp + 1) =
                static_cast<std::int32_t>(dest - (reinterpret_cast<std::uintptr_t>(tramp) + 5));
            DWORD old = 0;
            if (!VirtualProtect(reinterpret_cast<void*>(target), 5, PAGE_EXECUTE_READWRITE, &old))
                return false;
            auto* patch = reinterpret_cast<std::uint8_t*>(target);
            *reinterpret_cast<std::int32_t*>(patch + 1) =
                static_cast<std::int32_t>(reinterpret_cast<std::uintptr_t>(replacement) - (target + 5));
            VirtualProtect(reinterpret_cast<void*>(target), 5, old, &old);
            FlushInstructionCache(GetCurrentProcess(), reinterpret_cast<void*>(target), 5);
            d.target = target;
            d.trampoline = tramp;
            d.stolen = 5;
            d.installed = true;
            _MESSAGE("Detour %s installed, chained behind an existing jmp to %08X.", name, static_cast<unsigned>(dest));
            return true;
        }
        while (len < 5)
        {
            std::size_t n = PrologueInstrLength(code + len);
            if (n == 0)
            {
                _ERROR("Detour %s: unknown instruction at +%u, not hooking.", name, static_cast<unsigned>(len));
                LogBytes(name, target, 16);
                return false;
            }
            len += n;
        }

        auto* tramp = static_cast<std::uint8_t*>(
            VirtualAlloc(nullptr, len + 5, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE));
        if (!tramp)
            return false;

        std::memcpy(tramp, code, len);
        tramp[len] = 0xE9;
        *reinterpret_cast<std::int32_t*>(tramp + len + 1) =
            static_cast<std::int32_t>((target + len) - (reinterpret_cast<std::uintptr_t>(tramp) + len + 5));

        DWORD old = 0;
        if (!VirtualProtect(reinterpret_cast<void*>(target), len, PAGE_EXECUTE_READWRITE, &old))
            return false;
        auto* patch = reinterpret_cast<std::uint8_t*>(target);
        patch[0] = 0xE9;
        *reinterpret_cast<std::int32_t*>(patch + 1) =
            static_cast<std::int32_t>(reinterpret_cast<std::uintptr_t>(replacement) - (target + 5));
        for (std::size_t i = 5; i < len; ++i)
            patch[i] = 0x90;
        VirtualProtect(reinterpret_cast<void*>(target), len, old, &old);
        FlushInstructionCache(GetCurrentProcess(), reinterpret_cast<void*>(target), len);

        d.target = target;
        d.trampoline = tramp;
        d.stolen = len;
        d.installed = true;
        _MESSAGE("Detour %s installed (%u bytes relocated).", name, static_cast<unsigned>(len));
        return true;
    }
}
