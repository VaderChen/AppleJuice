            graphics_handled=true;auto swap=typed(arg(0),Kind::SwapChain);if(!d3d11_on_stream_thread)present_thread_=threads_.current;
            require(u32(1)<=4 && !(u32(2)&~0x21bU));
            // 合成交換鏈尚未繫結視窗（或視窗已銷毀）：畫面留在後方緩衝，由合成層在提交時取用。
            const bool composition_only=swap->swap_fields->composition && !gui_.windows.contains(swap->window);
            const bool target_available=!composition_only && (swap->swap_fields->remote_window || gui_.windows.contains(swap->window));
            // 本程序的子視窗掛在其他程序的視窗下（例如繪圖程序替瀏覽器程序視窗建立的合成子視窗）：螢幕上可見的是父視窗，
            // 子視窗在本程序沒有可見的原生視圖，影格改發布到父視窗的共用影格，由父視窗擁有者呈現。
            std::uint64_t remote_parent=0;
            if(const auto local=gui_.windows.find(swap->window);local!=gui_.windows.end() && (local->second.style&0x40000000U) && local->second.parent &&
               !gui_.windows.contains(local->second.parent)){
                const auto shared=shared_gui_window(local->second.parent);
                if(shared && shared->process!=process_id())remote_parent=local->second.parent;
            }
            const auto& area=swap->swap_fields->presentation;
            const bool submit_frame=!(u32(2)&1);
            // 可等待交換鏈依真正的 Metal 完成狀態限制在途幀數。TEST 呈現不消耗額度。
            if(area->waitable && submit_frame && (composition_only || target_available)){
                area->retire();
                if(area->pending.size()>=area->latency){
                    if(u32(2)&8)result=0x887a000aU; // DXGI_ERROR_WAS_STILL_DRAWING
                    else {
                        (composition_only?object(swap->device).identity->native:swap->native)->graphics_flush(true);
                        area->retire();
                    }
                }
            }
            if(composition_only){if(submit_frame && !result){++swap->frames;swap->swap_fields->present_ticks=runtime_.clock_ticks;}}
            else if(!target_available)result=0x887a0001U; // 本程序已經銷毀交換鏈綁定的 HWND。
            // 顯示緩衝都在途時，呈現會在 nextDrawable 等到下一次垂直同步；Present 在全體靜止的服務邊界執行，等待期間
            // 所有客體執行緒一起停（DQ3 讀取畫面每幀約 12 ms，讀取執行緒近四成時間被凍結）。改讓呼叫端進入重試等待、
            // 交出 vCPU，緩衝釋出或約兩幀的保底期限到時重新執行整個 Present（見 resolve_thread_waits）。只用於常駐 AOT 多 vCPU：
            // 協調者每 0.25 ms 輪詢等待者；單 vCPU 與依指令預算切時間片的執行要到時間片結束才重新檢查，維持原本的阻塞呈現。
            // X64ARM_PRESENT_WAIT=0 關閉。
            static const bool present_wait=[] {const auto* value=std::getenv("X64ARM_PRESENT_WAIT");return !value || std::string_view(value)!="0";}();
            if(target_available && !result && !d3d11_on_stream_thread && present_wait && !(u32(2)&9) && resident_execution_depth_>0 && runtime_.processor_count>1 && threads_.items.size()>1 &&
               gui_.windows.contains(swap->window) && !swap->native->graphics_present_ready()){
                std::erase_if(present_waits_,[&](const auto& entry){const auto waiter=threads_.items.find(entry.first);
                    return waiter==threads_.items.end() || waiter->second.status!=ThreadStatus::Waiting || waiter->second.wait.kind!=ThreadWaitKind::PresentRetry;});
                auto& thread=threads_.items.at(threads_.current);thread.status=ThreadStatus::Waiting;thread.wait={};thread.wait.kind=ThreadWaitKind::PresentRetry;
                thread.wait.deadline=runtime_.clock_ticks+340000;present_waits_[threads_.current]=swap->native;record_diagnostic("d3d11_present_wait");
                schedule(state,memory);return std::nullopt;
            }
            if(target_available && !result && submit_frame){
                auto view=view_of(swap->bindings.at("Backbuffers")[0]);const auto shared_view=view;
                const auto width=view.resource->desc.width,height=view.resource->desc.height;
                using Rect=std::array<std::int64_t,4>;
                std::vector<Rect> dirty;std::optional<Rect> scroll;std::array<std::int64_t,2> offset{};
                if(symbol=="Present1" && arg(3)){
                    const auto data=read_bytes(memory,arg(3),x86_?16:32);const auto count=word(data,0);
                    const auto pointer=[&](unsigned index){return memory.load(GuestAddress{arg(3)+pointer_size*(index+1)},pointer_bits);};
                    const auto rect=[&](std::uint64_t address){
                        const auto bytes=read_bytes(memory,address,16);Rect r{};
                        for(unsigned i=0;i<4;++i)r[i]=static_cast<std::int32_t>(word(bytes,4*i));
                        require(r[0]>=0 && r[1]>=0 && r[0]<r[2] && r[1]<r[3] && r[2]<=width && r[3]<=height);return r;
                    };
                    // 先驗證全部客體輸入，再建立 GPU 命令；無效參數不改變前幀與計數。
                    require(count<=1048576 && (!count || pointer(0)));
                    if(count){memory.check(GuestAddress{pointer(0)},std::uint64_t{count}*16,Access::Read);dirty.reserve(count);
                        for(unsigned i=0;i<count;++i)dirty.push_back(rect(pointer(0)+std::uint64_t{i}*16));}
                    const auto scroll_pointer=pointer(1),offset_pointer=pointer(2);
                    require(bool(scroll_pointer)==bool(offset_pointer));
                    if(scroll_pointer){
                        require(word(swap->desc,x86_?52:60)==3);scroll=rect(scroll_pointer);
                        const auto bytes=read_bytes(memory,offset_pointer,8);
                        for(unsigned i=0;i<2;++i)offset[i]=static_cast<std::int32_t>(word(bytes,4*i));
                    }
                    require(view.resource->desc.samples==1 || (dirty.empty() && !scroll));
                }
                auto producer=object(swap->device).identity->native;
                static const bool gpu_handoff=[] {const auto* value=std::getenv("X64ARM_METAL_PRESENT_HANDOFF");return !value || std::string_view(value)=="1";}();
                // 命令串流：整段呈現依序交給命令執行緒（只碰 GPU 資源，不碰客體記憶體），串流執行緒不必等它把前面的繪製編碼完。交換鏈其他方法都走完整服務，那裡會先等呈現做完。
                const bool stream_present=d3d11_on_stream_thread && gpu_handoff && dirty.empty() && !scroll && view.resource->desc.samples==1 && !remote_parent && gui_.windows.contains(swap->window);
                if(stream_present){
                    d3d11_stream_post_present(producer,[swap,producer,view,shared_view,interval=u32(1)?1:0]{
                        producer->graphics_handoff(*swap->native,shared_view);
                        swap->native->swap_interval(interval);
                        if(!swap->swap_fields->present_spare){auto desc=view.resource->desc;desc.samples=1;desc.levels=desc.layers=1;desc.bind=0x28;swap->swap_fields->present_spare=swap->native->graphics_resource(desc);}
                        const GraphicsView composed{swap->swap_fields->present_spare,view.format,0,1,0,1};
                        swap->native->graphics_copy(composed,view,{},{});
                        swap->native->graphics_present(composed);
                        std::swap(swap->swap_fields->present_frame,swap->swap_fields->present_spare);
                        swap->native->graphics_handoff(*producer,shared_view);
                    });
                    record_diagnostic("d3d11_present_local");
                }else{
                if(gpu_handoff)producer->graphics_handoff(*swap->native,shared_view);else producer->graphics_flush(true);
                swap->native->swap_interval(u32(1)?1:0);
                if(view.resource->desc.samples>1){auto resolved=view_of(swap->bindings.at("PresentResolve")[0]);swap->native->graphics_resolve(resolved,view,view.resource->desc.format);view=resolved;}
                // 每條交換鏈獨立保存完整畫面，使用兩個 GPU 紋理避免捲動來源與目的重疊。
                // 只有呈現成功才交換前／後幀，失敗或 DXGI_PRESENT_TEST 不提交新歷史。
                if(!swap->swap_fields->present_spare){auto desc=view.resource->desc;desc.samples=1;desc.levels=desc.layers=1;desc.bind=0x28;swap->swap_fields->present_spare=swap->native->graphics_resource(desc);}
                GraphicsView composed{swap->swap_fields->present_spare,view.format,0,1,0,1};
                if(dirty.empty() || !swap->swap_fields->present_frame)swap->native->graphics_copy(composed,view,{},{});
                else {
                    const GraphicsView previous{swap->swap_fields->present_frame,view.format,0,1,0,1};
                    swap->native->graphics_copy(composed,previous,{},{});
                    if(scroll){
                        // pScrollRect 描述目前影格的目的區域；來源座標為目的減去位移。
                        // 以 64 位元運算裁切超出來源邊界的區域，避免 LONG 位移溢位。
                        const auto left=std::max((*scroll)[0],offset[0]),top=std::max((*scroll)[1],offset[1]);
                        const auto right=std::min((*scroll)[2],std::int64_t{width}+offset[0]),bottom=std::min((*scroll)[3],std::int64_t{height}+offset[1]);
                        if(left<right && top<bottom)swap->native->graphics_copy(composed,previous,
                            {static_cast<std::uint32_t>(left),static_cast<std::uint32_t>(top),0},
                            {static_cast<std::uint32_t>(left-offset[0]),static_cast<std::uint32_t>(top-offset[1]),0,
                             static_cast<std::uint32_t>(right-offset[0]),static_cast<std::uint32_t>(bottom-offset[1]),1});
                    }
                    // 更新區域優先於捲動；未更新的像素維持前幀內容。
                    for(const auto& r:dirty)swap->native->graphics_copy(composed,view,
                        {static_cast<std::uint32_t>(r[0]),static_cast<std::uint32_t>(r[1]),0},
                        {static_cast<std::uint32_t>(r[0]),static_cast<std::uint32_t>(r[1]),0,static_cast<std::uint32_t>(r[2]),static_cast<std::uint32_t>(r[3]),1});
                }
                if(area->cropped){
                    const GraphicsView cropped{area->cropped,view.format,0,1,0,1};
                    swap->native->graphics_copy(cropped,composed,{},{0,0,0,area->width,area->height,1});
                    composed=cropped;
                }
                if(remote_parent){publish_remote_frame(remote_parent,*swap->native,composed);record_diagnostic("d3d11_present_remote_parent");}
                else if(gui_.windows.contains(swap->window)){swap->native->graphics_present(composed);record_diagnostic("d3d11_present_local");}
                else {publish_remote_frame(swap->window,*swap->native,composed);record_diagnostic("d3d11_present_remote");}
                std::swap(swap->swap_fields->present_frame,swap->swap_fields->present_spare);
                if(gpu_handoff)swap->native->graphics_handoff(*producer,shared_view);else swap->native->graphics_flush(true);
                }
                // Flip model 成功呈現後解除 back buffer 0 的管線綁定與 COM 強參照。
                // TEST、失敗及 DO_NOT_SEQUENCE 不改綁定；deferred context 的錄製狀態也不受影響。
                const auto effect=word(swap->desc,x86_?52:60);
                if((effect==3 || effect==4) && !(u32(2)&2U)) {
                    const std::array buffers{swap->bindings.at("Backbuffers")[0]};
                    for(const auto& [pointer,entry]:bridge.objects)
                        if(entry.kind==Kind::Context && entry.identity->root==pointer &&
                           !entry.identity->context_type && entry.identity->device==swap->device)
                            remove_conflicts(entry.identity,buffers,{});
                }
                ++swap->frames;++bridge.graphics_frames;swap->swap_fields->present_ticks=runtime_.clock_ticks;
                // 診斷：X64ARM_TRACE_GRAPHICS_STATS=1 每 600 幀輸出一次裝置的 Metal 後端統計（GPU 忙碌、CPU 等待、encoder 數），
                // 遊戲被強制結束時也有資料；統計字串由命令執行緒代理同步後讀取。
                static const bool trace_stats=[] {const auto* value=std::getenv("X64ARM_TRACE_GRAPHICS_STATS");return value && std::string_view(value)=="1";}();
                if(trace_stats && swap->frames%600==0){
                    std::string creations;for(const auto& [name,count]:bridge.resource_creations)creations+=name+":"+std::to_string(count)+",";
                    d3d11_stream_trace();
                    std::fprintf(stderr,"[d3d11_map] discard_calls=%llu discard_bytes=%llu no_overwrite_calls=%llu no_overwrite_bytes=%llu alias_renames=%llu alias_pairs=%llu alias_fallbacks=%llu alias_mib=%llu\n",static_cast<unsigned long long>(bridge.unmap_calls[4]),static_cast<unsigned long long>(bridge.unmap_bytes[4]),static_cast<unsigned long long>(bridge.unmap_calls[5]),static_cast<unsigned long long>(bridge.unmap_bytes[5]),static_cast<unsigned long long>(bridge.discard_aliases->renames.load()),static_cast<unsigned long long>(bridge.discard_aliases->created.load()),static_cast<unsigned long long>(bridge.discard_aliases->fallbacks.load()),static_cast<unsigned long long>(bridge.discard_aliases->bytes>>20));
                    std::fprintf(stderr,"[d3d11_metal] frames=%llu draws=%llu repeated_updates=%llu draw_cache_full=%llu draw_cache_incremental=%llu destroyed_objects=%llu setter_front_hits=%llu setter_front_fallbacks=%llu draw_front_hits=%llu draw_front_fallbacks=%llu d3d11_resource_creations=%s %s\n",static_cast<unsigned long long>(bridge.graphics_frames),
                        static_cast<unsigned long long>(bridge.graphics_draws),static_cast<unsigned long long>(bridge.repeated_updates),static_cast<unsigned long long>(bridge.draw_cache_full),static_cast<unsigned long long>(bridge.draw_cache_incremental),static_cast<unsigned long long>(bridge.destroyed_objects),static_cast<unsigned long long>(bridge.setter_front_hits),static_cast<unsigned long long>(bridge.setter_front_fallbacks),static_cast<unsigned long long>(bridge.draw_front_hits),static_cast<unsigned long long>(bridge.draw_front_fallbacks),creations.empty()?"none":creations.c_str(),producer->statistics().c_str());
                }
                graphics_close_after_present(swap->window,swap->frames,[&](std::uint64_t target){if(!gui_.windows.contains(target))return false;enqueue_gui_message({target,0,0,0x10});return true;});
            }
            if(area->waitable && submit_frame && !result){
                auto done=(composition_only?object(swap->device).identity->native:swap->native)->graphics_fence();
                area->pending.push_back(done);
                queue_gpu_signal(memory,done,swap->root,[this,area](GuestMemory&){
                    area->retire();
                    if(area->pending.size()>=area->latency)return;
                    if(const auto it=runtime_.wait_states.find(area->semaphore);it!=runtime_.wait_states.end())
                        it->second.release_semaphore(1,nullptr,true);
                },true,true);
            }
