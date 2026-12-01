// 各 WDDM 佇列有獨立的 Metal 命令佇列。取得可用的命令緩衝區可能等待，
// 因此提交在各自的串列工作佇列中進行，客體仍可從其他內容或 CPU 發出訊號。
struct MetalKmtStorage {
    id<MTLCommandQueue> queue;
    dispatch_queue_t submission;
    id<MTLBuffer> buffer;
    std::shared_ptr<GpuMemoryReservation> reservation;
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
        if(padding>range.storage.size()-start-length || length+padding>device.maxBufferLength)return {};
        // 已提交的命令仍可持有 buffer；等 Metal 放棄最後一份參考再解除頁鎖。
        id<MTLBuffer> buffer=[device newBufferWithBytesNoCopy:range.storage.data()+start length:length+padding
                        options:MTLResourceStorageModeShared deallocator:^(void*,NSUInteger){(void)page_owner;}];
        if(!buffer)return {};
        [result->buffers addObject:buffer];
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

class MetalKmtGate final : public KmtQueueGate {
    id<MTLSharedEvent> event_;
public:
    explicit MetalKmtGate(id<MTLSharedEvent> event):event_(event){}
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
KmtQueuePacket enqueue_kmt_barrier(std::span<const std::shared_ptr<void>> queues,bool at_submission,
                                  std::span<const int> ranks){@autoreleasepool{
    if(queues.empty() || (!ranks.empty() && queues.size()!=ranks.size()))return {};
    const auto first=std::static_pointer_cast<MetalKmtStorage>(queues.front());
    id<MTLSharedEvent> event=[first->queue.device newSharedEvent];
    if(!event)return {};
    auto gate=std::make_shared<MetalKmtGate>(event);
    auto reached=std::make_shared<std::atomic<bool>>(false);
    auto failed=std::make_shared<std::atomic<bool>>(false);
    auto remaining=std::make_shared<std::atomic<std::size_t>>(queues.size());
    for(std::size_t i=0;i<queues.size();++i){
        auto storage=std::static_pointer_cast<MetalKmtStorage>(queues[i]);
        id<MTLCommandQueue> queue=storage->queue;
        dispatch_async(storage->submission,kmt_submission_block(ranks.empty()?0:ranks[i],^{@autoreleasepool{
            id<MTLCommandBuffer> arrival=[queue commandBuffer];
            id<MTLCommandBuffer> barrier=[queue commandBuffer];
            const auto arrive=^(bool success){
                if(!success)failed->store(true,std::memory_order_release);
                if(remaining->fetch_sub(1,std::memory_order_acq_rel)==1)
                    reached->store(true,std::memory_order_release);
            };
            if(!arrival || !barrier){arrive(false);return;}
            [barrier encodeWaitForEvent:event value:1];
            if(at_submission)[arrival addScheduledHandler:^(id<MTLCommandBuffer> scheduled){arrive(scheduled.status!=MTLCommandBufferStatusError);}];
            else [arrival addCompletedHandler:^(id<MTLCommandBuffer> completed){arrive(completed.status==MTLCommandBufferStatusCompleted);}];
            [arrival commit];
            [barrier commit];
        }}));
    }
    return {std::move(reached),std::move(failed),std::move(gate)};
}}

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
KmtCommandContext make_kmt_command_context(std::size_t bytes){@autoreleasepool{
    id<MTLDevice> device=MTLCreateSystemDefaultDevice();
    if(!device)return {};
    auto storage=std::make_shared<MetalKmtStorage>();
    storage->queue=[device newCommandQueue];
    storage->submission=dispatch_queue_create("AppleJuice.WDDM",DISPATCH_QUEUE_SERIAL);
    if(!storage->queue || !storage->submission)throw std::bad_alloc();
    return kmt_storage(storage,device,bytes);
}}
