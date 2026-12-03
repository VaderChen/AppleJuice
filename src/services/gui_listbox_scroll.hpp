#pragma once
#include "x64arm/windows_gui.hpp"
#include <algorithm>

namespace x64arm {
inline std::uint32_t listbox_page_size(const GuiWindow& window){
    return std::max(1U,window.height/listbox_base_height(window));
}
inline std::size_t listbox_row_at_y(const GuiWindow& window,std::size_t top,std::uint32_t y){
    if(!(window.style&0x20U))return top+y/listbox_base_height(window);
    while(top<window.items.size()){
        const auto height=listbox_item_height(window,top);
        if(y<height)break;
        y-=height;
        ++top;
    }
    return top;
}
inline std::uint32_t listbox_max_top(const GuiWindow& window){
    if((window.style&0x20U) && !window.items.empty()){
        auto top=window.items.size()-1;
        auto remaining=window.height;
        for(auto index=window.items.size();index>0;--index){
            const auto height=listbox_item_height(window,index-1);
            if(height>remaining)break;
            remaining-=height;
            top=index-1;
        }
        return static_cast<std::uint32_t>(top);
    }
    const auto visible=listbox_page_size(window);
    return window.items.size()>visible?static_cast<std::uint32_t>(window.items.size()-visible):0U;
}
inline std::uint32_t listbox_top(NativeGui* native,std::uint64_t handle,const GuiWindow& window){
    if(native)if(const auto rows=native->list_visible_rows(handle);rows && (*rows)[0]>=0)
        return static_cast<std::uint32_t>((*rows)[0]);
    return std::min(window.list_top_index,listbox_max_top(window));
}
inline void listbox_set_top(NativeGui* native,std::uint64_t handle,GuiWindow& window,std::uint32_t row){
    window.list_top_index=std::min(row,listbox_max_top(window));
    if(native)native->list_set_top_row(handle,static_cast<std::int32_t>(row));
}
}
