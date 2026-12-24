#pragma once
#include "x64arm/memory.hpp"
#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <string_view>

namespace x64arm::detail {
inline bool native_crt_string_copy_enabled() noexcept {
    static const bool enabled=[] {
        const auto* value=std::getenv("X64ARM_CRT_NATIVE_STRING_COPY");
        return !value || std::string_view(value)!="0";
    }();
    return enabled;
}

// 只借用本次呼叫的記憶體。呼叫者持映射鎖，或正在完整服務中。
// 先找出實際來源長度，再驗證整段目的；任何失敗都在第一次寫入前交回原服務。
// 寬字元是客體的雙位元組單元，不使用宿主 wchar_t 或假設對齊。
inline bool copy_crt_string(GuestMemory& memory,std::uint64_t destination,std::uint64_t source,
                            bool wide,bool bounded,std::uint64_t count,std::uint64_t sp,unsigned return_bytes) {
    if(!native_crt_string_copy_enabled())return false;
    constexpr std::uint64_t maximum=1048576;
    if(bounded && (!count || count>maximum || (!wide && count>UINT64_MAX-source)))return false;
    const std::size_t width=wide?2:1;
    // read_ansi 允許上限個字元再加終止字元，寬字串的上限已包含終止字元。
    const std::size_t limit=(bounded?count:maximum+!wide)*width;
    const std::uint8_t* input=nullptr;
    std::size_t available=0,used=0;
    while(used<limit){
        if(used>UINT64_MAX-source)return false;
        const auto page=memory.native_window(GuestAddress{source+used},1);
        if(!page.data || page.after<width)return false;
        if(!used){input=page.data;available=page.after;}
        const auto size=std::min(page.after,limit-used);
        if(wide){
            std::size_t i=0;
            while(i+1<size && (page.data[i] || page.data[i+1]))i+=2;
            used+=i;
            if(i+1<size)break;
            if(i!=size)return false; // 字元跨頁時由一般 16 位元讀取保留故障語義。
        }else{
            if(const auto* end=static_cast<const std::uint8_t*>(std::memchr(page.data,0,size))){
                used+=static_cast<std::size_t>(end-page.data);
                break;
            }
            used+=size;
        }
    }
    if(!bounded && used==limit)return false;
    const auto size=bounded?limit:used+width;
    if(destination>UINT64_MAX-size || sp>UINT64_MAX-return_bytes ||
       (destination<sp+return_bytes && destination+size>sp))return false;
    if(used>available){
        const auto range=memory.native_private_span(GuestAddress{source},used,1);
        if(range.empty())return false;
        input=range.data();
    }
    const auto page=memory.native_window(GuestAddress{destination},2);
    auto* output=page.data;
    if(!output || page.after<size){
        const auto range=memory.native_private_span(GuestAddress{destination},size,2);
        if(range.empty())return false;
        output=range.data();
    }
    // 先搬移再補零，保留原服務先取來源快照的重疊行為。
    if(used)std::memmove(output,input,used);
    if(size>used)std::memset(output+used,0,size-used);
    return true;
}
}
