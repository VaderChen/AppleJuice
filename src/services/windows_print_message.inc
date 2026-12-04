std::optional<std::uint32_t> WindowsServices::invoke_window_print_message(
    GuestState& state,GuestMemory& memory,const WindowsServiceDescriptor& service) {
    const WindowsCall call(state,memory,service);
    const auto handle=gui_expand_short_window(gui_,call(0)),dc=call(2);
    const auto message=static_cast<std::uint32_t>(call(1));
    const auto flags=static_cast<std::uint32_t>(call(3));
    const auto found=gui_.windows.find(handle);
    if(message==0x318){
        if(found!=gui_.windows.end() && found->second.builtin && dc){
            try{(void)copy_window_client_to_dc(memory,handle,dc);}
            catch(const std::bad_alloc&){last_error_=8;}
            catch(const std::runtime_error&){last_error_=50;}
        }
        call.return_to(state,0);
        return std::nullopt;
    }
    return nested_continuation(state,memory,"WM_PRINT",
        [this,service,handle,dc,flags](GuestState& guest,GuestMemory& data)
            ->service_callback::Task<std::optional<std::uint32_t>> {
        const WindowsCall print(guest,data,service);
        const auto done=[&]{print.return_to(guest,0);return std::optional<std::uint32_t>{};};
        auto root=gui_.windows.find(handle);
        if(root==gui_.windows.end() || !dc || root->second.display_affinity==0x11U)
            co_return done();
        const auto user=[&](std::string_view api){return resolve("user32.dll",api).value;};
        const auto gdi=[&](std::string_view api){return resolve("gdi32.dll",api).value;};
        if((flags&1U) && !(co_await service_callback::call(user("IsWindowVisible"),{handle})))
            co_return done();
        root=gui_.windows.find(handle);
        if(root==gui_.windows.end())co_return done();
        const auto frame=gui_frame_insets(root->second);
        const auto outer=gui_outer_size(root->second);
        const auto width=root->second.width,height=root->second.height;
        const auto style=root->second.style,ex_style=root->second.ex_style;
        const auto start=gui_client_origin(gui_,handle);
        const auto outer_x=start[0]-frame.left,outer_y=start[1]-frame.top;
        const bool capturable=root->second.display_affinity==0;
        const auto save=gdi("SaveDC"),restore=gdi("RestoreDC"),move=gdi("OffsetViewportOrgEx");
        const auto clip=gdi("IntersectClipRect");
        const auto send=user(service.symbol.ends_with('W')?"SendMessageW":"SendMessageA");
        const auto initial=co_await service_callback::call(save,{dc});
        if(!initial)co_return done();
        GuestScratch scratch(*this,data,guest);
        const auto rectangle=scratch.allocate(16);
        const auto fill=[&](std::array<std::uint32_t,4> rect,std::uint64_t brush)
            ->service_callback::Task<bool> {
            if(!rectangle || rect[0]>=rect[2] || rect[1]>=rect[3])co_return false;
            for(unsigned i=0;i<rect.size();++i)data.store(GuestAddress{rectangle+i*4},32,rect[i]);
            co_return brush && (co_await service_callback::call(user("FillRect"),{dc,rectangle,brush}));
        };
        if(!capturable){
            const auto black=co_await service_callback::call(gdi("GetStockObject"),{4});
            (void)co_await fill({0,0,outer[0],outer[1]},black);
        }
        else if(flags&2U){
            // 外框與標題沿用系統色及 DrawCaption，只填非客戶區。
            const auto face=co_await service_callback::call(user("GetSysColorBrush"),{15});
            (void)co_await fill({0,0,outer[0],frame.top},face);
            (void)co_await fill({0,frame.top,frame.left,frame.top+height},face);
            (void)co_await fill({frame.left+width,frame.top,outer[0],frame.top+height},face);
            (void)co_await fill({0,frame.top+height,outer[0],outer[1]},face);
            if(rectangle && (style&0x00c00000U)==0x00c00000U && frame.top &&
               outer[0]>frame.left+frame.right && gui_.windows.contains(handle)){
                const auto dpi=static_cast<std::uint32_t>(co_await service_callback::call(user("GetDpiForWindow"),{handle}));
                const auto caption=gui_scale_metric(ex_style&0x80U?18U:24U,dpi?dpi:96);
                const auto caption_height=std::min(caption,frame.top);
                const auto y=std::min(frame.left,frame.top-caption_height);
                const std::array bounds{frame.left,y,outer[0]-frame.right,y+caption_height};
                for(unsigned i=0;i<bounds.size();++i)data.store(GuestAddress{rectangle+i*4},32,bounds[i]);
                const unsigned caption_flags=(gui_.active==handle?1U:0U)|4U|8U|32U|(ex_style&0x80U?2U:0U);
                (void)co_await service_callback::call(user("DrawCaption"),{handle,dc,rectangle,caption_flags});
            }
        }
        if(capturable && (flags&(4U|8U|16U)) && gui_.windows.contains(handle)){
            const auto client=co_await service_callback::call(save,{dc});
            if(client){
                (void)co_await service_callback::call(move,{dc,frame.left,frame.top,0});
                (void)co_await service_callback::call(clip,{dc,0,0,width,height});
                if(flags&8U)(void)co_await service_callback::call(send,{handle,0x14,dc,0});
                if((flags&4U) && gui_.windows.contains(handle))
                    (void)co_await service_callback::call(send,{handle,0x318,dc,flags});
                if(flags&16U){
                    // 由下層畫到上層，使重疊子視窗的順序與一般合成一致。
                    const auto order=gui_.z_order;
                    for(auto it=order.rbegin();it!=order.rend();++it){
                        const auto child=gui_.windows.find(*it);
                        if(child==gui_.windows.end() || child->second.parent!=handle ||
                           !child->second.visible || child->second.destroying)continue;
                        const auto at=std::array{child->second.x,child->second.y};
                        const auto size=gui_outer_size(child->second);
                        const auto saved=co_await service_callback::call(save,{dc});
                        if(!saved)continue;
                        (void)co_await service_callback::call(move,{dc,static_cast<std::uint32_t>(at[0]),
                                                                  static_cast<std::uint32_t>(at[1]),0});
                        (void)co_await service_callback::call(clip,{dc,0,0,size[0],size[1]});
                        (void)co_await service_callback::call(send,{*it,0x317,dc,flags&~32U});
                        (void)co_await service_callback::call(restore,{dc,saved});
                    }
                }
                (void)co_await service_callback::call(restore,{dc,client});
            }
        }
        if(capturable && (flags&32U)){
            const auto order=gui_.z_order;
            for(auto it=order.rbegin();it!=order.rend();++it){
                const auto owned=gui_.windows.find(*it);
                if(owned==gui_.windows.end() || *it==handle || owned->second.owner!=handle ||
                   !owned->second.visible || owned->second.destroying)continue;
                const auto origin=gui_client_origin(gui_,owned->second.parent);
                const auto x=origin[0]+owned->second.x-outer_x,y=origin[1]+owned->second.y-outer_y;
                if(x<INT32_MIN || x>INT32_MAX || y<INT32_MIN || y>INT32_MAX)continue;
                const auto size=gui_outer_size(owned->second);
                const auto saved=co_await service_callback::call(save,{dc});
                if(!saved)continue;
                (void)co_await service_callback::call(move,{dc,static_cast<std::uint32_t>(x),
                                                          static_cast<std::uint32_t>(y),0});
                (void)co_await service_callback::call(clip,{dc,0,0,size[0],size[1]});
                (void)co_await service_callback::call(send,{*it,0x317,dc,flags&~32U});
                (void)co_await service_callback::call(restore,{dc,saved});
            }
        }
        (void)co_await service_callback::call(restore,{dc,initial});
        co_return done();
    });
}
