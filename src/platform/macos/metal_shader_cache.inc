// 只保存不依賴 Metal 裝置的翻譯結果。共用快取驗證轉譯版本，Metal 函式仍由目前裝置建立。
constexpr std::uint32_t metal_hlslcc_record_version=4; // 4：原文已套用輸出補齊和頂點 MAD 設定。
static_assert(std::is_trivially_copyable_v<GraphicsBinding> && sizeof(GraphicsBinding)==9*sizeof(std::uint32_t));

std::vector<std::uint8_t> encode_metal_hlslcc_shader(const MetalShader& shader){
    std::vector<std::uint8_t> bytes;
    bytes.reserve(shader.source.size()+shader.bindings.size()*sizeof(GraphicsBinding)+256);
    const auto put=[&](const auto& value){
        const auto* data=reinterpret_cast<const std::uint8_t*>(&value);bytes.insert(bytes.end(),data,data+sizeof(value));
    };
    const auto text=[&](std::string_view value){
        put(static_cast<std::uint32_t>(value.size()));bytes.insert(bytes.end(),value.begin(),value.end());
    };
    const auto varyings=[&](const auto& list){
        put(static_cast<std::uint32_t>(list.size()));
        for(const auto& v:list){
            text(v.name);
            text(v.semantic);
            put(v.index);
            put(v.components);
            put(v.type);
            put(v.system);
            put(v.clip_offset);
            put(v.clip_count);
        }
    };
    put(metal_hlslcc_record_version);text(shader.source);put(shader.buffer_views_slot);
    for(const auto value:shader.threads)put(value);
    put(static_cast<std::uint32_t>(shader.bindings.size()));
    for(const auto& binding:shader.bindings)put(binding);
    put(static_cast<std::uint32_t>(shader.inputs.size()));
    for(const auto& input:shader.inputs){text(input.semantic);put(input.index);put(input.attribute);put(input.component);}
    varyings(shader.input_varyings);varyings(shader.output_varyings);
    return bytes;
}

bool decode_metal_hlslcc_shader(std::span<const std::uint8_t> bytes,MetalShader& shader){
    const auto get=[&](auto& value){
        if(bytes.size()<sizeof(value))return false;
        std::memcpy(&value,bytes.data(),sizeof(value));bytes=bytes.subspan(sizeof(value));return true;
    };
    const auto text=[&](std::string& value){
        std::uint32_t size=0;if(!get(size) || size>bytes.size())return false;
        value.assign(reinterpret_cast<const char*>(bytes.data()),size);bytes=bytes.subspan(size);return true;
    };
    const auto list=[&](auto& values,std::size_t minimum,const auto& read){
        std::uint32_t count=0;if(!get(count) || count>bytes.size()/minimum)return false;
        values.resize(count);return std::ranges::all_of(values,read);
    };
    const auto varying=[&](MetalVarying& v){
        return text(v.name) && text(v.semantic) && get(v.index) && get(v.components) &&
            get(v.type) && get(v.system) && get(v.clip_offset) && get(v.clip_count);
    };
    std::uint32_t version=0;
    if(!get(version) || version!=metal_hlslcc_record_version || !text(shader.source) || shader.source.empty() || !get(shader.buffer_views_slot))return false;
    if(!std::ranges::all_of(shader.threads,get))return false;
    if(!list(shader.bindings,sizeof(GraphicsBinding),get))return false;
    if(!list(shader.inputs,4*sizeof(std::uint32_t),[&](GraphicsInput& input){return text(input.semantic) && get(input.index) && get(input.attribute) && get(input.component);}))return false;
    return list(shader.input_varyings,8*sizeof(std::uint32_t),varying) &&
        list(shader.output_varyings,8*sizeof(std::uint32_t),varying) && bytes.empty();
}

// 幾何階段的 MSL 在連結 VS、GS、輸入配置與緩衝槽之後才完整。
// 以最終原文與編譯選項辨認，不能只用任一著色器的 DXBC 或程序內序號。
static bool metal_warm_geometry(){
    static const bool enabled=[] {const auto* v=std::getenv("X64ARM_METAL_WARM_GEOMETRY");return !v || std::string_view(v)!="0";}();
    return enabled && metal_warm_wait_us() && detail::shader_memory_cache_enabled();
}
static detail::ShaderCacheKey metal_geometry_key(unsigned flags,const MetalLibraryCacheRequest& request){
    return detail::shader_cache_key(0x30000U|flags,request.digest);
}
struct MetalGeometryLibrary {
    id<MTLLibrary> library;
    id<MTLComputePipelineState> compute;
};
static MetalGeometryLibrary metal_geometry_library(id<MTLDevice> device,const std::string& source,bool modern,bool expand,
                                                   MTLCompileOptions* options,NSError** error,MetalWarmLibraries* warm){
    const auto compile=[&](){return metal_new_library(device,[NSString stringWithUTF8String:source.c_str()],options,error);};
    if(!metal_warm_geometry() || source.size()>128U*1024-4 || source.find('\0')!=std::string::npos)
        return {compile(),nil};
    const auto request=metal_library_request(source,options);
    if(!request)return {compile(),nil};
    const unsigned flags=(modern?1U:0U)|(expand?2U:0U);
    const auto key=metal_geometry_key(flags,request);
    if(warm)if(auto hit=warm->take(request,key,expand?@"x64GeometryExpand":@"xlatMtlMain")){
        metal_warm_trace(expand?"geometry_expand_hit":"geometry_capture_hit");
        return {hit->library,hit->compute};
    }
    const auto start=clock_gettime_nsec_np(CLOCK_UPTIME_RAW);
    auto library=compile();
    if(library && (clock_gettime_nsec_np(CLOCK_UPTIME_RAW)-start)/1000>=metal_warm_wait_us()){
        try{
            std::vector<std::uint8_t> record{'G','S',1,static_cast<std::uint8_t>(flags)};
            record.insert(record.end(),source.begin(),source.end());
            detail::shader_memory_cache_store(key,record);
            detail::shader_memory_cache_hint(key);
            metal_warm_trace(expand?"geometry_expand_wait":"geometry_capture_wait");
        }catch(const std::bad_alloc&){} // 提示失敗不影響已編譯的函式庫。
    }
    return {library,nil};
}

// 既有轉譯結果只借用一次。每份最多 128 KiB，單一低優先權工作依序處理，
// 不保留客體物件、快取指標或 MetalGl。正式建立時再比對完整編譯身分。
std::shared_ptr<MetalWarmLibraries> metal_start_library_warmup(id<MTLDevice> device,const detail::ShaderCacheKey& current){
    auto hints=detail::shader_memory_cache_take_hints();
    for(auto& key:hints)if(key && *key==current)key.reset();
    if(std::none_of(hints.begin(),hints.end(),[](const auto& key){return key.has_value();}))return {};
    auto result=std::make_shared<MetalWarmLibraries>();
    std::weak_ptr<MetalWarmLibraries> owner=result;
    dispatch_async(dispatch_get_global_queue(QOS_CLASS_UTILITY,0),^{
        for(std::size_t i=0;i<hints.size();++i)@autoreleasepool{
            if(owner.expired())return;
            if(!hints[i])continue;
            try{
                const auto bytes=detail::shader_memory_cache_find(*hints[i]);
                if(!bytes || bytes->size()>128U*1024)continue;
                MetalLibraryCacheRequest request;
                NSError* error=nil;
                const auto start=clock_gettime_nsec_np(CLOCK_UPTIME_RAW);
                id<MTLLibrary> library=nil;
                const bool geometry=bytes->size()>4 && (*bytes)[0]=='G' && (*bytes)[1]=='S';
                const bool expand=geometry && ((*bytes)[3]&2);
                if(geometry){
                    if(!metal_warm_geometry() || (*bytes)[2]!=1 || (*bytes)[3]>3)continue;
                    const auto flags=(*bytes)[3];
                    const std::string_view source(reinterpret_cast<const char*>(bytes->data()+4),bytes->size()-4);
                    // 與同步幾何路徑完全相同，不對已連結的原文再做位置屬性改寫。
                    auto options=metal_d3d_compile_options(flags&1);
                    request=metal_library_request(source,options);
                    if(!request || metal_geometry_key(flags,request)!=*hints[i])continue;
                    auto text=[[NSString alloc] initWithBytes:source.data() length:source.size() encoding:NSUTF8StringEncoding];
                    if(!text)continue;
                    library=metal_new_library(device,text,options,&error);
                }else{
                    MetalShader shader;
                    if(!decode_metal_hlslcc_shader(*bytes,shader))continue;
                    // 只有 VS 帶點大小輸出；與 metal_queue_shader_library 使用同一份原文，摘要才會相符。
                    library=metal_library_with_source(device,metal_plain_vertex()?metal_nonpoint_source(shader.source):shader.source,metal_d3d_compile_options(metal_hlslcc_relaxed()),&error,&request);
                }
                if(!library || !request)continue;
                // 共享資料不含裝置物件。由當前裝置辨認獨立 HLSLcc 入口，僅在背景依序
                // 準備一條運算管線。完成前不發布，正常請求無須等待預熱工作或持有其鎖。
                const bool compute=!geometry && [library.functionNames containsObject:@"computeMain"];
                if((compute && !metal_warm_compute()) || owner.expired())continue;
                auto prepared=std::make_shared<MetalPendingLibrary>();
                prepared->entry=expand?@"x64GeometryExpand":compute?@"computeMain":@"xlatMtlMain";
                prepared->library=library;prepared->done=true;prepared->keep_library=geometry;
                if(compute || (expand && metal_warm_compute())){
                    metal_prebuild_compute(device,prepared,library);
                    std::unique_lock guard(prepared->mutex);
                    if(!prepared->compute_pending)continue;
                    prepared->ready.wait(guard,[&]{return prepared->compute_done;});
                    if(!prepared->compute)continue;
                }
                const bool slow=(clock_gettime_nsec_np(CLOCK_UPTIME_RAW)-start)/1000>=metal_warm_wait_us();
                auto target=owner.lock();if(!target)return;
                {std::lock_guard guard(target->lock);target->entries[i]={request.digest,std::move(prepared),slow};}
                if(compute)metal_warm_trace("compute_ready");
                if(geometry)metal_warm_trace(expand?"geometry_expand_ready":"geometry_capture_ready");
                metal_warm_trace("ready");
            }catch(const std::exception&){metal_warm_trace("skip");}
        }
    });
    return result;
}
