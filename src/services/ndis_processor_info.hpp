#pragma once
#include "visible_processors.hpp"
#include "x64arm/cpu_features.hpp"
#include "x64arm/memory.hpp"
#include <cstdint>

namespace x64arm::ndis_processor {
// 此虛擬機的每個 vCPU 槽位為一個核心（核心內的 SMT 執行緒見 visible_processors.hpp），共用同一個封裝及 NUMA 節點。
// count 是客體可見的邏輯處理器數，slots 是 vCPU 槽位數（0＝與 count 相同）。
inline std::uint32_t topology(GuestMemory& memory, bool x86, unsigned count,
                              std::uint64_t output, std::uint64_t size_pointer, bool extended, unsigned slots=0) {
    if(!count)count=1;
    if(!slots || slots>count)slots=count;
    const VisibleProcessors layout{slots,count};
    const unsigned cores=slots,threads=layout.max_threads();
    constexpr std::uint32_t too_short=0xc0010016U;
    const std::uint8_t width=x86?32:64;
    const unsigned rss_pointer=x86?36:40;
    const unsigned header=extended?40:rss_pointer+width/8;
    const unsigned stride=extended?20:16;
    const unsigned required=header+stride*(extended?count:width);
    std::uint64_t rss=0;
    if(extended){
        const auto capacity=memory.load(GuestAddress{size_pointer},width);
        memory.store(GuestAddress{size_pointer},width,required);
        if(!output || capacity<required)return too_short;
    }else{
        if(memory.load(GuestAddress{output+2},16)<required)return too_short;
        rss=memory.load(GuestAddress{output+rss_pointer},width);
        if(rss)memory.check(GuestAddress{rss},count,Access::Write);
    }
    memory.check(GuestAddress{output},required,Access::Write);
    const auto put=[&](unsigned offset,std::uint8_t bits,std::uint64_t value){
        memory.store(GuestAddress{output+offset},bits,value);
    };
    const auto cpu=virtual_cpuid(0,0,count);
    const bool intel=cpu[1]==0x756e6547 && cpu[3]==0x49656e69 && cpu[2]==0x6c65746e;
    const bool amd=cpu[1]==0x68747541 && cpu[3]==0x69746e65 && cpu[2]==0x444d4163;
    put(0,8,0x80);put(1,8,1);put(2,16,extended?header:required);
    put(4,32,0);put(8,32,intel?1:amd?2:0);put(12,32,1);
    put(16,32,cores);put(20,32,cores);put(24,32,threads);
    put(28,32,extended?header:0);put(32,32,count);
    if(extended)put(36,32,stride);
    for(unsigned i=0;i<count;++i){
        const auto offset=header+stride*i;
        put(offset,32,extended?i<<16:i);
        const auto core=layout.slot(i);put(offset+4,32,0);put(offset+8,32,core);put(offset+12,32,i-layout.number(core));
        // 目前無已註冊的 NDIS miniport。一般呼叫者沒有 NIC 距離資訊。
        if(extended)put(offset+16,32,0xffff0000U);
        if(rss)memory.store(GuestAddress{rss+i},8,i);
    }
    return 0;
}
}
