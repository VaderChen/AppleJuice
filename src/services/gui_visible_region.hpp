#pragma once
#include "x64arm/windows_geometry.hpp"
#include "gui_paint_region.hpp"

namespace x64arm {
// GetDCEx 要求裁去兄弟或子視窗時，先在螢幕座標計算，再轉回該 DC 的客戶區。
inline GuiRegion gui_visible_client_region(const GuiState& gui,std::uint64_t target,
                                          const std::vector<GuiMonitor>& monitors,bool siblings,bool children) {
    const auto offset=[](GuiRegion region,std::int64_t x,std::int64_t y){
        for(auto& rect:region)for(unsigned i=0;i<4;++i)
            rect[i]=static_cast<std::int32_t>(std::clamp<std::int64_t>(rect[i]+(i%2?y:x),INT32_MIN,INT32_MAX));
        return region;
    };
    const auto shape=[&](std::uint64_t handle,bool client){
        const auto& window=gui.windows.at(handle);
        const auto origin=gui_client_origin(gui,handle);
        const auto border=gui_frame_insets(window);
        const auto size=gui_outer_size(window);
        GuiRegion area{{0,0,static_cast<std::int32_t>(size[0]),static_cast<std::int32_t>(size[1])}};
        if(window.window_region)area=gui_region_combine(area,*window.window_region,1);
        area=offset(std::move(area),origin[0]-border.left,origin[1]-border.top);
        if(client)area=gui_region_combine(area,offset(gui_client_region(window),origin[0],origin[1]),1);
        return area;
    };
    GuiRegion visible;
    for(const auto& monitor:monitors)visible.push_back(monitor.rect);
    auto handle=target;
    for(unsigned depth=0;handle && handle!=gui.desktop && depth<64;++depth){
        const auto it=gui.windows.find(handle);
        if(it==gui.windows.end() || !it->second.visible || it->second.show_command==2)return {};
        const auto parent=it->second.parent;
        visible=gui_region_combine(visible,shape(handle,true),1);
        if(children && handle==target){
            for(const auto peer:gui.z_order){
                const auto w=gui.windows.find(peer);
                if(w!=gui.windows.end() && w->second.parent==target && w->second.visible && w->second.show_command!=2)
                    visible=gui_region_combine(visible,shape(peer,false),4);
            }
        }
        if(siblings || depth){
            for(const auto peer:gui.z_order){
                if(peer==handle)break;
                const auto w=gui.windows.find(peer);
                if(w!=gui.windows.end() && w->second.parent==parent && w->second.visible && w->second.show_command!=2)
                    visible=gui_region_combine(visible,shape(peer,false),4);
            }
        }
        if(visible.empty())break;
        handle=parent;
    }
    const auto origin=gui_client_origin(gui,target);
    return offset(std::move(visible),-origin[0],-origin[1]);
}
}
