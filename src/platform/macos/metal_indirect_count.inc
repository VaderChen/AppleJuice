// ExecuteIndirect 的計數緩衝：GPU 依計數遮罩參數陣列，第 i≥min(計數, maximum) 筆的實例數（Draw／DrawIndexed 的第 2 個字）
// 或三個群組數（Dispatch）歸零，其餘原樣搬到 target（每筆 words×4 位元組緊密排列）。之後的間接繪製／派送直接讀 target，
// CPU 不必等前面的 GPU 工作完成再回讀計數。一批共用一個 compute encoder，只打斷一次 render pass。
// X64ARM_METAL_INDIRECT_COUNT_GPU=0 關閉（回到回讀路徑）作同成品對照。
bool metal_indirect_count_gpu_enabled(){static const bool value=[] {const auto* text=std::getenv("X64ARM_METAL_INDIRECT_COUNT_GPU");return !text || std::string_view(text)!="0";}();return value;}
bool metal_indirect_count_shapes(std::span<const GraphicsIndirectCountMask> masks,const GraphicsResource* target){
    if(!metal_indirect_count_gpu_enabled() || masks.empty() || !target || target->desc.dimension!=1)return false;
    for(const auto& m:masks){
        if(!m.count || !m.maximum || m.words<3 || m.words>5 || m.stride<m.words*4 || (m.stride&3) || (m.offset&3) || (m.count_offset&3) || (m.target_offset&3))return false;
        if((m.arguments && m.arguments->desc.dimension!=1) || m.count->desc.dimension!=1)return false;
        if(!m.arguments && (m.offset || m.stride!=m.words*4 || m.literal.size()!=std::size_t{m.maximum}*m.words))return false;
        if((m.arguments && std::uint64_t{m.offset}+std::uint64_t{m.maximum-1}*m.stride+m.words*4U>m.arguments->desc.width) || std::uint64_t{m.count_offset}+4U>m.count->desc.width ||
           std::uint64_t{m.target_offset}+std::uint64_t{m.maximum}*m.words*4U>target->desc.width)return false;
    }
    return true;
}
bool MetalGl::graphics_indirect_count_masks(std::span<const GraphicsIndirectCountMask> masks,const std::shared_ptr<GraphicsResource>& target){@autoreleasepool{
    if(!metal_indirect_count_shapes(masks,target.get()))return false;
    auto& output=metal_resource(target);if(!output.buffer)throw std::invalid_argument("間接計數遮罩缺少 Metal 輸出緩衝");
    for(const auto& m:masks)if((m.arguments && !metal_resource(m.arguments).buffer) || !metal_resource(m.count).buffer)throw std::invalid_argument("間接計數遮罩缺少 Metal 緩衝");
    if(!indirect_count_pipeline_){
        const char* code="#include <metal_stdlib>\nusing namespace metal;\n"
            "kernel void x64IndirectCount(device const uint* source [[buffer(0)]],device const uint* count [[buffer(1)]],device uint* out [[buffer(2)]],"
            "constant uint4& shape [[buffer(3)]],uint index [[thread_position_in_grid]]){"
            "if(index>=shape.z)return;const bool live=index<min(count[0],shape.z);"
            "for(uint w=0;w<shape.y;++w){uint value=source[index*shape.x+w];if(!live && (shape.w!=0u || w==1u))value=0u;out[index*shape.y+w]=value;}}\n";
        NSError* error=nil;auto options=[MTLCompileOptions new];options.fastMathEnabled=NO;
        auto library=[device_ newLibraryWithSource:[NSString stringWithUTF8String:code] options:options error:&error];
        if(!library)throw std::invalid_argument("Metal 間接計數遮罩編譯失敗："+std::string(error.localizedDescription.UTF8String));
        indirect_count_pipeline_=[device_ newComputePipelineStateWithFunction:[library newFunctionWithName:@"x64IndirectCount"] error:&error];
        if(!indirect_count_pipeline_)throw std::invalid_argument("Metal 間接計數遮罩 pipeline 失敗："+std::string(error.localizedDescription.UTF8String));
    }
    graphics_pending_.push_back(target);output.constant_bytes_valid=false;
    for(const auto& m:masks){if(m.arguments)graphics_pending_.push_back(m.arguments);graphics_pending_.push_back(m.count);}
    begin_commands(true,"indirect_count");auto encoder=[commands_ computeCommandEncoder];MetalEncoderScope scope{encoder};[encoder setComputePipelineState:indirect_count_pipeline_];
    const auto width=std::min<NSUInteger>(64,indirect_count_pipeline_.maxTotalThreadsPerThreadgroup);
    for(const auto& m:masks){
        if(m.arguments)[encoder setBuffer:metal_resource(m.arguments).buffer offset:m.offset atIndex:0];
        else if(const auto bytes=m.literal.size()*4;bytes<=4096)[encoder setBytes:m.literal.data() length:bytes atIndex:0];
        else{auto staging=graphics_scratch_buffer(bytes,true);if(!staging || !staging->buffer)throw std::bad_alloc{};
            std::memcpy(staging->buffer.contents,m.literal.data(),bytes);graphics_pending_.push_back(staging);[encoder setBuffer:staging->buffer offset:0 atIndex:0];}
        [encoder setBuffer:metal_resource(m.count).buffer offset:m.count_offset atIndex:1];
        [encoder setBuffer:output.buffer offset:m.target_offset atIndex:2];
        const std::array<std::uint32_t,4> shape{m.stride/4,m.words,m.maximum,m.dispatch?1U:0U};[encoder setBytes:shape.data() length:sizeof(shape) atIndex:3];
        [encoder dispatchThreads:MTLSizeMake(m.maximum,1,1) threadsPerThreadgroup:MTLSizeMake(width,1,1)];
    }
    scope.end();indirect_count_masks_+=masks.size();++indirect_count_batches_;
    return true;
}}

// D3D12 SetPredication：述詞值在命令順序的當下由 GPU 讀出並寫成 0／0xFFFFFFFF，之後的間接參數以它當計數遮罩（計數 0＝整批歸零），
// 緩衝複製與清除由運算核心自行判斷。CPU 不必等前面的 GPU 工作完成再讀回。X64ARM_METAL_PREDICATE_GPU=0 關閉（回到同步讀回）作對照。
bool metal_predicate_enabled(){static const bool value=[] {const auto* text=std::getenv("X64ARM_METAL_PREDICATE_GPU");return !text || std::string_view(text)!="0";}();return value && metal_indirect_count_gpu_enabled();}
bool metal_predicate_shape(const GraphicsResource* source,std::uint32_t offset,const GraphicsResource* target){
    return metal_predicate_enabled() && source && target && source->desc.dimension==1 && target->desc.dimension==1 && !(offset&7) && std::uint64_t{offset}+8<=source->desc.width && target->desc.width>=4;
}
bool metal_predicated_write_shape(const GraphicsPredicatedWrite& write,const GraphicsResource* predicate){
    if(!metal_predicate_enabled() || !predicate || predicate->desc.dimension!=1 || !write.target || write.target->desc.dimension!=1 || !write.bytes || ((write.target_offset|write.bytes|write.source_offset)&3))return false;
    if(std::uint64_t{write.target_offset}+write.bytes>write.target->desc.width)return false;
    // 同一緩衝內的複製可能重疊，維持 blit 的定義由呼叫端處理。
    return !write.source || (write.source!=write.target && write.source->desc.dimension==1 && std::uint64_t{write.source_offset}+write.bytes<=write.source->desc.width);
}
// 緩衝 UAV 清除換成帶述詞的填值；元素大小都能整除 16，樣式重複到 16 位元組即可。
bool metal_predicated_clear(const GraphicsView& view,const std::array<std::uint32_t,4>& values,bool floating,GraphicsPredicatedWrite& write){
    std::array<std::uint8_t,16> pattern{};unsigned size=0;
    if(!view.resource || view.resource->desc.dimension!=1 || !metal_unordered_clear_pattern(view,values,floating,pattern,size) || !size || 16%size)return false;
    write.target=view.resource;write.target_offset=view.first;write.bytes=view.count;
    for(unsigned at=0;at<16;++at)write.pattern[at]=pattern[at%size];
    return true;
}
void MetalGl::metal_predicate_pipelines(){
    if(predicate_pipeline_ && predicated_write_pipeline_)return;
    const char* code="#include <metal_stdlib>\nusing namespace metal;\n"
        "kernel void x64Predicate(device const uint* source [[buffer(0)]],device uint* out [[buffer(1)]],constant uint& skip_when_zero [[buffer(2)]]){"
        "const bool zero=(source[0]|source[1])==0u;out[0]=(zero==(skip_when_zero!=0u))?0u:0xffffffffu;}\n"
        "kernel void x64PredicatedWrite(device const uint* predicate [[buffer(0)]],device uint* out [[buffer(1)]],device const uint* source [[buffer(2)]],"
        "constant uint4& pattern [[buffer(3)]],constant uint& copy [[buffer(4)]],uint index [[thread_position_in_grid]]){"
        "if(predicate[0]==0u)return;out[index]=copy!=0u?source[index]:pattern[index&3u];}\n";
    NSError* error=nil;auto options=[MTLCompileOptions new];options.fastMathEnabled=NO;
    auto library=[device_ newLibraryWithSource:[NSString stringWithUTF8String:code] options:options error:&error];
    if(!library)throw std::invalid_argument("Metal 述詞核心編譯失敗："+std::string(error.localizedDescription.UTF8String));
    predicate_pipeline_=[device_ newComputePipelineStateWithFunction:[library newFunctionWithName:@"x64Predicate"] error:&error];
    predicated_write_pipeline_=[device_ newComputePipelineStateWithFunction:[library newFunctionWithName:@"x64PredicatedWrite"] error:&error];
    if(!predicate_pipeline_ || !predicated_write_pipeline_)throw std::invalid_argument("Metal 述詞 pipeline 失敗："+std::string(error?error.localizedDescription.UTF8String:"?"));
}
bool MetalGl::graphics_predicate(const std::shared_ptr<GraphicsResource>& source,std::uint32_t offset,bool skip_when_zero,const std::shared_ptr<GraphicsResource>& target){@autoreleasepool{
    if(!metal_predicate_shape(source.get(),offset,target.get()))return false;
    auto& input=metal_resource(source);auto& output=metal_resource(target);if(!input.buffer || !output.buffer)throw std::invalid_argument("述詞缺少 Metal 緩衝");
    metal_predicate_pipelines();begin_commands(true,"predicate");auto encoder=[commands_ computeCommandEncoder];MetalEncoderScope scope{encoder};if(metal_labels())encoder.label=@"predicate";
    [encoder setComputePipelineState:predicate_pipeline_];[encoder setBuffer:input.buffer offset:offset atIndex:0];[encoder setBuffer:output.buffer offset:0 atIndex:1];
    const std::uint32_t skip=skip_when_zero?1U:0U;[encoder setBytes:&skip length:sizeof(skip) atIndex:2];
    [encoder dispatchThreads:MTLSizeMake(1,1,1) threadsPerThreadgroup:MTLSizeMake(1,1,1)];scope.end();
    graphics_pending_.push_back(source);graphics_pending_.push_back(target);output.constant_bytes_valid=false;
    return true;
}}
bool MetalGl::graphics_predicated_write(const GraphicsPredicatedWrite& write,const std::shared_ptr<GraphicsResource>& predicate){@autoreleasepool{
    if(!metal_predicated_write_shape(write,predicate.get()))return false;
    auto& output=metal_resource(write.target);auto& gate=metal_resource(predicate);id<MTLBuffer> source=write.source?metal_resource(write.source).buffer:nil;
    if(!output.buffer || !gate.buffer || (write.source && !source))throw std::invalid_argument("述詞寫入缺少 Metal 緩衝");
    metal_predicate_pipelines();
    begin_commands(true,"predicated_write");auto encoder=[commands_ computeCommandEncoder];MetalEncoderScope scope{encoder};if(metal_labels())encoder.label=@"predicated-write";
    [encoder setComputePipelineState:predicated_write_pipeline_];[encoder setBuffer:gate.buffer offset:0 atIndex:0];[encoder setBuffer:output.buffer offset:write.target_offset atIndex:1];
    [encoder setBuffer:source?source:gate.buffer offset:source?write.source_offset:0 atIndex:2];[encoder setBytes:write.pattern.data() length:16 atIndex:3];
    const std::uint32_t copy=source?1U:0U;[encoder setBytes:&copy length:sizeof(copy) atIndex:4];
    const auto width=std::min<NSUInteger>(64,predicated_write_pipeline_.maxTotalThreadsPerThreadgroup);
    [encoder dispatchThreads:MTLSizeMake(write.bytes/4,1,1) threadsPerThreadgroup:MTLSizeMake(width,1,1)];scope.end();
    if(write.source)graphics_pending_.push_back(write.source);
    graphics_pending_.push_back(predicate);graphics_pending_.push_back(write.target);
    note_gpu_buffer_copy(output,write.target_offset,std::uint64_t{write.target_offset}+write.bytes);output.constant_bytes_valid=false;
    return true;
}}

// 遮擋查詢解析：kernel 以各查詢 visibility 緩衝的 GPU 位址讀取計數並相加（Metal 3 的裝置位址），一次派送解析整段查詢。
// X64ARM_METAL_OCCLUSION_RESOLVE_GPU=0 關閉（回到同步讀回）作同成品對照。
bool metal_occlusion_resolve_shape(std::span<const GraphicsOcclusionQuery> queries,const GraphicsResource* destination,std::uint64_t offset){
    static const bool enabled=[] {const auto* text=std::getenv("X64ARM_METAL_OCCLUSION_RESOLVE_GPU");return !text || std::string_view(text)!="0";}();
    if(!enabled || queries.empty() || !destination || destination->desc.dimension!=1 || (offset&7) || offset+queries.size()*8>destination->desc.width)return false;
    for(const auto& query:queries)if(query.buffer && (query.buffer->desc.dimension!=1 || (std::uint64_t{query.first}+query.slots)*8>query.buffer->desc.width))return false;
    return true;
}
bool MetalGl::graphics_resolve_occlusion(std::span<const GraphicsOcclusionQuery> queries,const std::shared_ptr<GraphicsResource>& destination,std::uint64_t offset,bool binary){@autoreleasepool{
    if(@available(macOS 13.0,*)){}else return false; // 裝置位址需要 macOS 13。
    if(occlusion_resolve_failed_ || !metal_occlusion_resolve_shape(queries,destination.get(),offset))return false;
    auto& output=metal_resource(destination);if(!output.buffer)return false;
    if(!occlusion_resolve_pipeline_){
        const char* code="#include <metal_stdlib>\nusing namespace metal;\n"
            "struct Query {ulong address; uint slots; uint pad;};\n"
            "kernel void x64OcclusionResolve(device const Query* queries [[buffer(0)]],device ulong* out [[buffer(1)]],constant uint2& shape [[buffer(2)]],uint index [[thread_position_in_grid]]){"
            "if(index>=shape.x)return;const Query q=queries[index];ulong sum=0;"
            "if(q.address){device const ulong* counts=reinterpret_cast<device const ulong*>(q.address);for(uint s=0;s<q.slots;++s)sum+=counts[s];}"
            "if(shape.y!=0u)sum=sum!=0ul?1ul:0ul;out[index]=sum;}\n";
        NSError* error=nil;auto options=[MTLCompileOptions new];options.fastMathEnabled=NO;
        auto library=[device_ newLibraryWithSource:[NSString stringWithUTF8String:code] options:options error:&error];
        if(library)occlusion_resolve_pipeline_=[device_ newComputePipelineStateWithFunction:[library newFunctionWithName:@"x64OcclusionResolve"] error:&error];
        if(!occlusion_resolve_pipeline_){occlusion_resolve_failed_=true;std::fprintf(stderr,"[metal] 遮擋查詢 GPU 解析不可用：%s\n",error?error.localizedDescription.UTF8String:"?");return false;}
    }
    struct Query {std::uint64_t address;std::uint32_t slots,pad;};std::vector<Query> entries(queries.size());
    begin_commands(true,"occlusion_resolve");auto encoder=[commands_ computeCommandEncoder];MetalEncoderScope scope{encoder};
    if(metal_labels())encoder.label=[NSString stringWithFormat:@"occlusion-resolve %zu",queries.size()];
    [encoder setComputePipelineState:occlusion_resolve_pipeline_];
    for(std::size_t i=0;i<queries.size();++i){
        if(!queries[i].buffer || !queries[i].slots)continue;
        auto& source=metal_resource(queries[i].buffer);if(!source.buffer)continue;
        if(@available(macOS 13.0,*))entries[i]={source.buffer.gpuAddress+std::uint64_t{queries[i].first}*8,queries[i].slots,0};[encoder useResource:source.buffer usage:MTLResourceUsageRead];graphics_pending_.push_back(queries[i].buffer);
    }
    const auto bytes=entries.size()*sizeof(Query);
    if(bytes<=4096)[encoder setBytes:entries.data() length:bytes atIndex:0];
    else{auto staging=graphics_scratch_buffer(bytes,true);if(!staging || !staging->buffer)throw std::bad_alloc{};
        std::memcpy(staging->buffer.contents,entries.data(),bytes);graphics_pending_.push_back(staging);[encoder setBuffer:staging->buffer offset:0 atIndex:0];}
    [encoder setBuffer:output.buffer offset:offset atIndex:1];
    const std::array<std::uint32_t,2> shape{static_cast<std::uint32_t>(queries.size()),binary?1U:0U};[encoder setBytes:shape.data() length:sizeof(shape) atIndex:2];
    const auto width=std::min<NSUInteger>(64,occlusion_resolve_pipeline_.maxTotalThreadsPerThreadgroup);
    [encoder dispatchThreads:MTLSizeMake(queries.size(),1,1) threadsPerThreadgroup:MTLSizeMake(width,1,1)];
    scope.end();graphics_pending_.push_back(destination);note_gpu_buffer_copy(output,offset,offset+std::uint64_t{queries.size()}*8);output.constant_bytes_valid=false;
    return true;
}}

// 散落項目寫入：索引與資料整批上傳，每個目的緩衝派送一次，每條執行緒寫一項。D3D12 描述元鏡像依命令順序改寫時一批數百筆，
// 逐筆排入 blit 的累計成本很高。少數幾筆仍逐筆寫入。
void MetalGl::graphics_write_scattered(std::span<const std::uint32_t> indices,std::span<const GraphicsScatter> targets){@autoreleasepool{
    std::size_t bytes=indices.size_bytes();
    for(const auto& target:targets){
        if(!target.destination || target.destination->desc.dimension!=1 || !target.stride || target.stride%4 || target.data.size()!=indices.size()*target.stride)throw std::invalid_argument("散落寫入的目的或資料長度不合法");
        for(const auto index:indices)if((std::uint64_t{index}+1)*target.stride>target.destination->desc.width)throw std::invalid_argument("散落寫入越界");
        bytes+=target.data.size();
    }
    if(!scatter_pipeline_ && !scatter_failed_ && indices.size()>4){
        const char* code="#include <metal_stdlib>\nusing namespace metal;\n"
            "kernel void x64Scatter(device const uint* indices [[buffer(0)]],device const uint* data [[buffer(1)]],device uint* out [[buffer(2)]],constant uint2& shape [[buffer(3)]],uint item [[thread_position_in_grid]]){"
            "if(item>=shape.x)return;const uint from=item*shape.y,to=indices[item]*shape.y;for(uint w=0;w<shape.y;++w)out[to+w]=data[from+w];}\n";
        NSError* error=nil;auto library=[device_ newLibraryWithSource:[NSString stringWithUTF8String:code] options:[MTLCompileOptions new] error:&error];
        if(library)scatter_pipeline_=[device_ newComputePipelineStateWithFunction:[library newFunctionWithName:@"x64Scatter"] error:&error];
        if(!scatter_pipeline_){scatter_failed_=true;std::fprintf(stderr,"[metal] 散落寫入核心不可用，改為逐筆寫入：%s\n",error?error.localizedDescription.UTF8String:"?");}
    }
    if(!scatter_pipeline_ || indices.size()<=4){NativeGraphics::graphics_write_scattered(indices,targets);return;}
    begin_commands(true,"scatter");auto encoder=[commands_ computeCommandEncoder];MetalEncoderScope scope{encoder};
    if(metal_labels())encoder.label=[NSString stringWithFormat:@"scatter %zu",indices.size()];
    [encoder setComputePipelineState:scatter_pipeline_];
    auto staging=graphics_scratch_buffer(bytes,true);if(!staging || !staging->buffer)throw std::bad_alloc{};
    graphics_pending_.push_back(staging);auto* const base=static_cast<std::uint8_t*>(staging->buffer.contents);
    std::memcpy(base,indices.data(),indices.size_bytes());[encoder setBuffer:staging->buffer offset:0 atIndex:0];
    std::size_t at=indices.size_bytes();const auto width=std::min<NSUInteger>(64,scatter_pipeline_.maxTotalThreadsPerThreadgroup);
    for(const auto& target:targets){
        auto& output=metal_resource(target.destination);std::memcpy(base+at,target.data.data(),target.data.size());
        [encoder setBuffer:staging->buffer offset:at atIndex:1];[encoder setBuffer:output.buffer offset:0 atIndex:2];
        const std::array<std::uint32_t,2> shape{static_cast<std::uint32_t>(indices.size()),target.stride/4};[encoder setBytes:shape.data() length:sizeof(shape) atIndex:3];
        [encoder dispatchThreads:MTLSizeMake(indices.size(),1,1) threadsPerThreadgroup:MTLSizeMake(width,1,1)];
        at+=target.data.size();graphics_pending_.push_back(target.destination);note_gpu_buffer_copy(output);output.constant_bytes_valid=false;
    }
    scope.end();
}}
