namespace {
// 以與一般 GDI 相同的填色圖元畫插入箭頭。白邊讓黑色箭身在深色背景仍可見。
template<class Draw> void drag_insertion_arrow(std::int32_t x,std::int32_t y,Draw&& draw){
    for(int row=-4;row<=4;++row){
        const int edge=std::abs(row);
        GuiDraw span;
        span.kind=GuiDraw::Kind::Fill;
        span.drag_insert_overlay=true;
        span.x=x+(edge<=1?0:6);
        span.right=x+14-edge;
        span.y=y+row+4;span.bottom=span.y+1;
        span.color=0xffffff;draw(span);
        if(edge<4){
            ++span.x;--span.right;
            if(edge==1)span.x=x+7;
            span.color=0;draw(span);
        }
    }
}
}
void WindowsServices::paint_drag_insertions(std::uint64_t parent,bool restore){
    const auto window=gui_.windows.find(parent);
    if(window==gui_.windows.end())return;
    const auto raster=rasters_.find(0x10000000ULL+parent);
    auto& draws=window->second.drawing;
    // 同一父視窗內的箭頭可能重疊。反序還原舊圖層，再依原順序重新擷取底圖。
    if(restore){
        std::erase_if(draws,[](const GuiDraw& d){return d.drag_insert_overlay;});
        for(auto i=gui_.drag_insertions.rbegin();i!=gui_.drag_insertions.rend();++i){
            const auto& mark=i->second;
            if(mark.parent!=parent || !mark.background || raster==rasters_.end() || raster->second!=mark.target)continue;
            const GuiRect area{0,0,mark.bounds[2]-mark.bounds[0],mark.bounds[3]-mark.bounds[1]};
            mark.target->blit(*mark.background,mark.bounds,area,GuiDc{},UINT32_MAX);
        }
    }else{
        for(auto& [list,mark]:gui_.drag_insertions){
            (void)list;
            if(mark.parent!=parent)continue;
            if(mark.background){
                if(raster==rasters_.end() || !raster->second)continue;
                mark.target=raster->second;
                const GuiRect area{0,0,mark.bounds[2]-mark.bounds[0],mark.bounds[3]-mark.bounds[1]};
                mark.background->blit(*mark.target,area,mark.bounds,GuiDc{},UINT32_MAX);
            }
            drag_insertion_arrow(mark.x,mark.y,[&](const GuiDraw& d){
                if(mark.target)mark.target->draw(d);
                else draws.push_back(d);
            });
        }
        if(raster!=rasters_.end() && raster->second)raster->second->flush();
        present_gui(parent);
    }
}
void WindowsServices::remove_drag_insertion(std::uint64_t list){
    const auto node=gui_.drag_insertions.find(list);
    if(node==gui_.drag_insertions.end())return;
    const auto parent=node->second.parent;
    paint_drag_insertions(parent,true);
    gui_.drag_insertions.erase(node);
    paint_drag_insertions(parent,false);
}
void WindowsServices::draw_drag_insertion(GuestMemory& memory,std::uint64_t parent,std::uint64_t list,std::int32_t row){
    if(row<0){remove_drag_insertion(list);return;}
    const auto& box=gui_.windows.at(list);
    const auto window=gui_.windows.find(parent);
    if(window==gui_.windows.end() || static_cast<std::size_t>(row)>box.items.size()){last_error_=87;return;}
    const auto a=gui_client_origin(gui_,list),b=gui_client_origin(gui_,parent);
    const auto top=listbox_top(native_gui_.get(),list,box);
    auto offset=(static_cast<std::int64_t>(row)-top)*16;
    if(native_gui_)if(const auto r=native_gui_->list_row_rect(list,row))offset=(*r)[1];
    const std::int64_t x=static_cast<std::int64_t>(a[0])-b[0]-15;
    const std::int64_t y=static_cast<std::int64_t>(a[1])-b[1]+offset-4;
    if(offset<0 || offset>box.height || x+14<=0 || y+9<=0 || x>=window->second.width || y>=window->second.height){
        remove_drag_insertion(list);return;
    }
    GuiState::DragInsertion mark;
    mark.parent=parent;mark.x=static_cast<std::int32_t>(x);mark.y=static_cast<std::int32_t>(y);
    mark.bounds={std::max(0,mark.x),std::max(0,mark.y),
        static_cast<std::int32_t>(std::min<std::int64_t>(x+14,window->second.width)),
        static_cast<std::int32_t>(std::min<std::int64_t>(y+9,window->second.height))};
    mark.target=raster_for_target(memory,0x10000000ULL+parent,0,true);
    if(mark.target){
        mark.background=make_hardware_raster(static_cast<std::uint32_t>(mark.bounds[2]-mark.bounds[0]),
                                             static_cast<std::uint32_t>(mark.bounds[3]-mark.bounds[1]));
        if(!mark.background)return;
    }
    const auto old=gui_.drag_insertions.find(list);
    if(old!=gui_.drag_insertions.end() && old->second.parent!=parent)remove_drag_insertion(list);
    paint_drag_insertions(parent,true);
    gui_.drag_insertions.insert_or_assign(list,std::move(mark));
    paint_drag_insertions(parent,false);
}
