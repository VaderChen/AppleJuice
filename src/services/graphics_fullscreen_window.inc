    // D3D9／DXGI 共用視窗狀態、原生顯示模式與 Win32 尺寸通知。
    const auto notify_swap_window=[&](std::uint64_t hwnd,std::int32_t x,std::int32_t y,std::uint32_t width,std::uint32_t height){
        auto& window=gui_.windows.at(hwnd);const bool moved=window.x!=x || window.y!=y,sized=window.width!=width || window.height!=height;
        window.x=x;window.y=y;window.width=width;window.height=height;present_gui(hwnd);
        if(moved)enqueue_gui_message({hwnd,0,gui_move_lparam(window),3});
        if(sized)enqueue_gui_message({hwnd,0,static_cast<std::uint64_t>(width)|(static_cast<std::uint64_t>(height)<<16),5});
    };
    const auto restore_graphics_fullscreen=[&](auto& id){
        auto& shape=fullscreen_fields(id); // 視窗化時的狀態：各圖形介面自己存放的位置不同
        if(!shape.fullscreen)return true;
        if(native_gui_ && !native_gui_->display_fullscreen(id.window,false))return false;
        if(gui_.windows.contains(id.window)){
            auto& window=gui_.windows.at(id.window);window.style=shape.windowed_style;window.ex_style=shape.windowed_ex_style;window.frame_insets=shape.windowed_insets;
            notify_swap_window(id.window,shape.windowed_rect[0],shape.windowed_rect[1],static_cast<std::uint32_t>(shape.windowed_rect[2]),static_cast<std::uint32_t>(shape.windowed_rect[3]));
        }
        shape.fullscreen=false;return true;
    };
    const auto enter_graphics_fullscreen=[&](auto& id,const std::optional<GuiDisplayMode>& mode){
        auto& shape=fullscreen_fields(id);
        if(!shape.fullscreen){
            const auto directory=processes_ && runtime_.network.external_io?mapping_session():std::string{};
            if(vidpn_fse_block(directory,{},directory.empty() && local_vidpn_fse_block(dxcore_)))return false;
        }
        const auto found=gui_.windows.find(id.window);
        if(found==gui_.windows.end() || found->second.parent || found->second.show_command==2)return false;
        // 尚未顯示的頂層視窗：獨占全螢幕由圖形執行階段接管裝置視窗並把它顯示出來（Direct3D 9 的 CreateDevice／Reset 不要求
        // 程式先呼叫 ShowWindow；不少程式建立視窗後直接建立全螢幕裝置）。原本一律拒絕，CreateDevice 回 D3DERR_NOTAVAILABLE、
        // 程式隨即結束。DXGI 的 SetFullscreenState 相同。
        if(!found->second.visible){found->second.visible=true;found->second.style|=0x10000000U;if(native_gui_)show_native_window(id.window,true);}
        // 獨占全螢幕的裝置視窗同時成為前景／作用中視窗（程式常以 GetForegroundWindow 判斷是否該繼續執行）。目前沒有作用中視窗時
        // 補上狀態並投遞 WM_ACTIVATEAPP、WM_ACTIVATE、WM_SETFOCUS；已有作用中視窗（一般的 ShowWindow 流程）不重複處理。
        if(!gui_.active){
            gui_.active=id.window;gui_.focus=id.window;
            enqueue_gui_message({id.window,1,0,0x1c});enqueue_gui_message({id.window,1,0,6});enqueue_gui_message({id.window,0,0,7});
        }
        if(native_gui_ && !native_gui_->display_fullscreen(id.window,true,mode)){
            if(static const bool trace=std::getenv("X64ARM_TRACE_GRAPHICS_ERRORS")!=nullptr;trace)
                std::fprintf(stderr,"[graphics] 進入全螢幕失敗 hwnd=%llx mode=%ux%u\n",static_cast<unsigned long long>(id.window),mode?mode->width:0U,mode?mode->height:0U);
            return false;
        }
        auto& window=found->second;
        if(!shape.fullscreen){shape.windowed_rect={window.x,window.y,static_cast<std::int32_t>(window.width),static_cast<std::int32_t>(window.height)};shape.windowed_style=window.style;shape.windowed_ex_style=window.ex_style;shape.windowed_insets=window.frame_insets;}
        window.style=(window.style&~0x00cf0000U)|0x80000000U;window.frame_insets=std::array<std::uint32_t,4>{};
        // 全螢幕視窗蓋滿實際生效的顯示模式：切換實體模式後，螢幕框架要稍後才更新，直接用原生回報的目前模式尺寸
        //（客體自訂的 ChangeDisplaySettings 模式仍以螢幕範圍為準）。
        gui_area_cached_={};auto rect=gui_screen_area();
        if(!gui_.display_mode && native_gui_)if(const auto actual=native_gui_->current_display_mode();actual && actual->width && actual->height){
            rect[2]=rect[0]+static_cast<std::int32_t>(actual->width);rect[3]=rect[1]+static_cast<std::int32_t>(actual->height);}
        notify_swap_window(id.window,rect[0],rect[1],static_cast<std::uint32_t>(rect[2]-rect[0]),static_cast<std::uint32_t>(rect[3]-rect[1]));
        shape.fullscreen=true;return true;
    };
