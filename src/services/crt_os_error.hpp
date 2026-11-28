#pragma once
#include "x64arm/memory.hpp"
#include "guest_crt_state.h"
#include "crt_os_error_map.h"
#include <cstdint>
namespace x64arm::crt_os_error {
// 主執行緒 runtime 與其他執行緒 TEB 都預留八位元組：errno、DOS error。
inline std::uint64_t cell(std::uint64_t errno_cell){return errno_cell+GUEST_CRT_DOSERRNO_DELTA;}
inline unsigned mapped(unsigned error){return crt_map_os_error(error,CrtUniversalOsError);}
inline void store(GuestMemory& memory,std::uint64_t errno_cell,unsigned error,
                  CrtOsErrorVersion version=CrtUniversalOsError){
    memory.store(GuestAddress{cell(errno_cell)},32,error);
    memory.store(GuestAddress{errno_cell},32,crt_map_os_error(error,version));
}
}
