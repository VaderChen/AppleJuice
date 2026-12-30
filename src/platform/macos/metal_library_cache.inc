// 原生 Metal IR 以完整原始碼、編譯選項及系統版本識別；引擎 UUID 改變不會使它失效。
// 離線產生工具負責限額與原子發布；執行時只讀取，損毀或不相容便回到原生編譯。
// 頂點位置在深度預先繪製與著色 pass 間必須一致；兩個編譯入口共用同一份選項與 MSL 調整。
// 預設保留位置一致性；X64ARM_METAL_POSITION_INVARIANCE=0 僅供診斷對照。
// D3D 著色器的 Metal 編譯選項。同一管線的各變體（細分、幾何、片段連結、alpha test、非點、雙來源）必須共用同一設定，
// 位置計算才會一致（深度預先繪製與 EQUAL 測試），所以由產生它的著色器路徑決定（modern）。
// 預設：現代路徑（D3D12 的 SM5.1／DXIL，經 vkd3d→SPIRV-Cross）用 relaxed 數學模式＋快速超越函式——允許 FMA 與重組、保留 Inf／NaN，
// D3D 的 precise 運算由 SPIRV-Cross 包成 optnone 輔助函式不受影響；電馭叛客 Benchmark 熱快取 44.7→54.2（+21%），對馬 GPU −12%。
// D3D11（HLSLcc 轉譯的 SM4／5）2026-11-26 起同樣預設 relaxed：3DMark Fire Strike GT2 1080p 4 vCPU 31.8／31.8→35.8／36.1（+13%），
// 仁王第一關 GPU 每幀約 31→17～23 ms，畫面逐張比對一致；頂點位置仍以 preserveInvariance 與 MAD 分開捨入保護。D3D9 舊路徑維持 safe。
// X64ARM_METAL_HLSLCC_MATH=safe 只把 D3D11 路徑恢復 safe（對照用）。
// X64ARM_METAL_SHADER_MATH 覆寫全部路徑：safe、fastfunc（safe＋快速超越函式）、relaxed。
inline bool metal_hlslcc_relaxed() noexcept {static const bool enabled=[] {const auto* value=std::getenv("X64ARM_METAL_HLSLCC_MATH");return !value || std::string_view(value)!="safe";}();return enabled;}
// 頂點著色器的 MAD 以分開捨入的乘、加執行（與明列 MUL、ADD 的程式一致）；改變轉譯原文，跨程序快取的鍵要分開。
inline bool metal_separate_vertex_mad() noexcept {static const bool enabled=[] {const auto* value=std::getenv("X64ARM_METAL_VERTEX_SEPARATE_MAD");return !value || std::string_view(value)!="0";}();return enabled;}
// 產生的 MSL 以 3.1 為上限（SPIRV-Cross 的 set_msl_version 與 HLSLcc），編譯時也明確指定同一版本。不指定就使用系統最新版本，
// 而新版標準庫的貼圖型別樣板在每份著色器都要重新具現化，編譯時間是 3.1 的數倍，
// 輸出的 GPU 指令則相同。X64ARM_METAL_LANGUAGE=default 改用系統預設（對照用）。
inline void metal_use_shader_language(MTLCompileOptions* options) noexcept {
    static const bool enabled=[] {const auto* value=std::getenv("X64ARM_METAL_LANGUAGE");return !value || std::string_view(value)!="default";}();
    if(@available(macOS 14.0,*))if(enabled)options.languageVersion=MTLLanguageVersion3_1;
}
// 用到較新語法而無法以 3.1 編譯的原文，改以系統預設版本再試一次；不是因此失敗時回傳 nil。
inline MTLCompileOptions* metal_newer_language_options(MTLCompileOptions* options){
    if(@available(macOS 14.0,*)){
        const auto latest=[MTLCompileOptions new].languageVersion;
        if(options && options.languageVersion==MTLLanguageVersion3_1 && latest>MTLLanguageVersion3_1){
            MTLCompileOptions* copy=[options copy];copy.languageVersion=latest;return copy;
        }
    }
    return nil;
}
inline void metal_library_compiled(NSString* source,std::uint64_t start,bool built);
inline id<MTLLibrary> metal_new_library(id<MTLDevice> device,NSString* source,MTLCompileOptions* options,NSError** error){
    const auto start=clock_gettime_nsec_np(CLOCK_UPTIME_RAW);
    NSString* prepared=metal_prelude_source(source,options);
    if(prepared)if(id<MTLLibrary> library=[device newLibraryWithSource:prepared options:options error:nil]){metal_prelude_result(true,true);metal_library_compiled(source,start,true);return library;}
    if(id<MTLLibrary> library=[device newLibraryWithSource:source options:options error:error]){if(prepared)metal_prelude_result(false,true);metal_library_compiled(source,start,true);return library;}
    auto* newer=metal_newer_language_options(options);
    return newer?[device newLibraryWithSource:source options:newer error:error]:nil;
}
// X64ARM_TRACE_METAL_LIBRARY=<毫秒>：列出達到門檻的程式庫編譯（送出到完成的時間、原文長度與摘要）。命中系統快取約 0.1 ms，數十毫秒以上是重新編譯。
inline double metal_library_trace_limit() noexcept {static const double limit=[] {const auto* value=std::getenv("X64ARM_TRACE_METAL_LIBRARY");return value?std::atof(value):-1.0;}();return limit;}
inline void metal_library_compiled(NSString* source,std::uint64_t start,bool built){
    const double ms=double(clock_gettime_nsec_np(CLOCK_UPTIME_RAW)-start)/1e6;if(metal_library_trace_limit()<0 || ms<metal_library_trace_limit())return;
    const char* text=source.UTF8String;const std::size_t size=text?std::strlen(text):0;
    std::uint64_t hash=UINT64_C(1469598103934665603);for(std::size_t i=0;i<size;++i){hash^=static_cast<std::uint8_t>(text[i]);hash*=UINT64_C(1099511628211);}
    std::fprintf(stderr,"[metal_library] ms=%.1f bytes=%zu hash=%016llx urgent=%d built=%d end_unix_us=%lld\n",ms,size,static_cast<unsigned long long>(hash),
        [source hasSuffix:@"// urgent\n"]?1:0,built?1:0,static_cast<long long>(std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::system_clock::now().time_since_epoch()).count()));
}
inline void metal_new_library_async(id<MTLDevice> device,NSString* source,MTLCompileOptions* options,void(^completed)(id<MTLLibrary>,NSError*)){
    void(^handler)(id<MTLLibrary>,NSError*)=completed;
    if(metal_library_trace_limit()>=0){
        const auto start=clock_gettime_nsec_np(CLOCK_UPTIME_RAW);
        handler=^(id<MTLLibrary> library,NSError* failure){metal_library_compiled(source,start,library!=nil);completed(library,failure);};
    }
    NSString* prepared=metal_prelude_source(source,options);
    void(^original)(void)=^{
        [device newLibraryWithSource:source options:options completionHandler:^(id<MTLLibrary> library,NSError* failure){
            if(prepared && library)metal_prelude_result(false,true);
            auto* newer=library?nil:metal_newer_language_options(options);
            if(!newer){handler(library,failure);return;}
            [device newLibraryWithSource:source options:newer completionHandler:handler];
        }];
    };
    if(!prepared){original();return;}
    [device newLibraryWithSource:prepared options:options completionHandler:^(id<MTLLibrary> library,NSError* failure){
        if(library){metal_prelude_result(true,true);handler(library,failure);}else original();
    }];
}
inline MTLCompileOptions* metal_d3d_compile_options(bool modern=false){
    static const int forced=[] {const auto* text=std::getenv("X64ARM_METAL_SHADER_MATH");if(!text)return -1;const std::string_view value(text);return value=="relaxed"?2:value=="fastfunc"?1:0;}();
    const int mode=forced>=0?forced:modern?2:0;
    auto options=[MTLCompileOptions new];metal_use_shader_language(options);
    if(@available(macOS 15.0,*)){
        if(mode){options.mathMode=mode==2?MTLMathModeRelaxed:MTLMathModeSafe;options.mathFloatingPointFunctions=MTLMathFloatingPointFunctionsFast;return options;}
    }
    options.fastMathEnabled=NO;return options;
}
struct MetalLibraryCompilation {
    std::string source;MTLCompileOptions* options{};
};
// MSL 屬性「[[ 名稱 ]]」（中間允許空白）：at 指向 "[[" 時回傳屬性結束位置，否則 npos。
// 每支著色器的整份 MSL 都要找階段關鍵字與 [[position]]；原本用 std::regex，在 Forza Horizon 6 的著色器最佳化階段
// 占背景轉譯執行緒 19%（該執行緒滿載），改為手寫掃描，比對規則不變。
inline std::size_t metal_attribute_end(std::string_view source,std::size_t at,std::string_view name) noexcept {
    const auto space=[](char c){return c==' ' || c=='\t' || c=='\n' || c=='\v' || c=='\f' || c=='\r';};
    std::size_t i=at+2;while(i<source.size() && space(source[i]))++i;
    if(source.compare(i,name.size(),name)!=0)return std::string_view::npos;
    i+=name.size();while(i<source.size() && space(source[i]))++i;
    return source.compare(i,2,"]]")==0?i+2:std::string_view::npos;
}
// 頂點函式（獨立字詞 vertex 後接空白）或 mesh 函式（[[mesh]]）。
inline bool metal_source_outputs_position(std::string_view source) noexcept {
    const auto word=[](char c){return std::isalnum(static_cast<unsigned char>(c)) || c=='_';};
    const auto space=[](char c){return c==' ' || c=='\t' || c=='\n' || c=='\v' || c=='\f' || c=='\r';};
    for(auto at=source.find("vertex");at!=std::string_view::npos;at=source.find("vertex",at+1))
        if((at==0 || !word(source[at-1])) && at+6<source.size() && space(source[at+6]))return true;
    for(auto at=source.find("[[");at!=std::string_view::npos;at=source.find("[[",at+1))
        if(metal_attribute_end(source,at,"mesh")!=std::string_view::npos)return true;
    return false;
}
MetalLibraryCompilation metal_library_compilation(std::string_view source,MTLCompileOptions* options){
    static const bool enabled=[] {const auto* text=std::getenv("X64ARM_METAL_POSITION_INVARIANCE");return !text || std::string_view(text)!="0";}();
    if(!enabled)return {};
    // mesh shader 同樣輸出 [[position]]（可見性 pass 與以深度 EQUAL 重畫的材質 pass 各是一支 mesh shader）：relaxed 數學下兩支的
    // 位置運算可能差 1 ULP，會動的幾何（風吹植被）逐幀有部分像素通不過深度測試而閃爍，所以一併納入。
    if(!metal_source_outputs_position(source))return {};
    // 每個 [[position]] 換成 [[position, invariant]]（由左至右、不重疊）。
    std::string prepared;bool replaced=false;std::size_t copied=0;
    for(auto at=source.find("[[");at!=std::string_view::npos;){
        const auto end=metal_attribute_end(source,at,"position");
        if(end==std::string_view::npos){at=source.find("[[",at+1);continue;}
        if(!replaced){prepared.reserve(source.size()+64);replaced=true;}
        prepared.append(source,copied,at-copied);prepared+="[[position, invariant]]";copied=end;at=source.find("[[",end);
    }
    if(replaced)prepared.append(source,copied,std::string_view::npos);
    else{
        if(source.find("invariant")==std::string_view::npos)return {};
        prepared.assign(source);
    }
    MTLCompileOptions* copy=options?[options copy]:[MTLCompileOptions new];copy.preserveInvariance=YES;
    static const bool trace=std::getenv("X64ARM_TRACE_GRAPHICS_ERRORS")!=nullptr;
    static std::atomic<unsigned> reported{0};
    if(trace && reported.fetch_add(1,std::memory_order_relaxed)<4)std::fprintf(stderr,"metal_position_invariance prepared=1 preserve=1\n");
    return {std::move(prepared),copy};
}
struct MetalLibraryCacheRequest {
    std::string key,prefix;std::array<unsigned char,CC_SHA256_DIGEST_LENGTH> digest{};
    unsigned language{},math{},functions{};bool invariance{};
    explicit operator bool()const{return !key.empty();}
};
std::array<unsigned char,CC_SHA256_DIGEST_LENGTH> metal_library_digest(std::string_view bytes){
    std::array<unsigned char,CC_SHA256_DIGEST_LENGTH> result{};
    CC_SHA256(bytes.data(),static_cast<CC_LONG>(bytes.size()),result.data());return result;
}
MetalLibraryCacheRequest metal_library_request(std::string_view source,MTLCompileOptions* options){
    MetalLibraryCacheRequest request;
    static const bool enabled=[] {const auto* value=std::getenv("X64ARM_METAL_LIBRARY_CACHE");return !value || std::string_view(value)!="0";}();
    if(!enabled || source.empty() || source.size()>16U*1024U*1024U)return request;
    if(@available(macOS 15.0,*)){
        if(!options)options=[MTLCompileOptions new];
        // 其餘設定尚無離線對應時直接沿用完整原生路徑，不遺漏巨集、外部函式或連結契約。
        if(options.preprocessorMacros.count || options.libraries.count || options.libraryType!=MTLLibraryTypeExecutable ||
           options.optimizationLevel!=MTLLibraryOptimizationLevelDefault ||
           options.compileSymbolVisibility!=MTLCompileSymbolVisibilityDefault || options.allowReferencingUndefinedSymbols)return request;
        request.language=static_cast<unsigned>(options.languageVersion);request.math=static_cast<unsigned>(options.mathMode);
        request.functions=static_cast<unsigned>(options.mathFloatingPointFunctions);
        request.invariance=options.preserveInvariance;
        // 保留既有預設選項的快取身分；位置一致性另列入編譯契約，不與未啟用的 IR 混用。
        request.prefix="x64arm-metal-library-v1\n"+std::to_string(request.language)+":"+std::to_string(request.math)+":"+std::to_string(request.functions)+(request.invariance?":invariant":"")+"\n"+
            std::string(NSProcessInfo.processInfo.operatingSystemVersionString.UTF8String)+"\n";
        auto identity=request.prefix;identity.append(source);request.digest=metal_library_digest(identity);
        static constexpr char hex[]="0123456789abcdef";
        for(const auto byte:request.digest){request.key.push_back(hex[byte>>4]);request.key.push_back(hex[byte&15]);}
    }
    return request;
}
std::filesystem::path metal_library_cache_directory(){
    if(const auto* path=std::getenv("X64ARM_METAL_LIBRARY_CACHE_DIR");path && *path)return path;
    const auto root=generated_resource_cache_directory();return root.empty()?root:root/"metal-libraries-v1";
}
void metal_library_cache_note(bool hit,bool invalid=false){
    static const bool trace=std::getenv("X64ARM_METAL_LIBRARY_CACHE_TRACE")!=nullptr;
    if(!trace)return;
    static std::atomic<std::uint64_t> hits{},misses{},invalids{};
    if(hit)++hits;else ++misses;if(invalid)++invalids;
    const auto count=hits.load()+misses.load();
    if(count==1 || count%256==0)std::fprintf(stderr,"metal_library_cache requests=%llu hits=%llu misses=%llu invalid=%llu\n",
        static_cast<unsigned long long>(count),static_cast<unsigned long long>(hits.load()),
        static_cast<unsigned long long>(misses.load()),static_cast<unsigned long long>(invalids.load()));
}
id<MTLLibrary> metal_library_cached(id<MTLDevice> device,const MetalLibraryCacheRequest& request){
    if(!request)return nil;
    const auto directory=metal_library_cache_directory();if(directory.empty())return nil;
    const auto path=directory/(request.key+".ajmetallib");
    const int fd=::open(path.c_str(),O_RDONLY|O_CLOEXEC|O_NOFOLLOW);
    if(fd<0){metal_library_cache_note(false);return nil;}
    struct stat metadata{};std::vector<unsigned char> bytes;
    if(::fstat(fd,&metadata)==0 && S_ISREG(metadata.st_mode) && metadata.st_uid==::geteuid() &&
       metadata.st_size>72 && metadata.st_size<=64*1024*1024){
        bytes.resize(static_cast<std::size_t>(metadata.st_size));std::size_t offset=0;
        while(offset<bytes.size()){const auto count=::read(fd,bytes.data()+offset,bytes.size()-offset);if(count<=0)break;offset+=static_cast<std::size_t>(count);}
        if(offset!=bytes.size())bytes.clear();
    }
    ::close(fd);
    if(bytes.size()<=72 || std::memcmp(bytes.data(),"AJMTLIB1",8) ||
       std::memcmp(bytes.data()+8,request.digest.data(),32)) {metal_library_cache_note(false,true);return nil;}
    const std::string_view payload(reinterpret_cast<const char*>(bytes.data()+72),bytes.size()-72);
    const auto digest=metal_library_digest(payload);
    if(std::memcmp(bytes.data()+40,digest.data(),32)){metal_library_cache_note(false,true);return nil;}
    NSError* error=nil;
    auto data=dispatch_data_create(payload.data(),payload.size(),nullptr,DISPATCH_DATA_DESTRUCTOR_DEFAULT);
    auto library=[device newLibraryWithData:data error:&error];metal_library_cache_note(library!=nil,library==nil);return library;
}
void metal_library_capture(const MetalLibraryCacheRequest& request,std::string_view source){
    static const char* directory=std::getenv("X64ARM_METAL_LIBRARY_CAPTURE_DIR");
    if(!request || !directory || !*directory)return;
    try{
        const std::filesystem::path root(directory);std::error_code error;std::filesystem::create_directories(root,error);if(error)return;
        const auto metal=root/(request.key+".metal"),metadata=root/(request.key+".json");if(std::filesystem::exists(metadata,error))return;
        auto text=[NSData dataWithBytes:source.data() length:source.size()];
        if(![text writeToFile:[NSString stringWithUTF8String:metal.c_str()] atomically:YES])return;
        auto values=@{@"format":@1,@"key":[NSString stringWithUTF8String:request.key.c_str()],
            @"identity_prefix":[NSString stringWithUTF8String:request.prefix.c_str()],@"language":@(request.language),
            @"math":@(request.math),@"functions":@(request.functions),@"preserve_invariance":@(request.invariance)};
        auto json=[NSJSONSerialization dataWithJSONObject:values options:0 error:nil];
        [json writeToFile:[NSString stringWithUTF8String:metadata.c_str()] atomically:YES];
    }catch(const std::exception&){} // 診斷檔案失敗不影響執行。
}
id<MTLLibrary> metal_library_with_source(id<MTLDevice> device,std::string_view source,MTLCompileOptions* options,NSError** error,
                                        MetalLibraryCacheRequest* identity=nullptr){
    const auto compilation=metal_library_compilation(source,options);
    if(!compilation.source.empty()){source=compilation.source;options=compilation.options;}
    const auto request=metal_library_request(source,options);
    if(identity)*identity=request;
    if(auto library=metal_library_cached(device,request))return library;
    metal_library_capture(request,source);
    return metal_new_library(device,[[NSString alloc] initWithBytes:source.data() length:source.size() encoding:NSUTF8StringEncoding],options,error);
}
