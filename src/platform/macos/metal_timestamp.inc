// 原生繪圖與 ANGLE 使用相同 counter 實作；GL 工作的 queue 邊界由各自的後端維持。
bool MetalGl::graphics_timestamp_supported()const{return metal_timestamp_supported(device_);}
GraphicsTimestamp MetalGl::graphics_timestamp(){@autoreleasepool{
    begin_commands(true,"timestamp");auto commands=commands_;return metal_timestamp_sample(device_,commands,[&]{flush(true);});
}}
// MTLDevice sampleTimestamps 同時取 CPU 與 GPU 時鐘；GPU 值與計數器取樣緩衝的時間戳同一時基（Metal 用來對齊兩者的介面）。
std::optional<std::uint64_t> MetalGl::graphics_gpu_clock(){@autoreleasepool{
    if(!metal_timestamp_supported(device_))return std::nullopt;
    const auto sample=metal_clock_pair(device_);
    if(!sample)return std::nullopt;
    return sample->gpu;
}}
// 非同步：取樣編在目前命令緩衝（沒有待提交工作時建立一個只含取樣的緩衝），提交後由完成回呼解析。
// 不等待 GPU；Steam 的 Chromium 每幀約兩對 TIMESTAMP／DISJOINT 查詢，同步版每次 End 要等 GPU 閒置約 0.4 ms。
std::shared_ptr<const GraphicsTimestampFuture> MetalGl::graphics_timestamp_future(){
    auto future=std::make_shared<GraphicsTimestampFuture>();timestamp_into(future);return future;
}
// 把取樣編進目前命令緩衝，完成時寫入呼叫端提供的 future（命令執行緒代理先回傳 future、再依序排入此步驟）。
// 繪製 pass 還開著時不為了取樣結束它：這個 pass 的繪製要到 pass 結束才真正執行，時間戳延到 pass 結束時取樣，
// 數值仍不早於先前的命令、彼此順序不變。為取樣切開 pass 會讓附件多存、多載一次（程式的 GPU 計時範圍常落在同一個 pass 中間）。
// X64ARM_METAL_TIMESTAMP_DEFER=0 恢復每次取樣都結束 pass。
void MetalGl::timestamp_into(const std::shared_ptr<GraphicsTimestampFuture>& future){
    static const bool defer=[] {const auto* value=std::getenv("X64ARM_METAL_TIMESTAMP_DEFER");return !value || std::string_view(value)!="0";}();
    if(defer && open_render_ && commands_){
        if(auto* trace=metal_timestamp_trace())std::fprintf(trace,"[ts] defer %p pending=%zu sub=%llu\n",static_cast<void*>(future.get()),deferred_timestamps_.size()+1,static_cast<unsigned long long>(submissions_));
        deferred_timestamps_.push_back(future);return;}
    timestamp_encode(future);
}
void MetalGl::encode_deferred_timestamps(){
    auto pending=std::move(deferred_timestamps_);deferred_timestamps_.clear();
    for(const auto& future:pending)timestamp_encode(future);
}
void MetalGl::timestamp_encode(const std::shared_ptr<GraphicsTimestampFuture>& future){@autoreleasepool{
    begin_commands(true,"timestamp");
    // block 擷取 C++ 參照時不複製物件：先複製 shared_ptr，回呼持有自己的所有權。
    auto target=future;
    auto sample=metal_timestamp_encode(device_,commands_,&timestamp_pool_);
    if(auto* trace=metal_timestamp_trace())std::fprintf(trace,"[ts] encode %p sub=%llu flushing=%d\n",static_cast<void*>(future.get()),static_cast<unsigned long long>(submissions_),flushing_?1:0);
    [commands_ addCompletedHandler:^(id<MTLCommandBuffer> completed){
        GraphicsTimestamp value{};
        try{if(completed.status==MTLCommandBufferStatusCompleted)value=metal_timestamp_resolve(sample.samples,sample.index);else value.disjoint=true;}
        catch(const std::exception&){value.disjoint=true;}
        (void)sample.reservation;
        target->value=value;target->done.store(true,std::memory_order_release);target->done.notify_all();
    }];
    // 不在此提交：時間戳隨下一次 Present／GetData（無 DONOTFLUSH）或 flight 額度一起提交，避免每個 End 一個 command buffer。
}}
