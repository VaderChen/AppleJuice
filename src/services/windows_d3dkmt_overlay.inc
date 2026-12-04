if(name.starts_with("D3DKMTCheckMultiPlaneOverlaySupport"))try{
    constexpr std::uint32_t invalid=0xc000000dU,removed=0xc00002b6U;
    const auto p=arg(0);
    if(!p)return finish(invalid);
    const unsigned version=name.ends_with('3')?3:name.ends_with('2')?2:1;
    const KmtOverlayAbi abi{memory,x86_};
    const auto unit=abi.pointer_size();
    const auto device_id=abi.word(p+(version==1?0:4));
    const auto count=abi.word(p+(version==1?4:8));
    const unsigned pointer_at=version==1?8:x86_?12:16;
    const auto plane_list=abi.pointer(p+pointer_at);
    if(!count || count>8 || !plane_list)return finish(invalid);
    const unsigned post_count_at=x86_?16:24,post_list_at=x86_?20:32;
    const auto post_count=version==3?abi.word(p+post_count_at):0U;
    if(post_count>1)return finish(invalid);
    const auto post_list=post_count?abi.pointer(p+post_list_at):0;
    if(post_count && !post_list)return finish(invalid);
    const GuestAddress output{p+(version==3?post_list_at+unit:pointer_at+unit)};
    memory.check(output,8,Access::Write);

    const std::lock_guard lock(graphics_mutex());
    const auto device=gui_.kmt_devices.find(device_id);
    // 同一個虛擬配接器可有多個開啟的 handle。
    if(device==gui_.kmt_devices.end() || (version!=1 && !gui_.kmt_adapters.contains(abi.word(p))))return finish(invalid);
    if(device->second.gpu_failed && device->second.gpu_failed->load(std::memory_order_acquire))return finish(removed);
    const auto primary=kmt_desktop_primary();
    const GuiRect extent{0,0,primary?static_cast<std::int32_t>(primary->mode.width):0,
                             primary?static_cast<std::int32_t>(primary->mode.height):0};
    const bool active=primary && primary->pixels;
    std::optional<unsigned> failing_plane;
    const unsigned stride=version==1?(x86_?112:120):(x86_?120:128);
    for(unsigned i=0;i<count;++i){
        const auto plane=version==3?abi.pointer(plane_list+i*unit):plane_list+i*stride;
        if(!plane)return finish(invalid);
        const auto resource=gui_.kmt_resource_handles.find(abi.word(plane+(version==1?0:4)));
        if(resource==gui_.kmt_resource_handles.end() || resource->second.device!=device_id ||
           abi.word(plane+(version==1?12:16)))return finish(invalid);
        const auto layer=version==1?i:abi.word(plane);
        const auto wire=plane+(version==1?16:x86_?20:24);
        const auto attributes=version==3?abi.pointer(wire):wire;
        if(!attributes || layer>=8)return finish(invalid);
        KmtOverlayAbi::DirtyRects dirty;
        const bool identity=active && abi.identity_plane(attributes,version,extent,dirty);
        const bool usable=active && !i && !layer && identity &&
            std::any_of(gui_.kmt_allocations.begin(),gui_.kmt_allocations.end(),[&](const auto& entry){
                const auto& allocation=entry.second;
                return allocation.device==device_id && allocation.resource==resource->second.object && allocation.backing &&
                       kmt_overlay_primary_backing(gui_,*allocation.backing,*primary);
            });
        if(!usable && !failing_plane)failing_plane=i;
    }
    if(post_count){
        const auto post=abi.pointer(post_list);
        if(!post || abi.word(post))return finish(invalid);
        if(!abi.identity_post_composition(post+4,extent) && !failing_plane)failing_plane=0;
    }
    // Supported 為 BOOL，ReturnInfo 低四位回傳第一個不相容平面的零基索引。
    memory.store(output,64,failing_plane?std::uint64_t{*failing_plane}<<32:1U);
    return finish(0);
}catch(const MemoryFault&){return finish(0xc0000005U);}
 catch(const std::invalid_argument&){return finish(0xc000000dU);}
 catch(const std::bad_alloc&){return finish(0xc0000017U);}

if(name.starts_with("D3DKMTPresentMultiPlaneOverlay"))
    return nested_continuation(state,memory,"KMT 平面掃描輸出",[this,service](GuestState& s,GuestMemory& m)->service_callback::Task<std::optional<std::uint32_t>>{
        const WindowsCall call(s,m,service);
        const auto finish=[&](std::uint32_t status){call.return_to(s,status);return std::optional<std::uint32_t>{};};
        constexpr std::uint32_t invalid=0xc000000dU,unsupported=0xc00000bbU,removed=0xc00002b6U;
        try{
            const auto p=call(0);
            if(!p)co_return finish(invalid);
            const unsigned version=service.symbol.ends_with('3')?3:service.symbol.ends_with('2')?2:1;
            const KmtOverlayAbi abi{m,x86_};
            const auto unit=abi.pointer_size();
            std::uint32_t owner{},allocation_id{};
            std::uint64_t attributes{},post{};
            KmtOverlayAbi::DirtyRects dirty;
            {
                const std::lock_guard lock(graphics_mutex());
                if(version==3){
                    const auto context_count=abi.word(p+4);
                    const auto contexts=abi.pointer(p+8);
                    const auto source=p+8+unit;
                    const auto count=abi.word(source+12);
                    const auto planes=abi.pointer(source+16);
                    post=abi.pointer(source+16+unit);
                    if(!count || count>8 || !planes || !context_count || context_count>64 || !contexts || abi.word(source))
                        co_return finish(invalid);
                    m.check(GuestAddress{planes},count*unit,Access::Read);
                    m.check(GuestAddress{contexts},context_count*4,Access::Read);
                    if(count!=1 || context_count!=1 || abi.word(source+8))co_return finish(unsupported);
                    owner=abi.word(contexts);
                    const auto plane=abi.pointer(planes);
                    if(!plane || abi.word(plane)>=8 || (abi.word(plane+4)&~1U))co_return finish(invalid);
                    const auto allocations=abi.word(plane+16);
                    if(abi.word(plane) || abi.word(plane+4)!=1 || abi.word(plane+8) || abi.word(plane+12) || allocations!=1)
                        co_return finish(unsupported);
                    const auto list=abi.pointer(plane+(x86_?20:24));
                    attributes=abi.pointer(plane+(x86_?32:48));
                    if(!list || !attributes)co_return finish(invalid);
                    if(abi.word(plane+(x86_?24:32)) || abi.word(plane+(x86_?36:56)) || abi.word(plane+(x86_?40:60)))
                        co_return finish(unsupported);
                    allocation_id=abi.word(list);
                }else{
                    const auto owner_at=version==1?0U:4U;
                    owner=abi.word(p+owner_at);
                    const auto source=p+owner_at+264;
                    const auto count=abi.word(source+16);
                    const auto planes=abi.pointer(source+(version==1 && !x86_?24U:20U));
                    const auto flags=abi.word(source+12);
                    if(!count || count>8 || !planes || abi.word(source))co_return finish(invalid);
                    if(count!=1 || abi.word(p+owner_at+4) || abi.word(source+8) || (flags&~0x104U))co_return finish(unsupported);
                    if(abi.word(planes)>=8 || abi.word(planes+4)>1)co_return finish(invalid);
                    if(abi.word(planes) || !abi.word(planes+4))co_return finish(unsupported);
                    allocation_id=abi.word(planes+8);
                    attributes=planes+(x86_?12:16);
                }
                auto device=gui_.kmt_devices.find(owner);
                if(device==gui_.kmt_devices.end())device=std::find_if(gui_.kmt_devices.begin(),gui_.kmt_devices.end(),
                    [&](const auto& entry){return entry.second.contexts.contains(owner);});
                const auto allocation=gui_.kmt_allocations.find(allocation_id);
                if(device==gui_.kmt_devices.end() || allocation==gui_.kmt_allocations.end() || allocation->second.device!=device->first ||
                   (version!=1 && !gui_.kmt_adapters.contains(abi.word(p))))
                    co_return finish(invalid);
                if(device->second.gpu_failed && device->second.gpu_failed->load(std::memory_order_acquire))co_return finish(removed);
                const auto primary=kmt_desktop_primary();
                if(!primary || !primary->pixels || !allocation->second.backing ||
                   !kmt_overlay_primary_backing(gui_,*allocation->second.backing,*primary))co_return finish(unsupported);
                const GuiRect extent{0,0,static_cast<std::int32_t>(primary->mode.width),static_cast<std::int32_t>(primary->mode.height)};
                if(!abi.identity_plane(attributes,version,extent,dirty) || (post && !abi.identity_post_composition(post,extent)))
                    co_return finish(unsupported);
            }

            // 將單一完整主平面交給既有獨占 flip。共用配置、Metal 佇列、擁有權及像素提交仍走同一路徑。
            constexpr unsigned request_size=1496,regions_size=32;
            const auto request=allocate_heap(m,request_size+regions_size);
            if(!request)co_return finish(0xc0000017U);
            struct ReleaseOverlayRequest {
                WindowsServices& services; GuestMemory& memory; const GuestState& state; std::uint64_t address;
                ~ReleaseOverlayRequest(){(void)services.free_heap(memory,address,state);}
            } scratch{*this,m,s,request};
            const std::array<std::uint8_t,request_size+regions_size> zero{};
            m.write(GuestAddress{request},zero);
            m.store(GuestAddress{request},32,owner);
            m.store(GuestAddress{request+2*unit+4},32,allocation_id);
            std::uint32_t flags=4;
            if(dirty.count){
                constexpr std::uint32_t present_regions=0x00400000U;
                const auto regions=request+request_size;
                const auto bits=static_cast<std::uint8_t>(unit*8);
                m.store(GuestAddress{regions},32,dirty.count);
                m.store(GuestAddress{regions+unit},bits,dirty.address);
                m.store(GuestAddress{request+(x86_?1424:1440)},bits,regions);
                flags|=present_regions;
            }
            m.store(GuestAddress{request+(x86_?72:88)},32,flags);
            const auto result=co_await service_callback::call(resolve("gdi32.dll","D3DKMTPresent").value,{request});
            co_return finish(static_cast<std::uint32_t>(result));
        }catch(const MemoryFault&){co_return finish(0xc0000005U);}
         catch(const std::invalid_argument&){co_return finish(invalid);}
         catch(const std::bad_alloc&){co_return finish(0xc0000017U);}
    });
