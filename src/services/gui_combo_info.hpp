#pragma once
#include "x64arm/memory.hpp"
#include <algorithm>
#include <array>

namespace x64arm {
inline bool check_combo_info_output(GuestMemory& memory,std::uint64_t output,bool x86,std::uint32_t& error){
    const auto size=x86?52U:64U;
    try{
        if(!output || memory.load(GuestAddress{output},32)<size){error=87;return false;}
        memory.check(GuestAddress{output},size,Access::Write);
    }catch(const MemoryFault&){error=998;return false;}
    return true;
}

// COMBOBOXINFO 的兩個 RECT 與按鈕狀態共用固定寬度，末三欄依查詢者的 HWND 寬度寫入。
inline bool write_combo_info_output(GuestMemory& memory,std::uint64_t output,bool x86,std::uint32_t& error,
    std::uint32_t width,std::uint32_t client_height,std::uint32_t style,std::array<std::uint64_t,3> windows){
    if(!check_combo_info_output(memory,output,x86,error))return false;
    const bool simple=(style&3U)==1U;
    const auto height=std::min(client_height,24U),button=simple?0U:std::min(width,16U);
    const auto left=std::min(width,2U),top=std::min(height,2U);
    const auto right=std::max(left,width-button>2?width-button-2:0U),bottom=std::max(top,height>2?height-2:0U);
    const std::array<std::uint32_t,9> fields{left,top,right,bottom,simple?0U:width-button,0,
        simple?0U:width,simple?0U:height,simple?0x8000U:0U};
    const std::uint8_t bits=x86?32:64;
    try{
        for(unsigned i=0;i<fields.size();++i)memory.store(GuestAddress{output+4+i*4},32,fields[i]);
        for(unsigned i=0;i<windows.size();++i)memory.store(GuestAddress{output+40+i*(bits/8U)},bits,windows[i]);
    }catch(const MemoryFault&){error=998;return false;}
    return true;
}
}
