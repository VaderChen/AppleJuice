// 僅收尚未交給新資源、已由最後一個持有者歸還的 MTLBuffer。
// DISCARD 與 CreateBuffer 共用同一個 Shared 池。幾何暫存依儲存模式另用獨立實例。
// 協調者與 Metal 命令執行緒都會取用及歸還。額度由資源的租約管理，不隨緩衝區入池。
struct MetalBufferPool {
    struct Slot {
        id<MTLBuffer> buffer;
        std::uint64_t epoch;
    };
    struct Bucket {
        std::vector<Slot> slots;
        std::uint64_t touched{};
    };
    std::mutex mutex;
    std::unordered_map<std::size_t,Bucket> buckets;
    std::multimap<std::size_t,id<MTLBuffer>> baseline;
    std::size_t bytes{},entries{};
    std::uint64_t hits{},misses{},puts{},drops{},epoch{},expired{},expired_bytes{};
    const std::size_t limit;
    const bool grouped;
    static bool grouping_enabled(){
        static const bool enabled=[] {
            const auto* setting=std::getenv("X64ARM_METAL_BUFFER_BINS");
            return !setting || std::string_view(setting)!="0";
        }();
        return enabled;
    }
    explicit MetalBufferPool(std::size_t capacity=std::size_t{64}<<20,bool group=grouping_enabled())
        :limit(capacity),grouped(group){}
    id<MTLBuffer> take(std::size_t length){
        const std::lock_guard lock(mutex);
        id<MTLBuffer> result=nil;
        if(grouped){
            const auto it=buckets.find(length);
            if(it==buckets.end() || it->second.slots.empty()){++misses;return nil;}
            auto& bucket=it->second;
            result=bucket.slots.back().buffer;
            bucket.slots.pop_back();
            bucket.touched=epoch;
        }else{
            const auto it=baseline.find(length);
            if(it==baseline.end()){++misses;return nil;}
            result=it->second;
            baseline.erase(it);
        }
        bytes-=length;--entries;++hits;
        return result;
    }
    void put(id<MTLBuffer> buffer){
        const auto length=static_cast<std::size_t>(buffer.length);
        const std::lock_guard lock(mutex);
        if(!length || length>limit-bytes){++drops;return;}
        try{
            if(grouped){
                auto& bucket=buckets[length];
                bucket.slots.push_back({buffer,epoch});
                bucket.touched=epoch;
            }else baseline.emplace(length,buffer);
        }catch(const std::bad_alloc&){
            // 歸還可發生在解構中。池無法擴充時照常釋放。
            ++drops;return;
        }
        bytes+=length;++entries;++puts;
    }
    // 每 16 個已完成批次推進一次。相同尺寸優先取最新歸還的緩衝區，
    // 經過至少 8 個完整週期都沒被取用的前段才釋放。每次限制數量和容量，
    // 避免在單幀或持鎖期間集中銷毀大量 Metal 物件。
    void retire_batch_group(){
        if(!grouped)return;
        static constexpr std::uint64_t keep=8;
        std::array<id<MTLBuffer>,16> retired{};
        std::size_t count=0,released=0;
        const std::lock_guard lock(mutex);
        if(++epoch<=keep)return;
        for(auto it=buckets.begin();it!=buckets.end();){
            auto& bucket=it->second;
            auto& slots=bucket.slots;
            std::size_t n=0;
            while(n<slots.size() && epoch-slots[n].epoch>keep && count<retired.size() && released<(std::size_t{8}<<20)){
                retired[count++]=std::move(slots[n++].buffer);
                released+=it->first;
            }
            if(n)slots.erase(slots.begin(),slots.begin()+static_cast<std::ptrdiff_t>(n));
            if(slots.empty() && epoch-bucket.touched>keep)it=buckets.erase(it);
            else ++it;
            if(count==retired.size() || released>=(std::size_t{8}<<20))break;
        }
        entries-=count;bytes-=released;expired+=count;expired_bytes+=released;
    }
    std::string statistics(){
        const std::lock_guard lock(mutex);
        return " metal_buffer_pool_hits="+std::to_string(hits)+" metal_buffer_pool_misses="+std::to_string(misses)+
            " metal_buffer_pool_puts="+std::to_string(puts)+" metal_buffer_pool_drops="+std::to_string(drops)+
            " metal_buffer_pool_bytes="+std::to_string(bytes)+" metal_buffer_pool_entries="+std::to_string(entries)+
            " metal_buffer_pool_expired="+std::to_string(expired)+" metal_buffer_pool_expired_bytes="+std::to_string(expired_bytes);
    }
};
