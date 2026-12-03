// 查詢與回收都在擁有配置的程序執行。每個共用配置僅計一次，而且所有仍可使用它的裝置都必須同意解除承諾。
std::uint32_t WindowsServices::kmt_process_offers(bool trim,std::array<std::uint64_t,5>& values)try{
    static std::atomic<std::uint64_t> decommit_generation{0};
    const auto flags=values[0],requested=values[1];
    if(flags>3)return 87;
    const std::lock_guard lock(graphics_mutex());
    struct Candidate {
        std::shared_ptr<GuiState::KmtBacking> storage;
        std::uint32_t priority{};
        bool required{};
    };
    std::map<std::uint64_t,Candidate> candidates;
    for(const auto& [handle,dev]:gui_.kmt_devices)
        for(const auto& [entry,offer]:dev.offers)
            if(offer.flags&2)candidates.try_emplace(entry);
    const auto consider=[&](std::uint32_t device,std::uint64_t entry,const std::shared_ptr<GuiState::KmtBacking>& storage,
                            std::uint32_t priority,bool locked){
        const auto found=candidates.find(entry);
        if(found==candidates.end())return;
        const auto& dev=gui_.kmt_devices.at(device);
        const auto offer=dev.offers.find(entry);
        if(!storage || !storage->size || storage->decommitted || storage->resource_pin || locked || offer==dev.offers.end() || !(offer->second.flags&2)){
            candidates.erase(found);return;
        }
        auto& item=found->second;
        item.storage=storage;
        const auto rank=offer->second.priority==4?(priority<0x50000000U?1U:priority>0xa0000000U?3U:2U):offer->second.priority;
        item.priority=std::max(item.priority,rank);
        const auto resident=dev.residency.find(entry);
        item.required|=resident!=dev.residency.end() && resident->second.references;
    };
    if(!candidates.empty()){
        for(const auto& [handle,allocation]:gui_.kmt_allocations)
            consider(allocation.device,allocation.entry,allocation.backing,allocation.priority,allocation.locks!=0);
        for(const auto& [handle,local]:gui_.kmt_resource_handles){
            const auto& resource=gui_.kmt_resources.at(local.object);
            for(const auto& [entry,storage]:resource.backings){
                const auto p=resource.priorities.find(entry);
                consider(local.device,entry,storage,p==resource.priorities.end()?0x78000000U:p->second,false);
            }
        }
    }
    struct Release {std::uint32_t priority;std::uint64_t entry,bytes;};
    std::vector<Release> order;
    std::uint64_t total=0;
    for(const auto& [entry,item]:candidates){
        if(!item.storage)continue;
        const auto resident=resident_pages(gui_,entry,item.storage.get());
        // 外部提供的 CPU 位址屬於呼叫端；只有本程序持有的 GPU 頁鎖或 NT 區段參考可供回收。
        const auto bytes=resident?resident->charge->size():item.storage->section?item.storage->size:0;
        if(!bytes)continue;
        if(trim){
            if(((flags&1) && item.required) || ((flags&2) && !item.storage->repurposed))continue;
            order.push_back({item.priority,entry,bytes});
        }else total+=std::min(bytes,UINT64_MAX-total);
    }
    if(!trim){
        values={decommit_generation.load(std::memory_order_relaxed),total,0,0,0};
        return 0;
    }
    std::sort(order.begin(),order.end(),[](const auto& a,const auto& b){
        return a.priority==b.priority?a.entry<b.entry:a.priority<b.priority;
    });
    for(const auto& release:order){
        if(total>=requested)break;
        for(auto& [handle,dev]:gui_.kmt_devices)dev.residency.erase(release.entry);
        auto& storage=*candidates.at(release.entry).storage;
        if(storage.gpu_va_allocation)storage.gpu_va_allocation->committed.store(false,std::memory_order_release);
        storage.section.reset();storage.address=0;storage.decommitted=true;
        total+=std::min(release.bytes,UINT64_MAX-total);
    }
    if(total)decommit_generation.fetch_add(1,std::memory_order_relaxed);
    values={total,0,0,0,0};
    return 0;
}catch(const std::bad_alloc&){return 8;}
