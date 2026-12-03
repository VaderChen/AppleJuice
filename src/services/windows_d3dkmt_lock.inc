        if(name=="D3DKMTLock" || name=="D3DKMTLock2" || name=="D3DKMTUnlock" || name=="D3DKMTUnlock2"){
            constexpr std::uint32_t cant_lock=0xc01e0101U,busy=0xc01e0102U,too_many=0xc01e0103U;
            constexpr std::uint32_t read_only=1,write_only=2,ignore_sync=8,entire=0x10,aperture=0x40,alternate=0x200;
            constexpr std::uint64_t page_size=4096;
            try{
                const auto device=static_cast<std::uint32_t>(memory.load(GuestAddress{p},32));
                const auto dev=gui_.kmt_devices.find(device);
                if(dev==gui_.kmt_devices.end())return finish(kmt_invalid);
                const bool second=name.ends_with('2');
                if(name.starts_with("D3DKMTUnlock")){
                    const auto count=second?1:memory.load(GuestAddress{p+4},32);
                    const auto handles=second?p+4:memory.load(GuestAddress{p+8},bits);
                    if(!count || !handles)return finish(kmt_invalid);
                    memory.check(GuestAddress{handles},count*4,Access::Read);
                    std::map<std::uint32_t,std::uint32_t> batch;
                    for(std::uint64_t i=0;i<count;++i){
                        const auto handle=static_cast<std::uint32_t>(memory.load(GuestAddress{handles+i*4},32));
                        const auto found=gui_.kmt_allocations.find(handle);
                        if(found==gui_.kmt_allocations.end() || found->second.device!=device ||
                           ++batch[handle]>found->second.locks)return finish(kmt_invalid);
                    }
                    for(const auto& [handle,refs]:batch){
                        auto& allocation=gui_.kmt_allocations.at(handle);
                        allocation.locks-=refs;
                        if(!allocation.locks){
                            unmap_locked_sections(allocation);
                            allocation.section_views={};allocation.lock_flags=0;
                        }
                    }
                    return finish(kmt_ok);
                }
                const auto handle=static_cast<std::uint32_t>(memory.load(GuestAddress{p+4},32));
                const auto found=gui_.kmt_allocations.find(handle);
                if(found==gui_.kmt_allocations.end() || found->second.device!=device)return finish(kmt_invalid);
                auto& allocation=found->second;
                const auto flags=static_cast<std::uint32_t>(memory.load(GuestAddress{p+(second?8:16+2*unit)},32));
                if((second && flags) || (flags&~0x7ffU) || (flags&3U)==(read_only|write_only) ||
                   ((flags&ignore_sync) && (flags&aperture)) || ((flags&alternate) && !(flags&aperture)))return finish(kmt_invalid);
                if(!second && memory.load(GuestAddress{p+(x86_?32:40)},64))return finish(kmt_invalid);
                if(allocation.backing && allocation.backing->decommitted)return finish(0xc01e0106U);
                if(!allocation.backing || !allocation.backing->size)return finish(cant_lock);
                const auto& backing=*allocation.backing;
                if(!allocation.owner && !is_kmt_primary_mapping(backing.section))return finish(cant_lock);
                if(dev->second.offers.contains(allocation.entry))return finish(busy);
                if(allocation.locks==UINT32_MAX)return finish(too_many);
                if(allocation.locks && ((allocation.lock_flags&aperture) || (flags&aperture)))return finish(busy);
                if((flags&alternate) && allocation.resource && gui_.kmt_resources.at(allocation.resource).shared)return finish(kmt_invalid);
                // 線性區段可以建立額外 CPU 位址；呼叫者持有的私人虛擬記憶體無獨立映射。
                if((flags&alternate) && !backing.section)return finish(cant_lock);
                const auto output=p+(second?(x86_?12U:16U):16+unit);
                memory.check(GuestAddress{output},unit,Access::Write);
                const bool whole=second || (flags&entire);
                const bool writable=!(flags&read_only);
                const auto check_backing=[&](std::uint64_t offset,std::uint64_t length){
                    if(backing.section)return true;
                    try{
                        memory.check(GuestAddress{backing.address+offset},length,writable?Access::Write:Access::Read);
                        return true;
                    }catch(const MemoryFault&){return false;}
                };
                std::uint64_t first_offset=0;
                if(whole){
                    if(!check_backing(0,backing.size))return finish(cant_lock);
                }else{
                    const auto count=memory.load(GuestAddress{p+12},32),pages=memory.load(GuestAddress{p+16},bits);
                    if(!count || !pages)return finish(kmt_invalid);
                    memory.check(GuestAddress{pages},count*4,Access::Read);
                    for(std::uint64_t i=0;i<count;++i){
                        const auto offset=memory.load(GuestAddress{pages+4*i},32)*page_size;
                        if(offset>=backing.size)return finish(kmt_invalid);
                        if(!check_backing(offset,std::min(page_size,backing.size-offset)))return finish(cant_lock);
                        if(!i)first_offset=offset;
                    }
                }
                auto base=backing.address;
                if(backing.section){
                    auto& view=allocation.section_views[writable?1:0];
                    if(!view){
                        const auto previous_error=last_error_;
                        view=map_file_view(memory,*backing.section,writable?2U:4U,0,backing.size,0,true);
                        const auto error=last_error_;last_error_=previous_error;
                        if(!view)return finish(error==5?0xc0000022U:error==8?kmt_no_memory:cant_lock);
                    }
                    base=view;
                }
                memory.store(GuestAddress{output},bits,base+first_offset);
                ++allocation.locks;allocation.lock_flags=flags;
                return finish(kmt_ok);
            }catch(const MemoryFault&){return finish(0xc0000005U);}
            catch(const std::bad_alloc&){return finish(kmt_no_memory);}
        }
