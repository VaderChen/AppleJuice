        constexpr std::uint32_t no_video_memory=0xc01e0100U,invalid_allocation=0xc01e0106U,removed=0xc00002b6U;
        const auto release_deferred=[&](bool repurpose){
            std::size_t released=0;
            for(auto& [id,device]:gui_.kmt_devices){
                released+=std::erase_if(device.residency,[&](const auto& item){
                    if(item.second.references)return false;
                    if(repurpose && item.second.pages.use_count()==1)
                        if(auto backing=item.second.pages->source.lock())backing->repurposed=true;
                    return true;
                });
            }
            return released;
        };
        if(name=="D3DKMTFlushHeapTransitions")try{
            const auto adapter=static_cast<std::uint32_t>(memory.load(GuestAddress{p},32));
            if(!gui_.kmt_adapters.contains(adapter))return finish(kmt_invalid);
            // 所有配接器 handle 指向同一個虛擬配接器。同步釋放已逐出而延後解除釘選的頁面。
            (void)release_deferred(false);
            return finish(kmt_ok);
        }catch(const MemoryFault&){return finish(0xc0000005U);}
        const auto pin_pages=[&](std::uint64_t entry,const std::shared_ptr<GuiState::KmtBacking>& storage,
                                     std::shared_ptr<const KmtResidentPages>& pages)->std::uint32_t{
            if(!storage || storage->decommitted || !storage->size || (!storage->section && !storage->address))
                return invalid_allocation;
            pages=resident_pages(gui_,entry,storage.get());
            if(pages)return kmt_ok;
            try{
                auto pinned=std::make_shared<KmtResidentPages>();
                pinned->source=storage;
                pinned->charge=reserve_gpu_memory(storage->size,storage->placement.top_down);
                auto base=storage->address;
                if(storage->section){
                    const auto saved=last_error_;
                    base=map_file_view(memory,*storage->section,4U,0,storage->size,0,true);
                    const auto error=last_error_;last_error_=saved;
                    if(!base)return error==8?no_video_memory:invalid_allocation;
                }
                try{pin_kmt_pages(*pinned,memory,base,storage->size);}
                catch(...){if(storage->section)(void)unmap_file_view(memory,base,true);throw;}
                if(storage->section)(void)unmap_file_view(memory,base,true);
                pages=std::move(pinned);
                return kmt_ok;
            }catch(const std::bad_alloc&){return no_video_memory;}
             catch(const MemoryFault&){return invalid_allocation;}
        };
        const auto acquire_pages=[&](std::uint64_t entry,const std::shared_ptr<GuiState::KmtBacking>& storage,
                                     std::shared_ptr<const KmtResidentPages>& pages)->std::uint32_t{
            const auto status=pin_pages(entry,storage,pages);
            if(status!=no_video_memory)return status;
            return release_deferred(true)?pin_pages(entry,storage,pages):status;
        };
#include "windows_d3dkmt_resource_pins.inc"
        if(name=="D3DKMTMakeResident" || name=="D3DKMTEvict")try{
            const bool make=name=="D3DKMTMakeResident";
            auto device=static_cast<std::uint32_t>(memory.load(GuestAddress{p},32));
            if(make){
                const auto queue=gui_.kmt_paging_queues.find(device);
                if(queue==gui_.kmt_paging_queues.end())return finish(kmt_invalid);
                device=queue->second.device;
            }
            const auto owner=gui_.kmt_devices.find(device);
            if(owner==gui_.kmt_devices.end())return finish(kmt_invalid);
            auto& dev=owner->second;
            if(make && dev.gpu_failed && dev.gpu_failed->load(std::memory_order_acquire))return finish(removed);
            const auto count=memory.load(GuestAddress{p+4},32),list=memory.load(GuestAddress{p+8},bits);
            const auto flags_at=8+(make?2:1)*unit;
            const auto flags=memory.load(GuestAddress{p+flags_at},32);
            if(!count || !list || flags>3 || (make && flags==2))return finish(kmt_invalid);
            const auto output=p+((flags_at+4+7)&~7U);
            const auto trim=output+(make?8:0);
            memory.check(GuestAddress{output},make?16:8,Access::Write);
            if(make)memory.check(GuestAddress{p+4},4,Access::Write);
            memory.check(GuestAddress{list},count*4,Access::Read);
            std::map<std::uint64_t,std::uint32_t> references;
            std::vector<const GuiState::KmtAllocation*> allocations;
            for(std::uint64_t i=0;i<count;++i){
                const auto handle=static_cast<std::uint32_t>(memory.load(GuestAddress{list+i*4},32));
                const auto found=gui_.kmt_allocations.find(handle);
                if(found==gui_.kmt_allocations.end() || found->second.device!=device)return finish(kmt_invalid);
                const auto entry=found->second.entry;
                const auto resident=dev.residency.find(entry);
                const auto old=resident==dev.residency.end()?0U:resident->second.references;
                const auto next=++references[entry];
                if(make && next>UINT32_MAX-old)return finish(0xc01e0103U);
                if(!make && next>old)return finish(kmt_invalid);
                allocations.push_back(&found->second);
            }
            memory.store(GuestAddress{trim},64,0);
            if(!make){
                for(const auto& [entry,subtract]:references){
                    auto it=dev.residency.find(entry);
                    it->second.references-=subtract;
                    // UMA 頁對 CPU 與 GPU 一致；NotWrittenTo 無須額外回寫。延後逐出只適用於最後一個參考。
                    if(!it->second.references && !(flags&1))dev.residency.erase(it);
                }
                const auto budget=gpu_memory_budget(true);
                if(budget.usage>budget.budget)memory.store(GuestAddress{trim},64,budget.usage-budget.budget);
                return finish(kmt_ok);
            }
            memory.store(GuestAddress{p+4},32,0);
            memory.store(GuestAddress{output},64,0); // 所有分頁工作在返回前完成。
            if((flags&2) && !dev.gpu_failed)dev.gpu_failed=std::make_shared<std::atomic<bool>>(false);
            const auto acquire=[&](const GuiState::KmtAllocation& allocation)->std::uint32_t{
                const auto old=dev.residency.find(allocation.entry);
                if(old!=dev.residency.end()){++old->second.references;return kmt_ok;}
                std::shared_ptr<const KmtResidentPages> pages;
                if(const auto status=acquire_pages(allocation.entry,allocation.backing,pages))return status;
                try{dev.residency.emplace(allocation.entry,GuiState::KmtDevice::Residency{std::move(pages),1});}
                catch(const std::bad_alloc&){return no_video_memory;}
                allocation.backing->repurposed=false;
                return kmt_ok;
            };
            for(std::size_t i=0;i<allocations.size();++i){
                auto status=acquire(*allocations[i]);
                if(status==no_video_memory){
                    std::uint64_t needed=0;
                    // 扣掉已完成的前綴，別名與重複的 handle 只計一次實際配置。
                    for(std::size_t j=i;j<allocations.size();++j){
                        const auto& item=*allocations[j];
                        if(!references.erase(item.entry) || !item.backing || !item.backing->size || resident_pages(gui_,item.entry,item.backing.get()))continue;
                        const auto charge=gpu_memory_charge(item.backing->size);
                        needed+=std::min<std::uint64_t>(charge,UINT64_MAX-needed);
                    }
                    const auto budget=gpu_memory_budget(true);
                    const auto free=budget.budget-std::min(budget.budget,budget.usage);
                    const auto deficit=needed>free?needed-free:0;
                    memory.store(GuestAddress{trim},64,deficit);
                    if(!(flags&1U) && deficit)queue_trim_notifications(deficit);
                    if(flags&2){
                        dev.gpu_failed->store(true,std::memory_order_release);kmt_wake_waiters();status=removed;
                    }
                }
                if(status)return finish(status);
                memory.store(GuestAddress{p+4},32,i+1);
            }
            return finish(kmt_ok);
        }catch(const MemoryFault&){return finish(0xc0000005U);}
        catch(const std::bad_alloc&){return finish(kmt_no_memory);}
