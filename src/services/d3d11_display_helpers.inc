        // DXGI 裝置、父物件與資源共用原有 COM identity；強參照只朝父層，避免循環。
        const auto device_adapter=[&](const std::shared_ptr<Identity>& device){
            if(!device->adapter){
                auto factory=create(Kind::Factory);
                try {auto adapter=create(Kind::Adapter,factory->root);adapter->native=device->native;device->adapter=adapter->root;}
                catch(...){release(factory->root);throw;}
                release(factory->root);
            }
            return device->adapter;
        };
        const auto scanout_format=[](std::uint32_t format){return format==24 || format==28 || format==29 || format==87 || format==91;};
        const auto display_mode_bytes=[&](const GuiDisplayMode& mode,std::uint32_t format){
            std::vector<std::uint8_t> data(28);put_word(data,0,mode.width);put_word(data,4,mode.height);put_word(data,8,mode.refresh_numerator);put_word(data,12,mode.refresh_denominator);put_word(data,16,format);put_word(data,20,mode.scanline);put_word(data,24,mode.scaling);return data;
        };
        // 主顯示器的模式來自 Core Graphics；其他顯示器與 EnumDisplaySettings 相同，只公開目前的桌面模式。
        const auto output_modes=[&](std::uint32_t index)->std::vector<GuiDisplayMode>{
            if(!native_gui_)return {};
            if(!index)return native_gui_->display_modes();
            const auto& monitors=gui_monitors();if(index>=monitors.size())return {};
            const auto& monitor=monitors[index];GuiDisplayMode mode;
            mode.width=static_cast<std::uint32_t>(monitor.rect[2]-monitor.rect[0]);mode.height=static_cast<std::uint32_t>(monitor.rect[3]-monitor.rect[1]);
            mode.refresh_numerator=monitor.refresh?monitor.refresh:60U;return {mode};
        };
        const auto closest_display_mode=[&](const std::vector<std::uint8_t>& desired,std::uint32_t index=0)->std::optional<GuiDisplayMode>{
            require((!word(desired,0))==(!word(desired,4)) && (!word(desired,8) || word(desired,12)) && word(desired,20)<=3 && word(desired,24)<=2);
            if(!native_gui_)return {};
            // 非主顯示器只有目前的桌面模式。
            if(index){const auto modes=output_modes(index);if(modes.empty())return {};return modes.front();}
            auto modes=native_gui_->display_modes();const auto current=native_gui_->current_display_mode();if(!current || modes.empty())return {};
            const auto width=word(desired,0)?word(desired,0):current->width,height=word(desired,4)?word(desired,4):current->height;
            const double rate=word(desired,8)?static_cast<double>(word(desired,8))/word(desired,12):static_cast<double>(current->refresh_numerator)/current->refresh_denominator;
            const auto score=[&](const GuiDisplayMode& mode){return std::tuple{
                word(desired,20) && word(desired,20)!=mode.scanline,word(desired,24) && word(desired,24)!=mode.scaling,
                std::abs(static_cast<std::int64_t>(mode.width)-width)+std::abs(static_cast<std::int64_t>(mode.height)-height),
                std::abs(static_cast<double>(mode.refresh_numerator)/mode.refresh_denominator-rate),mode.native_id!=current->native_id};};
            return *std::min_element(modes.begin(),modes.end(),[&](const auto& a,const auto& b){return score(a)<score(b);});
        };
        // DXGI 輸出與 User32 共用 gui_monitors() 的序號：第 n 個輸出（slice＝n）是 HMONITOR n+1、\\.\DISPLAY(n+1)，主顯示器排第一。
        // 多螢幕宿主上輸出數、DisplayConfig 路徑數與 SM_CMONITORS 一致（RE Engine 比對三者，不一致時每幀重建交換鏈）。
        const auto create_output=[&](std::uint64_t adapter,std::uint32_t index=0){auto output=create(Kind::Output,adapter);output->slice=index;return output->root;};
        // DXGI_OUTPUT_DESC：裝置名稱、桌面座標、AttachedToDesktop、旋轉（IDENTITY）、HMONITOR。顯示器已移除的輸出回報未連接。
        const auto output_desc=[&](std::uint32_t index,std::vector<std::uint8_t>& desc){
            const auto& monitors=gui_monitors();const bool attached=index<monitors.size() && native_gui_ && native_gui_->current_display_mode();
            const auto name=utf16_bytes(u"\\\\.\\DISPLAY"+display_identity::monitor_digits(index+1,10,1));std::copy(name.begin(),name.end(),desc.begin());
            if(index<monitors.size())for(unsigned i=0;i<4;++i)put_word(desc,64+4*i,static_cast<std::uint32_t>(monitors[index].rect[i]));
            put_word(desc,80,attached?1:0);put_word(desc,84,1);put_word(desc,88,index<monitors.size()?index+1:0);
        };
        // 交換鏈視窗所在（交集最大，沒有交集時取最近）的顯示器序號。
        const auto window_output=[&](std::uint64_t window)->std::uint32_t{
            const auto found=gui_.windows.find(window);if(found==gui_.windows.end())return 0;
            const auto monitor=gui_monitor_from_rect(gui_window_screen_rect(found->second),2);
            return monitor && monitor<=gui_monitors().size()?static_cast<std::uint32_t>(monitor-1):0U;
        };
        // 交換鏈所在的介面卡：D3D11 交換鏈取其裝置的介面卡。D3D12 交換鏈的顯示身分（見 make_swap 的 display_only）沒有 D3D11 裝置，
        // 取建立它的工廠上的介面卡（與 EnumAdapters(0) 相同的物件種類），由交換鏈身分持有到銷毀。
        const auto swap_adapter=[&](const std::shared_ptr<Identity>& swap){
            if(swap->device)return device_adapter(object(swap->device).identity);
            if(!swap->adapter)swap->adapter=create(Kind::Adapter,swap->factory)->root;
            return swap->adapter;
        };
        const auto set_fullscreen=[&](const std::shared_ptr<Identity>& swap,bool enabled,std::uint64_t target)->std::uint32_t{
            if(!enabled){if(target)return invalid;if(!restore_fullscreen(swap))return 0x887a0022U;if(swap->swap_fields->fullscreen_output){release(swap->swap_fields->fullscreen_output);swap->swap_fields->fullscreen_output=0;}return 0;}
            if(target)(void)typed(target,Kind::Output);
            for(const auto& [pointer,item]:bridge.objects){(void)pointer;if(item.kind==Kind::SwapChain && item.identity!=swap && item.identity->swap_fields->fullscreen)return 0x887a0022U;}
            const auto found=gui_.windows.find(swap->window);
            if(!native_gui_ || found==gui_.windows.end() || found->second.parent || found->second.show_command==2)return 0x887a0022U; // 尚未顯示的頂層視窗由 enter_graphics_fullscreen 顯示。
            auto mode=native_gui_->current_display_mode();if(word(swap->desc,x86_?56:64)&2U)mode=closest_display_mode(swap->swap_fields->target_mode);if(!mode)return not_found;
            if(!target)target=create_output(swap_adapter(swap),window_output(swap->window));else hold(target);
            if(!enter_graphics_fullscreen(*swap,mode)){release(target);return 0x887a0022U;}
            // 交換鏈的目標模式回報實際生效的顯示模式（未切換實體模式時是桌面模式），應用程式依此決定緩衝大小。
            if(const auto actual=native_gui_->current_display_mode())mode=actual;
            const auto previous=swap->swap_fields->fullscreen_output;swap->swap_fields->fullscreen_output=target;if(previous)release(previous);
            swap->swap_fields->target_mode=display_mode_bytes(*mode,word(swap->desc,16));put_word(swap->desc,x86_?48:56,0);return 0;
        };
