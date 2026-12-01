// PHYSICAL_MONITOR 的 ABI 是一個 HANDLE 接 128 個 WCHAR，不含尾端填補。
namespace {
std::array<std::uint8_t,256> physical_monitor_description(){
    std::array<std::uint8_t,256> result{};
    static_assert(display_identity::monitor_name.size()<128);
    const auto name=utf16_bytes(display_identity::monitor_name);
    std::copy(name.begin(),name.end(),result.begin());return result;
}
enum class PhysicalLayout {records,handles};
std::uint32_t acquire_physical_monitors(GuestMemory& memory,unsigned unit,std::map<std::uint64_t,std::shared_ptr<ddcci::Channel>>& live,
                                        std::uint64_t& next,const std::vector<std::uint64_t>& monitors,std::uint64_t out,bool native,
                                        PhysicalLayout layout=PhysicalLayout::records){
    if(next>UINT32_MAX || monitors.size()>UINT32_MAX-next)return 8;
    const auto stride=layout==PhysicalLayout::records?unit+256:unit;
    memory.check(GuestAddress{out},monitors.size()*stride,Access::Write);
    std::vector<std::uint8_t> records(monitors.size()*stride);
    const auto description=physical_monitor_description();
    std::map<std::uint64_t,std::shared_ptr<ddcci::Channel>> pending;
    for(std::size_t i=0;i<monitors.size();++i){
        const auto handle=next+i;
        auto record=records.data()+i*stride;
        for(unsigned b=0;b<unit;++b)record[b]=static_cast<std::uint8_t>(handle>>(8*b));
        if(layout==PhysicalLayout::records)std::copy(description.begin(),description.end(),record+unit);
        pending.emplace(handle,native?ddcci::native_monitor_channel(monitors[i]):nullptr);
    }
    memory.write(GuestAddress{out},records);
    live.merge(pending);next+=monitors.size();
    return 0;
}

// 透過客體 COM 取得建立裝置時的配接器；群組裝置依 D3DCAPS9 宣告的組內序號列舉。
service_callback::Task<std::uint32_t> physical_device_monitors(GuestMemory& m,WindowsServices::GuestScratch& scratch,
        unsigned unit,std::uint64_t device,std::vector<std::uint64_t>& monitors){
    const auto bits=static_cast<std::uint8_t>(unit*8);
    const auto method=[&](std::uint64_t object,unsigned slot){
        const auto table=m.load(GuestAddress{object},bits);
        return m.load(GuestAddress{table+unit*slot},bits);
    };
    const auto data=scratch.allocate(304); // D3DCAPS9，大於 D3DDEVICE_CREATION_PARAMETERS。
    if(!data)co_return 0x8007000eU;
    std::uint32_t hr=co_await service_callback::call(method(device,9),{device,data});
    if(hr>>31)co_return hr;
    const auto ordinal=m.load(GuestAddress{data},32),type=m.load(GuestAddress{data+4},32);
    const bool group=(m.load(GuestAddress{data+8+unit},32)&0x200)!=0;
    m.store(GuestAddress{data},bits,0);
    hr=co_await service_callback::call(method(device,6),{device,data});
    if(hr>>31)co_return hr;
    const auto factory=m.load(GuestAddress{data},bits);
    if(!factory)co_return 0x80004003U;
    const auto release=method(factory,2);
    try{
        std::vector<std::uint64_t> adapters{ordinal};
        if(group){
            hr=co_await service_callback::call(method(factory,14),{factory,ordinal,type,data});
            if(!(hr>>31)){
                const auto heads=m.load(GuestAddress{data+232},32);
                const auto total=static_cast<std::uint32_t>(co_await service_callback::call(method(factory,4),{factory}));
                if(!heads || heads>total)hr=0x80004005;
                else{
                    adapters.assign(heads,UINT64_MAX);
                    for(std::uint32_t i=0;i<total;++i){
                        const auto status=static_cast<std::uint32_t>(co_await service_callback::call(method(factory,14),{factory,i,type,data}));
                        if((status>>31) || m.load(GuestAddress{data+224},32)!=ordinal)continue;
                        const auto index=m.load(GuestAddress{data+228},32);
                        if(index>=heads || adapters[index]!=UINT64_MAX){hr=0x80004005;break;}
                        adapters[index]=i;
                    }
                }
            }
        }
        if(!(hr>>31))for(const auto adapter:adapters){
            if(adapter==UINT64_MAX){hr=0x80004005;break;}
            const auto monitor=co_await service_callback::call(method(factory,15),{factory,adapter});
            if(std::find(monitors.begin(),monitors.end(),monitor)==monitors.end())monitors.push_back(monitor);
        }
    }catch(const MemoryFault&){hr=0x80004003;}catch(const std::bad_alloc&){hr=0x8007000e;}
    (void)co_await service_callback::call(release,{factory});
    co_return hr;
}
}
