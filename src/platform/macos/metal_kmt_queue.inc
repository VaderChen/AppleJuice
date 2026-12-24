struct MetalKmtFenceLogs {
    KmtCommandContext storage;
    MetalTimestampPool samples;
    std::mutex mutex;
    std::array<std::uint64_t,2> last_end{};

    void publish(std::span<const KmtFenceLogPoint> points,bool signal,std::uint64_t observed,std::uint64_t end){
        const std::lock_guard lock(mutex);
        auto& last=last_end[signal];
        if(end){end=std::max(end,last);last=end;}
        auto* target=reinterpret_cast<kmt_fence_log::Buffer*>(storage.memory.data()+(signal?kmt_fence_log::buffer_bytes:0));
        target->append(points,signal,observed,end);
    }
};

// 各 WDDM 佇列有獨立的 Metal 命令佇列。取得可用的命令緩衝區可能等待，
// 因此提交在各自的串列工作佇列中進行，客體仍可從其他內容或 CPU 發出訊號。
struct MetalKmtStorage {
    id<MTLCommandQueue> queue;
    dispatch_queue_t submission;
    id<MTLBuffer> buffer;
    std::shared_ptr<GpuMemoryReservation> reservation;
    std::shared_ptr<MetalKmtFenceLogs> fence_logs;
};

struct MetalKmtResidency {
    NSMutableArray<id<MTLBuffer>>* buffers=[NSMutableArray new];
    id set;
    ~MetalKmtResidency(){
        if(@available(macOS 15.0,*))[(id<MTLResidencySet>)set endResidency];
    }
};

std::shared_ptr<void> make_kmt_resident_buffers(std::span<const KmtPageRange> ranges,std::shared_ptr<const void> page_owner){@autoreleasepool{
    id<MTLDevice> device=MTLCreateSystemDefaultDevice();
    if(!device || ranges.empty())return {};
    const auto page=NSPageSize();
    auto result=std::make_shared<MetalKmtResidency>();
    for(const auto& range:ranges){
        if(!range.length || range.offset>range.storage.size() || range.length>range.storage.size()-range.offset)return {};
        const auto base=reinterpret_cast<std::uintptr_t>(range.storage.data());
        const auto prefix=(base+range.offset)%page;
        if(prefix>range.offset)return {};
        const auto start=range.offset-prefix;
        const auto length=range.length+prefix;
        const auto padding=(page-length%page)%page;
        if(padding>range.storage.size()-start-length)return {};
        auto* data=range.storage.data()+start;
        auto remaining=length+padding;
        while(remaining){
            const auto bytes=metal_buffer_span(data,std::min(remaining,device.maxBufferLength),page);
            if(!bytes)return {};
            // 每一段都保留原頁鎖，包含先前已交給命令佇列的緩衝。
            id<MTLBuffer> buffer=[device newBufferWithBytesNoCopy:data length:bytes
                            options:MTLResourceStorageModeShared deallocator:^(void*,NSUInteger){(void)page_owner;}];
            if(!buffer)return {};
            [result->buffers addObject:buffer];
            data+=bytes;
            remaining-=bytes;
        }
    }
    if(@available(macOS 15.0,*)){
        MTLResidencySetDescriptor* desc=[MTLResidencySetDescriptor new];
        desc.label=@"AppleJuice WDDM";desc.initialCapacity=result->buffers.count;
        NSError* error=nil;
        id<MTLResidencySet> set=[device newResidencySetWithDescriptor:desc error:&error];
        if(set){
            for(id<MTLBuffer> buffer in result->buffers)[set addAllocation:buffer];
            [set commit];[set requestResidency];result->set=set;
        }
    }
    return result;
}}

struct MetalKmtLogStatus {
    std::atomic<bool> completed{},stalled{};
};
class MetalKmtGate final : public KmtQueueGate {
    id<MTLSharedEvent> event_;
public:
    MetalKmtGate(id<MTLSharedEvent> event,std::shared_ptr<MetalKmtLogStatus> log):event_(event),log(std::move(log)){}
    std::shared_ptr<MetalKmtLogStatus> log;
    void open() noexcept override {
        if(event_.signaledValue<1)event_.signaledValue=1;
    }
    ~MetalKmtGate() override {open();}
};

static dispatch_block_t kmt_submission_block(int rank,dispatch_block_t work){
    if(!rank)return work;
    const auto qos=rank<=-16?QOS_CLASS_BACKGROUND:rank<0?QOS_CLASS_UTILITY:
                   rank<32?QOS_CLASS_USER_INITIATED:QOS_CLASS_USER_INTERACTIVE;
    const int top=rank<=-16?-16:rank<0?-1:rank<32?16:46;
    return dispatch_block_create_with_qos_class(DISPATCH_BLOCK_ENFORCE_QOS_CLASS,qos,
                                               std::clamp(rank-top,-15,0),work);
}
std::optional<bool> kmt_queue_event_support(){@autoreleasepool{
    id<MTLDevice> device=MTLCreateSystemDefaultDevice();
    return device && [device newSharedEvent] && [device newCommandQueue];
}}
static MetalTimestampSample try_kmt_timestamp(id<MTLCommandBuffer> command,MetalTimestampPool& pool)noexcept{
    try{return metal_timestamp_encode(command.device,command,&pool);}
    catch(const std::exception&){return {};}
}
static std::uint64_t kmt_timestamp_value(const MetalTimestampSample& sample)noexcept{
    if(!sample.samples)return 0;
    try{return metal_timestamp_resolve(sample.samples,sample.index).ticks;}
    catch(const std::exception&){return 0;}
}
KmtQueuePacket enqueue_kmt_fence_barrier(std::span<const std::shared_ptr<void>> queues,bool at_submission,
    std::span<const int> ranks,bool signal,std::span<const KmtFenceLogPoint> points){@autoreleasepool{
    if(queues.empty() || (!ranks.empty() && queues.size()!=ranks.size()))return {};
    const auto first=std::static_pointer_cast<MetalKmtStorage>(queues.front());
    id<MTLSharedEvent> event=[first->queue.device newSharedEvent];
    if(!event)return {};
    const auto log=points.empty()?nullptr:std::make_shared<MetalKmtLogStatus>();
    const auto operations=points.empty()?nullptr:std::make_shared<const std::vector<KmtFenceLogPoint>>(points.begin(),points.end());
    auto gate=std::make_shared<MetalKmtGate>(event,log);
    auto arrivals=std::make_shared<MetalKmtArrivals>(queues.size());
    for(std::size_t i=0;i<queues.size();++i){
        auto storage=std::static_pointer_cast<MetalKmtStorage>(queues[i]);
        id<MTLCommandQueue> queue=storage->queue;
        const auto logs=log?std::atomic_load_explicit(&storage->fence_logs,std::memory_order_acquire):nullptr;
        const auto observed=logs && !signal?std::make_shared<std::atomic<std::uint64_t>>(0):nullptr;
        dispatch_async(storage->submission,kmt_submission_block(ranks.empty()?0:ranks[i],^{@autoreleasepool{
            id<MTLCommandBuffer> arrival=[queue commandBuffer];
            id<MTLCommandBuffer> barrier=[queue commandBuffer];
            if(!arrival || !barrier){arrivals->arrive(false);return;}
            [barrier encodeWaitForEvent:event value:1];
            const auto arrival_sample=observed?try_kmt_timestamp(arrival,logs->samples):MetalTimestampSample{};
            if(logs){
                const auto end=try_kmt_timestamp(barrier,logs->samples);
                [barrier addCompletedHandler:^(id<MTLCommandBuffer> completed){
                    if(completed.status!=MTLCommandBufferStatusCompleted || !log->completed.load(std::memory_order_acquire))return;
                    const auto start=observed && log->stalled.load(std::memory_order_acquire)?observed->load(std::memory_order_acquire):0;
                    logs->publish(*operations,signal,start,kmt_timestamp_value(end));
                }];
            }
            if(at_submission)[arrival addScheduledHandler:^(id<MTLCommandBuffer> scheduled){arrivals->arrive(scheduled.status!=MTLCommandBufferStatusError);}];
            else [arrival addCompletedHandler:^(id<MTLCommandBuffer> completed){
                const bool ok=completed.status==MTLCommandBufferStatusCompleted;
                if(ok && observed)observed->store(kmt_timestamp_value(arrival_sample),std::memory_order_release);
                arrivals->arrive(ok);
            }];
            [arrival commit];
            [barrier commit];
        }}));
    }
    return {{arrivals,&arrivals->reached},{arrivals,&arrivals->failed},std::move(gate)};
}}
KmtQueuePacket enqueue_kmt_barrier(std::span<const std::shared_ptr<void>> queues,bool at_submission,std::span<const int> ranks){
    return enqueue_kmt_fence_barrier(queues,at_submission,ranks,false,{});
}
void mark_kmt_fence_log(const KmtQueuePacket& packet,bool completed)noexcept{
    const auto* gate=dynamic_cast<const MetalKmtGate*>(packet.gate.get());
    if(!gate || !gate->log)return;
    (completed?gate->log->completed:gate->log->stalled).store(true,std::memory_order_release);
}

static KmtCommandContext kmt_storage(const std::shared_ptr<MetalKmtStorage>& storage,id<MTLDevice> device,std::size_t bytes){
    if(!bytes)return {storage,{},0};
    storage->reservation=reserve_gpu_memory(bytes);
    storage->buffer=[device newBufferWithLength:bytes options:MTLResourceStorageModeShared];
    if(!storage->buffer || !storage->buffer.contents)throw std::bad_alloc();
    return {storage,{static_cast<std::uint8_t*>(storage->buffer.contents),bytes},storage->reservation->address()};
}
KmtCommandContext make_kmt_fence_storage(std::size_t bytes){@autoreleasepool{
    id<MTLDevice> device=MTLCreateSystemDefaultDevice();
    return device?kmt_storage(std::make_shared<MetalKmtStorage>(),device,bytes):KmtCommandContext{};
}}
std::optional<KmtFenceLogDetails> kmt_fence_log_details(const std::shared_ptr<void>& queue){@autoreleasepool{
    const auto storage=std::static_pointer_cast<MetalKmtStorage>(queue);
    if(!storage || !storage->queue)return {};
    auto logs=std::atomic_load_explicit(&storage->fence_logs,std::memory_order_acquire);
    if(!logs){
        if(!metal_timestamp_supported(storage->queue.device))return {};
        auto pending=std::make_shared<MetalKmtFenceLogs>();
        pending->storage=kmt_storage(std::make_shared<MetalKmtStorage>(),storage->queue.device,2*kmt_fence_log::buffer_bytes);
        auto* raw=pending->storage.memory.data();
        std::construct_at(reinterpret_cast<kmt_fence_log::Buffer*>(raw))->initialize(false);
        std::construct_at(reinterpret_cast<kmt_fence_log::Buffer*>(raw+kmt_fence_log::buffer_bytes))->initialize(true);
        if(!bind_native_gpu_virtual_storage(pending->storage.gpu_address,pending->storage.memory.size(),
                                            std::shared_ptr<const void>(pending,raw)))return {};
        if(std::atomic_compare_exchange_strong_explicit(&storage->fence_logs,&logs,pending,std::memory_order_acq_rel,std::memory_order_acquire))
            logs=std::move(pending);
    }
    const auto address=logs->storage.gpu_address;
    return KmtFenceLogDetails{kmt_fence_log::entry_count,kmt_fence_log::entry_count,address,address+kmt_fence_log::buffer_bytes};
}}
bool kmt_fence_log_enabled(const std::shared_ptr<void>& queue){
    const auto storage=std::static_pointer_cast<MetalKmtStorage>(queue);
    return storage && std::atomic_load_explicit(&storage->fence_logs,std::memory_order_acquire)!=nullptr;
}
KmtCommandContext make_kmt_command_context(std::size_t bytes){@autoreleasepool{
    id<MTLDevice> device=MTLCreateSystemDefaultDevice();
    if(!device)return {};
    auto storage=std::make_shared<MetalKmtStorage>();
    storage->queue=[device newCommandQueue];
    storage->submission=dispatch_queue_create("AppleJuice.WDDM",DISPATCH_QUEUE_SERIAL);
    if(!storage->queue || !storage->submission)throw std::bad_alloc();
    return kmt_storage(storage,device,bytes);
}}
