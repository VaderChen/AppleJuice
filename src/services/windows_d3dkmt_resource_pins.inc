        const bool pin_resources=name.ends_with("PinResources") || name.ends_with("PinDirectFlipResources");
        const bool unpin_resources=name.ends_with("UnpinResources") || name.ends_with("UnpinDirectFlipResources");
        if(pin_resources || unpin_resources)try{
            const bool legacy=name.ends_with("DirectFlipResources");
            const auto word=[&](std::uint64_t at){return static_cast<std::uint32_t>(memory.load(GuestAddress{at},32));};
            const auto device=word(p),count=word(p+4);
            const auto list=memory.load(GuestAddress{p+8},bits);
            const auto owner=gui_.kmt_devices.find(device);
            if(owner==gui_.kmt_devices.end() || !list || !count)return finish(kmt_invalid);
            if(pin_resources && owner->second.gpu_failed && owner->second.gpu_failed->load(std::memory_order_acquire))
                return finish(removed);
            std::uint64_t fence=0;
            if(!legacy){
                const auto flags=word(p+8+unit);
                // Metal 共用緩衝區直接包裝原頁，DirectFlip 也保持原位置。
                if(flags>(pin_resources?1U:0U))return finish(kmt_invalid);
                if(pin_resources){
                    const auto queue=word(p+12+unit);
                    if(queue){
                        const auto q=gui_.kmt_paging_queues.find(queue);
                        if(q==gui_.kmt_paging_queues.end() || q->second.device!=device)return finish(kmt_invalid);
                        fence=p+24; // 兩種 ABI 的 UINT64 欄位皆對齊至八位元組。
                        memory.check(GuestAddress{fence},8,Access::Write);
                    }
                }
            }
            memory.check(GuestAddress{list},std::uint64_t{count}*4,Access::Read);
            std::map<std::uint32_t,std::uint32_t> changes;
            std::set<std::uint64_t> objects;
            for(std::uint64_t i=0;i<count;++i){
                const auto handle=word(list+4*i);
                const auto found=gui_.kmt_resource_handles.find(handle);
                if(found==gui_.kmt_resource_handles.end() || found->second.device!=device)return finish(kmt_invalid);
                const auto delta=++changes[handle];
                if(pin_resources && delta>UINT32_MAX-found->second.pins)return finish(0xc01e0103U);
                if(unpin_resources && delta>found->second.pins)return finish(kmt_invalid);
                objects.insert(found->second.object);
            }
            // 先取得整批資源所需的頁與配額。中途失敗由暫存參考自動釋放。
            struct PendingPin {
                GuiState::KmtBacking* storage;
                std::shared_ptr<const KmtResidentPages> pages;
            };
            std::vector<PendingPin> pending;
            if(pin_resources)for(const auto object:objects){
                const auto& resource=gui_.kmt_resources.at(object);
                if(resource.allocation_ids.empty() || resource.allocation_ids.size()!=resource.backings.size())
                    return finish(invalid_allocation);
                for(const auto& [entry,storage]:resource.backings){
                    if(storage->resource_pin)continue;
                    std::shared_ptr<const KmtResidentPages> pages;
                    if(const auto status=acquire_pages(entry,storage,pages))return finish(status);
                    pending.push_back({storage.get(),std::move(pages)});
                }
            }
            if(fence)memory.store(GuestAddress{fence},64,0); // 同步完成，沒有待等候的分頁工作。
            for(auto& pin:pending){
                pin.storage->resource_pin=std::move(pin.pages);
                pin.storage->repurposed=false;
            }
            for(const auto& [handle,delta]:changes){
                auto& pins=gui_.kmt_resource_handles.at(handle).pins;
                if(pin_resources)pins+=delta;
                else pins-=delta;
            }
            if(unpin_resources)for(const auto object:objects)drop_unused_pins(object);
            return finish(kmt_ok);
        }catch(const MemoryFault&){return finish(0xc0000005U);}
        catch(const std::bad_alloc&){return finish(kmt_no_memory);}
