        if(name=="D3DKMTInvalidateCache" || name=="D3DKMTUpdateAllocationProperty")try{
            const bool update=name=="D3DKMTUpdateAllocationProperty";
            const auto word=[&](unsigned offset){return static_cast<std::uint32_t>(memory.load(GuestAddress{p+offset},32));};
            auto device=word(0);
            if(update){
                const auto queue=gui_.kmt_paging_queues.find(device);
                if(queue==gui_.kmt_paging_queues.end())return finish(kmt_invalid);
                device=queue->second.device;
            }
            const auto owner=gui_.kmt_devices.find(device);
            const auto local=gui_.kmt_allocations.find(word(4));
            if(owner==gui_.kmt_devices.end() || local==gui_.kmt_allocations.end() || local->second.device!=device)
                return finish(kmt_invalid);
            if(owner->second.gpu_failed && owner->second.gpu_failed->load(std::memory_order_acquire))return finish(removed);
            const auto& backing=local->second.backing;
            if(!backing || backing->decommitted)return finish(invalid_allocation);
            if(update){
                auto placement=backing->placement;
                if(!placement.update(word(8),word(12),word(16),word(32)))return finish(kmt_invalid);
                if(backing->resource_pin && placement.unmoveable && placement.aperture!=backing->placement.aperture)
                    return finish(0xc01e0102U);
                // UMA 原頁及 Metal 共用緩衝區皆保持原位，改變偏好只影響下一次實際配置。
                memory.store(GuestAddress{p+24},64,0);
                backing->placement=placement;
                return finish(kmt_ok);
            }
            const auto offset=memory.load(GuestAddress{p+8},bits);
            const auto length=memory.load(GuestAddress{p+8+unit},bits);
            if(offset>backing->size || length>backing->size-offset)return finish(kmt_invalid);
            if(!length)return finish(kmt_ok);
            if(const auto pages=resident_pages(gui_,local->second.entry,backing.get()))
                return finish(flush_kmt_allocation_cache(*pages->pins,offset,length)?kmt_ok:kmt_invalid);

            std::uint64_t base=backing->address,relative=offset;
            if(backing->section){
                const auto aligned=offset&~UINT64_C(0xffff);
                relative=offset-aligned;
                const auto saved=last_error_;
                base=map_file_view(memory,*backing->section,4U,aligned,relative+length,0,true);
                const auto error=last_error_;last_error_=saved;
                if(!base)return finish(error==8?kmt_no_memory:kmt_invalid);
            }
            bool flushed;
            try{
                const auto pages=memory.pin_data_pages(GuestAddress{base+relative},length,Access::Read);
                flushed=flush_kmt_allocation_cache(pages,0,length);
            }catch(...){
                if(backing->section)(void)unmap_file_view(memory,base,true);
                throw;
            }
            if(backing->section)(void)unmap_file_view(memory,base,true);
            return finish(flushed?kmt_ok:kmt_invalid);
        }catch(const MemoryFault&){return finish(0xc0000005U);}
         catch(const std::bad_alloc&){return finish(kmt_no_memory);}
