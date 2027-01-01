// 走 DXIL／SM5.1→SPIR-V→MSL 的著色器：每次轉譯都用獨立的 vkd3d／SPIRV-Cross 物件，可與其他轉譯同時進行；HLSLcc 與 D3D9 的轉譯不行。
// SM5.1 DXBC 的幾何階段沿用 HLSLcc 的資源正規化及 Metal compute 幾何流程。
// DXIL 不含這種 token 串，仍須由現代轉譯器處理，不能誤送舊解碼器。
bool metal_modern_translation(std::uint32_t stage,std::span<const std::uint8_t> bytes){
    if(!metal_independent_shader(stage,bytes) || !graphics_modern_shader_required(bytes))return false;
    if(stage!=2 || metal_word(bytes,24)!=bytes.size())return true;
    const auto count=metal_word(bytes,28);if(count>64 || 32ULL+4ULL*count>bytes.size())return true;
    bool found=false;
    for(unsigned i=0;i<count;++i){const auto at=metal_word(bytes,32+4*i);if(at>bytes.size()-8)return true;
        const auto tag=metal_word(bytes,at),size=metal_word(bytes,at+4);if(std::uint64_t{at}+8+size>bytes.size())return true;
        if(tag==0x4c495844U)return true;
        if((tag==0x52444853U || tag==0x58454853U) && size>=8)found=metal_word(bytes,at+8)==0x00020051U;
    }return !found;
}
std::shared_ptr<GraphicsShader> MetalGl::graphics_shader(std::uint32_t stage,std::span<const std::uint8_t> bytes){return graphics_shader_shared(stage,bytes);}
// HLSLcc 獨立轉譯結果在跨程序快取中的鍵；診斷開關會改變原文或要看到每次轉譯時沒有鍵。幾何階段另有流程，不使用這份快取。
static std::optional<detail::ShaderCacheKey> metal_hlslcc_cache_key(std::uint32_t stage,std::span<const std::uint8_t> bytes){
    // 對照開關 X64ARM_METAL_MODERN_TEXTURE1D=0／_SKIP 改變翻譯結果、TRACE 要看到每次翻譯：不讀寫跨程序快取，免得混入或取到另一種結果。
    static const bool texture1d_default=[] {const auto* value=std::getenv("X64ARM_METAL_MODERN_TEXTURE1D");
        return (!value || std::string_view(value)!="0") && !std::getenv("X64ARM_TRACE_TEXTURE1D") && !std::getenv("X64ARM_TRACE_TEXTURE1D_SKIP");}();
    // 覆寫診斷會改變原文：不讀寫跨程序快取，否則實驗版本會留給之後的執行。
    static const bool overridden=[] {const auto* value=std::getenv("X64ARM_METAL_OVERRIDE_DIR");return value && *value;}();
    if(stage==2 || !texture1d_default || overridden || !detail::shader_memory_cache_enabled())return std::nullopt;
    return detail::shader_cache_key(0x10000U|stage|(stage==0 && metal_separate_vertex_mad()?0x100U:0U),bytes);
}
// library：這次新建的著色器還在編譯的原生程式庫；發布到快取之前取得，不和之後使用它的執行緒競爭。
std::shared_ptr<GraphicsShader> MetalGl::graphics_shader_shared(std::uint32_t stage,std::span<const std::uint8_t> bytes,std::shared_ptr<MetalPendingLibrary>* library){
    // 串流輸出簽章容器（stage 6）只保存位元組，不經快取。
    if(stage==6)return graphics_shader_create(stage,bytes);
    std::uint64_t key=UINT64_C(1469598103934665603)^stage;for(const auto value:bytes){key^=value;key*=UINT64_C(1099511628211);}
    const auto cached_shader=[&]()->std::shared_ptr<GraphicsShader>{
        const std::lock_guard lock(shader_cache_mutex_);
        if(const auto found=shader_cache_.find(key);found!=shader_cache_.end())for(const auto& cached:found->second)
            if(cached->stage==stage && cached->same_code(bytes))return cached;
        return nullptr;
    };
    if(auto cached=cached_shader())return cached;
    // 背景編譯與協調者可能同時要同一份內容：取得編譯鎖後再查一次快取，不重複轉譯。
    MetalStallScope compilation_timing("shader_compile_gate",0,stage,key);
    const std::lock_guard compile(shader_translation_mutex(key,stage,bytes));
    if(auto cached=cached_shader())return cached;
    auto created=graphics_shader_create(stage,bytes);
    if(auto native=std::dynamic_pointer_cast<MetalShader>(created)){
        native->content_key=key;native->debug_key=key;if(library)*library=native->pending;
        // 診斷：X64ARM_METAL_DUMP_KEYS=<雜湊,…> 與 X64ARM_METAL_DUMP_DIR=<目錄>：把命中的著色器原始位元組與翻譯後的 MSL 寫出
        // （雜湊同 X64ARM_METAL_LABELS 的標籤）。
        static const char* dump_keys=std::getenv("X64ARM_METAL_DUMP_KEYS");static const char* dump_dir=std::getenv("X64ARM_METAL_DUMP_DIR");
        if(dump_keys && dump_dir){
            char hex[17];std::snprintf(hex,sizeof hex,"%016llx",static_cast<unsigned long long>(key));
            if(std::string_view(dump_keys)=="*" || std::string_view(dump_keys).find(hex)!=std::string_view::npos){
                const auto base=std::string(dump_dir)+"/"+hex;
                if(auto* out=std::fopen((base+".bin").c_str(),"wb")){std::fwrite(bytes.data(),1,bytes.size(),out);std::fclose(out);}
                if(auto* out=std::fopen((base+".metal").c_str(),"wb")){std::fwrite(native->source.data(),1,native->source.size(),out);std::fclose(out);}
                // 繫結對應（類型、D3D 暫存器、Metal 槽、space）：對照追蹤檔的暫存器編號與 MSL 資源名稱。
                if(auto* out=std::fopen((base+".bind").c_str(),"wb")){for(const auto& b:native->bindings)std::fprintf(out,"type=%u slot=%u native=%u space=%u count=%u\n",b.type,b.slot,b.native_slot,b.space,b.count);std::fclose(out);}
            }
        }
    }
    if(auto native=std::dynamic_pointer_cast<MetalShader>(created);native && native->bytecode.size()==bytes.size()){
        metal_cache_shader_source(*native);
        const std::lock_guard lock(shader_cache_mutex_);
        shader_cache_[key].push_back(std::move(native));shader_cache_order_.push_back(key);
        // 上限 2048 個範本，先進先出淘汰（被淘汰者只是下次重新編譯）。
        while(shader_cache_order_.size()>2048){const auto old=shader_cache_order_.front();shader_cache_order_.pop_front();
            if(const auto found=shader_cache_.find(old);found!=shader_cache_.end()){found->second.erase(found->second.begin());if(found->second.empty())shader_cache_.erase(found);}}
    }
    return created;
}
std::uint64_t MetalGl::graphics_shader_prefetch(std::uint32_t stage,std::span<const std::uint8_t> bytes,
                                              const std::shared_ptr<SharedWake>& wake,bool library){
    // 只用於 DXBC 容器（SM4／5 與 DXIL，stage 0～5 與 mesh／amplification 的 7／8）；D3D9 legacy 與串流輸出容器照常同步建立。背景序列佇列呼叫 graphics_shader
    // 完成 HLSLcc／SPIR-V 轉譯（Metal 程式庫本來就非同步編譯）並放進快取；呼叫端以票號等待後重試，命中快取即直接取得。
    // 雙人成行每輪約 432 個（轉譯中位 0.9 ms、p90 約 14 ms），操作中仍持續出現；原本在協調者持獨占映射鎖並等命令執行緒排空時
    // 同步轉譯。X64ARM_SHADER_ASYNC=0 關閉。
    static const bool enabled=[] {const auto* value=std::getenv("X64ARM_SHADER_ASYNC");return !value || std::string_view(value)!="0";}();
    static const bool trace=std::getenv("X64ARM_TRACE_SHADER_ASYNC")!=nullptr;
    if(!enabled || !metal_independent_shader(stage,bytes)){
        if(trace)std::fprintf(stderr,"[shader_async] prefetch skip enabled=%d stage=%u size=%zu magic=%x\n",enabled?1:0,stage,bytes.size(),bytes.size()>=4?metal_word(bytes,0):0U);
        return 0;
    }
    std::uint64_t key=UINT64_C(1469598103934665603)^stage;for(const auto value:bytes){key^=value;key*=UINT64_C(1099511628211);}
    const std::uint64_t ticket=key?key:1;
    // 轉譯完成就會進快取，但票號可能還在等原生程式庫（見下方 settle）：這時仍回傳票號，管線的每個階段才都等得到。
    if(library){
        const std::lock_guard lock(shader_jobs_mutex_);
        if(const auto job=shader_jobs_.find(ticket);job!=shader_jobs_.end()){if(wake)job->second=wake;return ticket;}
    }
    {
        const std::lock_guard lock(shader_cache_mutex_);
        if(const auto found=shader_cache_.find(key);found!=shader_cache_.end())for(const auto& cached:found->second)
            if(cached->stage==stage && cached->same_code(bytes)){
                if(trace)std::fprintf(stderr,"[shader_async] prefetch cached stage=%u key=%llx\n",stage,static_cast<unsigned long long>(key));
                return 0;
            }
    }
    const std::lock_guard lock(shader_jobs_mutex_);
    if(shader_failed_.contains(ticket))return 0;
    if(const auto job=shader_jobs_.find(ticket);job!=shader_jobs_.end()){
        if(wake)job->second=wake;
        return ticket;
    }
    // 第 0 條序列佇列給 HLSLcc（不能同時執行）；DXIL／SM5.1 輪流分到其餘幾條，新區域一次建立數百個 PSO 時不必逐份排隊。
    // HLSLcc 的結果已在跨程序快取時同樣不必轉譯：先到其餘幾條核對，沒有才轉到第 0 條。遊戲每次啟動都會重建數萬份，
    // 全部排在同一條時，光是逐份取回就要數十秒。X64ARM_SHADER_CACHED_LANES=0 恢復一律排在第 0 條（對照用）。
    static const bool cached_lanes=[] {const auto* value=std::getenv("X64ARM_SHADER_CACHED_LANES");return !value || std::string_view(value)!="0";}();
    const auto lane_queue=[&](std::size_t lane)->dispatch_queue_t{
        auto& queue=shader_queues_[lane];
        if(!queue)queue=dispatch_queue_create("x64arm.shader-compile",dispatch_queue_attr_make_with_qos_class(DISPATCH_QUEUE_SERIAL,QOS_CLASS_USER_INITIATED,0));
        return queue;
    };
    const bool modern=metal_modern_translation(stage,bytes),probe=!modern && cached_lanes && stage!=2;
    const auto queue=lane_queue(modern || probe?1+shader_lane_++%(shader_queues_.size()-1):0);
    const auto translator=probe?lane_queue(0):nil;
    const auto copy=std::make_shared<std::vector<std::uint8_t>>(bytes.begin(),bytes.end());
    shader_jobs_.emplace(ticket,wake);
    // 原生驅動在建立管線的呼叫內就編譯完成，遊戲因此在背景執行緒建立、下一幀直接使用。只等轉譯的話，剩下的編譯會落在第一次繪製，
    // 停住整個畫面。載入時一秒內建立數百份，逐份等完會拖長載入，那時維持只等轉譯。
    // X64ARM_D3D12_SHADER_SETTLE=0 一律只等轉譯（對照用）。
    static const bool settle_enabled=[] {const auto* value=std::getenv("X64ARM_D3D12_SHADER_SETTLE");return !value || std::string_view(value)!="0";}();
    const auto job_time=clock_gettime_nsec_np(CLOCK_UPTIME_RAW);auto& oldest=recent_shader_jobs_[recent_shader_job_++%recent_shader_jobs_.size()];
    const bool settle=library && settle_enabled && job_time-oldest>=UINT64_C(1000000000);oldest=job_time;
    const auto queued=std::chrono::steady_clock::now();
    dispatch_block_t work=^{@autoreleasepool{
        bool failed=false;const auto started=std::chrono::steady_clock::now();
        std::shared_ptr<MetalPendingLibrary> compiling;
        try{(void)graphics_shader_shared(stage,*copy,settle?&compiling:nullptr);}catch(...){failed=true;}
        if(trace)std::fprintf(stderr,"[shader_async] compiled stage=%u queued_ms=%.1f compile_ms=%.1f failed=%d\n",stage,
            std::chrono::duration<double,std::milli>(started-queued).count(),std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-started).count(),failed?1:0);
        dispatch_block_t finish=^{
            std::shared_ptr<SharedWake> notify;
            {
                const std::lock_guard done(shader_jobs_mutex_);
                auto job=shader_jobs_.find(ticket);
                notify=std::move(job->second);
                shader_jobs_.erase(job);
                if(failed)try{shader_failed_.insert(ticket);}catch(const std::bad_alloc&){}
            }
            // 先發布票號完成，再通知已登記等待的協調者。
            if(notify)notify->notify();
        };
        if(compiling){
            const auto settling=shader_settling_;dispatch_group_enter(settling);
            metal_urge_library(compiling);metal_when_library_done(compiling,^{finish();dispatch_group_leave(settling);});
        }
        else finish();
    }};
    if(translator)dispatch_async(queue,^{
        bool ready=false;
        try{const auto cached=metal_hlslcc_cache_key(stage,*copy);ready=cached && detail::shader_memory_cache_contains(*cached);}catch(const std::bad_alloc&){}
        if(ready)work();else dispatch_async(translator,work);
    });
    else dispatch_async(queue,work);
    return ticket;
}
// 背景佇列適合第一次轉譯；先前轉譯過的只需由共享快取取回（約 1 毫秒），排隊、停駐呼叫者再重試的往返反而占去多數時間。
// 遊戲每次啟動會由多條執行緒重建數萬個管線，由呼叫執行緒直接取回即可各自並行。
std::vector<std::shared_ptr<GraphicsShader>> MetalGl::graphics_shaders_prepared(std::span<const GraphicsShaderRequest> requests){
    if(requests.empty())return {};
    std::vector<std::shared_ptr<GraphicsShader>> result(requests.size());std::vector<std::size_t> missing;
    std::vector<std::uint64_t> keys;keys.reserve(requests.size());
    for(const auto& request:requests){
        if(!metal_independent_shader(request.stage,request.bytes))return {};
        std::uint64_t key=UINT64_C(1469598103934665603)^request.stage;for(const auto value:request.bytes){key^=value;key*=UINT64_C(1099511628211);}
        keys.push_back(key);
    }
    {
        // 票號仍在：背景正在轉譯，或零星建立時還在等原生程式庫，呼叫端要沿用原本的等待。
        const std::lock_guard lock(shader_jobs_mutex_);
        for(const auto key:keys)if(shader_jobs_.contains(key?key:1) || shader_failed_.contains(key?key:1))return {};
    }
    for(std::size_t i=0;i<requests.size();++i){
        const auto& request=requests[i];
        {
            const std::lock_guard lock(shader_cache_mutex_);
            if(const auto found=shader_cache_.find(keys[i]);found!=shader_cache_.end())for(const auto& cached:found->second)
                if(cached->stage==request.stage && cached->same_code(request.bytes)){result[i]=cached;break;}
        }
        if(result[i])continue;
        std::optional<detail::ShaderCacheKey> prepared;
        if(metal_modern_translation(request.stage,request.bytes)){
            if(request.stage!=2 && detail::shader_memory_cache_enabled())prepared=detail::shader_cache_key(request.stage,request.bytes);
        }else prepared=metal_hlslcc_cache_key(request.stage,request.bytes);
        if(!prepared || !detail::shader_memory_cache_contains(*prepared))return {};
        missing.push_back(i);
    }
    if(missing.empty())return result;
    {
        // 短時間內大量建立才在這裡取回；遊玩中零星建立時交給背景，票號會連原生程式庫一併等完（見 graphics_shader_prefetch 的 settle）。
        const auto now=clock_gettime_nsec_np(CLOCK_UPTIME_RAW);const std::lock_guard lock(shader_jobs_mutex_);
        if(now-recent_shader_jobs_[recent_shader_job_%recent_shader_jobs_.size()]>=UINT64_C(1000000000))return {};
        for(std::size_t i=0;i<missing.size();++i)recent_shader_jobs_[recent_shader_job_++%recent_shader_jobs_.size()]=now;
    }
    auto* const shaders=result.data();const auto* const pending=missing.data();const auto* const inputs=requests.data();
    const auto load=^(std::size_t n){@autoreleasepool{
        const auto i=pending[n];try{shaders[i]=graphics_shader_shared(inputs[i].stage,inputs[i].bytes);}catch(...){}
    }};
    if(missing.size()==1)load(0);else dispatch_apply(missing.size(),DISPATCH_APPLY_AUTO,load);
    // 取回失敗（快取剛被淘汰後轉譯失敗等）由原流程重做並回報。
    if(std::ranges::any_of(result,[](const auto& shader){return !shader;}))return {};
    return result;
}
bool MetalGl::graphics_shader_ticket_ready(std::uint64_t ticket){const std::lock_guard lock(shader_jobs_mutex_);return !shader_jobs_.contains(ticket);}
// 私有複本：共用快取中的編譯結果，但給新 serial 並清掉串流輸出狀態，供呼叫端之後自行設定。
std::shared_ptr<GraphicsShader> MetalGl::graphics_shader_private(std::uint32_t stage,std::span<const std::uint8_t> bytes){
    auto shared=graphics_shader(stage,bytes);
    if(const auto* native=dynamic_cast<const MetalShader*>(shared.get())){
        auto copy=std::make_shared<MetalShader>(*native);copy->serial=++shader_serial_;copy->stream_output.clear();copy->stream_strides={};copy->rasterized_stream={};return copy;
    }
    return shared;
}
// D3D9 陰影取樣器變體：繪製端已依 PS 物件快取，這裡只在編譯鎖內建立（不進內容快取，避免與無陰影版本同鍵）。
std::shared_ptr<GraphicsShader> MetalGl::graphics_legacy_shader_variant(std::uint32_t stage,std::span<const std::uint8_t> bytes,std::uint32_t shadow_samplers){
    if(!shadow_samplers)return graphics_shader(stage,bytes);
    const std::lock_guard compile(shader_compile_mutex_);return graphics_shader_create(stage,bytes,shadow_samplers);
}
// D3D12 靜態取樣器變體：同一份位元組碼可能搭配不同根簽章，鍵混入靜態取樣器內容；不放進一般內容快取（避免與無變體結果同鍵）。
std::shared_ptr<GraphicsShader> MetalGl::graphics_shader_static_samplers(std::uint32_t stage,std::span<const std::uint8_t> bytes,std::span<const GraphicsStaticSampler> statics){
    if(statics.empty())return graphics_shader(stage,bytes);
    std::uint64_t key=UINT64_C(1469598103934665603)^stage;
    const auto mix=[&](std::uint8_t value){key^=value;key*=UINT64_C(1099511628211);};
    for(const auto value:bytes)mix(value);
    for(const auto& sampler:statics){
        for(const auto word:{sampler.space,sampler.reg})for(unsigned i=0;i<4;++i)mix(static_cast<std::uint8_t>(word>>(8*i)));
        for(const auto value:sampler.desc)mix(value);
    }
    const auto cached=[&]()->std::shared_ptr<GraphicsShader>{
        const std::lock_guard lock(shader_cache_mutex_);
        if(const auto found=static_sampler_shaders_.find(key);found!=static_sampler_shaders_.end())for(const auto& [samplers,shader]:found->second)
            if(shader->stage==stage && std::ranges::equal(samplers,statics) && shader->same_code(bytes))return shader;
        return nullptr;
    };
    if(auto shader=cached())return shader;
    const std::lock_guard compile(shader_translation_mutex(key,stage,bytes));
    if(auto shader=cached())return shader;
    auto created=graphics_shader_create(stage,bytes,0,statics);
    if(auto native=std::dynamic_pointer_cast<MetalShader>(created)){
        native->content_key=key;native->debug_key=key;
        metal_cache_shader_source(*native);
        const std::lock_guard lock(shader_cache_mutex_);
        // 只有超出取樣器槽位的少數著色器會走這裡；超過 256 項時整批清空（被清掉者只是下次重新轉譯）。
        if(static_sampler_shaders_.size()>256)static_sampler_shaders_.clear();
        static_sampler_shaders_[key].push_back({{statics.begin(),statics.end()},std::move(native)});
    }
    return created;
}
// 診斷：X64ARM_METAL_OVERRIDE_DIR=<目錄>：目錄內有 <內容雜湊>.metal 時以該檔取代翻譯結果（只供 A/B 實驗，繫結不變）。
static void metal_override_source(std::uint32_t stage,std::span<const std::uint8_t> bytes,std::string& source){
    static const char* const directory=std::getenv("X64ARM_METAL_OVERRIDE_DIR");if(!directory || !*directory)return;
    std::uint64_t key=UINT64_C(1469598103934665603)^stage;for(const auto value:bytes){key^=value;key*=UINT64_C(1099511628211);}
    char hex[17];std::snprintf(hex,sizeof hex,"%016llx",static_cast<unsigned long long>(key));
    if(std::ifstream file(std::string(directory)+"/"+hex+".metal",std::ios::binary);file){
        std::ostringstream text;text<<file.rdbuf();source=text.str();
        std::fprintf(stderr,"[metal_override] %s\n",hex);
    }
}
std::shared_ptr<GraphicsShader> MetalGl::graphics_shader_create(std::uint32_t stage,std::span<const std::uint8_t> bytes,std::uint32_t shadow_samplers,std::span<const GraphicsStaticSampler> statics){@autoreleasepool{
    const bool modern=metal_modern_translation(stage,bytes);
    // DXBC 由 graphics_translate_shader 在真正轉譯時才取這把鎖；其餘（D3D9 與串流輸出）整段持有。
    std::unique_lock compile(shader_compile_mutex_,std::defer_lock);if(!modern && !metal_independent_shader(stage,bytes))compile.lock();
    // stage 6 是僅含輸出簽章的 SO 轉送物件；實際資料由目前綁定的 VS 產生。
    if(stage==6){
        if(bytes.size()<32 || metal_word(bytes,0)!=0x43425844 || metal_word(bytes,24)!=bytes.size())throw std::invalid_argument("SO 簽章容器不合法");
        auto shader=std::make_shared<MetalShader>();shader->stage=0;shader->serial=++shader_serial_;shader->bytecode.assign(bytes.begin(),bytes.end());return shader;
    }
    if(bytes.size()>=8 && (metal_word(bytes,0)>>16)==(stage==0?0xfffeU:0xffffU)){
        auto translated=graphics_legacy_shader(stage,bytes,shadow_samplers);auto shader=std::make_shared<MetalShader>();shader->stage=stage;shader->serial=++shader_serial_;shader->source=std::move(translated.source);shader->bindings=std::move(translated.bindings);shader->inputs=std::move(translated.inputs);shader->bytecode.assign(bytes.begin(),bytes.end());
        if(std::getenv("X64ARM_D3D9_CAPTURE_SURFACES"))if(const auto* folder=std::getenv("X64ARM_D3D9_CAPTURE_DIR");folder && *folder){std::filesystem::create_directories(folder);std::ofstream out(std::filesystem::path(folder)/("legacy-"+std::to_string(shader->serial)+"-stage-"+std::to_string(stage)+".metal"));out<<shader->source;}
        shader->writes_depth=stage==1 && shader->source.find("[[depth(")!=std::string::npos;
        // 位元碼驗證與轉譯仍在建立時完成。限制整個程序同時編譯的傳統著色器數量，避免載入時累積各份原始碼。
        static const bool async=[] {const auto* value=std::getenv("X64ARM_METAL_ASYNC_D3D9");return !value || std::string_view(value)!="0";}();
        auto options=metal_d3d_compile_options();
        NSString* entry=[NSString stringWithUTF8String:translated.entry.c_str()];
        if(async){
            static dispatch_semaphore_t slots=dispatch_semaphore_create(4);
            if(slots && metal_queue_shader_library(device_,*shader,shader->source,entry,options,slots))return shader;
        }
        NSError* error=nil;auto library=metal_library_with_source(device_,shader->source,options,&error);
        if(!library)throw std::invalid_argument("D3D9 Metal shader 編譯失敗："+std::string(error.localizedDescription.UTF8String)+"\n"+shader->source);
        shader->function=[library newFunctionWithName:entry];if(!shader->function)throw std::invalid_argument("D3D9 Metal shader 沒有入口");return shader;
    }
    if(modern){
        // VS／PS／CS 的 SM5.1 與 DXIL 沿用 SPIR-V 路徑。
        MetalStallScope timing("modern_translate",0,stage);
        GraphicsGeometryStream geometry;
        if(stage==2)geometry=graphics_modern_geometry_stream(bytes);
        auto translated=stage==2?std::move(geometry.shader):statics.empty()?graphics_modern_shader(stage,bytes):graphics_modern_shader(stage,bytes,statics);
        timing.next("modern_source");
        auto shader=std::make_shared<MetalShader>();
        shader->stage=stage;shader->serial=++shader_serial_;shader->bytecode.assign(bytes.begin(),bytes.end());shader->source=std::move(translated.source);
        metal_override_source(stage,bytes,shader->source);
        shader->bindings=std::move(translated.bindings);shader->inputs=std::move(translated.inputs);shader->threads=translated.threads;shader->buffer_sizes_slot=translated.buffer_sizes_slot;
        shader->mesh_info=translated.mesh_info;shader->shared_key=translated.cache_key;
        shader->signature_inputs=std::move(translated.signature_inputs);shader->signature_outputs=std::move(translated.signature_outputs);
        // 1D 貼圖以高度 1 的 2D 儲存（見 metal_texture1d.inc）；現代路徑的 MSL 同樣要把 texture1d 宣告與呼叫改成 2D，否則型別不符、取樣固定落在第 0 個 texel。
        metal_texture1d_shader(*shader);
        // 診斷：X64ARM_DUMP_MSL=<目錄> 也保存現代路徑（SM5.1／DXIL）的 MSL，檔名加 modern。
        if(const char* folder=std::getenv("X64ARM_DUMP_MSL");folder && *folder){std::ofstream out(std::filesystem::path(folder)/("stage"+std::to_string(stage)+"-"+std::to_string(shader->serial)+"-modern.metal"));out<<shader->source;}
        shader->isoline=stage==3 && translated.tess_info[graphics_tess_domain]==2;
        shader->modern_math=true;
        shader->writes_depth=stage==1 && metal_writes_depth(shader->source); // 沒有綁定深度時要補私有附件（見 graphics_draw_impl）
        shader->reduction_marker=shader->source.find(metal_reduction_marker)!=std::string::npos;
        shader->reduction_by_sampler=metal_reduction_by_sampler(*shader);
        if(shader->reduction_marker && !shader->reduction_by_sampler && metal_reduction_flag().load(std::memory_order_acquire)){shader->source=metal_reduction_source(std::move(shader->source));shader->reduction_enabled=true;}
        metal_reduction_publish(*shader);
        // HS／DS 要和 VS 一起依連結重新轉譯（見 graphics_modern_tessellation）；這裡只需綁定表與細分設定，不編譯單獨的 Metal 程式庫。
        if(stage==3 || stage==4)return shader;
        NSError* error=nil;auto options=metal_d3d_compile_options(true);
        if(stage==2){
            metal_dxil_geometry(*shader,geometry);
            const auto validation=shader->source+"\nkernel void x64GeometryValidate() {}\n";
            if(!metal_library_with_source(device_,validation,options,&error))
                throw std::invalid_argument("Metal 幾何運算著色器編譯失敗："+std::string(error.localizedDescription.UTF8String));
            return shader;
        }
        timing.next("modern_library");
        if(metal_queue_shader_library(device_,*shader,shader->source,[NSString stringWithUTF8String:translated.entry.c_str()],options))return shader;
        MetalStallScope validation_timing("shader_validation_sync",shader->serial,stage);
        auto library=metal_library_with_source(device_,shader->source,options,&error);
        if(!library)throw std::invalid_argument("Metal 著色器編譯失敗："+std::string(error.localizedDescription.UTF8String)+"\n"+shader->source);
        shader->function=[library newFunctionWithName:[NSString stringWithUTF8String:translated.entry.c_str()]];if(!shader->function)throw std::invalid_argument("Metal 著色器沒有入口");
        if(stage==5){shader->compute=[device_ newComputePipelineStateWithFunction:shader->function error:&error];if(!shader->compute)throw std::invalid_argument("Metal compute pipeline 建立失敗："+std::string(error.localizedDescription.UTF8String));shader->function=nil;}
        return shader;
    }
    return graphics_translate_shader(stage,bytes,nullptr);
}}
std::shared_ptr<GraphicsShader> MetalGl::graphics_compute_source(const GraphicsModernShader& source){@autoreleasepool{
    // 與 SM5.1／DXIL 路徑相同的 compute pipeline 建立；fast math 開啟（相容層核心自行處理精度需求）。
    auto shader=std::make_shared<MetalShader>();shader->stage=5;shader->serial=++shader_serial_;shader->source=source.source;
    shader->bindings=source.bindings;shader->threads=source.threads;
    NSError* error=nil;auto options=[MTLCompileOptions new];metal_use_shader_language(options);options.fastMathEnabled=YES;
    auto library=metal_library_with_source(device_,shader->source,options,&error);
    if(!library)throw std::invalid_argument("Metal 核心編譯失敗："+std::string(error.localizedDescription.UTF8String)+"\n"+shader->source);
    shader->function=[library newFunctionWithName:[NSString stringWithUTF8String:source.entry.c_str()]];if(!shader->function)throw std::invalid_argument("Metal 核心沒有入口");
    shader->compute=[device_ newComputePipelineStateWithFunction:shader->function error:&error];
    if(!shader->compute)throw std::invalid_argument("Metal compute pipeline 建立失敗："+std::string(error.localizedDescription.UTF8String));
    return shader;
}}
std::shared_ptr<GraphicsShader> MetalGl::graphics_translate_shader(std::uint32_t stage,std::span<const std::uint8_t> bytes,GLSLCrossDependencyData* shared){@autoreleasepool{
    MetalStallScope translation_timing("shader_translation",0,stage);
    if(stage>5)throw std::invalid_argument("Metal 著色器階段不合法");
    // 先檢查容器與 token 邊界，避免把截斷的客體資料交給第三方解碼器。
    if(bytes.size()<32 || metal_word(bytes,0)!=0x43425844 || metal_word(bytes,24)!=bytes.size() || metal_word(bytes,28)>64 || 32ULL+4ULL*metal_word(bytes,28)>bytes.size())throw std::invalid_argument("DXBC 容器不合法");
    bool code=false;
    for(unsigned i=0;i<metal_word(bytes,28);++i){const auto off=metal_word(bytes,32+4*i);if(off>bytes.size()-8)throw std::invalid_argument("DXBC 區塊越界");const auto n=metal_word(bytes,off+4);if(std::uint64_t{off}+8+n>bytes.size())throw std::invalid_argument("DXBC 區塊長度不合法");const auto tag=metal_word(bytes,off);
        if(tag==0x52444853 || tag==0x58454853){if(n<8 || n%4 || metal_word(bytes,off+12)!=n/4)throw std::invalid_argument("DXBC token 長度不合法");const auto version=metal_word(bytes,off+8);const unsigned expected=stage==0?1:stage==1?0:stage==2?2:stage==3?3:stage==4?4:5;if((version>>16)!=expected || ((version>>4)&15)<4 || ((version>>4)&15)>5)throw std::invalid_argument("DXBC 著色器階段不符");for(std::uint32_t at=2;at<n/4;){const auto token=metal_word(bytes,off+8+4*at);const auto len=(token&0x7ff)==53?metal_word(bytes,off+12+4*at):(token>>24)&0x7f;if(!len || len>n/4-at)throw std::invalid_argument("DXBC 指令截斷");at+=len;}code=true;}
    }
    if(!code)throw std::invalid_argument("DXBC 沒有 shader model 4／5 token");
    if(const char* directory=std::getenv("X64ARM_DUMP_DXBC");directory && *directory){
        // 只在明確開啟診斷時保存原始 bytecode，供離線重現轉譯問題。
        static std::atomic<std::uint64_t> sequence{};
        const auto path=std::filesystem::path(directory)/(std::to_string(getpid())+"-"+std::to_string(++sequence)+"-stage"+std::to_string(stage)+".dxbc");
        std::filesystem::create_directories(path.parent_path());std::ofstream output(path,std::ios::binary);
        output.write(reinterpret_cast<const char*>(bytes.data()),static_cast<std::streamsize>(bytes.size()));
        if(!output)throw std::runtime_error("無法保存 DXBC 診斷資料");
    }
    if((stage==3 || stage==4) && !shared){
        auto shader=std::make_shared<MetalShader>();shader->stage=stage;shader->serial=++shader_serial_;shader->bytecode.assign(bytes.begin(),bytes.end());
        // HS／DS 要和前一階段一起翻譯（細分管線建立時才做）；這裡先單獨翻譯一次取得暫存器綁定表，
        // D3D12 依綁定表決定要解析哪些根參數，描述元池也依它複製槽位。單獨翻譯失敗時維持空表（D3D11 不依賴此表）。
        try{GLSLCrossDependencyData local;if(auto translated=std::dynamic_pointer_cast<MetalShader>(graphics_translate_shader(stage,bytes,&local)))shader->bindings=translated->bindings;}
        catch(const std::exception&){}
        return shader;
    }
    const auto translate=[&]{
        const std::lock_guard compile(shader_compile_mutex_); // 曲面細分等直接呼叫者與背景編譯共用 HLSLcc
        struct Reflection final:HLSLccReflection {
            std::map<std::string,std::uint32_t> constants,buffers,textures,inputs;
            std::array<std::uint32_t,3> threads{1,1,1};std::string error;
            std::array<unsigned,4> tessellation{};
            void OnTessellationInfo(unsigned partition,unsigned winding,unsigned factor,unsigned patches)override{tessellation={partition,winding,factor,patches};}
            void OnDiagnostics(const std::string& message,int,bool bad)override{
                if(bad)error+=message;
                else if(static const bool trace=std::getenv("X64ARM_TRACE_GRAPHICS_ERRORS")!=nullptr;trace)std::fprintf(stderr,"[metal] 著色器轉譯：%s\n",message.c_str());
            }
            void OnInputBinding(const std::string& name,int bind)override{
                // Metal 的宣告使用 input.SEMANTIC；DXBC signature 只保存 SEMANTIC。
                // 使用轉譯器分配的位置，不能由原始暫存器編號推測活躍 attribute。
                const auto key=name.starts_with("input.")?name.substr(6):name;
                inputs[key]=static_cast<std::uint32_t>(bind);
            }
            void OnConstantBufferBinding(const std::string& name,int bind)override{constants[name]=static_cast<std::uint32_t>(bind);}
            void OnBufferBinding(const std::string& name,int bind,bool)override{buffers[name]=static_cast<std::uint32_t>(bind);}
            void OnTextureBinding(const std::string& name,int bind,int,bool,HLSLCC_TEX_DIMENSION,bool)override{textures[name]=static_cast<std::uint32_t>(bind);}
            void OnThreadGroupSize(unsigned x,unsigned y,unsigned z)override{threads={x,y,z};}
        } reflection;
        GLSLShader translated;GLSLCrossDependencyData deps;HLSLccSamplerPrecisionInfo precision;
        std::vector<std::uint32_t> aligned((bytes.size()+3)/4);std::memcpy(aligned.data(),bytes.data(),bytes.size());
        // 診斷：X64ARM_METAL_DUMP_PENDING=<目錄> 時每次轉譯前覆寫 pending.bin（翻譯器本身崩潰時留下觸發的那支著色器）。
        if(static const char* pending=std::getenv("X64ARM_METAL_DUMP_PENDING");pending && *pending){
            if(auto* out=std::fopen((std::string(pending)+"/pending.bin").c_str(),"wb")){std::fwrite(bytes.data(),1,bytes.size(),out);std::fflush(out);std::fclose(out);}
        }
        if(!TranslateHLSLFromMem(reinterpret_cast<const char*>(aligned.data()),HLSLCC_FLAG_INOUT_SEMANTIC_NAMES|HLSLCC_FLAG_UNIFORM_BUFFER_OBJECT|HLSLCC_FLAG_TRANSLATE_MATRICES|(shared?HLSLCC_FLAG_METAL_TESSELLATION:0),LANG_METAL,nullptr,shared?shared:&deps,precision,reflection,&translated)){
            // 診斷：X64ARM_DUMP_DXBC=<目錄> 保存轉譯失敗的 DXBC（檔名為階段與內容雜湊），供離線重現。
            if(const char* folder=std::getenv("X64ARM_DUMP_DXBC");folder && *folder){std::uint64_t hash=1469598103934665603ULL;for(const auto value:bytes){hash^=value;hash*=1099511628211ULL;}
                std::ofstream out(std::filesystem::path(folder)/("failed-stage"+std::to_string(stage)+"-"+std::to_string(hash)+".dxbc"),std::ios::binary);out.write(reinterpret_cast<const char*>(bytes.data()),static_cast<std::streamsize>(bytes.size()));}
            throw std::invalid_argument("DXBC 至 Metal 轉譯失敗："+reflection.error);
        }
        if(!reflection.error.empty())throw std::invalid_argument("DXBC 至 Metal 語義不支援："+reflection.error);
        auto shader=std::make_shared<MetalShader>();shader->stage=stage;shader->threads=reflection.threads;
        // D3D 的 SV_InstanceID 從 0 起算，不含 StartInstanceLocation；Metal 的 [[instance_id]] 含 base instance，要讓 HLSLcc 產生的減法生效。
        shader->source="#define UNITY_SUPPORT_INDIRECT_BUFFERS 1\n"+translated.sourceCode;
        shader->tessellation=reflection.tessellation;
        metal_shader_varyings(*shader,translated.reflection);if(stage==2)metal_geometry_metadata(*shader,bytes);
        const auto matching=[&](const std::map<std::string,std::uint32_t>& names,const std::string& name)->std::uint32_t{auto it=names.find(name);if(it!=names.end())return it->second;for(const auto& [key,slot]:names)if(key=="_"+name || key.ends_with(name))return slot;throw std::invalid_argument("Metal 反射找不到資源："+name);};
        // DXBC 資源陣列的名稱可含 [n]，Metal 宣告會將括號改成底線。
        // 每個實際宣告獨立查表，不能假定 HLSL 暫存器與 Metal binding 連續。
        const auto samplers=metal_sampler_bindings(shader->source);
        const auto has_name=[&](const auto& map,const std::string& name){return map.contains(name) || map.contains("_"+name) || (shared && std::any_of(map.begin(),map.end(),[&](const auto& item){return item.first.ends_with("_"+name);}));};
        for(const auto& binding:translated.reflection.psResourceBindings){
            const auto type=static_cast<unsigned>(binding.eType);
            std::string base=binding.name;for(auto& character:base)if(character=='[' || character==']')character='_';
            for(unsigned j=0;j<binding.ui32BindCount;++j){std::uint32_t native=0,kind=0;const auto name=base+(j?std::to_string(j):std::string{});
                if(type==0){auto constant=name;if(!constant.empty() && constant[0]=='$')constant=(shared?"":stage==0?"V":stage==1?"F":stage==2?"G":"")+constant.substr(1);native=matching(reflection.constants,constant);kind=0;}
                else if(type==3){if(!has_name(samplers,name) && !has_name(samplers,"x64arm_sampler_"+name))continue;native=matching(samplers,name);kind=2;}
                else if(has_name(reflection.textures,name)){native=matching(reflection.textures,name);kind=type==4?5:1;}
                else if(has_name(reflection.buffers,name)){native=matching(reflection.buffers,name);kind=ShaderInfo::ResourceTypeToResourceGroup(binding.eType)==RGROUP_UAV?4:3;}
                else continue;
                const bool sm51=translated.reflection.ui32MajorVersion==5 && translated.reflection.ui32MinorVersion==1;
                shader->bindings.push_back({kind,binding.ui32BindPoint+j,native&0xffff,(native>>16)?(native>>16)-1:UINT32_MAX,binding.ui32Space,0,sm51?binding.ui32SourceBindPoint+j:UINT32_MAX,static_cast<std::uint32_t>(binding.eDimension)});
            }
        }
        // 診斷：X64ARM_METAL_MODERN_TEXTURE1D=0 不轉換現代路徑的一維 texture（對照用；轉換是正確行為，預設開啟）。
        // X64ARM_TRACE_TEXTURE1D=1 列出含一維 texture 的著色器鍵（同 X64ARM_METAL_DUMP_KEYS 的雜湊）；X64ARM_TRACE_TEXTURE1D_SKIP=<鍵,…>
        // 只對指定的著色器不轉換，用來找出行為差異來自哪一支。兩者都會略過跨程序著色器快取（見下方 cache_key）。
        static const bool modern_texture1d=[] {const auto* value=std::getenv("X64ARM_METAL_MODERN_TEXTURE1D");return !value || std::string_view(value)!="0";}();
        static const bool trace_texture1d=std::getenv("X64ARM_TRACE_TEXTURE1D")!=nullptr;
        static const char* skip_texture1d=std::getenv("X64ARM_TRACE_TEXTURE1D_SKIP");
        bool convert_texture1d=modern_texture1d;
        if(convert_texture1d && (trace_texture1d || skip_texture1d) && shader->source.find("texture1d")!=std::string::npos){
            std::uint64_t key=UINT64_C(1469598103934665603)^stage;for(const auto value:bytes){key^=value;key*=UINT64_C(1099511628211);}
            char hex[17];std::snprintf(hex,sizeof hex,"%016llx",static_cast<unsigned long long>(key));
            if(skip_texture1d && std::string_view(skip_texture1d).find(hex)!=std::string_view::npos)convert_texture1d=false;
            if(trace_texture1d)std::fprintf(stderr,"[metal_texture1d] key=%s stage=%u %s\n",hex,stage,convert_texture1d?"轉換":"略過");
        }
        if(convert_texture1d)metal_texture1d_shader(*shader);
        if(!shared)metal_buffer_shader(*shader);
        for(const auto& input:translated.reflection.psInputSignatures){
            if(input.eSystemValueType!=NAME_UNDEFINED)continue;
            const auto name=input.semanticName+std::to_string(input.ui32SemanticIndex);std::optional<std::uint32_t> slot;
            if(auto it=reflection.inputs.find(name);it!=reflection.inputs.end())slot=it->second;
            else if(auto prefixed=reflection.inputs.find("_"+name);prefixed!=reflection.inputs.end())slot=prefixed->second;
            else if(shared)for(const auto& [key,v]:reflection.inputs)if(key.ends_with("_"+name)){slot=v;break;}
            // signature 可保留已最佳化移除的輸入；未產生 Metal 宣告就不建立 fetch。
            if(slot)shader->inputs.push_back({input.semanticName,input.ui32SemanticIndex,*slot,input.eComponentType==INOUT_COMPONENT_UINT32?1U:input.eComponentType==INOUT_COMPONENT_SINT32?2U:0U});
        }
        return shader;
    };
    // 共享結果只用於獨立翻譯；VS／HS／DS 的合成與幾何階段仍走各自的相依流程。
    const auto cache_key=shared?std::nullopt:metal_hlslcc_cache_key(stage,bytes);
    const bool separate_vertex_mad=metal_separate_vertex_mad();
    std::shared_ptr<MetalShader> shader;
    if(cache_key)try{
        if(const auto cached=detail::shader_memory_cache_find(*cache_key)){
            auto decoded=std::make_shared<MetalShader>();
            if(decode_metal_hlslcc_shader(*cached,*decoded))shader=std::move(decoded);
        }
    }catch(const std::bad_alloc&){}
    const bool prepared=bool(shader);
    if(!shader)shader=translate();
    if(!shared)metal_override_source(stage,bytes,shader->source);
    // 共用記錄只存翻譯結果。編譯選項和連結變體在命中時也必須使用本次程序的數學模式。
    shader->modern_math=metal_hlslcc_relaxed();
    shader->stage=stage;shader->serial=++shader_serial_;shader->bytecode.assign(bytes.begin(),bytes.end());
    shader->writes_depth=stage==1 && metal_writes_depth(shader->source);
    if(shared){if(const char* folder=std::getenv("X64ARM_DUMP_DXBC");folder && *folder){std::ofstream out(std::filesystem::path(folder)/("tess-stage-"+std::to_string(stage)+".metal"));out<<shader->source;}}
    if(shared)return shader;
    // VS 接到 GS 時可以只輸出自訂 varying，裁切位置由 GS 產生。
    const bool intermediate=stage==0 && std::none_of(shader->output_varyings.begin(),shader->output_varyings.end(),[](const auto& v){return v.system==NAME_POSITION;});
    // 沒有任何輸出的頂點著色器（例如只搭配串流輸出或不光柵化的流程）：HLSLcc 產生「return output;」卻不宣告 Mtl_VertexOut 與 output。
    // D3D11 接受這種著色器；補上只含位置的輸出結構並回傳零（w=0 的頂點會被裁掉，不會繪出任何東西）。
    if(!prepared && stage==0 && shader->source.find("struct Mtl_VertexOut")==std::string::npos && shader->source.find("Mtl_VertexOut xlatMtlMain(")!=std::string::npos &&
       shader->source.find("Mtl_VertexOut output")==std::string::npos){
        const auto at=shader->source.find(shader->source.find("vertex Mtl_VertexOut xlatMtlMain(")!=std::string::npos?"vertex Mtl_VertexOut xlatMtlMain(":"Mtl_VertexOut xlatMtlMain(");
        shader->source.insert(at,"struct Mtl_VertexOut\n{\n    float4 mtl_Position [[ position ]];\n};\n\n");
        metal_replace(shader->source,"    return output;","    Mtl_VertexOut output = {};\n    return output;");
    }
    // 像素輸出分量少於目標格式：D3D11 允許（未寫的分量未定義），Metal 卻要求色彩輸出的分量足夠，寫入遮罩排除也不行
    //（實測 float3 輸出到 RGB10A2 一律建立管線失敗）。輸出結構的色彩成員一律補成 4 分量，函式內的存取改用原本分量數的 swizzle（可讀可寫）。
    if(!prepared && stage==1)if(const auto begin=shader->source.find("struct Mtl_FragmentOut");begin!=std::string::npos){
        const auto end=shader->source.find("};",begin);
        if(end!=std::string::npos){
            static const std::regex member(R"(\b(float|half|int|uint|short|ushort)([123]?)(\s+)(\w+)(\s*\[\[\s*color\s*\())");
            std::string block=shader->source.substr(begin,end-begin),padded;std::vector<std::pair<std::string,unsigned>> widened;
            std::size_t last=0;
            for(std::sregex_iterator it(block.begin(),block.end(),member),done;it!=done;++it){
                const auto& m=*it;const unsigned count=m[2].length()?static_cast<unsigned>(m[2].str()[0]-'0'):1U;
                padded+=block.substr(last,static_cast<std::size_t>(m.position(0))-last);
                padded+=m[1].str()+"4"+m[3].str()+m[4].str()+m[5].str();last=static_cast<std::size_t>(m.position(0)+m.length(0));
                widened.emplace_back(m[4].str(),count);
            }
            if(!widened.empty()){
                padded+=block.substr(last);
                std::string body=shader->source.substr(end);
                for(const auto& [name,count]:widened){
                    const std::regex use("output\\."+name+"(?![\\w.])");
                    body=std::regex_replace(body,use,"output."+name+"."+std::string("xyzw").substr(0,count));
                }
                // 補上的分量給確定值（0，alpha 為 1），不讓未初始化的值流到之後讀取這些通道的 pass。
                std::string init;
                for(const auto& [name,count]:widened){init+=" output."+name+"=0;";if(count<4)init+=" output."+name+".w=1;";}
                const std::regex declaration(R"((\bMtl_FragmentOut\s+output\s*;))");
                body=std::regex_replace(body,declaration,"$1"+init,std::regex_constants::format_first_only);
                shader->source=shader->source.substr(0,begin)+padded+body;
            }
        }
    }
    if(!prepared && stage==0 && !intermediate && separate_vertex_mad){
        // DXBC MAD 允許分開捨入。與明列 MUL、ADD 的頂點程式採用同一捨入方式，讓深度前置遍與等深度材質遍一致。
        // 此設定會改變原文，必須分開存放兩個版本。
        metal_replace(shader->source,"#if !(__HAVE_FMA__)","#if 1");
        shader->source.insert(0,"#pragma clang fp contract(off)\n");
    }
    // 頂點與像素輸出只整理一次，避免每次啟動都重做整段字串搜尋、複製和改寫。
    if(!prepared && cache_key)try{detail::shader_memory_cache_store(*cache_key,encode_metal_hlslcc_shader(*shader));}catch(const std::bad_alloc&){}
    shader->shared_key=cache_key;
    // 命中跨程序快取也從同一份原文推導，無須修改快取格式。細分共用程式仍用整張表。
    if(shader->buffer_views_slot!=UINT32_MAX){
        static const bool prefix=[] {const auto* setting=std::getenv("X64ARM_METAL_BUFFER_VIEW_PREFIX");
            return !setting || std::string_view(setting)!="0";}();
        if(prefix)shader->buffer_view_count=static_cast<std::uint8_t>(metal_buffer_view_prefix(shader->source));
    }
    // 診斷：X64ARM_DUMP_MSL=<目錄> 保存轉譯後的 MSL（檔名含階段與序號，與繪製追蹤的 vs／ps／cs 編號相同）。
    if(const char* folder=std::getenv("X64ARM_DUMP_MSL");folder && *folder){std::ofstream out(std::filesystem::path(folder)/("stage"+std::to_string(stage)+"-"+std::to_string(shader->serial)+".metal"));out<<shader->source;}
    if(stage==2){shader->geometry_original=shader->source;shader->source=metal_geometry_clean(shader->source);}
    // 仍編譯驗證 VS 主體，真正執行沿用幾何管線的 rasterization-disabled capture。
    // 此路徑先由原始 EXE A/B 驗證；開關不影響 GPU 執行位置或浮點模式。
    if(stage==5)if(const auto* compact=std::getenv("X64ARM_METAL_COMPUTE_LOOP_COMPACTION");compact && std::string_view(compact)=="1"){
        unsigned block=1;if(const auto* value=std::getenv("X64ARM_METAL_COMPUTE_LOOP_BLOCK")){const auto parsed=std::string_view(value);if(parsed=="2")block=2;else if(parsed=="4")block=4;else if(parsed=="8")block=8;else if(parsed=="16")block=16;}
        auto folded=metal_compact_compute_loops(shader->source,block);
        if(folded!=shader->source)std::fprintf(stderr,"[metal-compute-loop] source_bytes=%zu compacted_bytes=%zu\n",shader->source.size(),folded.size());
        shader->source=std::move(folded);
    }
    // 一般 VS／PS／CS 直接交給編譯器，只有驗證用入口需要另一份可修改的文字。
    std::string validation;
    if(stage==2)validation=shader->source+"\nkernel void x64GeometryValidate() {}\n";
    if(intermediate){
        validation=metal_strip_attributes(stage==2?validation:shader->source);
        metal_replace(validation,"vertex Mtl_VertexOut xlatMtlMain(","Mtl_VertexOut xlatMtlMain(");
        validation+="\nkernel void x64VertexValidate() {}\n";
    }
    const auto& compilation=stage==2 || intermediate?validation:shader->source;
    NSError* error=nil;auto options=metal_d3d_compile_options(shader->modern_math);
    // 一般 VS／PS／CS 改為非同步編譯：讀檔時 UE4 連續建立大量著色器，原本每個都在建立呼叫內等 Metal 編譯器
    // （讀檔時段主執行緒約 15%）。多個編譯同時在 Metal 編譯服務進行，第一次繪製／運算才等待結果。
    // 僅供驗證的 GS 與 VS→GS 中介編譯維持同步（沒有後續使用點可回報錯誤）。X64ARM_METAL_ASYNC_SHADER=0 關閉。
    const auto* warm_key=cache_key && (stage<=1 || (stage==5 && metal_warm_compute())) && !intermediate && metal_warm_wait_us()?&*cache_key:nullptr;
    std::shared_ptr<MetalWarmLibraries> warm;bool start_warmup=false;
    if(warm_key){
        const std::lock_guard guard(shader_cache_mutex_);
        start_warmup=!shader_warm_started_;shader_warm_started_=true;warm=shader_warm_;
    }
    if(start_warmup){
        try{
            auto libraries=metal_start_library_warmup(device_,*warm_key);
            // 幾何繪製可與背景轉譯同時執行。只在發布指標時取鎖。
            std::lock_guard guard(shader_cache_mutex_);
            warm=shader_warm_=std::move(libraries);
        }catch(const std::bad_alloc&){}
    }
    if(stage!=2 && !intermediate && metal_queue_shader_library(device_,*shader,compilation,stage==5?@"computeMain":@"xlatMtlMain",options,
                                                                  nullptr,warm_key,warm.get()))return shader;
    MetalStallScope validation_timing("shader_validation_sync",shader->serial,stage);
    auto library=metal_library_with_source(device_,compilation,options,&error);
    if(!library)throw std::invalid_argument("Metal 著色器編譯失敗："+std::string(error.localizedDescription.UTF8String)+"\n"+compilation);
    if(stage==2 || intermediate)return shader;
    shader->function=[library newFunctionWithName:stage==5?@"computeMain":@"xlatMtlMain"];if(!shader->function)throw std::invalid_argument("Metal 著色器沒有入口");
    if(stage==5){shader->compute=[device_ newComputePipelineStateWithFunction:shader->function error:&error];if(!shader->compute)throw std::invalid_argument("Metal compute pipeline 建立失敗："+std::string(error.localizedDescription.UTF8String));shader->function=nil;}
    return shader;
}}
