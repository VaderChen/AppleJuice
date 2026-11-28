#pragma once
#include "crt_random_state.h"
#include "crt_token_exports.hpp"
#include "x64arm/memory.hpp"

namespace x64arm::crt_random {
static_assert(CRT_ERROR_X86_OFFSET+4*CRT_ERROR_CAPACITY<=CRT_RANDOM_X86_OFFSET);
static_assert(CRT_ERROR_X64_OFFSET+3*CRT_ERROR_CAPACITY<=CRT_RANDOM_X64_OFFSET);
static_assert([]{
    for(const auto& p:crt_token::providers)
        if(CRT_RANDOM_X86_OFFSET+4*(p.slot+1)>X64ARM_MESSAGE_X86_BASE ||
           CRT_RANDOM_X64_OFFSET+4*(p.slot+1)>GUEST_CRT_ERRNO_OFFSET)return false;
    return true;
}());
inline unsigned slot(std::string_view module) {
    const auto* provider=crt_token::provider(module);
    return provider?provider->slot:0;
}
inline unsigned update(GuestMemory& memory,GuestAddress cell,bool reseed,unsigned seed) {
    if(!reseed)seed=crt_random_next(static_cast<unsigned>(memory.load(cell,32))^1U);
    memory.store(cell,32,seed^1U);
    return seed;
}
}
