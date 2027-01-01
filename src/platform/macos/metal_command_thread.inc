// D3D11 立即 context 的 Metal 命令執行緒：繪製、運算、寫入、複製與清除依序排入專用宿主執行緒，客體執行緒
// 不必等 Metal 編碼完成即可繼續處理下一批狀態與客體程式碼；查詢用的 fence、時間戳與非等待提交也依序排入。
// 讀回、呈現、交接及等待提交先等佇列清空，再於呼叫端執行緒同步執行。
// 獨立 DXBC 著色器建立沿用背景轉譯的鎖與快取。背景編碼例外延到下一次同步時在呼叫端拋出。
// graphics_*_retained 只保留參照：呼叫端保證參照內容在下一次 graphics_sync() 前不變（D3D11 繪製狀態快取）。
// 依序完成時設定的 fence 中繼旗標：命令執行緒處理到 fence 時才掛到當下 command buffer 的完成回呼。
struct MetalFenceRelays {
    std::mutex mutex;bool fired{};std::vector<std::shared_ptr<std::atomic<bool>>> items;
    void fire(){std::lock_guard lock(mutex);fired=true;for(auto& item:items)item->store(true,std::memory_order_release);items.clear();}
    void attach(std::shared_ptr<std::atomic<bool>> relay){std::lock_guard lock(mutex);if(fired)relay->store(true,std::memory_order_release);else items.push_back(std::move(relay));}
};
void metal_fence_relay(NativeOpenGlContext&,std::shared_ptr<std::atomic<bool>>,bool flush);
void metal_timestamp_relay(NativeOpenGlContext&,const std::shared_ptr<GraphicsTimestampFuture>&);
// 只讀資源描述的資格判斷（定義於 metal_programmable.inc／metal_unordered_clear.inc）：代理據此在呼叫端回傳結果並非同步排入。
bool metal_copy_buffer_texture_eligible(const GraphicsView&,const GraphicsView&,std::uint64_t,std::uint32_t,std::uint32_t,const std::array<std::uint32_t,6>&);
bool metal_unordered_clear_pattern(const GraphicsView&,const std::array<std::uint32_t,4>&,bool,std::array<std::uint8_t,16>&,unsigned&);
// 上傳通道（定義於 opengl_metal.mm）：landed 在編碼執行緒登記目的緩衝已由 GPU 寫入；pending 為尚未完成的最後一批序號（0 表示沒有）；order 讓之後的命令緩衝等到該批。
void metal_uploads_landed(NativeOpenGlContext&,std::span<const std::shared_ptr<GraphicsResource>>);
std::uint64_t metal_upload_pending(NativeOpenGlContext&);
void metal_upload_order(NativeOpenGlContext&,std::uint64_t);
bool metal_indirect_count_shapes(std::span<const GraphicsIndirectCountMask>,const GraphicsResource*);
bool metal_occlusion_resolve_shape(std::span<const GraphicsOcclusionQuery>,const GraphicsResource*,std::uint64_t);
bool metal_predicate_shape(const GraphicsResource*,std::uint32_t,const GraphicsResource*);
bool metal_predicated_write_shape(const GraphicsPredicatedWrite&,const GraphicsResource*);
bool metal_predicated_clear(const GraphicsView&,const std::array<std::uint32_t,4>&,bool,GraphicsPredicatedWrite&);
// 已在共用切片上的常數緩衝的寫入快路徑（定義於 metal_programmable.inc）；回傳否表示要走一般寫入。
bool metal_write_resident_constant(NativeOpenGlContext&,GraphicsResource&,std::span<const std::uint8_t>,std::uint32_t first,std::uint32_t count,bool in_place);
// 排入端直接寫入切片（見 MetalConstantLoans）：備妥借出的區塊、收回寫滿的區塊、採用切片。都只由命令執行緒呼叫。
std::shared_ptr<MetalConstantChunk> metal_lend_constant_chunk(NativeOpenGlContext&);
void metal_close_constant_chunk(NativeOpenGlContext&,std::shared_ptr<MetalConstantChunk>);
bool metal_adopt_constant_slice(NativeOpenGlContext&,GraphicsResource&,const std::shared_ptr<MetalConstantChunk>&,std::uint32_t at);
class MetalCommandThread final:public NativeOpenGlContext {
public:
    explicit MetalCommandThread(std::shared_ptr<NativeOpenGlContext> inner,std::function<void(const std::string&)> on_error={}):
        inner_(std::move(inner)),on_error_(std::move(on_error)) {
        worker_=std::thread([this]{run();});
    }
    ~MetalCommandThread() override {
        stop_requested_.store(true,std::memory_order_release);
        {std::lock_guard lock(mutex_);stopping_=true;}
        cv_.notify_all();worker_.join();
    }
    NativeOpenGlContext& inner() noexcept {return *inner_;}
    std::uint64_t graphics_ticket()const override {return queued_.load(std::memory_order_acquire);}
    void graphics_sync() override {sync_through(queued_.load(std::memory_order_acquire),full_waits_);}
    // 序號 0 不等待，只取回命令執行緒延後的例外。
    void graphics_sync_until(std::uint64_t ticket) override {sync_through(ticket,until_waits_);}
    bool graphics_reached(std::uint64_t ticket)const noexcept override {return on_worker() || completed_.load(std::memory_order_acquire)>=ticket;}
    // park 為否時只短暫自旋，尚未完成就回報否，由呼叫端決定是否繼續排入。
    bool graphics_wait(std::uint64_t ticket,bool park=true) override {
        if(on_worker() || completed_.load(std::memory_order_acquire)>=ticket)return true;
        const EventWaiter hurry{hurry_};
        for(unsigned i=0;i<20000;++i){
            if(completed_.load(std::memory_order_acquire)>=ticket)return true;
            if(compiling_.load(std::memory_order_acquire))return false;
#if defined(__aarch64__)
            __builtin_arm_yield();
#endif
        }
        if(!park)return completed_.load(std::memory_order_acquire)>=ticket;
        // 先取事件序號再看狀態：完成序號與編譯狀態都在遞增事件序號之前發布，不會遺失通知。
        const EventWaiter waiter{event_waiters_};
        for(;;){
            const auto event=events_.load(std::memory_order_acquire);
            if(completed_.load(std::memory_order_seq_cst)>=ticket)return true;
            if(compiling_.load(std::memory_order_acquire))return false;
            events_.wait(event,std::memory_order_acquire);
        }
    }
    // 命令執行緒停在管線或著色器編譯時標記：前端可以繼續排入更後面的繪製，讓等待期間能一併準備它們的管線。只由命令執行緒呼叫。
    static void compiling(NativeOpenGlContext& inner,bool value) noexcept {
        auto* owner=current_instance();if(!owner || owner->inner_.get()!=&inner || owner->compiling_.load(std::memory_order_relaxed)==value)return;
        owner->compiling_.store(value,std::memory_order_release);owner->note_event();
    }
    // 小型緩衝寫入（多半是逐次繪製的常數）：內容直接放在工作裡，只帶資源與範圍，不另外配置內容，也不複製整份 view。
    // 每次繪製前常連續更新數個常數緩衝；佇列最後一筆若仍是還沒取走的寫入批次就附加進去，不再每次各走一筆工作
    //（一次配置、一次完成通知）。批次內依序執行，中間沒有其他工作，順序與逐筆排入相同；票號沿用該批次。
    // X64ARM_METAL_JOIN_WRITES=0 改回一筆工作一次寫入。
    // 單筆上限：整份改寫的常數緩衝多半不超過 4 KiB（D3D11 單一階段可見的上限是 64 KiB），都放進批次；更大的內容仍各自配置。
    // X64ARM_METAL_SMALL_WRITE_BYTES=<位元組>（16～4096）供同引擎對照。
    static constexpr std::size_t small_write_most=4096;
    static std::size_t small_write_bytes(){
        static const std::size_t value=[] {const auto* text=std::getenv("X64ARM_METAL_SMALL_WRITE_BYTES");
            return text && *text?std::clamp<std::size_t>(std::strtoull(text,nullptr,10),16,small_write_most):small_write_most;}();
        return value;
    }
    enum class SmallWriteKind:std::uint8_t {Plain,Discard,Unused,NoOverwrite,Release,Slice}; // Slice：內容已在借出的區塊，first 是位移、count 是長度
    // 每筆的標頭與內容相鄰：多數寫入整筆落在一條快取線，命令執行緒依序讀取一段連續記憶體。
    // 常更新的緩衝由 retained_ 保活，這裡只帶原始指標；owner 非空時由這一筆自己保活（Release 只為了在此時放掉它）。
    struct SmallWrite {std::shared_ptr<GraphicsResource> owner;GraphicsResource* resource{};std::uint32_t first{},count{},size{};SmallWriteKind kind{};};
    struct alignas(128) SmallWriteBatch {
        // 放得下兩筆最大的寫入；整體大小避開 16 KiB 的整數倍，輪流使用的批次才不會全部落在相同的快取組。
        static constexpr unsigned header=(sizeof(SmallWrite)+15U)&~15U,capacity=2*(small_write_most+header)+1024;
        unsigned used{},done{};alignas(16) std::array<std::byte,capacity> storage;
        SmallWriteBatch() noexcept {} // storage 不清零
        SmallWriteBatch(const SmallWriteBatch&)=delete;
        SmallWriteBatch& operator=(const SmallWriteBatch&)=delete;
        ~SmallWriteBatch(){run([](SmallWrite&,std::span<const std::uint8_t>){});}
        static unsigned footprint(std::size_t size) noexcept {return (header+static_cast<unsigned>(size)+15U)&~15U;}
        // 一筆寫入最多另帶一筆 Release。
        bool fits(std::size_t size)const noexcept {return capacity-used>=footprint(size)+footprint(0);}
        void add(SmallWrite&& item,std::span<const std::uint8_t> data) noexcept {
            auto* const at=storage.data()+used;item.size=static_cast<std::uint32_t>(data.size());
            ::new(static_cast<void*>(at)) SmallWrite{std::move(item)};
            if(!data.empty())std::memcpy(at+header,data.data(),data.size());
            used+=footprint(data.size());
        }
        // 依序處理並銷毀每一筆；處理函式不可拋出例外。
        template<class Work> void run(const Work& work) noexcept {
            while(done<used){
                auto* const at=storage.data()+done;auto& item=*std::launder(reinterpret_cast<SmallWrite*>(at));
                done+=footprint(item.size);work(item,std::span<const std::uint8_t>{reinterpret_cast<const std::uint8_t*>(at+header),item.size});
                std::destroy_at(&item);
            }
            used=done=0;
        }
    };
    // 命令執行緒：切片屬於較後面的區塊，表示前面借出的都已寫滿，收回並補上新的。
    void adopt_slice(const SmallWrite& item,std::span<const std::uint8_t> payload){
        MetalConstantChunk* chunk=nullptr;std::memcpy(&chunk,payload.data(),sizeof(chunk));
        bool refill=false;
        while(loans_.lent.front().get()!=chunk){metal_close_constant_chunk(*inner_,std::move(loans_.lent.front()));loans_.lent.pop_front();refill=true;}
        if(!metal_adopt_constant_slice(*inner_,*item.resource,loans_.lent.front(),item.first)){
            GraphicsView target;target.resource=item.resource->shared_from_this();
            inner_->graphics_write_discard(target,std::span<const std::uint8_t>{chunk->bytes+item.first,item.count},0,0);
        }
        if(refill)lend_chunks();
    }
    void lend_chunks(){
        while(loans_.lent.size()<MetalConstantLoans::target){
            auto chunk=metal_lend_constant_chunk(*inner_);if(!chunk)return;
            loans_.lent.push_back(chunk);const auto lock=lock_queue();loans_.ready.push_back(std::move(chunk));
        }
    }
    // 呼叫端持佇列鎖。反覆更新同幾個緩衝時，參照計數會被排入端與命令執行緒輪流加減，每次都要把快取線搶回來；
    // 改由這張表保活，被其他緩衝換下來時才以一筆 Release 依序交給命令執行緒釋放（先前用到它的寫入都排在前面）。
    void append_write(SmallWriteBatch& batch,const std::shared_ptr<GraphicsResource>& resource,std::uint32_t first,std::uint32_t count,std::span<const std::uint8_t> data,SmallWriteKind kind) noexcept {
        SmallWrite item{nullptr,resource.get(),first,count,0,kind};
        // 大緩衝不保活：應用程式釋放後要能立即收回。
        if(resource->desc.width>65536)item.owner=resource;
        else{
            const auto bits=reinterpret_cast<std::uintptr_t>(item.resource);auto& kept=retained_[((bits>>4)^(bits>>12)^(bits>>20))&(retained_.size()-1)];
            if(kept.get()!=item.resource){
                if(kept){batch.add({std::move(kept),nullptr,0,0,0,SmallWriteKind::Release},{});retained_replaced_.store(retained_replaced_.load(std::memory_order_relaxed)+1,std::memory_order_relaxed);}
                kept=resource;
            }
        }
        batch.add(std::move(item),data);
    }
    void perform(const GraphicsView& view,std::span<const std::uint8_t> data,SmallWriteKind kind){
        switch(kind){
        case SmallWriteKind::Plain:inner_->graphics_write(view,data,0,0);break;
        case SmallWriteKind::Discard:inner_->graphics_write_discard(view,data,0,0);break;
        case SmallWriteKind::Unused:inner_->graphics_write_unused(view,data);break;
        case SmallWriteKind::NoOverwrite:inner_->graphics_write_no_overwrite(view,data,0,0);break;
        case SmallWriteKind::Release:case SmallWriteKind::Slice:break;
        }
    }
    bool post_buffer_write(const GraphicsView& view,std::span<const std::uint8_t> data,SmallWriteKind kind,const char* operation=__builtin_FUNCTION()){
        return post_buffer_write(view.resource,view.first,view.count,data,kind,operation);
    }
    bool post_buffer_write(const std::shared_ptr<GraphicsResource>& resource,std::uint32_t first,std::uint32_t count,std::span<const std::uint8_t> data,SmallWriteKind kind,const char* operation=__builtin_FUNCTION()){
        if(!resource || resource->desc.dimension!=1 || data.empty())return false;
        // 常數緩衝的整份改寫：直接寫進借來的共用區塊。
        const auto width=resource->desc.width;
        const bool whole=(kind==SmallWriteKind::Plain || kind==SmallWriteKind::Discard) && resource->desc.bind==4 && !first && (!count || count==width) &&
            data.size()>=width && width>=MetalConstantLoans::smallest() && width<=32768 && !on_worker() && (metal_constant_modes().load(std::memory_order_relaxed)&2U);
        if(!whole && data.size()>small_write_bytes())return false;
        if(on_worker()){note_cross_instance(operation);GraphicsView view;view.resource=resource;view.first=first;view.count=count;perform(view,data,kind);return true;}
        bool wake=false;
        {
            const auto lock=lock_queue();
            MetalConstantChunk* chunk=nullptr;
            // 只在編碼端落後時代寫：搬進冷記憶體的成本落在有空檔的一端。
            if(whole && queue_.size()>=MetalConstantLoans::backlog()){
                const auto [target,at]=loans_.write(data.first(width));
                if(target){chunk=target;first=at;count=width;kind=SmallWriteKind::Slice;data={reinterpret_cast<const std::uint8_t*>(&chunk),sizeof(chunk)};}
            }
            if(!chunk && data.size()>small_write_bytes())return false;
            // 佇列裡有尚未取走的工作時，命令執行緒必定醒著或已被喚醒，附加不必再通知。
            if(join_writes_ && !queue_.empty() && queue_.back().writes && queue_.back().writes->fits(data.size())){
                append_write(*queue_.back().writes,resource,first,count,data,kind);writes_joined_.store(writes_joined_.load(std::memory_order_relaxed)+1,std::memory_order_relaxed);return true;
            }
            std::unique_ptr<SmallWriteBatch> batch;
            if(spare_writes_.empty())batch=std::make_unique<SmallWriteBatch>();
            else{batch=std::move(spare_writes_.back());spare_writes_.pop_back();}
            append_write(*batch,resource,first,count,data,kind);
            // 每個批次順便看一格：只剩這張表持有的緩衝依序釋放。
            if(auto& kept=retained_[retained_sweep_++&(retained_.size()-1)];kept && kept.use_count()==1 && kept.get()!=resource.get())batch->add({std::move(kept),nullptr,0,0,0,SmallWriteKind::Release},{});
            queue_.emplace_back(std::function<void()>{},operation,nullptr,std::move(batch));queued_.store(++submitted_,std::memory_order_release);wake=sleeping_;
        }
        if(wake)cv_.notify_one();
        return true;
    }
    // 非同步：只依呼叫當下的參數，資料在排入時複製。
    void graphics_write(const GraphicsView& view,std::span<const std::uint8_t> data,std::uint32_t row,std::uint32_t image) override {
        if(post_buffer_write(view,data,SmallWriteKind::Plain))return;
        post([this,view,bytes=std::vector<std::uint8_t>(data.begin(),data.end()),row,image]{inner_->graphics_write(view,bytes,row,image);});
    }
    void graphics_write_bytes(const std::shared_ptr<GraphicsResource>& resource,std::span<const std::uint8_t> data,bool discard) override {
        if(!post_buffer_write(resource,0,0,data,discard?SmallWriteKind::Discard:SmallWriteKind::Plain))NativeOpenGlContext::graphics_write_bytes(resource,data,discard);
    }
    void graphics_write_discard(const GraphicsView& view,std::span<const std::uint8_t> data,std::uint32_t row,std::uint32_t image) override {
        if(post_buffer_write(view,data,SmallWriteKind::Discard))return;
        // 大緩衝的整份 DISCARD：在呼叫端直接寫進新 backing，命令執行緒只換手（見 metal_discard_stage）。
        if(const id<MTLBuffer> staged=metal_discard_stage(*inner_,view,data)){post([this,view,staged]{metal_adopt_discard(*inner_,view,staged);});return;}
        post([this,view,bytes=std::vector<std::uint8_t>(data.begin(),data.end()),row,image]{inner_->graphics_write_discard(view,bytes,row,image);});
    }
    void graphics_write_scattered(std::span<const std::uint32_t> indices,std::span<const GraphicsScatter> targets) override {
        std::vector<std::vector<std::uint8_t>> bytes;std::vector<GraphicsScatter> copy(targets.begin(),targets.end());bytes.reserve(copy.size());
        for(auto& target:copy){bytes.emplace_back(target.data.begin(),target.data.end());target.data=bytes.back();}
        post([this,copy=std::move(copy),bytes=std::move(bytes),index=std::vector<std::uint32_t>(indices.begin(),indices.end())]{inner_->graphics_write_scattered(index,copy);});
    }
    void graphics_write_unused(const GraphicsView& view,std::span<const std::uint8_t> data) override {
        if(post_buffer_write(view,data,SmallWriteKind::Unused))return;
        post([this,view,bytes=std::vector<std::uint8_t>(data.begin(),data.end())]{inner_->graphics_write_unused(view,bytes);});
    }
    void graphics_write_no_overwrite(const GraphicsView& view,std::span<const std::uint8_t> data,std::uint32_t row,std::uint32_t image) override {
        if(post_buffer_write(view,data,SmallWriteKind::NoOverwrite))return;
        post([this,view,bytes=std::vector<std::uint8_t>(data.begin(),data.end()),row,image]{inner_->graphics_write_no_overwrite(view,bytes,row,image);});
    }
    void graphics_write_region(const GraphicsView& view,std::span<const std::uint8_t> data,std::uint32_t row,std::uint32_t image,std::array<std::uint32_t,6> region) override {
        post([this,view,bytes=std::vector<std::uint8_t>(data.begin(),data.end()),row,image,region]{inner_->graphics_write_region(view,bytes,row,image,region);});
    }
    void graphics_copy(const GraphicsView& target,const GraphicsView& source,std::array<std::uint32_t,3> offset,std::array<std::uint32_t,6> box) override {
        post([this,target,source,offset,box]{inner_->graphics_copy(target,source,offset,box);});
    }
    // 資格只看資源本身：呼叫端判定後排入，D3D12 串流貼圖的每次上傳不再等編碼執行緒清空。
    bool graphics_copy_buffer_texture(const GraphicsView& texture,const GraphicsView& buffer,std::uint64_t offset,std::uint32_t row,std::uint32_t image,std::array<std::uint32_t,6> box,bool to_texture) override {
        if(!metal_copy_buffer_texture_eligible(texture,buffer,offset,row,image,box))return false;
        post([this,texture,buffer,offset,row,image,box,to_texture]{
            if(!inner_->graphics_copy_buffer_texture(texture,buffer,offset,row,image,box,to_texture))throw std::logic_error("緩衝紋理複製資格與編碼端不一致");});
        return true;
    }
    // 上傳通道自成佇列，不碰編碼狀態，在呼叫端直接提交；只有目的緩衝的狀態標記排到編碼執行緒，早於之後任何使用它的命令。
    bool graphics_upload_accepts(const GraphicsUpload& upload) override {return inner_->graphics_upload_accepts(upload);}
    std::shared_ptr<const std::atomic<bool>> graphics_upload(std::span<const GraphicsUpload> uploads) override {
        auto done=inner_->graphics_upload(uploads);std::vector<std::shared_ptr<GraphicsResource>> buffers;
        for(const auto& upload:uploads)if(upload.target->desc.dimension==1 && (buffers.empty() || buffers.back()!=upload.target))buffers.push_back(upload.target);
        if(!buffers.empty())post([this,buffers=std::move(buffers)]{metal_uploads_landed(*inner_,buffers);});
        return done;
    }
    void graphics_upload_order() override {if(const auto value=metal_upload_pending(*inner_))post([this,value]{metal_upload_order(*inner_,value);});}
    void graphics_resolve(const GraphicsView& target,const GraphicsView& source,std::uint32_t format) override {
        post([this,target,source,format]{inner_->graphics_resolve(target,source,format);});
    }
    bool graphics_temporal_upscale_supported() override {return inner_->graphics_temporal_upscale_supported();}
    void graphics_temporal_upscale(const GraphicsTemporalUpscale& upscale) override {post([this,upscale]{inner_->graphics_temporal_upscale(upscale);});}
    void graphics_temporal_upscale_release(std::uint64_t history) override {post([this,history]{inner_->graphics_temporal_upscale_release(history);});}
    void graphics_clear(const GraphicsView& view,std::array<float,4> color,std::uint32_t flags) override {
        post([this,view,color,flags]{inner_->graphics_clear(view,color,flags);});
    }
    void graphics_clear_rects(const GraphicsView& view,std::array<float,4> color,std::uint32_t flags,std::span<const std::array<std::int32_t,4>> rects) override {
        post([this,view,color,flags,list=std::vector(rects.begin(),rects.end())]{inner_->graphics_clear_rects(view,color,flags,list);});
    }
    void graphics_mips(const GraphicsView& view) override {post([this,view]{inner_->graphics_mips(view);});}
    void graphics_resource_min_lod(const std::shared_ptr<GraphicsResource>& resource,float minimum) override {post([this,resource,minimum]{inner_->graphics_resource_min_lod(resource,minimum);});}
    void graphics_uav_barrier() override {post([this]{inner_->graphics_uav_barrier();});}
    void graphics_transition_barrier() override {post([this]{inner_->graphics_transition_barrier();});}
    void graphics_order_encoders() override {if(!ordered_.exchange(true))post([this]{inner_->graphics_order_encoders();});}
    void graphics_clear_barrier(const std::shared_ptr<GraphicsResource>& resource) override {post([this,resource]{inner_->graphics_clear_barrier(resource);});}
    void graphics_draw(const GraphicsDraw& draw) override {
        auto copy=std::make_shared<const GraphicsDraw>(draw);post([this,copy]{inner_->graphics_draw(*copy);},copy.get());
    }
    void graphics_draw_retained(const GraphicsDraw& draw) override {post([this,&draw]{inner_->graphics_draw(draw);},&draw);}
    // 不可變快照直接排隊（X64ARM_METAL_SHARED_SNAPSHOT=0 改回複製，對照用）。
    static bool shared_snapshots(){static const bool value=[] {const auto* text=std::getenv("X64ARM_METAL_SHARED_SNAPSHOT");return !text || std::string_view(text)!="0";}();return value;}
    void graphics_draw_shared(const std::shared_ptr<const GraphicsDraw>& draw) override {
        if(!shared_snapshots()){graphics_draw(*draw);return;}
        post([this,draw]{inner_->graphics_draw(*draw);},draw.get());
    }
    void graphics_dispatch_shared(const std::shared_ptr<const GraphicsStage>& stage,std::array<std::uint32_t,3> groups) override {
        if(!shared_snapshots()){graphics_dispatch(*stage,groups);return;}
        post([this,stage,groups]{inner_->graphics_dispatch(*stage,groups);});
    }
    void graphics_dispatch_indirect_shared(const std::shared_ptr<const GraphicsStage>& stage,const std::shared_ptr<GraphicsResource>& arguments,std::uint32_t offset) override {
        if(!shared_snapshots()){graphics_dispatch_indirect(*stage,arguments,offset);return;}
        post([this,stage,arguments,offset]{inner_->graphics_dispatch_indirect(*stage,arguments,offset);});
    }
    void graphics_dispatch(const GraphicsStage& stage,std::array<std::uint32_t,3> groups) override {
        auto copy=std::make_shared<const GraphicsStage>(stage);post([this,copy,groups]{inner_->graphics_dispatch(*copy,groups);});
    }
    void graphics_dispatch_retained(const GraphicsStage& stage,std::array<std::uint32_t,3> groups) override {
        post([this,&stage,groups]{inner_->graphics_dispatch(stage,groups);});
    }
    void graphics_dispatch_indirect(const GraphicsStage& stage,const std::shared_ptr<GraphicsResource>& arguments,std::uint32_t offset) override {
        auto copy=std::make_shared<const GraphicsStage>(stage);post([this,copy,arguments,offset]{inner_->graphics_dispatch_indirect(*copy,arguments,offset);});
    }
    // 形狀只看資源描述，在呼叫端核對後才排入；內層同一核對必定成立，之後的間接繪製一定讀到遮罩結果。
    bool graphics_indirect_count_masks(std::span<const GraphicsIndirectCountMask> masks,const std::shared_ptr<GraphicsResource>& target) override {
        if(!metal_indirect_count_shapes(masks,target.get()))return false;
        post([this,copy=std::vector<GraphicsIndirectCountMask>(masks.begin(),masks.end()),target]{
            if(!inner_->graphics_indirect_count_masks(copy,target))throw std::invalid_argument("間接計數遮罩形狀不一致");});
        return true;
    }
    bool graphics_predicate(const std::shared_ptr<GraphicsResource>& source,std::uint32_t offset,bool skip_when_zero,const std::shared_ptr<GraphicsResource>& target) override {
        if(!metal_predicate_shape(source.get(),offset,target.get()))return false;
        post([this,source,offset,skip_when_zero,target]{if(!inner_->graphics_predicate(source,offset,skip_when_zero,target))throw std::invalid_argument("述詞形狀不一致");});
        return true;
    }
    bool graphics_predicated_write(const GraphicsPredicatedWrite& write,const std::shared_ptr<GraphicsResource>& predicate) override {
        if(!metal_predicated_write_shape(write,predicate.get()))return false;
        post([this,write,predicate]{if(!inner_->graphics_predicated_write(write,predicate))throw std::invalid_argument("述詞寫入形狀不一致");});
        return true;
    }
    bool graphics_predicated_clear_unordered(const GraphicsView& view,std::array<std::uint32_t,4> values,bool floating,const std::shared_ptr<GraphicsResource>& predicate) override {
        GraphicsPredicatedWrite write;return metal_predicated_clear(view,values,floating,write) && graphics_predicated_write(write,predicate);
    }
    bool graphics_resolve_occlusion(std::span<const GraphicsOcclusionQuery> queries,const std::shared_ptr<GraphicsResource>& destination,std::uint64_t offset,bool binary) override {
        if(!metal_occlusion_resolve_shape(queries,destination.get(),offset))return false;
        post([this,copy=std::vector<GraphicsOcclusionQuery>(queries.begin(),queries.end()),destination,offset,binary]{
            if(!inner_->graphics_resolve_occlusion(copy,destination,offset,binary))throw std::invalid_argument("遮擋查詢解析形狀不一致");});
        return true;
    }
    // 其餘方法：先等佇列清空，再同步轉交。
    bool fixed_vertex_supported()const noexcept override {return inner_->fixed_vertex_supported();}
    void graphics_fixed_targets(const GraphicsView& color,const GraphicsView& depth) override {graphics_sync();inner_->graphics_fixed_targets(color,depth);}
    bool graphics_fixed_texture(const GraphicsView& view) override {graphics_sync();return inner_->graphics_fixed_texture(view);}
    bool graphics_fixed_sampler(const std::shared_ptr<GraphicsSampler>& sampler) override {graphics_sync();return inner_->graphics_fixed_sampler(sampler);}
    void graphics_fixed_stencil(const std::array<std::uint32_t,12>& state) override {graphics_sync();inner_->graphics_fixed_stencil(state);}
    void graphics_fixed_draw(const FixedGraphicsDraw& draw) override {graphics_sync();inner_->graphics_fixed_draw(draw);}
    void graphics_fixed_visibility(const std::shared_ptr<GraphicsResource>& resource,std::uint32_t offset) override {graphics_sync();inner_->graphics_fixed_visibility(resource,offset);}
    // 建立資源只配置新的 Metal 物件（GPU 記憶體額度有自己的鎖），不碰編碼狀態，不必等佇列清空。額度不足時才補救：非等待提交排入後，已完成批次的回收
    // 在命令執行緒稍後才執行，這裡先排空佇列（放掉工作持有的資源），再提交一次回收已完成批次，然後重試；仍失敗才讓 bad_alloc 往外傳。
    std::shared_ptr<GraphicsResource> graphics_resource(const GraphicsResourceDesc& desc) override {
        try{return inner_->graphics_resource(desc);}
        catch(const std::bad_alloc&){graphics_sync();inner_->graphics_flush(false);return inner_->graphics_resource(desc);}
    }
    void graphics_post(std::function<void(NativeGraphics&)> task) override {post([this,task=std::move(task)]{task(*inner_);});}
    // 零複製緩衝別名與 graphics_resource 相同只建立新的 Metal 物件，不碰編碼狀態，不必等佇列清空（電馭判客 CreateCommittedResource1
    // 原本每次在協調者上等編碼執行緒排空，約 0.3 ms）。
    std::shared_ptr<GraphicsResource> graphics_buffer_alias(std::shared_ptr<void> owner,std::span<std::uint8_t> bytes) override {return inner_->graphics_buffer_alias(std::move(owner),bytes);}
    bool graphics_adopt_alias(const GraphicsView& view,const std::shared_ptr<GraphicsResource>& alias,std::shared_ptr<void> lease) override {
        if(!lease || !metal_alias_adoptable(view,alias))return false;
        post([this,view,alias,lease=std::move(lease)]{inner_->graphics_adopt_alias(view,alias,lease);});return true;
    }
    // heap 與 placed 資源同樣只建立 Metal 物件（heap 內部自行加鎖），不碰編碼狀態。
    std::shared_ptr<GraphicsHeap> graphics_heap(std::uint64_t size,bool zeroed) override {return inner_->graphics_heap(size,zeroed);}
    std::shared_ptr<GraphicsResource> graphics_resource_placed(const GraphicsResourceDesc& desc,const std::shared_ptr<GraphicsHeap>& heap,std::uint64_t offset) override {return inner_->graphics_resource_placed(desc,heap,offset);}
    bool graphics_tiled_supported() override {return inner_->graphics_tiled_supported();}
    bool graphics_typed_uav_load_supported() override {return inner_->graphics_typed_uav_load_supported();}
    bool graphics_rasterizer_ordered_supported() override {return inner_->graphics_rasterizer_ordered_supported();}
    bool graphics_stencil_ref_supported() override {return inner_->graphics_stencil_ref_supported();}
    MeshSupport graphics_mesh_support()const noexcept override {return inner_->graphics_mesh_support();}
    bool graphics_atomic64_supported() override {return inner_->graphics_atomic64_supported();}
    std::shared_ptr<GraphicsResource> graphics_resource_reserved(const GraphicsResourceDesc& desc,std::uint64_t length) override {return inner_->graphics_resource_reserved(desc,length);}
    GraphicsTiling graphics_resource_tiling(const std::shared_ptr<GraphicsResource>& resource) override {return inner_->graphics_resource_tiling(resource);}
    // 對映更新與命令錄製同序：排在之前張貼的繪製／複製之後，於命令執行緒提交。
    void graphics_update_tile_mappings(const std::shared_ptr<GraphicsResource>& resource,const std::shared_ptr<GraphicsHeap>& heap,std::vector<GraphicsTileMapping> operations) override {
        post([this,resource,heap,operations=std::move(operations)]() mutable {inner_->graphics_update_tile_mappings(resource,heap,std::move(operations));});
    }
    void graphics_tile_alias_copy(const std::shared_ptr<GraphicsResource>& target,std::uint32_t target_tile,const std::shared_ptr<GraphicsResource>& source,std::uint32_t source_tile) override {
        post([this,target,target_tile,source,source_tile]{inner_->graphics_tile_alias_copy(target,target_tile,source,source_tile);});
    }
    bool graphics_tile_pages_supported(std::uint64_t length) override {return inner_->graphics_tile_pages_supported(length);}
    std::shared_ptr<GraphicsResource> graphics_tile_buffer(std::shared_ptr<void> owner,std::span<std::uint8_t> bytes,std::uint32_t width) override {return inner_->graphics_tile_buffer(std::move(owner),bytes,width);}
    void graphics_tile_buffer_replaced(const std::shared_ptr<GraphicsResource>& current,const std::shared_ptr<GraphicsResource>& previous) override {
        post([this,current,previous]{inner_->graphics_tile_buffer_replaced(current,previous);});
    }
    GraphicsResourceAllocation graphics_resource_allocation(const GraphicsResourceDesc& desc) override {return inner_->graphics_resource_allocation(desc);}
    void graphics_submission_depth(std::uint32_t depth) override {graphics_sync();inner_->graphics_submission_depth(depth);}
    static bool direct_capability_queries(){
        static const bool enabled=[] {
            const auto* value=std::getenv("X64ARM_METAL_DIRECT_CAPS");
            return !value || std::string_view(value)!="0";
        }();
        return enabled;
    }
    // 格式與取樣能力只讀固定映射表與 MTLDevice，不依賴已排入的命令。
    bool graphics_samples_supported(std::uint32_t format,std::uint32_t samples) override {
        if(!direct_capability_queries())graphics_sync();
        return inner_->graphics_samples_supported(format,samples);
    }
    bool graphics_vertex_format_supported(std::uint32_t format) override {
        if(!direct_capability_queries())graphics_sync();
        return inner_->graphics_vertex_format_supported(format);
    }
    std::shared_ptr<GraphicsShader> graphics_legacy_shader_variant(std::uint32_t stage,std::span<const std::uint8_t> bytes,std::uint32_t shadow_samplers) override {
        graphics_sync();return inner_->graphics_legacy_shader_variant(stage,bytes,shadow_samplers);
    }
    std::shared_ptr<GraphicsShader> graphics_shader_static_samplers(std::uint32_t stage,std::span<const std::uint8_t> bytes,std::span<const GraphicsStaticSampler> statics) override {
        graphics_sync();return inner_->graphics_shader_static_samplers(stage,bytes,statics);
    }
    std::shared_ptr<GraphicsShader> graphics_shader(std::uint32_t stage,std::span<const std::uint8_t> bytes) override {
        // 建立 DXBC／DXIL 只讀 bytecode 與裝置，和背景 prefetch 共用具備同步保護的入口。
        // 私有複本還會讀取繪圖執行緒更新的函式狀態，仍由下方 graphics_shader_private 等編碼完成。
        static const bool independent=[] {
            const auto* value=std::getenv("X64ARM_METAL_INDEPENDENT_SHADER");
            return !value || std::string_view(value)!="0";
        }();
        if(!independent || !metal_independent_shader(stage,bytes))graphics_sync();
        return inner_->graphics_shader(stage,bytes);
    }
    std::shared_ptr<GraphicsShader> graphics_shader_private(std::uint32_t stage,std::span<const std::uint8_t> bytes) override {graphics_sync();return inner_->graphics_shader_private(stage,bytes);}
    // 背景編譯只動 MetalGl 自帶鎖的快取與工作表，不碰編碼狀態，不必等命令執行緒排空。
    std::uint64_t graphics_shader_prefetch(std::uint32_t stage,std::span<const std::uint8_t> bytes,
                                           const std::shared_ptr<SharedWake>& wake,bool library) override {
        return inner_->graphics_shader_prefetch(stage,bytes,wake,library);
    }
    bool graphics_shader_ticket_ready(std::uint64_t ticket) override {return inner_->graphics_shader_ticket_ready(ticket);}
    std::vector<std::shared_ptr<GraphicsShader>> graphics_shaders_prepared(std::span<const GraphicsShaderRequest> requests) override {
        return inner_->graphics_shaders_prepared(requests);
    }
    void graphics_warm_pipeline(GraphicsPipelineWarm item) override {
        post([this,shared=std::make_shared<GraphicsPipelineWarm>(std::move(item))]{inner_->graphics_warm_step(shared.get());});
    }
    std::shared_ptr<GraphicsShader> graphics_compute_source(const GraphicsModernShader& shader) override {graphics_sync();return inner_->graphics_compute_source(shader);}
    // 取樣器建立只讀描述、查自帶鎖的取樣器快取並呼叫執行緒安全的 newSamplerStateWithDescriptor，不碰編碼狀態，
    // 不必等命令執行緒排空（UE 每幀建立數個取樣器，原本每次等佇列清空）。X64ARM_METAL_SAMPLER_SYNC=1 恢復同步。
    std::shared_ptr<GraphicsSampler> graphics_sampler(std::span<const std::uint8_t> desc) override {
        static const bool sync=[] {const auto* value=std::getenv("X64ARM_METAL_SAMPLER_SYNC");return value && std::string_view(value)=="1";}();
        if(sync)graphics_sync();
        return inner_->graphics_sampler(desc);
    }
    bool graphics_timestamp_supported()const override {return inner_->graphics_timestamp_supported();}
    GraphicsTimestamp graphics_timestamp() override {graphics_sync();return inner_->graphics_timestamp();}
    // 只讀裝置時鐘，不需等命令佇列。
    std::optional<std::uint64_t> graphics_gpu_clock() override {return inner_->graphics_gpu_clock();}
    // 時間戳查詢（電馭判客每幀數百次）：先回傳未完成的 future，取樣由命令執行緒依序編入，前端不等佇列清空。
    std::shared_ptr<const GraphicsTimestampFuture> graphics_timestamp_future() override {
        auto future=std::make_shared<GraphicsTimestampFuture>();post([this,future]{metal_timestamp_relay(*inner_,future);});return future;
    }
    std::vector<std::uint8_t> graphics_read(const GraphicsView& view) override {graphics_sync();return inner_->graphics_read(view);}
    bool graphics_descriptor(const GraphicsView& view,std::uint32_t type,std::array<std::uint64_t,2>& value,std::shared_ptr<void>& keep) override {graphics_sync();return inner_->graphics_descriptor(view,type,value,keep);}
    // 取樣器旗標是建立時決定的不可變資料，不需等命令佇列。
    std::uint32_t graphics_sampler_flags(const std::shared_ptr<GraphicsSampler>& object) override {return inner_->graphics_sampler_flags(object);}
    // 已完成範圍的 Shared 緩衝不必等命令執行緒排空；其他資源仍同步後讀回。
    std::vector<std::uint8_t> graphics_read_completed(const GraphicsView& view) override {
        if(metal_completed_readable(view.resource))return inner_->graphics_read_completed(view);
        graphics_sync();return inner_->graphics_read(view);
    }
    // UAV 清除：格式相容性只看資源描述，呼叫端判定後排入（後端以 GPU blit 清除，不等目標閒置）。
    bool graphics_clear_unordered(const GraphicsView& view,std::array<std::uint32_t,4> value,bool floating) override {
        std::array<std::uint8_t,16> pattern;unsigned size=0;
        if(!metal_unordered_clear_pattern(view,value,floating,pattern,size))return false;
        post([this,view,value,floating]{if(!inner_->graphics_clear_unordered(view,value,floating))throw std::logic_error("UAV 清除資格與編碼端不一致");});
        return true;
    }
    void graphics_export_frame(const GraphicsView& view,void* destination,std::size_t size,std::uint32_t pitch,std::shared_ptr<void> owner) override {
        graphics_sync();inner_->graphics_export_frame(view,destination,size,pitch,std::move(owner));
    }
    void graphics_present(const GraphicsView& view) override {graphics_sync();inner_->graphics_present(view);}
    bool graphics_present_ready() const noexcept override {return inner_->graphics_present_ready();}
    void graphics_handoff(NativeGraphics& consumer,const GraphicsView& view) override {
        graphics_sync();NativeGraphics* target=&consumer;
        if(auto* proxy=dynamic_cast<MetalCommandThread*>(target)){proxy->graphics_sync();target=&proxy->inner();}
        inner_->graphics_handoff(*target,view);
    }
    // 查詢 End 每幀上百次：不等佇列清空，回傳中繼旗標，由命令執行緒依序掛到當下的 command buffer。
    std::shared_ptr<const std::atomic<bool>> graphics_fence() override {
        auto relay=std::make_shared<std::atomic<bool>>(false);post([this,relay]{metal_fence_relay(*inner_,relay,true);inner_->graphics_warm_step(nullptr);});return relay;
    }
    std::shared_ptr<const std::atomic<bool>> graphics_fence_pending() override {
        auto relay=std::make_shared<std::atomic<bool>>(false);post([this,relay]{metal_fence_relay(*inner_,relay,false);inner_->graphics_warm_step(nullptr);});return relay;
    }
    // 非等待提交（D3D11 Flush／GetData）：依序排在先前的命令之後，不先排空。先前排入的 fence 與時間戳已掛上當下的批次，
    // 這次提交涵蓋它們，完成回呼直接觸發中繼旗標，呼叫端不必等編碼。等待版本維持同步。例外與其他排入工作相同，
    // 延到下一次同步時拋出。需要提交先於返回的呼叫端（共用貼圖的 Flush）自行接著 graphics_sync。
    // X64ARM_METAL_ASYNC_QUERY_FLUSH=0 恢復先排空再於呼叫端提交（同引擎對照）。
    void graphics_wait_resource(const std::shared_ptr<GraphicsResource>& resource) override {graphics_sync();inner_->graphics_wait_resource(resource);}
    void graphics_flush(bool wait) override {
        if(wait || !async_query_flush_){graphics_sync();inner_->graphics_flush(wait);return;}
        post([this]{@autoreleasepool{inner_->graphics_flush(false);inner_->graphics_warm_step(nullptr);}});
    }
    OpenGlShareResult share_objects(NativeOpenGlContext& source) override {
        graphics_sync();NativeOpenGlContext* target=&source;
        if(auto* proxy=dynamic_cast<MetalCommandThread*>(target)){proxy->graphics_sync();target=&proxy->inner();}
        return inner_->share_objects(*target);
    }
    bool copy_state(NativeOpenGlContext& source,std::uint32_t mask) override {
        graphics_sync();NativeOpenGlContext* from=&source;
        if(auto* proxy=dynamic_cast<MetalCommandThread*>(from)){proxy->graphics_sync();from=&proxy->inner();}
        return inner_->copy_state(*from,mask);
    }
    bool programmable()const noexcept override {return inner_->programmable();}
    std::shared_ptr<OpenGlBuffer> buffer_object(std::uint32_t name) override {graphics_sync();return inner_->buffer_object(name);}
    std::shared_ptr<OpenGlBuffer> bound_buffer(std::uint32_t target) override {graphics_sync();return inner_->bound_buffer(target);}
    void bind() override {graphics_sync();inner_->bind();}
    void drawable(void* view,std::uint32_t width,std::uint32_t height) override {graphics_sync();inner_->drawable(view,width,height);}
    bool swap() override {graphics_sync();return inner_->swap();}
    bool swap_interval(std::int32_t interval) override {graphics_sync();return inner_->swap_interval(interval);}
    std::uint64_t execute(GlOperation operation,std::span<const std::uint64_t> args,std::span<const std::uint8_t> data,std::span<std::uint8_t> output) override {
        graphics_sync();return inner_->execute(operation,args,data,output);
    }
    void array(unsigned index,std::int32_t size,std::uint32_t type,std::span<const std::uint8_t> bytes,bool enabled) override {graphics_sync();inner_->array(index,size,type,bytes,enabled);}
    std::string string(std::uint32_t name) override {graphics_sync();return inner_->string(name);}
    OpenGlRendererInfo info()const override {const_cast<MetalCommandThread*>(this)->graphics_sync();return inner_->info();}
    std::string statistics()const override {
        const_cast<MetalCommandThread*>(this)->graphics_sync();
        // 內層字串以換行結尾；欄位接在同一行，換行放回最後。
        auto text=inner_->statistics();while(!text.empty() && (text.back()=='\n' || text.back()==' '))text.pop_back();
        const auto until_count=until_waits_.count.load(std::memory_order_relaxed),until_ns=until_waits_.ns.load(std::memory_order_relaxed);
        const auto full_count=full_waits_.count.load(std::memory_order_relaxed),full_ns=full_waits_.ns.load(std::memory_order_relaxed);
        // metal_command_sync_waits／_wait_ns 維持兩組合計（既有判讀與 D3D12 彙整沿用）；until 是等指定序號（繪製快取、D3D12 繪製池），full 是全排空。
        return text+" metal_command_sync_waits="+std::to_string(until_count+full_count)+
            " metal_command_sync_wait_ns="+std::to_string(until_ns+full_ns)+
            " metal_command_sync_until_waits="+std::to_string(until_count)+" metal_command_sync_until_wait_ns="+std::to_string(until_ns)+
            " metal_command_sync_full_waits="+std::to_string(full_count)+" metal_command_sync_full_wait_ns="+std::to_string(full_ns)+
            " metal_command_busy_ns="+std::to_string(busy_ns_.load(std::memory_order_relaxed))+" metal_command_tasks="+std::to_string(completed_.load(std::memory_order_relaxed))+
            " metal_command_idle_ns="+std::to_string(idle_ns_.load(std::memory_order_relaxed))+" metal_command_batches="+std::to_string(batches_.load(std::memory_order_relaxed))+" metal_command_writes_joined="+std::to_string(writes_joined_.load(std::memory_order_relaxed))+" metal_command_retained_replaced="+std::to_string(retained_replaced_.load(std::memory_order_relaxed))+
            operation_statistics()+"\n";
    }
    std::string capture(const std::filesystem::path& path) override {graphics_sync();return inner_->capture(path);}
    GraphicsView graphics_drawable(bool depth) override {graphics_sync();return inner_->graphics_drawable(depth);}
    // 只在同一命令執行緒內借用。工作仍在佇列內，直至本次呼叫返回才會依序
    // 執行與釋放。不得將快照指標交給非同步編譯的完成回呼。
    // from：目前工作之後第幾筆工作開始看（目前這筆未完成前，位置固定不變）；每筆附上接著要看的位置，供下次續看。
    struct FollowingDraw {const GraphicsDraw* draw;std::size_t next;};
    static unsigned following_draws(NativeOpenGlContext& inner,const std::size_t from,std::span<FollowingDraw> draws){
        auto* owner=current_instance();
        if(!owner || owner->inner_.get()!=&inner || owner->active_batch_.empty())return 0;
        constexpr std::size_t horizon=4096;
        const auto active=owner->active_batch_.size()-1;unsigned count=0;auto at=from;
        for(;at<active && at<horizon && count<draws.size();++at)if(const auto* draw=owner->active_batch_[at+1].draw)draws[count++]={draw,at+1};
        if(at>=active && at<horizon && count<draws.size()){
            std::lock_guard lock(owner->mutex_);
            for(;at-active<owner->queue_.size() && at<horizon && count<draws.size();++at)
                if(const auto* draw=owner->queue_[at-active].draw)draws[count++]={draw,at+1};
        }
        return count;
    }
private:
    static bool& on_worker() noexcept {static thread_local bool value=false;return value;}
    // 目前執行緒所屬的命令執行緒實例（診斷：X64ARM_TRACE_FENCE_RELAY=1 時記錄跨實例內嵌執行）。
    static MetalCommandThread*& current_instance() noexcept {static thread_local MetalCommandThread* value=nullptr;return value;}
    void note_cross_instance(const char* operation) noexcept {
        static const bool trace=std::getenv("X64ARM_TRACE_FENCE_RELAY")!=nullptr;
        if(!trace || current_instance()==this)return;
        static std::atomic<unsigned> lines{};if(lines.fetch_add(1,std::memory_order_relaxed)<200)
            std::fprintf(stderr,"[fence_relay] 跨實例內嵌 operation=%s target=%p from=%p\n",operation?operation:"?",static_cast<void*>(this),static_cast<void*>(current_instance()));
    }
    // 診斷：計時開啟時依工作種類累計次數與執行時間（種類名稱是函式名稱常值，以位址辨識）。只有命令執行緒寫入；
    // 讀取端可能與寫入同時進行，因此逐欄使用 relaxed 原子值。
    struct OperationStat {std::atomic<const char*> name{};std::atomic<std::uint64_t> count{},ns{};};
    std::array<OperationStat,64> operation_stats_;
    void count_operation(const char* name,std::uint64_t ns) noexcept {
        for(auto& entry:operation_stats_){
            const auto* current=entry.name.load(std::memory_order_relaxed);
            if(!current)entry.name.store(current=name,std::memory_order_release);
            if(current!=name)continue;
            entry.count.fetch_add(1,std::memory_order_relaxed);entry.ns.fetch_add(ns,std::memory_order_relaxed);return;
        }
    }
    std::string operation_statistics()const {
        std::string text;
        for(const auto& entry:operation_stats_){
            const auto* name=entry.name.load(std::memory_order_acquire);if(!name)break;
            text+=(text.empty()?" metal_command_operations=":",")+std::string(name)+":"+std::to_string(entry.count.load(std::memory_order_relaxed))+":"+std::to_string(entry.ns.load(std::memory_order_relaxed));
        }
        return text;
    }
    // 統計：需要等待命令執行緒的同步次數與等待時間，依來源分組（隨 statistics 輸出，供判斷客體端是否被編碼速度卡住）。
    // 只在確實要等待時才計數與取時間，不必等待的同步不增加成本。
    struct SyncWaits {std::atomic<std::uint64_t> count{},ns{};};
    void sync_through(std::uint64_t ticket,SyncWaits& waits) {
        if(on_worker()){note_cross_instance("sync");return;}
        const auto target=std::min(ticket,queued_.load(std::memory_order_acquire));
        if(completed_.load(std::memory_order_acquire)<target){
            const auto wait_begin=std::chrono::steady_clock::now();
            struct WaitStat {SyncWaits& waits;std::chrono::steady_clock::time_point begin;
                ~WaitStat(){const auto elapsed=static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now()-begin).count());
                    waits.count.fetch_add(1,std::memory_order_relaxed);waits.ns.fetch_add(elapsed,std::memory_order_relaxed);
                    if(metal_stall_threshold_us() && elapsed/1000>=metal_stall_threshold_us()){
                        // 診斷：附上呼叫位置（相對映像基底，可用 atos 還原），區分是誰在等。
                        std::array<void*,6> frames{};const int depth=::backtrace(frames.data(),static_cast<int>(frames.size()));Dl_info info{};std::string callers;
                        for(int i=1;i<depth;++i)if(::dladdr(frames[static_cast<std::size_t>(i)],&info) && info.dli_fbase){char text[24];
                            std::snprintf(text,sizeof text,"%s0x%llx",callers.empty()?"":",",static_cast<unsigned long long>(static_cast<const char*>(frames[static_cast<std::size_t>(i)])-static_cast<const char*>(info.dli_fbase)));callers+=text;}
                        metal_stall_note("command_sync",elapsed/1000,callers.c_str());
                    }}
            } wait_stat{waits,wait_begin};
            const EventWaiter hurry{hurry_};
            // 繪製編碼通常數微秒內完成：先短暫自旋，避免每次同步都經 futex。
            for(unsigned i=0;i<20000 && completed_.load(std::memory_order_acquire)<target;++i)
#if defined(__aarch64__)
                __builtin_arm_yield();
#else
                ;
#endif
            if(completed_.load(std::memory_order_acquire)<target){
                if(native_ticket_wait_){
                    // 等已發布的完成序號，避免與排入、取出工作共用佇列鎖。
                    const EventWaiter waiter{event_waiters_};
                    for(;;){
                        const auto event=events_.load(std::memory_order_acquire);
                        if(completed_.load(std::memory_order_seq_cst)>=target)break;
                        events_.wait(event,std::memory_order_acquire);
                    }
                }else{
                    std::unique_lock lock(mutex_);++waiting_;
                    idle_cv_.wait(lock,[&]{return completed_.load(std::memory_order_acquire)>=target;});
                    --waiting_;
                }
            }
        }
        if(failed_.load(std::memory_order_acquire)){
            std::exception_ptr error;{std::lock_guard lock(mutex_);error=std::exchange(error_,nullptr);failed_.store(false,std::memory_order_release);}
            if(error)std::rethrow_exception(error);
        }
    }
    struct EventWaiter {
        std::atomic<unsigned>& count;
        explicit EventWaiter(std::atomic<unsigned>& value) noexcept:count(value){count.fetch_add(1,std::memory_order_seq_cst);}
        EventWaiter(const EventWaiter&)=delete;
        EventWaiter& operator=(const EventWaiter&)=delete;
        ~EventWaiter(){count.fetch_sub(1,std::memory_order_release);}
    };
    // 完成序號或編譯狀態改變時遞增並喚醒等待者；只有命令執行緒寫入。
    void note_event() noexcept {events_.store(events_.load(std::memory_order_relaxed)+1,std::memory_order_release);events_.notify_all();}
    // 佇列鎖只保護數十奈秒的存取。排入與取出速度相近時雙方常同時碰到，直接等待會進核心睡眠，喚醒比工作本身久得多；先短暫自旋。
    std::unique_lock<std::mutex> lock_queue(){
        std::unique_lock lock(mutex_,std::defer_lock);
        for(unsigned i=0;i<queue_lock_spin_;++i){
            if(lock.try_lock())return lock;
#if defined(__aarch64__)
            for(unsigned pause=0;pause<8;++pause)__builtin_arm_yield();
#endif
        }
        lock.lock();return lock;
    }
    template<class Task> void post(Task&& task,const GraphicsDraw* draw=nullptr,const char* operation=__builtin_FUNCTION()) {
        if(on_worker()){note_cross_instance(operation);task();return;}
        bool wake=false;
        {const auto lock=lock_queue();queue_.emplace_back(std::forward<Task>(task),operation,draw);queued_.store(++submitted_,std::memory_order_release);wake=sleeping_;}
        if(wake)cv_.notify_one();
    }
    void run() {
        on_worker()=true;current_instance()=this;
#if defined(__APPLE__)
        pthread_setname_np("x64arm.metal.commands");
        // 命令執行緒餵 GPU，與 D3D11 串流執行緒同為 USER_INTERACTIVE（原本繼承建立者的 QoS）；X64ARM_METAL_COMMAND_QOS=0 關閉。
        if(static const bool qos=[] {const auto* value=std::getenv("X64ARM_METAL_COMMAND_QOS");return !value || std::string_view(value)!="0";}();qos)
            (void)pthread_set_qos_class_self_np(QOS_CLASS_USER_INTERACTIVE,0);
#endif
        // 只有這條執行緒會取出工作。鎖內交換兩個佇列，鎖外逐筆執行與解構。
        // 新進工作一律排在本批之後；停止時也要處理完本批及已經排入的下一批。
        auto& batch=active_batch_;
        std::uint64_t completed=0,batches=0;
        std::vector<std::unique_ptr<SmallWriteBatch>> used_writes;used_writes.reserve(spare_write_limit); // 執行完的寫入批次，下次取工作時交回重用。
        for(;;){
            if(batch.empty()){
                auto lock=lock_queue();
                const auto empty_from=queue_.empty()?clock_gettime_nsec_np(CLOCK_UPTIME_RAW):0;
                // 同成品診斷對照專用；正常執行不輪詢空佇列。
                if(legacy_idle_spin_ && queue_.empty()){
                    lock.unlock();
                    for(unsigned i=0;i<200000 && queued_.load(std::memory_order_acquire)==completed && !stop_requested_.load(std::memory_order_acquire);++i)
#if defined(__aarch64__)
                        __builtin_arm_yield();
#else
                        ;
#endif
                    lock.lock();
                }
                // 有時限的閒置自旋：繪製之間客體工作通常只有數微秒到十幾微秒，佇列一空就睡會讓下一次 post 付出
                // notify 系統呼叫（DQ3 主執行緒約 2%），命令執行緒也要再等喚醒延遲。只看已提交序號、不取鎖；
                // 逾時仍回到下方的條件變數等待。X64ARM_METAL_COMMAND_SPIN_US=0 關閉（預設 20 µs）。
                if(idle_spin_ns_ && !legacy_idle_spin_ && queue_.empty() && !stopping_){
                    lock.unlock();
                    const auto deadline=std::chrono::steady_clock::now()+std::chrono::nanoseconds(idle_spin_ns_);
                    for(unsigned i=1;queued_.load(std::memory_order_acquire)==completed && !stop_requested_.load(std::memory_order_acquire);++i){
#if defined(__aarch64__)
                        __builtin_arm_yield();
#endif
                        if(!(i&63U) && std::chrono::steady_clock::now()>=deadline)break;
                    }
                    // 排入端比較慢時，逐件搶走會讓佇列鎖與序號的快取線每筆來回一次，拖慢的正是排入端。看到第一筆後再等一小段時間湊成一批；
                    // 有人在等完成序號就立刻開始。X64ARM_METAL_GATHER_US=0 關閉。
                    static const bool alternate=std::getenv("X64ARM_METAL_GATHER_ALTERNATE")!=nullptr; // 對照用：每 10 秒切換
                    if(gather_ns_ && !(alternate && (clock_gettime_nsec_np(CLOCK_UPTIME_RAW)/10000000000ULL&1U)) && queued_.load(std::memory_order_acquire)!=completed){
                        const auto until=clock_gettime_nsec_np(CLOCK_UPTIME_RAW)+gather_ns_;
                        while(queued_.load(std::memory_order_relaxed)-completed<gather_tasks && !hurry_.load(std::memory_order_relaxed) && !event_waiters_.load(std::memory_order_relaxed) &&
                              !stop_requested_.load(std::memory_order_acquire) && clock_gettime_nsec_np(CLOCK_UPTIME_RAW)<until)
                            for(unsigned pause=0;pause<16;++pause)
#if defined(__aarch64__)
                                asm volatile("isb");
#else
                                ;
#endif
                    }
                    lock=lock_queue(); // 序號在排入端還持鎖時就看得到，直接等待幾乎每次都會睡進核心。
                }
                // 佇列檢查、睡眠標記與 post 的喚醒判定共用 mutex，避免遺失通知。
                // 空佇列直接等待；停止時仍依序完成已排入的命令。
                const auto idle_from=gpu_timeline() && queue_.empty()?gpu_timeline_now():0.0;
                while(queue_.empty() && !stopping_){sleeping_=true;cv_.wait(lock);sleeping_=false;}
                if(idle_from!=0.0)if(const auto until=gpu_timeline_now();until-idle_from>=1e-4)std::fprintf(gpu_timeline(),"Q %p %.6f %.6f\n",static_cast<void*>(this),idle_from,until);
                if(queue_.empty())return;
                batch.swap(queue_);if(empty_from)idle_ns_.store(idle_ns_.load(std::memory_order_relaxed)+clock_gettime_nsec_np(CLOCK_UPTIME_RAW)-empty_from,std::memory_order_relaxed);
                while(!used_writes.empty() && spare_writes_.size()<spare_write_limit){spare_writes_.push_back(std::move(used_writes.back()));used_writes.pop_back();}
                batches_.store(++batches,std::memory_order_relaxed);
                const bool lend=std::exchange(loans_.wanted,false);
                if(lend){lock.unlock();lend_chunks();}
            }
            auto& pending=batch.front();
            const auto operation=pending.operation;
            // 忙碌時間（執行工作，不含等待佇列）：診斷用，只在提交追蹤或繪製計時開啟時量測。
            static const bool timing=std::getenv("X64ARM_TRACE_D3D12_SUBMIT") || std::getenv("X64ARM_TRACE_METAL_DRAW_TIME") || metal_stall_threshold_us();
            const auto task_start=timing || gpu_timeline()?clock_gettime_nsec_np(CLOCK_UPTIME_RAW):0;
            const auto guarded=[this](const auto& work){
                try{work();}
                catch(const std::exception& error){
                    if(on_error_)on_error_(error.what());
                    else{std::lock_guard lock(mutex_);if(!error_)error_=std::current_exception();failed_.store(true,std::memory_order_release);}
                }
                catch(...){
                    if(on_error_)on_error_("未知例外");
                    else{std::lock_guard lock(mutex_);if(!error_)error_=std::current_exception();failed_.store(true,std::memory_order_release);}
                }
            };
            if(pending.writes){
                // 每次寫入的失敗各自回報，不影響同批其他寫入；資源在寫入後立即釋放。
                pending.writes->run([&](SmallWrite& item,std::span<const std::uint8_t> bytes){
                    if(item.kind==SmallWriteKind::Release)return;
                    if(item.kind==SmallWriteKind::Slice){guarded([&]{adopt_slice(item,bytes);});return;}
                    guarded([&]{
                        if(item.kind!=SmallWriteKind::Unused && metal_write_resident_constant(*inner_,*item.resource,bytes,item.first,item.count,item.kind==SmallWriteKind::NoOverwrite))return;
                        GraphicsView target;target.resource=item.resource->shared_from_this();target.first=item.first;target.count=item.count;perform(target,bytes,item.kind);
                    });
                });
                if(used_writes.size()<spare_write_limit)used_writes.push_back(std::move(pending.writes));
            }else guarded(pending.run);
            // 釋放這筆工作保留的物件後才發布票號。仍逐筆喚醒等待快照的呼叫端。
            batch.pop_front();
            if(gpu_timeline())if(const auto until=clock_gettime_nsec_np(CLOCK_UPTIME_RAW);until-task_start>=200000)
                std::fprintf(gpu_timeline(),"K %p %.6f %.6f %s\n",static_cast<void*>(this),static_cast<double>(task_start)*1e-9,static_cast<double>(until)*1e-9,operation?operation:"none");
            if(task_start && timing){const auto spent=clock_gettime_nsec_np(CLOCK_UPTIME_RAW)-task_start;busy_ns_.fetch_add(spent,std::memory_order_relaxed);count_operation(operation?operation:"none",spent);metal_stall_note("encoder_task",spent/1000,operation);}
            // 發布序號後再看有沒有人要睡：等待者先登記再重看序號，兩邊至少有一邊看得到對方。沒有人等時不動事件序號，也不查喚醒表。
            completed_.store(++completed,std::memory_order_seq_cst);
            if(event_waiters_.load(std::memory_order_seq_cst))note_event();
            if(!native_ticket_wait_){std::lock_guard lock(mutex_);if(waiting_)idle_cv_.notify_all();}
        }
    }
    std::shared_ptr<NativeOpenGlContext> inner_;
    std::function<void(const std::string&)> on_error_;
    std::mutex mutex_;std::condition_variable cv_,idle_cv_;
    struct PendingTask {std::function<void()> run;const char* operation{};const GraphicsDraw* draw{};std::unique_ptr<SmallWriteBatch> writes;};
    std::deque<PendingTask> active_batch_;
    std::deque<PendingTask> queue_;
    const bool legacy_idle_spin_=[] {const auto* value=std::getenv("X64ARM_METAL_LEGACY_IDLE_SPIN");return value && std::string_view(value)=="1";}();
    const bool async_query_flush_=[] {const auto* value=std::getenv("X64ARM_METAL_ASYNC_QUERY_FLUSH");return !value || std::string_view(value)!="0";}();
    const bool native_ticket_wait_=[] {const auto* value=std::getenv("X64ARM_METAL_NATIVE_TICKET_WAIT");return !value || std::string_view(value)!="0";}();
    const std::int64_t idle_spin_ns_=[] {const auto* value=std::getenv("X64ARM_METAL_COMMAND_SPIN_US");
        if(!value || !*value)return std::int64_t{20000};const auto us=std::strtoll(value,nullptr,10);return us<0?std::int64_t{0}:std::min<std::int64_t>(us,1000)*1000;}();
    static constexpr std::uint64_t gather_tasks=32;
    const std::uint64_t gather_ns_=[] {const auto* value=std::getenv("X64ARM_METAL_GATHER_US");
        return (value && *value?std::min<std::uint64_t>(std::strtoull(value,nullptr,10),1000):20U)*1000U;}();
    // X64ARM_METAL_QUEUE_LOCK_SPIN=<次數>，0 回到直接等待（對照用）。
    const unsigned queue_lock_spin_=[] {const auto* value=std::getenv("X64ARM_METAL_QUEUE_LOCK_SPIN");
        return value && *value?static_cast<unsigned>(std::min<unsigned long>(std::strtoul(value,nullptr,10),100000)):500U;}();
    const bool join_writes_=[] {const auto* value=std::getenv("X64ARM_METAL_JOIN_WRITES");return !value || std::string_view(value)!="0";}();
    static constexpr std::size_t spare_write_limit=64;
    std::array<std::shared_ptr<GraphicsResource>,256> retained_;std::size_t retained_sweep_{}; // 見 append_write；佇列鎖保護。
    std::vector<std::unique_ptr<SmallWriteBatch>> spare_writes_;std::atomic<std::uint64_t> writes_joined_{},retained_replaced_{}; // 佇列鎖內更新。
    MetalConstantLoans loans_;
    std::uint64_t submitted_{};
    std::atomic<std::uint64_t> queued_{};
    // 命令執行緒每筆工作都寫的欄位另占快取線，不和排入端每次都寫的佇列鎖與已提交序號互搶。
    alignas(128) std::atomic<std::uint64_t> completed_{};
    alignas(128) std::atomic<std::uint64_t> events_{};
    std::atomic<std::uint64_t> busy_ns_{},batches_{},idle_ns_{};std::atomic<bool> compiling_{};std::atomic<unsigned> event_waiters_{},hurry_{};
    SyncWaits until_waits_,full_waits_;
    std::atomic<bool> failed_{},stop_requested_{};
    bool stopping_{},sleeping_{};unsigned waiting_{};std::atomic_bool ordered_{};
    std::exception_ptr error_;
    std::thread worker_;
};
