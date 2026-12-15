#pragma once
// 客體範圍到宿主原生記憶體片段的對應（worker 服務共用）。呼叫及使用期間須持服務層的共用映射鎖（撤除映射要取獨占鎖）。
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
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
}
