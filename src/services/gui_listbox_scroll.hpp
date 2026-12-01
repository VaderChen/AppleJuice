#pragma once
#include "x64arm/windows_gui.hpp"
#include <algorithm>

namespace x64arm {
inline std::uint32_t listbox_max_top(const GuiWindow& window){
    const auto visible=std::max(1U,window.height/16U);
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
