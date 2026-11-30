#pragma once
#include "adsi_binary.hpp"
#include "crt_bounded_length.hpp"
#include "x64arm/windows_abi.hpp"
#include <algorithm>
#include <new>

namespace x64arm::adsi {
// 兩個 DLL 共用程序 heap。重配可只複製原區塊的一部分，故不能直接使用一般 realloc。
template<class Allocate, class Release, class Size>
std::uint64_t memory_call(GuestMemory& memory, const WindowsCall& call, std::string_view name,
                          bool x86, Allocate allocate, Release release, Size allocation_size) {
    if (name == "ADsEncodeBinaryData" || name == "ADsDecodeBinaryData")
        return binary_call(memory, call, name == "ADsEncodeBinaryData", x86, allocate, release);
    const auto first = call(0);
    std::uint64_t replacement = 0;
    try {
        if (name == "FreeADsMem" || name == "FreeADsStr")
            return (!first || allocation_size(first)) && release(first);
        if (name == "AllocADsMem")
            return allocate(static_cast<std::uint32_t>(first));
        if (name == "ReallocADsMem") {
            const auto requested = static_cast<std::uint32_t>(call(2));
            const auto count = std::min(static_cast<std::uint32_t>(call(1)), requested);
            if (first) {
                const auto size = allocation_size(first);
                if (!size || count > size) return 0;
            }
            replacement = allocate(requested);
            if (!replacement) return 0;
            if (first && count) memory.move(GuestAddress{replacement}, GuestAddress{first}, count);
            if (first) release(first);
            return replacement;
        }

        const bool replacing = name == "ReallocADsStr";
        const auto source = replacing ? call(1) : first;
        if (!first || !source) return 0;
        const auto width = static_cast<std::uint8_t>(x86 ? 32 : 64);
        std::uint64_t old = 0;
        if (replacing) {
            memory.check(GuestAddress{first}, width / 8, Access::Write);
            old = memory.load(GuestAddress{first}, width);
            if (old && !allocation_size(old)) return 0;
        }
        // 來源可指向正要取代的字串內部，須在釋放舊值之前完成複製。
        const auto limit = std::min<std::uint64_t>(memory.limit() / 2, (UINT64_MAX - source) / 2 + 1);
        const auto length = crt_bounded_length(memory, source, limit, 2);
        if (length == limit) return 0;
        const auto bytes = (length + 1) * 2;
        replacement = allocate(bytes);
        if (!replacement) return 0;
        memory.move(GuestAddress{replacement}, GuestAddress{source}, bytes);
        if (!replacing) return replacement;
        memory.store(GuestAddress{first}, width, replacement);
        if (old) release(old);
        return 1;
    } catch (const MemoryFault&) {
    } catch (const std::bad_alloc&) {
    }
    if (replacement) release(replacement);
    return 0;
}
}
