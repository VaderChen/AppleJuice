#pragma once
#include "spoolss_pack_strings.h"
#include "x64arm/memory.hpp"

namespace x64arm {
inline std::uint64_t spool_pack_guest_strings(GuestMemory& memory, bool x86, std::uint64_t sources,
        std::uint64_t destination, std::uint64_t offsets, std::uint64_t end)
{
    SpoolStringMemory io{
        &memory, x86 ? 4U : 8U,
        [](void* context, uintptr_t at, unsigned bytes) -> uintptr_t {
            return static_cast<GuestMemory*>(context)->load(GuestAddress{at}, static_cast<std::uint8_t>(bytes*8));
        },
        [](void* context, uintptr_t at, unsigned bytes, uintptr_t value) {
            static_cast<GuestMemory*>(context)->store(GuestAddress{at}, static_cast<std::uint8_t>(bytes*8), value);
        },
        [](void* context, uintptr_t to, uintptr_t from, std::size_t bytes) {
            static_cast<GuestMemory*>(context)->move(GuestAddress{to}, GuestAddress{from}, bytes);
        }
    };
    return spool_pack_strings(io, sources, destination, offsets, end);
}
}
