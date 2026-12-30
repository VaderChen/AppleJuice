// 獨立上傳通道：把「CPU 可見緩衝 → GPU 資源」的整批複製放在另一個 MTLCommandQueue，提交後立即執行，
// 不排在繪圖命令緩衝之後。D3D12 的複製佇列在實體 GPU 上是獨立引擎，程式會逐批等它的 fence 再送下一批；
// 共用同一個佇列時，每批小量上傳都要等先前提交的整幀繪圖。
//
// 順序由呼叫端負責：通道內依提交順序執行；繪圖佇列要讀上傳結果時，以 MTLEvent 等到通道的對應值（見 MetalGl::upload_order）。
// 後端的自動危害追蹤只涵蓋同一個佇列，所以呼叫端只在來源與目的都沒有繪圖佇列在途工作的相依時使用通道。
//
// 可從任何執行緒提交，不碰編碼執行緒的狀態。資源保留到命令緩衝完成，由下一次提交或繪圖佇列的例行回收釋放。
class MetalUploadLane {
public:
    explicit MetalUploadLane(id<MTLDevice> device):queue_([device newCommandQueue]),event_([device newEvent]){
        if(!queue_ || !event_)throw std::runtime_error("Metal 上傳通道建立失敗");
        queue_.label=@"x64arm.upload";
    }
    ~MetalUploadLane(){for(const auto& flight:flights_)[flight.command waitUntilCompleted];}
    MetalUploadLane(const MetalUploadLane&)=delete;MetalUploadLane& operator=(const MetalUploadLane&)=delete;
    id<MTLEvent> event()const noexcept {return event_;}
    std::uint64_t submitted()const noexcept {return submitted_.load(std::memory_order_acquire);}
    std::uint64_t completed()const noexcept {return progress_->completed.load(std::memory_order_acquire);}
    std::uint64_t copies()const noexcept {return copies_.load(std::memory_order_relaxed);}
    static bool accepts(const GraphicsUpload& upload){
        const auto* target=dynamic_cast<const MetalResource*>(upload.target.get());const auto* source=dynamic_cast<const MetalResource*>(upload.source.get());
        if(!target || !source || !source->buffer || target->sparse || source->sparse)return false;
        if(target->texture){
            GraphicsView view{upload.target};view.level=upload.level;view.slice=upload.slice;
            return metal_copy_buffer_texture_eligible(view,GraphicsView{upload.source},upload.source_offset,upload.row,upload.image,upload.box);
        }
        // blit 的緩衝位移與長度須為 4 的倍數。
        const auto fits=[](std::uint64_t at,std::uint64_t size,std::uint64_t length){return at<=length && size<=length-at;};
        return target->buffer && target->buffer!=source->buffer && upload.size && !((upload.source_offset|upload.target_offset|upload.size)&3U) &&
            fits(upload.source_offset,upload.size,source->buffer.length) && fits(upload.target_offset,upload.size,target->buffer.length);
    }
    template<class Reporter> std::shared_ptr<const std::atomic<bool>> submit(std::span<const GraphicsUpload> uploads,const Reporter& reporter){@autoreleasepool{
        reap();
        const std::lock_guard lock(mutex_);
        const id<MTLCommandBuffer> command=[queue_ commandBuffer];const id<MTLBlitCommandEncoder> encoder=[command blitCommandEncoder];
        if(!command || !encoder)throw std::runtime_error("Metal 上傳命令建立失敗");
        Flight flight;flight.command=command;flight.targets.reserve(uploads.size());flight.sources.reserve(uploads.size());
        for(const auto& upload:uploads){
            const auto& target=static_cast<const MetalResource&>(*upload.target);const auto& source=static_cast<const MetalResource&>(*upload.source);
            if(target.texture){
                const auto depth=upload.box[5]-upload.box[2];
                [encoder copyFromBuffer:source.buffer sourceOffset:static_cast<NSUInteger>(upload.source_offset) sourceBytesPerRow:upload.row
                     sourceBytesPerImage:target.desc.dimension==4?static_cast<NSUInteger>(upload.image):0
                     sourceSize:MTLSizeMake(upload.box[3]-upload.box[0],upload.box[4]-upload.box[1],depth)
                     toTexture:target.texture destinationSlice:upload.slice destinationLevel:upload.level
                     destinationOrigin:MTLOriginMake(upload.box[0],upload.box[1],upload.box[2])];
            }else [encoder copyFromBuffer:source.buffer sourceOffset:static_cast<NSUInteger>(upload.source_offset)
                     toBuffer:target.buffer destinationOffset:static_cast<NSUInteger>(upload.target_offset) size:static_cast<NSUInteger>(upload.size)];
            if(flight.targets.empty() || flight.targets.back()!=upload.target)flight.targets.push_back(upload.target);
            if(flight.sources.empty() || flight.sources.back()!=upload.source)flight.sources.push_back(upload.source);
        }
        [encoder endEncoding];
        const auto value=submitted_.load(std::memory_order_relaxed)+1;[command encodeSignalEvent:event_ value:value];
        flight.value=value;auto done=std::make_shared<std::atomic<bool>>(false);
        const auto progress=progress_;const auto report=reporter;
        [command addCompletedHandler:^(id<MTLCommandBuffer> buffer){
            if(report && buffer.status==MTLCommandBufferStatusError)report.publish(metal_gl_reset_cause(buffer.error));
            progress->completed.store(value,std::memory_order_release);done->store(true,std::memory_order_release);
        }];
        static const bool labels=std::getenv("X64ARM_METAL_LABELS")!=nullptr;if(labels)command.label=[NSString stringWithFormat:@"upload-lane#%llu",static_cast<unsigned long long>(value)];
        watch_gpu_commands(command);flights_.push_back(std::move(flight));
        submitted_.store(value,std::memory_order_release);copies_.fetch_add(uploads.size(),std::memory_order_relaxed);
        [command commit];return done;
    }}
    // 釋放已完成批次的資源；解構可能連帶釋放其他後端物件，放在鎖外。
    void reap(){
        const auto through=completed();if(reaped_.load(std::memory_order_relaxed)>=through)return;
        std::vector<Flight> finished;
        {const std::lock_guard lock(mutex_);
            while(!flights_.empty() && flights_.front().value<=through){finished.push_back(std::move(flights_.front()));flights_.pop_front();}
            reaped_.store(std::max(through,reaped_.load(std::memory_order_relaxed)),std::memory_order_relaxed);}
    }
    // CPU 要直接存取資源內容之前：等通道內用到它的批次完成。只讀時不必等它當作來源的批次。
    void wait(const GraphicsResource* resource,bool writes_only){
        if(completed()>=submitted())return;
        id<MTLCommandBuffer> last=nil;
        {const std::lock_guard lock(mutex_);
            const auto uses=[&](const auto& list){return std::any_of(list.begin(),list.end(),[&](const auto& item){return item.get()==resource;});};
            for(const auto& flight:flights_)if(uses(flight.targets) || (!writes_only && uses(flight.sources)))last=flight.command;}
        [last waitUntilCompleted];
    }
private:
    struct Flight {id<MTLCommandBuffer> command;std::uint64_t value{};std::vector<std::shared_ptr<GraphicsResource>> targets,sources;};
    struct Progress {std::atomic<std::uint64_t> completed{};};
    id<MTLCommandQueue> queue_;id<MTLEvent> event_;std::mutex mutex_;std::deque<Flight> flights_;
    std::shared_ptr<Progress> progress_=std::make_shared<Progress>();
    std::atomic<std::uint64_t> submitted_{},reaped_{},copies_{};
};
