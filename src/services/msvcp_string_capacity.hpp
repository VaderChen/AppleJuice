#pragma once
#include <algorithm>
#include <cstdint>

namespace x64arm::msvcp_string_capacity {
inline std::uint64_t rounded(std::uint64_t size,std::uint64_t mask,std::uint64_t limit){
    const auto capacity=size|mask;
    return capacity<=limit?capacity:size;
}
inline std::uint64_t grow(std::uint64_t size,std::uint64_t previous,std::uint64_t mask,std::uint64_t limit){
    const auto capacity=std::max(rounded(size,mask,limit),previous<=limit-previous/2?previous+previous/2:size);
    return capacity<=limit?capacity:size;
}
}
