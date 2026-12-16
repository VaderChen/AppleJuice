// GetWriteWatch／ResetWriteWatch；於共用服務邊界停止其他 vCPU 後查詢與重設。
const WindowsCall call(state,memory,service);const bool query=service.symbol=="GetWriteWatch";
const auto finish=[&](std::uint32_t error){if(error)last_error_=error;call.return_to(state,error?UINT32_MAX:0);return std::optional<std::uint32_t>{};};
try{
    const auto address=call(query?1:0),size=call(query?2:1);const auto flags=query?static_cast<std::uint32_t>(call(0)):1U;
    if((flags&~1U) || !size || address>=user_address_limit() || size>user_address_limit()-address)return finish(87);
    auto found=runtime_.virtual_regions.upper_bound(address);
    if(found==runtime_.virtual_regions.begin())return finish(87);--found;
    if(!found->second.write_watch || address-found->first>=found->second.size || size>found->second.size-(address-found->first))return finish(87);
    const auto begin=address&~UINT64_C(4095),end=(address+size+4095)&~UINT64_C(4095);
    // 診斷：X64ARM_TRACE_WRITE_WATCH=1 依監看區域累計 Reset／Get 次數與回報的已寫入頁數，每 1024 次印前 8 個區域。
    static const bool trace_write_watch=std::getenv("X64ARM_TRACE_WRITE_WATCH")!=nullptr;
    struct WatchTrace{std::uint64_t size{},resets{},gets{},pages{},reset_bytes{};};
    static std::map<std::uint64_t,WatchTrace> watch_trace;static std::uint64_t watch_trace_calls=0;
    const auto note_watch=[&](std::uint64_t pages){
        if(!trace_write_watch)return;
        auto& item=watch_trace[found->first];item.size=found->second.size;
        if(query){++item.gets;item.pages+=pages;}else{++item.resets;item.reset_bytes+=end-begin;}
        if(++watch_trace_calls%1024)return;
        std::vector<std::pair<std::uint64_t,WatchTrace>> rows(watch_trace.begin(),watch_trace.end());
        std::sort(rows.begin(),rows.end(),[](const auto& a,const auto& b){return a.second.resets+a.second.gets>b.second.resets+b.second.gets;});
        std::fprintf(stderr,"[write_watch] calls=%llu regions=%zu\n",static_cast<unsigned long long>(watch_trace_calls),watch_trace.size());
        for(std::size_t i=0;i<std::min<std::size_t>(rows.size(),8);++i)
            std::fprintf(stderr,"[write_watch]   base=%#llx size=%llu resets=%llu reset_kib=%llu gets=%llu pages=%llu\n",static_cast<unsigned long long>(rows[i].first),
                static_cast<unsigned long long>(rows[i].second.size),static_cast<unsigned long long>(rows[i].second.resets),
                static_cast<unsigned long long>(rows[i].second.reset_bytes>>10),static_cast<unsigned long long>(rows[i].second.gets),
                static_cast<unsigned long long>(rows[i].second.pages));
    };
    if(!query){detail::reset_write_watch(runtime_,memory,begin,end);note_watch(0);return finish(0);}
    const unsigned unit=x86_?4U:8U;const auto bits=static_cast<std::uint8_t>(unit*8);
    const auto capacity=memory.load(GuestAddress{call(4)},bits);if(!capacity)return finish(87);
    if(!call(3) || !call(5))return finish(998);
    memory.check(GuestAddress{call(4)},unit,Access::Write);memory.check(GuestAddress{call(5)},4,Access::Write);
    detail::collect_write_watch(runtime_,memory,begin,end);
    std::vector<std::uint64_t> pages;
    const auto& dirty=found->second.written_pages;
    for(auto it=dirty.lower_bound(begin);it!=dirty.end() && *it<end && pages.size()<capacity;++it)pages.push_back(*it);
    memory.check(GuestAddress{call(3)},std::max<std::size_t>(unit,pages.size()*unit),Access::Write);
    // 容量不足仍成功，僅回傳及重設實際放入陣列的頁面；其餘歷史留待下一次查詢。
    if(flags&1U)for(const auto watched_page:pages)detail::reset_write_watch(runtime_,memory,watched_page,watched_page+4096);
    for(std::size_t i=0;i<pages.size();++i)memory.store(GuestAddress{call(3)+i*unit},bits,pages[i]);
    note_watch(pages.size());
    memory.store(GuestAddress{call(4)},bits,pages.size());memory.store(GuestAddress{call(5)},32,4096);return finish(0);
}catch(const MemoryFault&){return finish(998);}catch(const std::bad_alloc&){return finish(8);}catch(const std::invalid_argument&){return finish(87);}
