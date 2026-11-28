#pragma once
// KUSER_SHARED_DATA 中的客體功能位元組、處理器數與群組數。
#define X64ARM_PROCESSOR_FEATURES_ADDRESS 0x7ffe0274
#define X64ARM_PROCESSOR_COUNT_ADDRESS 0x7ffe03c0
#define X64ARM_PROCESSOR_GROUP_COUNT_ADDRESS 0x7ffe03c4
#define X64ARM_PROCESSOR_CACHE_ALIGNMENT 64
#ifndef __ASSEMBLER__
#include "x64arm/cpu_features.hpp"
namespace x64arm {
// 虛擬處理器各層快取均用同一個 line size，核心及 NDIS 對齊查詢沿用這一值。
static_assert([]{
    for(const auto cache:virtual_processor_caches(1))
        if(cache.line_size!=X64ARM_PROCESSOR_CACHE_ALIGNMENT)return false;
    return true;
}());
}
#endif
