#include "windows_d3dkmt_present_history.inc"

// 視窗化的 KMT 呈現沿用視窗的原生點陣表面。配置只提供記憶體時，以相同位址的 DIB 描述取得格式與掃描列方向。
if(name=="D3DKMTSetDisplayMode" || name=="D3DKMTPresent" || name=="NtGdiDdDDIPresent" || name.ends_with("SubmitPresentToHwQueue") ||
   name.ends_with("SubmitPresentBltToHwQueue"))
    return nested_continuation(state,memory,"D3DKMT 視窗呈現",[this,service](GuestState& s,GuestMemory& m)->service_callback::Task<std::optional<std::uint32_t>>{
        const WindowsCall call(s,m,service);
        const auto finish=[&](std::uint32_t status){call.return_to(s,status);return std::optional<std::uint32_t>{};};
        constexpr std::uint32_t invalid=0xc000000dU,unsupported=0xc00000bbU,removed=0xc00002b6U;
        constexpr std::uint32_t not_exclusive=0xc01e0000U,allocation_invalid=0xc01e0106U;
        constexpr std::uint32_t incompatible_private_format=0xc01e0355U;
        constexpr std::uint32_t blt=1,fill=2,flip=4,dst_valid=0x40,src_valid=0x80,restrict_output=0x100,src_key=0x200,count_valid=0x1000;
        constexpr std::uint32_t present_regions=0x00400000U;
        const auto request=call(0);
        if(!request)co_return finish(invalid);
        const bool set_mode=service.symbol=="D3DKMTSetDisplayMode";
        const bool fence_blt=service.symbol.ends_with("SubmitPresentBltToHwQueue");
        const bool hardware=fence_blt || service.symbol.ends_with("SubmitPresentToHwQueue");
        // 兩種 ABI 的 PRESENT 都按八位元組對齊。
        const auto p=request+(fence_blt?16U:hardware?8U:0U);
        std::unique_lock<GraphicsMutex> lock(graphics_mutex());
        try{
            const unsigned unit=x86_?4:8;
            const auto word=[&](unsigned offset){return static_cast<std::uint32_t>(m.load(GuestAddress{p+offset},32));};
            const auto pointer=[&](unsigned offset){return m.load(GuestAddress{p+offset},static_cast<std::uint8_t>(unit*8));};
            const auto read_rect=[&](std::uint64_t address){
                GuiRect r{};
                for(unsigned i=0;i<4;++i)r[i]=static_cast<std::int32_t>(m.load(GuestAddress{address+i*4},32));
                return r;
            };
            const auto owner=word(0),source_handle=word(set_mode?4:2*unit+4);
            const auto destination_handle=set_mode?0:word(2*unit+8);
            const auto hwnd=set_mode?0:pointer(unit);
            const unsigned dst_at=2*unit+16,flags_at=x86_?72:88;
            const auto flags=set_mode?flip:word(flags_at),op=flags&7;
            const bool scanout=op==flip;
            const GuestAddress output_field{p+(set_mode?16U:x86_?1452U:1488U)};
            // 兩種 ABI 的 SetDisplayMode 都是六個 DWORD。沙箱維持同一 VidPn 拓撲，採用原向的逐行掃描。
            if(set_mode){
                const auto scanline=word(8),orientation=word(12);
                if(scanline>3 || orientation<1 || orientation>4 || (word(20)&~1U))co_return finish(invalid);
                if(scanline>1 || orientation!=1)co_return finish(unsupported);
                m.check(output_field,4,Access::Write);
            }
            if(op!=blt && op!=fill && op!=flip)co_return finish(invalid);
            if((flags&restrict_output) && word(2*unit))co_return finish(invalid);
            if(scanout && !set_mode && (hwnd || destination_handle || word(flags_at-4) ||
                (flags&~(flip|restrict_output|present_regions))))co_return finish(unsupported);
            if(!scanout && (flags&~(blt|fill|dst_valid|src_valid|restrict_output|src_key|count_valid|present_regions)))co_return finish(unsupported);
            if((!hwnd && !scanout) || (op==fill && (flags&(src_valid|src_key|present_regions))))co_return finish(invalid);
            if(hardware && op!=blt)co_return finish(unsupported);
            const auto broadcast=set_mode?0:word(flags_at+4);
            // BroadcastSrcAllocation 與 BroadcastDstAllocation 用於連結顯示卡，本配接器只有一個實體節點。
            if(broadcast)co_return finish(hardware && !fence_blt && broadcast<=64?unsupported:invalid);
            if(destination_handle)co_return finish(op==blt && (flags&src_valid)?unsupported:invalid);
            if(op!=fill && !source_handle)co_return finish(invalid);

            // WDDM 2.0 的 history token 以八位元組對齊，含 union 共 1080 位元組。
            if(!set_mode && pointer(x86_?336:352))co_return finish(unsupported);
            auto token=set_mode?kmt_present_data::HistoryToken{}:read_present_history_token(m,p+(x86_?344U:360U));
            std::shared_ptr<kmt_present_data::HistoryTokens> history_tokens;
            if(!token.bytes.empty()){
                (void)kmt_present_data::ensure_history(dxcore_);
                history_tokens=std::make_shared<kmt_present_data::HistoryTokens>();
                history_tokens->push_back(std::move(token));
            }
            const auto private_size=set_mode?0:word(x86_?1444:1472);
            if(private_size>kmt_present_data::maximum_size || (private_size && op!=blt))co_return finish(invalid);
            if(!set_mode)m.check(output_field,1,Access::Write);
            const auto argb=op==fill || (flags&src_key)?word(2*unit+12):0;
            const auto color=((argb&255)<<16)|(argb&0xff00)|((argb>>16)&255);
            GuiRect destination{},source{};
            if(flags&dst_valid)destination=read_rect(p+dst_at);
            if(flags&src_valid)source=read_rect(p+dst_at+16);
            auto count=set_mode?0:word(dst_at+32);
            std::uint64_t array=0;
            if(flags&present_regions){
                // PRESENT_RGNS 有獨立的更新與移動清單。舊式 SubRects 仍適用於 blit。
                const auto regions=pointer(x86_?1424:1440);
                if(!regions || count)co_return finish(invalid);
                count=static_cast<std::uint32_t>(m.load(GuestAddress{regions},32));
                if(m.load(GuestAddress{regions+2*unit},32))co_return finish(unsupported);
                if(count)array=m.load(GuestAddress{regions+unit},static_cast<std::uint8_t>(unit*8));
            }else if(count){
                if(op!=blt)co_return finish(invalid);
                array=pointer(x86_?60:72);
            }
            if(count>16384)co_return finish(unsupported);
            std::vector<GuiRect> dirty;
            if(count){
                if(!array)co_return finish(invalid);
                m.check(GuestAddress{array},std::size_t(count)*16,Access::Read);
                dirty.reserve(count);
                for(unsigned i=0;i<count;++i)dirty.push_back(read_rect(array+i*16));
            }

            std::vector<std::shared_ptr<void>> queues;
            auto device=gui_.kmt_devices.end();
            std::uint32_t progress_handle=0;
            std::uint64_t progress_value=0;
            if(hardware){
                const auto list=fence_blt?request:m.load(GuestAddress{request},static_cast<std::uint8_t>(unit*8));
                if(!list)co_return finish(invalid);
                const auto queue_id=static_cast<std::uint32_t>(m.load(GuestAddress{list},32));
                if(fence_blt)progress_value=m.load(GuestAddress{request+8},64);
                for(auto it=gui_.kmt_devices.begin();it!=gui_.kmt_devices.end();++it){
                    for(const auto& [id,ctx]:it->second.contexts){
                        const auto q=ctx.queues.find(queue_id);
                        if(q==ctx.queues.end())continue;
                        if(owner && owner!=id && owner!=it->first)co_return finish(invalid);
                        device=it;
                        progress_handle=q->second.progress;
                        queues.push_back(q->second.native);
                        break;
                    }
                    if(device!=gui_.kmt_devices.end())break;
                }
                if(device==gui_.kmt_devices.end())co_return finish(invalid);
            }else{
                device=gui_.kmt_devices.find(owner);
                if(device==gui_.kmt_devices.end() && !set_mode)
                    device=std::find_if(gui_.kmt_devices.begin(),gui_.kmt_devices.end(),
                        [&](const auto& entry){return entry.second.contexts.contains(owner);});
                if(device==gui_.kmt_devices.end())co_return finish(invalid);
                for(const auto& [id,ctx]:device->second.contexts){
                    if(device->first!=owner && id!=owner)continue;
                    if(ctx.hardware){
                        if(device->first!=owner)co_return finish(unsupported);
                        for(const auto& [queue_id,queue]:ctx.queues)queues.push_back(queue.native);
                    }else queues.push_back(ctx.native);
                }
            }
            const auto device_id=device->first;
            kmt_wake_waiters();
            auto failed=device->second.gpu_failed;
            if(failed && failed->load(std::memory_order_acquire))co_return finish(removed);
            KmtQueuePacket packet;
            if(!hardware && !queues.empty()){
                if(!failed)failed=device->second.gpu_failed=std::make_shared<std::atomic<bool>>(false);
                packet=enqueue_kmt_barrier(queues);
                if(!packet.gate)co_return finish(unsupported);
                // 到達先前的提交界線後才讀取像素。後來的 GPU 命令等候本次 blit 完成。
                if(!packet.reached->load(std::memory_order_acquire)){
                    const auto event=nested_service(s,m,"kernel32.dll","CreateEventW",{0,1,0,0});
                    if(!event)co_return finish(0xc0000017U);
                    struct CloseEvent {
                        WindowsServices& self; GuestState& s; GuestMemory& m; std::uint64_t handle;
                        ~CloseEvent(){(void)self.nested_service(s,m,"kernel32.dll","CloseHandle",{handle});}
                    } cleanup{*this,s,m,event};
                    InheritedHandle transfer;
                    if(export_transfer_handle(event,transfer))co_return finish(0xc0000017U);
                    const auto signal=runtime_.wait_objects.at(event).shared_event;
                    if(!signal)co_return finish(0xc0000017U);
                    queue_gpu_signal(m,packet.reached,UINT64_C(0x8000000000000000)|gui_.next_kmt_object++,
                                     [signal](GuestMemory&){signal->set(true);});
                    lock.unlock();
                    const auto wait=co_await service_callback::call(resolve("kernel32.dll","WaitForSingleObject").value,{event,UINT32_MAX});
                    lock.lock();
                    if(wait)co_return finish(invalid);
                }
                if(packet.failed->load(std::memory_order_acquire))failed->store(true,std::memory_order_release);
                device=gui_.kmt_devices.find(device_id);
                if(failed->load(std::memory_order_acquire) || device==gui_.kmt_devices.end() ||
                   (device_id!=owner && !device->second.contexts.contains(owner)))co_return finish(removed);
            }
            constexpr std::uint64_t screen_dc=0x10000000U;
            std::shared_ptr<KmtPrimarySurface> primary;
            std::string vidpn_directory;
            if(scanout){
                if(processes_ && runtime_.network.external_io)vidpn_directory=mapping_session();
                std::uint32_t owner_type{};
                if(const auto status=vidpn_ownership(gui_,vidpn_directory,process_id(),process_id(),device_id,{},owner_type))co_return finish(status);
                if(gui_.kmt_vidpn_owner!=device_id || (owner_type!=2 && owner_type!=4))co_return finish(not_exclusive);
                primary=kmt_desktop_primary();
                if(!primary || !primary->pixels)co_return finish(unsupported);
                destination={0,0,static_cast<std::int32_t>(primary->mode.width),static_cast<std::int32_t>(primary->mode.height)};
            }else{
                const auto window=gui_.windows.find(hwnd);
                if(window==gui_.windows.end())co_return finish(invalid);
                // 重用 KMT 的遮蔽判定，含父視窗、最小化狀態與其他程序的獨占顯示來源。
                if(pointer(unit)!=hwnd)co_return finish(invalid);
                const auto occlusion=nested_service(s,m,"gdi32.dll","D3DKMTCheckOcclusion",{p+unit});
                if(occlusion)co_return finish(static_cast<std::uint32_t>(occlusion));
                if(gui_.kmt_vidpn_owner_type==2)co_return finish(unsupported);
                if(!(flags&dst_valid))destination={0,0,static_cast<std::int32_t>(window->second.width),static_cast<std::int32_t>(window->second.height)};
            }
            const auto width=std::int64_t(destination[2])-destination[0],height=std::int64_t(destination[3])-destination[1];
            if(width<=0 || height<=0 || width>INT32_MAX || height>INT32_MAX)co_return finish(invalid);

            std::shared_ptr<RasterSurface> input;
            std::shared_ptr<KmtQueuedDib> queued_input;
            std::uint64_t resource_object=0;
            bool direct_scanout=false;
            if(op!=fill){
                const auto allocation=gui_.kmt_allocations.find(source_handle);
                if(allocation==gui_.kmt_allocations.end() || allocation->second.device!=device_id)co_return finish(invalid);
                resource_object=allocation->second.resource;
                const auto& storage=allocation->second.backing;
                if(!storage || storage->decommitted || storage->repurposed)co_return finish(scanout?allocation_invalid:unsupported);
                if(scanout)if(const auto mapped=kmt_primary_from_mapping(storage->section)){
                    if(mapped->share!=primary->share)co_return finish(allocation_invalid);
                    direct_scanout=true;
                }
                if(!direct_scanout){
                    const auto bitmap_handle=kmt_allocation_bitmap(gui_,*storage);
                    if(!bitmap_handle)co_return finish(unsupported);
                    const auto& bitmap=gui_.bitmaps.at(bitmap_handle);
                    if(scanout && (bitmap.width!=width || bitmap.height!=height))co_return finish(invalid);
                    if(set_mode && !vidpn_directory.empty()){
                        std::uint32_t format{};
                        const auto status=vidpn_private_format(vidpn_directory,process_id(),device_id,{},format);
                        if(status)co_return finish(status);
                        const auto* tag=std::get_deleter<KmtDisplayBacking>(storage);
                        if(format!=(tag?tag->private_format:0)){
                            m.store(output_field,32,format);
                            co_return finish(incompatible_private_format);
                        }
                    }
                    if(!(flags&src_valid))source={0,0,static_cast<std::int32_t>(bitmap.width),static_cast<std::int32_t>(bitmap.height)};
                    if(gui_rect_empty(source) || source[0]<0 || source[1]<0 ||
                       source[2]>static_cast<std::int64_t>(bitmap.width) || source[3]>static_cast<std::int64_t>(bitmap.height))co_return finish(invalid);
                    for(const auto& rect:dirty)
                        if(gui_rect_empty(rect) || rect[0]<source[0] || rect[1]<source[1] || rect[2]>source[2] || rect[3]>source[3])co_return finish(invalid);
                    if(hardware){
                        const auto size=std::size_t(bitmap.stride)*bitmap.height;
                        queued_input=std::make_shared<KmtQueuedDib>(KmtQueuedDib{
                            m.pin_data_pages(GuestAddress{storage->address},size,Access::Read),bitmap.width,bitmap.height,
                            bitmap.stride,bitmap.signed_height<0,bitmap.bits_per_pixel,bitmap.dib_masks,bitmap.dib_palette});
                    }else{
                        input=raster_for_target(m,0,bitmap_handle,false);
                        if(!input)co_return finish(unsupported);
                    }
                }
            }
            kmt_present_data::Bytes private_data;
            if(private_size){
                const auto buffer=pointer(x86_?1448:1480);
                if(!buffer || !resource_object)co_return finish(invalid);
                m.check(GuestAddress{buffer},private_size,Access::Read);
                private_data.resize(private_size);
                m.read(GuestAddress{buffer},private_data);
                kmt_present_data::ensure(dxcore_,resource_object);
            }
            m.check(output_field,set_mode?4:1,Access::Write);
            // 同一主表面的 Metal 紋理與 ICD 映射共用 BGRA 緩衝區。DIB 後緩衝區走既有 Metal blit。
            if(direct_scanout){
                if(const auto raster=kmt_primary_binding(processes_).raster.lock())raster->flush(true);
                if(history_tokens)kmt_present_data::history(dxcore_)->publish(*history_tokens);
                m.store(output_field,set_mode?32:8,0);
                co_return finish(0);
            }
            auto output=!scanout || gui_.contexts.contains(screen_dc)?raster_for_target(m,hwnd+screen_dc,0,true):make_kmt_primary_raster(primary);
            if(!output)co_return finish(unsupported);
            const auto draw_present=[output,destination,source,dirty=std::move(dirty),flags,op,color,width,height]
                                    (const std::shared_ptr<RasterSurface>& surface){
              if(op==fill){
                GuiDraw draw;
                draw.kind=GuiDraw::Kind::Fill;draw.device_coordinates=true;draw.color=color;
                draw.x=destination[0];draw.y=destination[1];draw.right=destination[2];draw.bottom=destination[3];
                output->draw(draw);
              }else{
                RasterBlit options;
                if(flags&src_key)options.transparent=color;
                GuiDc dc;
                dc.stretch_mode=3; // COLORONCOLOR：KMT 複製不套用 GDI 預設的單色縮圖 ROP。
                if(dirty.empty())output->blit(*surface,destination,source,dc,UINT32_MAX,options);
                else{
                    dc.clipped=true;
                    for(const auto& rect:dirty){
                        // Metal 依目的像素中心取樣；只寫入取樣點落在來源子矩形的目的像素。
                        for(unsigned i=0;i<4;++i){
                            const auto axis=i%2;
                            const auto span=source[axis+2]-source[axis];
                            const auto delta=std::int64_t(rect[i]-source[axis])*(axis?height:width);
                            dc.clip[i]=static_cast<std::int32_t>(destination[axis]+(2*delta+span-1)/(2*span));
                        }
                        output->blit(*surface,destination,source,dc,UINT32_MAX,options);
                    }
                }
              }
              output->flush(true);
            };
            if(hardware){
                if(!failed)failed=device->second.gpu_failed=std::make_shared<std::atomic<bool>>(false);
                packet=enqueue_kmt_barrier(queues);
                if(!packet.gate)co_return finish(unsupported);
                const auto order=UINT64_C(0x8000000000000000)|gui_.next_kmt_object++;
                queue_gpu_signal(m,packet.reached,order,[this,packet,failed,progress_handle,progress_value,
                    fence_blt,draw_present,queued_input,resource_object,history_tokens,private_data=std::move(private_data)](GuestMemory&) mutable {
                    // 佇列銷毀時同步物件也會失效，釋放本筆 gate 即可讓已排入的 Metal 命令收尾。
                    const auto handle=gui_.kmt_sync_handles.find(progress_handle);
                    if(handle==gui_.kmt_sync_handles.end())return;
                    if(packet.failed->load(std::memory_order_acquire))failed->store(true,std::memory_order_release);
                    if(!failed->load(std::memory_order_acquire))try{
                        draw_present(queued_input->upload());
                        if(auto data=kmt_present_data::get(dxcore_,resource_object))data->swap(private_data);
                        if(fence_blt){
                            auto& fence=gui_.kmt_sync_objects.at(handle->second);
                            fence.set_value(std::max(fence.value,progress_value));
                        }
                        if(history_tokens)kmt_present_data::history(dxcore_)->publish(*history_tokens);
                    }catch(const std::exception&){failed->store(true,std::memory_order_release);}
                    kmt_wake_waiters();
                },false);
            }else{
                draw_present(input);
                if(auto data=kmt_present_data::get(dxcore_,resource_object))data->swap(private_data);
                if(history_tokens)kmt_present_data::history(dxcore_)->publish(*history_tokens);
            }
            m.store(output_field,set_mode?32:8,0);
            co_return finish(0);
        }catch(const MemoryFault&){co_return finish(0xc0000005U);}
         catch(const std::invalid_argument&){co_return finish(invalid);}
         catch(const std::bad_alloc&){co_return finish(0xc0000017U);}
         catch(const std::runtime_error&){co_return finish(removed);}
    });
