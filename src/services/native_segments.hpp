#pragma once
// 客體範圍到宿主原生記憶體片段的對應（worker 服務共用）。呼叫及使用期間須持服務層的共用映射鎖（撤除映射要取獨占鎖）。
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <span>
#include <string_view>
#include <utility>
#include <vector>
#include "x64arm/memory.hpp"

namespace x64arm {
// 原生視窗以客體頁為單位：逐頁取得範圍內的全部片段，任何一頁不符回 false，呼叫端尚未寫入即可交回協調者。
using NativeSegments=std::vector<std::pair<std::uint8_t*,std::size_t>>;
inline bool collect_native_segments(GuestMemory& memory,std::uint64_t address,std::uint64_t size,unsigned access,NativeSegments& out){
    out.clear();
    while(size){
        auto window=memory.native_window(GuestAddress{address},access);
        // 零複製的 GPU CPU 可見堆積（StableShared 外部 backing）沒有一般原生視窗：改取共用區段視窗。客體碼本來就直接讀寫這段
        // 宿主記憶體，撤除映射要取獨占映射鎖，worker 持共用鎖期間不會消失。死亡擱淺每秒約兩萬次 memcpy 寫入這類上傳堆積，
        // 原本每次都交回協調者。X64ARM_PARALLEL_SHARED_WINDOW=0 關閉。
        static const bool shared_window=[] {const auto* value=std::getenv("X64ARM_PARALLEL_SHARED_WINDOW");return !value || std::string_view(value)!="0";}();
        if((!window.data || !window.after) && shared_window)window=memory.native_shared_window(GuestAddress{address},access);
        if(!window.data || !window.after)return false;
        const auto part=std::min<std::uint64_t>(window.after,size);
        // 同一映射內相鄰的頁合成一段：後續一次 memmove／memset 完成，不必逐頁呼叫。
        if(!out.empty() && out.back().first+out.back().second==window.data)out.back().second+=static_cast<std::size_t>(part);
        else out.emplace_back(window.data,static_cast<std::size_t>(part));
        address+=part;size-=part;
    }
    return true;
}

// 借用期間須持有映射鎖或已停止其他 worker。長區塊先以 backing、權限和別名
// 證明整段連續，避免逐頁查表。短區塊仍沿用頁內視窗或原來的 CRT 服務。
inline std::span<std::uint8_t> crt_private_range(GuestMemory& memory,std::uint64_t address,std::size_t size,unsigned access){
    if(size<=2*GuestMemory::guest_page_size)return {};
    static const bool enabled=[] {const auto* v=std::getenv("X64ARM_CRT_PRIVATE_RANGE");return !v || std::string_view(v)!="0";}();
    return enabled?memory.native_private_span(GuestAddress{address},size,access):std::span<std::uint8_t>{};
}

// 完整服務路徑也可跨同一 backing 的相鄰權限區段。記憶體監看尚未觸頁、
// 需要私有化或外部映射可能互為別名時，仍由 GuestMemory 處理故障和快照。
inline void move_crt_range(GuestMemory& memory,std::uint64_t destination,std::uint64_t source,std::size_t size){
    if(const auto input=crt_private_range(memory,source,size,1);!input.empty()){
        if(const auto output=crt_private_range(memory,destination,size,2);!output.empty()){
            std::memmove(output.data(),input.data(),size);
            return;
        }
    }
    memory.move(GuestAddress{destination},GuestAddress{source},size);
}

// 來源和目的分開判定，上傳至共用 GPU 堆積時仍可直接借用私人來源。
// 單段資料只用呼叫端的一格，分散映射仍先驗證全部頁面才允許寫入。
inline std::span<const NativeSegments::value_type> crt_transfer_segments(
        GuestMemory& memory,std::uint64_t address,std::size_t size,unsigned access,
        NativeSegments::value_type& single,NativeSegments& scratch){
    if(const auto data=crt_private_range(memory,address,size,access);!data.empty()){
        single={data.data(),data.size()};
        return {&single,1};
    }
    if(size>(std::size_t{64}<<20) || !collect_native_segments(memory,address,size,access,scratch))return {};
    return scratch;
}
}
