#include "metal_depth_stencil.inc"
#include "metal_layered_rendering.inc"
#include "metal_unordered_clear.inc"
#include "metal_buffer_views.inc"
#include "metal_texture1d.inc"
// 每批命令數：累計這麼多個繪製／dispatch／緩衝上傳就提交命令緩衝，讓 GPU 提早開始（提交會結束沿用中的 render encoder）。
// X64ARM_METAL_BATCH=<數量>（16～8192）調整，對照用；預設 128。
static std::uint32_t metal_batch_limit(){static const std::uint32_t value=[] {const auto* text=std::getenv("X64ARM_METAL_BATCH");
    return text?std::clamp<std::uint32_t>(static_cast<std::uint32_t>(std::strtoul(text,nullptr,10)),16,8192):128U;}();return value;}
bool MetalGl::graphics_vertex_format_supported(std::uint32_t format){
    try{(void)metal_vertex_format(format);return true;}catch(const std::invalid_argument&){return false;}
}
// D3D11 的整數格式沒有平均 resolve 的定義。
static bool graphics_format_integer_msaa(std::uint32_t format){
    switch(format){case 3:case 4:case 12:case 14:case 17:case 18:case 25:case 30:case 32:case 36:case 38:case 42:case 43:case 50:case 52:case 57:case 59:case 62:case 64:return true;default:return false;}
}
static bool metal_samples_supported(id<MTLDevice> device,std::uint32_t format,std::uint32_t samples){@autoreleasepool{
    try{(void)metal_format(format);}catch(const std::invalid_argument&){return false;}
    if(graphics_format_bc_family(format))return samples==1 && device.supportsBCTextureCompression;
    if(samples==1)return true;
    // D3D11 的固定樣本模式包含標準與中心兩種；能力查詢必須涵蓋兩者。
    if(!device.areProgrammableSamplePositionsSupported)return false;
    if(format==67 || (format>=5 && format<=8))return false;
    if(samples!=2 && samples!=4 && samples!=8)return false;
    // 整數格式可以多重取樣繪製與取樣（D3D11 FL11 必備）；只是不能 resolve，由 graphics_resolve 拒絕。
    if(format==1 || format==2 || format==3 || format==4 || format==15 || format==16 || format==17 || format==18 || format==39 || format==41 || format==42 || format==43){if(@available(macOS 11.0,*)){if(!device.supports32BitMSAA)return false;}else return false;}
    return [device supportsTextureSampleCount:samples];
}}
bool MetalGl::graphics_samples_supported(std::uint32_t format,std::uint32_t samples){return metal_samples_supported(device_,format,samples);}
std::shared_ptr<GraphicsResource> MetalGl::graphics_buffer_alias(std::shared_ptr<void> owner,std::span<std::uint8_t> bytes){@autoreleasepool{
    // newBufferWithBytesNoCopy 要求宿主分頁對齊的位址與分頁倍數長度；共享儲存模式下 CPU 寫入不需另外標記。
    // 記憶體屬於呼叫端（客體同時映射），不另計 GPU 額度；不清零（呼叫端的記憶體內容即緩衝內容）。
    const auto page=static_cast<std::uintptr_t>(getpagesize());
    if(!owner || bytes.empty() || bytes.size()>UINT32_MAX || reinterpret_cast<std::uintptr_t>(bytes.data())%page || bytes.size()%page)return nullptr;
    auto r=std::make_shared<MetalResource>();r->desc.dimension=1;r->desc.width=static_cast<std::uint32_t>(bytes.size());r->desc.bind=0x8c;
    r->buffer=[device_ newBufferWithBytesNoCopy:bytes.data() length:bytes.size() options:MTLResourceStorageModeShared deallocator:nil];
    if(!r->buffer)return nullptr;
    r->host_owner=std::move(owner);return r;
}}
// 資源描述的共同檢查：獨立配置與 placed 資源共用。
static void metal_validate_resource(id<MTLDevice> device,const GraphicsResourceDesc& d){
    if(!d.width || !d.levels || !d.layers || !d.depth || !d.samples || (d.dimension!=1 && d.width>16384) || d.height>16384 || d.depth>2048 || d.layers>2048)throw std::invalid_argument("資源尺寸不合法");
    if(d.dimension!=1 && (!metal_samples_supported(device,d.format,d.samples) || (d.samples>1 && (d.dimension!=3 || d.levels!=1 || (d.bind&0x80)))))throw std::invalid_argument("Metal 資源格式／取樣數不支援");
    if(d.sample_quality && d.sample_quality!=UINT32_MAX && d.sample_quality!=UINT32_MAX-1U)throw std::invalid_argument("Metal MSAA 品質模式不支援");
    if(d.dimension!=1 && d.format>=5 && d.format<=8 && (d.bind&0x60))throw std::invalid_argument("RGB32 紋理不支援渲染／深度目標綁定");
}
// 64 位元紋理原子（RG32Uint／texture2d<ulong>）需要 Apple9 GPU 家族；系統預設裝置即引擎使用的裝置。
static bool metal_texture_atomic64_supported(){
    static const bool supported=[]{
        if(@available(macOS 14.0,*)){id<MTLDevice> device=MTLCreateSystemDefaultDevice();return device && [device supportsFamily:MTLGPUFamilyApple9];}
        return false;
    }();
    return supported;
}
// 紋理描述（格式、類型、用途、儲存模式）：獨立配置、placed 資源與 heap 大小查詢共用同一份規則。
static MTLTextureDescriptor* metal_resource_texture_descriptor(const GraphicsResourceDesc& d,bool standalone=false){
    auto t=[MTLTextureDescriptor new];t.pixelFormat=metal_format(d.format);if(d.format==22 || d.format==47)t.pixelFormat=MTLPixelFormatDepth32Float_Stencil8;if(d.bind&0x40){if(d.format==39)t.pixelFormat=MTLPixelFormatDepth32Float;if(d.format==53)t.pixelFormat=MTLPixelFormatDepth16Unorm;}t.width=d.width;t.height=d.height;t.depth=d.depth;t.mipmapLevelCount=d.levels;t.arrayLength=d.dimension==4?1:d.layers;t.sampleCount=d.samples;
    t.textureType=d.dimension==4?MTLTextureType3D:d.samples>1?(d.layers>1?MTLTextureType2DMultisampleArray:MTLTextureType2DMultisample):(d.layers>1?MTLTextureType2DArray:MTLTextureType2D);
    // PixelFormatView 會讓 Apple GPU 停用無損壓縮，只在需要時設定。實測（逐位元比對繪製、讀取、複製、CPU 讀回，含 mip 與陣列層）：
    // 通道配置相同的檢視（同一 DXGI 家族，例如 RGBA16F 與 RGBA16_UINT、線性與 sRGB）不設也正確；配置不同（RGBA8 與 R32_UINT）會讀到
    // 錯誤內容。D3D 的檢視與 CopyResource 只能在同一家族內換格式，例外只有 D3D12 明列的可轉型格式清單（desc.recast）與 UAV
    // （R32 檢視；帶 ShaderWrite 的貼圖本來就不壓縮）。
    // 只處理渲染目標：每個 pass 載入與寫回整張附件，壓縮省下的頻寬最多。X64ARM_METAL_COLOR_COMPRESSION=0 恢復一律設定。
    // 純深度格式（無模板）的檢視一律沿用深度格式，與色彩格式互拷走暫存緩衝 blit，同樣不設；含模板的 D32S8 需要 X32_Stencil8 檢視。
    // X64ARM_METAL_DEPTH_COMPRESSION=0 恢復一律設定。
    static const bool depth_compression=[] {const auto* value=std::getenv("X64ARM_METAL_DEPTH_COMPRESSION");return !value || std::string_view(value)!="0";}();
    const bool pure_depth=t.pixelFormat==MTLPixelFormatDepth16Unorm || t.pixelFormat==MTLPixelFormatDepth32Float;
    static const bool color_compression=[] {const auto* value=std::getenv("X64ARM_METAL_COLOR_COMPRESSION");return !value || std::string_view(value)!="0";}();
    const bool color_target=standalone && color_compression && (d.bind&0x20) && !(d.bind&0x80) && !d.recast && !metal_depth_format(t.pixelFormat);
    t.usage=(depth_compression && pure_depth) || color_target?MTLTextureUsageUnknown:MTLTextureUsagePixelFormatView;
    if(d.bind&8)t.usage|=MTLTextureUsageShaderRead;
    if(d.bind&0x80)t.usage|=MTLTextureUsageShaderRead|MTLTextureUsageShaderWrite;
    if(d.bind&0x60)t.usage|=MTLTextureUsageRenderTarget;
    if((d.bind&0x80) && (t.pixelFormat==MTLPixelFormatR32Uint || t.pixelFormat==MTLPixelFormatR32Sint)){
        if(@available(macOS 14.0,*))t.usage|=MTLTextureUsageShaderAtomic;
    }
    // R32G32_UINT／TYPELESS 的 UAV 可能以 uint64_t 做 64 位元原子（texture2d<ulong>），需要同一個原子用途。
    if((d.bind&0x80) && t.pixelFormat==MTLPixelFormatRG32Uint && metal_texture_atomic64_supported()){
        if(@available(macOS 14.0,*))t.usage|=MTLTextureUsageShaderAtomic;
    }
    // D3D Texture1D 使用高度為 1 的 Metal 二維紋理，沿用同一深度平面與陣列切片流程。
    if(metal_depth_format(t.pixelFormat) && d.dimension!=2 && d.dimension!=3)throw std::invalid_argument("深度／模板資源需要一維或二維紋理");
    // 渲染目標／UAV 的顏色紋理只由 GPU 存取（CPU 讀寫經 metal_private_color_transfer），改 Private 讓 Apple GPU 做無損壓縮、
    // 減少每個 render pass 載入／寫回附件的頻寬。其餘（可能直接 CPU 寫入的貼圖、staging）維持 Shared。
    const bool gpu_target=metal_private_targets() && d.samples==1 && (d.bind&(0x20U|0x80U));
    t.storageMode=metal_depth_format(t.pixelFormat) || d.samples>1 || gpu_target?MTLStorageModePrivate:MTLStorageModeShared;
    return t;
}
// 緩衝的實體長度。Metal 只把小於一個 VM 頁（引擎程序為 4 KiB）的緩衝合併到同一段 GPU 記憶體，到達一頁的每個都獨占 16 KiB；
// 補齊到整頁剛好越過門檻，D3D11 遊戲常有上萬個幾十到幾百位元組的常數緩衝，內容很少卻占用數百 MiB。
// 小緩衝改補到 4,080 位元組：仍低於門檻，而且內容之後到 4,080 位元組維持為零（D3D 規定讀超出常數緩衝的範圍得到 0）。
// 可能建立型別化檢視（SRV／UAV）或用途不明的緩衝維持整頁，供 texture buffer 的列對齊。X64ARM_METAL_COMPACT_BUFFERS=0 關閉。
static std::uint64_t metal_buffer_length(const GraphicsResourceDesc& d){
    static const bool compact=[] {const auto* text=std::getenv("X64ARM_METAL_COMPACT_BUFFERS");return !text || std::string_view(text)!="0";}();
    constexpr std::uint32_t small=4080,view=0x8U|0x80U;
    return compact && d.width<=small && d.bind && !(d.bind&view)?small:(std::uint64_t{d.width}+4095)&~std::uint64_t{4095};
}
std::shared_ptr<GraphicsResource> MetalGl::graphics_resource(const GraphicsResourceDesc& d){@autoreleasepool{
    auto r=std::make_shared<MetalResource>();r->desc=d;
    metal_validate_resource(device_,d);
    std::uint64_t size=0;
    if(d.dimension==1)size=metal_buffer_length(d);
    else for(unsigned i=0;i<d.levels;++i){const auto pitch=graphics_format_pitch(d.format>=5 && d.format<=8?2:d.format,std::max(1U,d.width>>i),std::max(1U,d.height>>i));size+=std::uint64_t{pitch[0]}*pitch[1]*std::max(1U,d.depth>>i)*d.layers*d.samples*((d.format>=44 && d.format<=47)?2U:1U);}
    if(size>SIZE_MAX)throw std::bad_alloc{};r->lease=reserve_gpu_memory(static_cast<std::size_t>(size));
    // 實體配置向頁邊界補齊，供不同 DXGI 格式建立對齊的 texture-buffer view；邏輯長度仍為 d.width。
    if(d.dimension==1){
        if(metal_create_pool_enabled()){r->buffer=discard_pool_->take(static_cast<std::size_t>(size));r->recycle=discard_pool_;}
        if(!r->buffer){r->buffer=[device_ newBufferWithLength:size options:MTLResourceStorageModeShared];if(!r->buffer)throw std::bad_alloc{};}
        // 呼叫端會立即寫入的前段（initialized）不先清零，只清其餘部分（含頁對齊補齊）。
        const auto filled=std::min<std::uint64_t>(d.initialized,size);std::memset(static_cast<std::uint8_t*>(r->buffer.contents)+filled,0,static_cast<std::size_t>(size-filled));
        if(metal_backing_generation_enabled()){r->backing=std::make_shared<MetalBufferBacking>();r->backing->buffer=r->buffer;r->backing->lease=r->lease;}}
    else {
        r->texture=[device_ newTextureWithDescriptor:metal_resource_texture_descriptor(d,true)];if(!r->texture)throw std::bad_alloc{};
    }
    if(auto* census=MetalResourceCensus::instance()){
        r->census={std::max<std::uint64_t>(1,d.dimension==1?d.width:size),r->buffer?r->buffer.allocatedSize:r->texture.allocatedSize};census->add(d.dimension!=1,r->census[0],r->census[1],1);
        if(d.dimension==1 && d.width<=4096)++census->small[d.bind==4?0:(d.bind&0x88U)?2:d.bind?1:3];
    }
    return r;
}}
std::shared_ptr<GraphicsHeap> MetalGl::graphics_heap(std::uint64_t size,bool zeroed){
    if(!size || size>(UINT64_C(1)<<40))return nullptr;
    auto heap=std::make_shared<MetalHeap>();heap->size=size;heap->zeroed=zeroed;return heap;
}
// placed 貼圖的描述：大小查詢與建立共用。D3D12 DEFAULT／CPU 不可存取的 CUSTOM heap 內的貼圖只由 GPU 存取，一律 Private
// （上傳走 GPU blit，CPU 讀寫走既有的 Private 傳輸），全部落在同一個 Private MTLHeap。Shared 儲存的取樣貼圖放進 placement heap 時
//《電馭叛客 2077》整個場景變黑（D3D12 Smoke 的單張貼圖正常，原因未明）；巫師三又必須讓取樣貼圖共用 heap 才不會用盡 GPU 記憶體。
// 另關閉 GPU 最佳化內容（無損壓縮）：別名重用的記憶體帶著前一個資源的壓縮中繼資料，應用程式以部分寫入或 DiscardResource 初始化時
// 會解出錯誤內容（叛客 Benchmark 開關前後約 52～53 FPS）。X64ARM_METAL_HEAP_TEXTURE_STORAGE=keep 沿用一般貼圖的儲存模式、
// X64ARM_METAL_HEAP_TEXTURE_OPTIMIZED=1 保留壓縮，供對照。
static MTLTextureDescriptor* metal_placed_texture_descriptor(const GraphicsResourceDesc& d){
    static const bool optimized=[]{const char* value=std::getenv("X64ARM_METAL_HEAP_TEXTURE_OPTIMIZED");return value && std::string_view(value)=="1";}();
    auto t=metal_resource_texture_descriptor(d,optimized);t.hazardTrackingMode=MTLHazardTrackingModeTracked;
    static const bool keep_storage=[]{const char* value=std::getenv("X64ARM_METAL_HEAP_TEXTURE_STORAGE");return value && std::string_view(value)=="keep";}();
    if(!keep_storage)t.storageMode=MTLStorageModePrivate;
    if(!optimized)t.allowGPUOptimizedContents=NO;
    return t;
}
// placed 資源所需的大小與對齊：與 graphics_resource_placed 使用相同的儲存模式與 hazard tracking，查 Metal 的實際要求。
GraphicsResourceAllocation MetalGl::graphics_resource_allocation(const GraphicsResourceDesc& d){@autoreleasepool{
    try{metal_validate_resource(device_,d);}catch(const std::exception&){return {};}
    MTLSizeAndAlign need{};
    if(d.dimension==1)need=[device_ heapBufferSizeAndAlignWithLength:(std::uint64_t{d.width}+4095)&~std::uint64_t{4095} options:MTLResourceStorageModeShared|MTLResourceHazardTrackingModeTracked];
    else need=[device_ heapTextureSizeAndAlignWithDescriptor:metal_placed_texture_descriptor(d)];
    return {need.size,need.align};
}}
// 在 heap 的偏移建立資源：D3D12 placed 資源共用 heap 記憶體。內容不清零（D3D12 placed 資源初始內容未定義，應用程式須先初始化）。
std::shared_ptr<GraphicsResource> MetalGl::graphics_resource_placed(const GraphicsResourceDesc& d,const std::shared_ptr<GraphicsHeap>& object,std::uint64_t offset){@autoreleasepool{
    auto heap=std::dynamic_pointer_cast<MetalHeap>(object);if(!heap)return nullptr;
    metal_validate_resource(device_,d);
    auto r=std::make_shared<MetalResource>();r->desc=d;
    // 診斷：X64ARM_TRACE_METAL_HEAPS=1 時記錄 placed 建立結果（前 400 筆）：成功、對齊不符、超出 heap、heap 配置失敗、Metal 回傳空值。
    static const bool trace=std::getenv("X64ARM_TRACE_METAL_HEAPS")!=nullptr;static std::atomic<unsigned> traced{0};
    const auto note=[&](const char* what,std::uint64_t need_size,std::uint64_t need_align){
        if(trace && traced.fetch_add(1)<400)std::fprintf(stderr,"[metal_heap] placed %s dim=%u %ux%ux%u fmt=%u bind=0x%x offset=%llu need=%llu/%llu heap=%llu\n",what,d.dimension,d.width,d.height,d.depth*d.layers,d.format,d.bind,
            static_cast<unsigned long long>(offset),static_cast<unsigned long long>(need_size),static_cast<unsigned long long>(need_align),static_cast<unsigned long long>(heap->size));};
    if(d.dimension==1){
        const auto length=(std::uint64_t{d.width}+4095)&~std::uint64_t{4095};constexpr auto options=MTLResourceStorageModeShared|MTLResourceHazardTrackingModeTracked;
        const auto need=[device_ heapBufferSizeAndAlignWithLength:length options:options];
        if(!need.align || offset%need.align){note("misaligned",need.size,need.align);return nullptr;}
        if(offset+need.size>heap->size){note("overflow",need.size,need.align);return nullptr;}
        auto* native=heap->get(device_,MTLStorageModeShared);if(!native){note("heap-failed",need.size,need.align);return nullptr;}
        r->buffer=[native newBufferWithLength:length options:options offset:offset];if(!r->buffer){note("nil",need.size,need.align);return nullptr;}r->placed_offset=offset;r->placed_size=need.size;
        note("ok",need.size,need.align);
        if(metal_backing_generation_enabled()){r->backing=std::make_shared<MetalBufferBacking>();r->backing->buffer=r->buffer;}
    }else{
        auto t=metal_placed_texture_descriptor(d);
        const auto need=[device_ heapTextureSizeAndAlignWithDescriptor:t];
        if(!need.align || offset%need.align){note("misaligned",need.size,need.align);return nullptr;}
        if(offset+need.size>heap->size){note("overflow",need.size,need.align);return nullptr;}
        id<MTLHeap> native=nil;
        if(auto part=heap->segment(offset,need.size,need.align,t.storageMode)){native=part->get(device_,t.storageMode);if(native)heap=std::move(part);}
        if(!native)native=heap->get(device_,t.storageMode);
        if(!native){note("heap-failed",need.size,need.align);return nullptr;}
        r->texture=[native newTextureWithDescriptor:t offset:offset-heap->origin];if(!r->texture){note("nil",need.size,need.align);return nullptr;}r->placed_offset=offset;r->placed_size=need.size;
        note(t.storageMode==MTLStorageModeShared?"ok-shared":"ok",need.size,need.align);
    }
    if(metal_place_trace())std::fprintf(stderr,"[metal_place] + heap=%p offset=%llu size=%llu shared=%d dim=%u bind=0x%x fmt=%u total=%llu\n",static_cast<const void*>(heap.get()),static_cast<unsigned long long>(offset),
        static_cast<unsigned long long>(r->placed_size),(r->texture?r->texture.storageMode:r->buffer.storageMode)==MTLStorageModeShared?1:0,d.dimension,d.bind,d.format,static_cast<unsigned long long>(heap->size));
    r->placement=std::move(heap);return r;
}}
namespace {
bool metal_capability_enabled(const char* name){const char* value=std::getenv(name);return !value || std::string_view(value)!="0";}
}
bool MetalGl::graphics_typed_uav_load_supported(){
    // 第二級讀寫貼圖涵蓋 Direct3D 的 TypedUAVLoadAdditionalFormats 保證清單，著色器不論此回報都能讀取。繪圖引擎以這項能力決定是否啟用
    // 即時全域光照等較重的路徑（GPU 時間與記憶體都明顯增加），所以預設回報不支援；X64ARM_METAL_TYPED_UAV_LOAD=1 回報支援（沒有就無法啟動的程式由 cli/program_compatibility.hpp 設定）。
    static const bool requested=[]{const char* value=std::getenv("X64ARM_METAL_TYPED_UAV_LOAD");return value && std::string_view(value)=="1";}();
    static const bool supported=device_.readWriteTextureSupport>=MTLReadWriteTextureTier2 && requested;return supported;
}
bool MetalGl::graphics_rasterizer_ordered_supported(){
    static const bool supported=device_.rasterOrderGroupsSupported && metal_capability_enabled("X64ARM_METAL_RASTER_ORDER");return supported;
}
bool MetalGl::graphics_stencil_ref_supported(){
    static const bool supported=metal_capability_enabled("X64ARM_METAL_STENCIL_REF");return supported;
}
// D3D12 保留（分塊）資源：Metal 4 placement sparse（64 KiB 分頁）緩衝／貼圖，磚對映到 D3D12 heap 的 Private placement MTLHeap
// （placement sparse 只接受 Private 儲存）。實測（M4 Pro）：未對映的磚讀到 0、寫入被丟棄；2D 與多重取樣的磚形狀與 D3D12 標準形狀相同。
// 需要 macOS 26.4 以上且 GPU 支援 placement sparse。X64ARM_D3D12_TILED=0 關閉（回報不支援分塊資源）。
bool MetalGl::graphics_tiled_supported(){
    static const bool enabled=[]{const char* value=std::getenv("X64ARM_D3D12_TILED");return !value || std::string_view(value)!="0";}();
    if(!enabled)return false;
    if(@available(macOS 26.4,*))return device_.supportsPlacementSparse;
    return false;
}
NativeGraphics::MeshSupport MetalGl::graphics_mesh_support()const noexcept {
    // DXIL 轉譯使用 MSL 3.1。Apple7 可繪製網格，Apple9 才能在 GPU 直接讀取間接參數。
    if(@available(macOS 14.0,*)){
        if([device_ supportsFamily:MTLGPUFamilyApple9])return MeshSupport::Indirect;
        if([device_ supportsFamily:MTLGPUFamilyApple7])return MeshSupport::Direct;
    }
    return MeshSupport::None;
}
// 64 位元原子：Apple9（M3／M4）起 RG32Uint 紋理以 texture2d<ulong> 的 atomic_max／atomic_min、device 緩衝區以
// atomic_ulong 的 atomic_max_explicit／atomic_min_explicit 執行（M4 Pro 實測結果正確）；只有無號 min／max，不回傳原值。
bool MetalGl::graphics_atomic64_supported(){
    if(@available(macOS 14.0,*))return [device_ supportsFamily:MTLGPUFamilyApple9] && metal_texture_atomic64_supported();
    return false;
}
// 以一般緩衝（或堆積宿主分頁）承載的保留緩衝長度上限；更長者使用 placement sparse。理由見 graphics_resource_reserved。
static std::uint64_t metal_reserved_commit_limit(){
    static const std::uint64_t limit=[] {const auto* text=std::getenv("X64ARM_METAL_RESERVED_COMMIT_BYTES");return text?std::strtoull(text,nullptr,0):UINT64_C(268435456);}();
    return limit;
}
static bool metal_reserved_trace(){static const bool enabled=std::getenv("X64ARM_TRACE_METAL_RESERVED")!=nullptr;return enabled;}
std::shared_ptr<GraphicsResource> MetalGl::graphics_resource_reserved(const GraphicsResourceDesc& d,std::uint64_t length){@autoreleasepool{
    if(!graphics_tiled_supported())return nullptr;
    if(@available(macOS 26.4,*)){
        auto r=std::make_shared<MetalResource>();r->desc=d;r->sparse=true;
        if(d.dimension==1){
            const auto bytes=(length+65535)&~UINT64_C(65535);
            if(!bytes || bytes>device_.maxBufferLength)return nullptr;
            // placement sparse 緩衝必須是 Private，而且不能建立 texture buffer 檢視（型別化 SRV／UAV 會拿不到資源）。只有一塊磚的
            // 保留緩衝（64 KiB 以下）改成一般的已配置緩衝：磚資訊照常回報、對映更新不需動作，內容直接留在緩衝本身。整個資源就是
            // 一塊磚，沒有區域之間的別名；代價是不支援與其他資源別名同一塊 heap 磚，以及重新對映後換成另一塊磚的內容（D3D12 Tier 1
            // 下未對映區域的讀寫本來就未定義）。較大的保留緩衝維持 placement sparse，型別化檢視仍無法建立。
            // FINAL FANTASY VII REBIRTH 的 64 KiB 保留緩衝以 Buffer<uint>／Buffer<float> 讀取。X64ARM_METAL_RESERVED_COMMIT_BYTES=0 關閉。
            // 2026-11-29 上限由 64 KiB 提高到 256 MiB（保留緩衝預設以一般緩衝承載）：FINAL FANTASY VII REBIRTH 以保留緩衝當可成長的緩衝
            //（場景約 2500 個、128 KiB～數 MiB，只對映用到的磚）。維持 placement sparse 時叢集／meshlet 資料讀到空值，地形與大部分場景幾何
            // 被剔除（畫面只剩天空與海面）。逐項二分的結果：自行把全部磚對映到私有 heap 仍缺地形（不是未對映磚語義或對映時序）、
            // 不轉換成一般緩衝仍缺（不是轉換時的舊描述元）、改用一般的 Private 緩衝就正確——問題只在 placement sparse 緩衝本身，
            // 成因未明。以一般緩衝承載後畫面正確，場景 21～24 → 28 FPS。
            // 代價（僅多塊磚的保留緩衝）：不支援與其他資源別名同一塊 heap 磚、重新對映後換成另一塊磚的內容；未對映磚的讀寫不保證
            // 讀到 0／被丟棄（Tiled Resources Tier 1 下本來就未定義，裝置回報的也是 Tier 1）。需要 placement sparse 路徑時設
            // X64ARM_METAL_RESERVED_COMMIT_BYTES=65536（d3d12_tiled_resources Smoke 以此設定驗證）。超過上限的保留緩衝仍走 placement sparse。
            const auto commit_limit=metal_reserved_commit_limit();
            // 診斷：X64ARM_TRACE_METAL_RESERVED=1 印出每個保留緩衝的大小與承載方式，以及之後轉成一般緩衝的時機。
            if(metal_reserved_trace())std::fprintf(stderr,"[metal_reserved] 建立 bytes=%llu %s\n",static_cast<unsigned long long>(bytes),bytes<=commit_limit?"一般緩衝":"sparse");
            if(bytes<=commit_limit){
                // 只配置緩衝本身的長度（256 位元組倍數）：最後一塊磚超出緩衝寬度的部分，程式無法經由這個資源存取。
                const auto stored=static_cast<std::size_t>((length+255)&~UINT64_C(255));
                r->lease=reserve_gpu_memory(stored);
                // 單塊磚（64 KiB 以下）維持 Shared；多塊磚的預設用 Private（與 placement sparse 相同的儲存模式，只是不分塊）。
                // X64ARM_METAL_RESERVED_STORAGE=shared 改回全部 Shared（對照用）。
                static const bool shared_storage=[] {const auto* text=std::getenv("X64ARM_METAL_RESERVED_STORAGE");return text && std::string_view(text)=="shared";}();
                r->buffer=[device_ newBufferWithLength:stored options:bytes<=65536 || shared_storage?MTLResourceStorageModeShared:MTLResourceStorageModePrivate];if(!r->buffer)return nullptr;
                r->committed_tiles=true;return r;
            }
            r->buffer=[device_ newBufferWithLength:bytes options:MTLResourceStorageModePrivate|MTLResourceHazardTrackingModeTracked placementSparsePageSize:MTLSparsePageSize64];
            if(!r->buffer)return nullptr;
        }else{
            metal_validate_resource(device_,d);
            auto t=metal_placed_texture_descriptor(d);t.storageMode=MTLStorageModePrivate;t.placementSparsePageSize=MTLSparsePageSize64;
            r->texture=[device_ newTextureWithDescriptor:t];if(!r->texture)return nullptr;
        }
        return r;
    }
    return nullptr;
}}
// 保留緩衝以堆積宿主分頁承載（D3D12 的 TileStorage::host_pages）：緩衝直接指向程式對映到的堆積分頁，未對映的磚指向共用零分頁，
// 只有已對映的磚占實體記憶體，共用同一塊堆積磚的緩衝也真的共用內容。標成 sparse，與其他緩衝可能重疊的判斷沿用保守路徑。
// X64ARM_METAL_RESERVED_HOST_TILES=0 改回每個保留緩衝整塊配置（對照用）。
bool MetalGl::graphics_tile_pages_supported(std::uint64_t length){
    static const bool enabled=[] {const auto* text=std::getenv("X64ARM_METAL_RESERVED_HOST_TILES");return !text || std::string_view(text)!="0";}();
    return enabled && length && length<=std::min<std::uint64_t>(metal_reserved_commit_limit(),UINT64_C(268435456)) && graphics_tiled_supported();
}
std::shared_ptr<GraphicsResource> MetalGl::graphics_tile_buffer(std::shared_ptr<void> owner,std::span<std::uint8_t> bytes,std::uint32_t width){
    if(!width || width>bytes.size())return nullptr;
    auto object=graphics_buffer_alias(std::move(owner),bytes);if(!object)return nullptr;
    auto& r=metal_resource(object);r.desc.width=width;r.desc.bind=0x0c;r.sparse=true;r.committed_tiles=true;object->host_tiles=true;return object;
}
void MetalGl::graphics_tile_buffer_replaced(const std::shared_ptr<GraphicsResource>& current,const std::shared_ptr<GraphicsResource>& previous){@autoreleasepool{
    // 新舊緩衝共用實體分頁而 Metal 只追蹤個別緩衝：編碼器依序執行，並把新緩衝當成這一批寫過的資源
    // （幾何展開不提早到主命令之前、CPU 讀回會等到先前的寫入完成）。
    graphics_order_encoders();ensure_commands(false);
    if(previous)graphics_pending_.push_back(previous);
    if(!current)return;
    graphics_pending_.push_back(current);auto& r=metal_resource(current);r.constant_bytes_valid=false;note_gpu_buffer_copy(r);
}}
GraphicsTiling MetalGl::graphics_resource_tiling(const std::shared_ptr<GraphicsResource>& object){
    GraphicsTiling tiling;const auto* r=dynamic_cast<const MetalResource*>(object.get());if(!r || !r->sparse)return tiling;
    if(r->buffer){tiling.shape={65536,1,1};return tiling;}
    if(@available(macOS 26.4,*)){
        const auto size=[device_ sparseTileSizeWithTextureType:r->texture.textureType pixelFormat:r->texture.pixelFormat sampleCount:r->texture.sampleCount sparsePageSize:MTLSparsePageSize64];
        tiling.shape={static_cast<std::uint32_t>(size.width),static_cast<std::uint32_t>(size.height),static_cast<std::uint32_t>(size.depth)};
        tiling.first_tail_level=static_cast<std::uint32_t>(r->texture.firstMipmapInTail);tiling.tail_bytes=r->texture.tailSizeInBytes;
    }
    return tiling;
}
// 在命令執行緒執行：先把已錄製的工作提交並在結尾送出事件值，Metal 4 佇列等到該值才更新對映、再送出下一個值，
// 之後主佇列的命令緩衝在開頭等這個值（ensure_commands）。對映到的 heap 與資源本身加入 residency set。
// 兩個以一般緩衝承載的保留緩衝共用 heap 磚：把來源磚的內容複製到目的磚（見介面說明）。X64ARM_METAL_RESERVED_ALIAS_COPY=0 關閉作對照。
void MetalGl::graphics_tile_alias_copy(const std::shared_ptr<GraphicsResource>& target_object,std::uint32_t target_tile,const std::shared_ptr<GraphicsResource>& source_object,std::uint32_t source_tile){@autoreleasepool{
    static const bool enabled=[] {const auto* text=std::getenv("X64ARM_METAL_RESERVED_ALIAS_COPY");return !text || std::string_view(text)!="0";}();
    auto* target=dynamic_cast<MetalResource*>(target_object.get());auto* source=dynamic_cast<MetalResource*>(source_object.get());
    if(!enabled || !target || !source || !target->committed_tiles || !source->committed_tiles || !target->buffer || !source->buffer)return;
    const auto from=std::uint64_t{source_tile}*65536,to=std::uint64_t{target_tile}*65536;
    if(from>=source->buffer.length || to>=target->buffer.length || (target==source && from==to))return;
    const auto bytes=std::min<std::uint64_t>({65536,source->buffer.length-from,target->buffer.length-to});
    begin_commands(true,"reserved_alias_copy");id<MTLBlitCommandEncoder> encoder=[commands_ blitCommandEncoder];MetalEncoderScope scope(encoder);if(metal_labels())encoder.label=@"reserved-alias-copy";
    [encoder copyFromBuffer:source->buffer sourceOffset:from toBuffer:target->buffer destinationOffset:to size:bytes];
    scope.end();graphics_pending_.push_back(target_object);graphics_pending_.push_back(source_object);note_gpu_buffer_copy(*target,to,to+bytes);target->constant_bytes_valid=false;
}}
void MetalGl::graphics_update_tile_mappings(const std::shared_ptr<GraphicsResource>& object,const std::shared_ptr<GraphicsHeap>& heap_object,std::vector<GraphicsTileMapping> operations){@autoreleasepool{
    auto* r=dynamic_cast<MetalResource*>(object.get());if(!r || !r->sparse || operations.empty())return;
    if(r->committed_tiles){
        // 以一般緩衝承載的保留緩衝：沒有實際的磚對映，但解除對映（NULL 範圍）的磚之後要讀到 0——程式把保留緩衝當可成長／可回收的
        // 資料池，釋放的區塊靠「未對映＝0」表示空（FINAL FANTASY VII REBIRTH 的 meshlet／實例資料池；殘留的舊資料會被當成有效項目，
        // 一批植被逐幀時有時無）。依命令順序以 blit 清零。X64ARM_METAL_RESERVED_UNMAP_ZERO=0 關閉作對照。
        static const bool zero=[] {const auto* text=std::getenv("X64ARM_METAL_RESERVED_UNMAP_ZERO");return !text || std::string_view(text)!="0";}();
        if(!zero || !r->buffer)return;
        id<MTLBlitCommandEncoder> encoder=nil;std::optional<MetalEncoderScope> scope;
        for(const auto& o:operations){
            if(o.map)continue;
            const auto first=std::uint64_t{o.origin[0]}*65536,bytes=std::min<std::uint64_t>(std::uint64_t{o.size[0]}*65536,r->buffer.length>first?r->buffer.length-first:0);
            if(!bytes)continue;
            if(!encoder){begin_commands(true,"reserved_unmap_zero");encoder=[commands_ blitCommandEncoder];scope.emplace(encoder);if(metal_labels())encoder.label=@"reserved-unmap-zero";}
            [encoder fillBuffer:r->buffer range:NSMakeRange(first,bytes) value:0];
        }
        if(encoder){scope->end();graphics_pending_.push_back(object);note_gpu_buffer_copy(*r);r->constant_bytes_valid=false;}
        return;
    }
    if(@available(macOS 26.4,*)){
        id<MTLHeap> native=nil;
        if(auto heap=std::dynamic_pointer_cast<MetalHeap>(heap_object)){
            native=heap->get(device_,MTLStorageModePrivate);if(!native)throw std::runtime_error("分塊對映的 heap 配置失敗");
            if(std::find(r->tile_heaps.begin(),r->tile_heaps.end(),heap)==r->tile_heaps.end())r->tile_heaps.push_back(heap);
            metal_make_heap_resident(*heap,native);
        }else for(const auto& operation:operations)if(operation.map)throw std::invalid_argument("分塊對映缺少 heap");
        metal_make_resident(r,r->texture?static_cast<id<MTLResource>>(r->texture):static_cast<id<MTLResource>>(r->buffer));
        metal_commit_residency();
        if(!sparse_queue_){
            sparse_queue_=[device_ newMTL4CommandQueue];sparse_event_=[device_ newSharedEvent];
            if(!sparse_queue_ || !sparse_event_)throw std::runtime_error("無法建立分塊對映用的 Metal 4 佇列");
        }
        const id<MTL4CommandQueue> queue=static_cast<id<MTL4CommandQueue>>(sparse_queue_);
        // 上一次對映之後還沒有建立新的命令緩衝時，對映佇列已等到先前全部工作完成，不必再提交一個空的命令緩衝，
        // 占用在途名額並讓兩個佇列各往返一次（串流資源時每幀可能多次）。同一佇列上的對映更新彼此不保證順序，
        // 仍要等到上一次對映送出的事件值，否則同一塊磚連續改對映時可能留下較早的結果。
        // X64ARM_METAL_TILE_MERGE=0 關閉作對照。
        static const bool merge=[] {const auto* text=std::getenv("X64ARM_METAL_TILE_MERGE");return !text || std::string_view(text)!="0";}();
        const bool joined=merge && !MetalAlternate::instance().on("tiles",false) && !commands_ && !side_commands_ && !side_capture_commands_ && pending_clears_.empty() && !sparse_signal_ && sparse_wait_>sparse_waited_;
        ++tile_mappings_;tile_mappings_joined_+=joined;
        auto before=sparse_wait_;
        if(!joined){ensure_commands(false);sparse_signal_=++sparse_value_;before=sparse_signal_;flush(false,"tile-mapping");}
        [queue waitForEvent:sparse_event_ value:before];
        if(r->buffer && metal_reserved_trace())for(const auto& o:operations)
            std::fprintf(stderr,"[metal_reserved] 對映 buffer=%p bytes=%llu %s tile=%u count=%u heap=%p heap_tile=%llu\n",(__bridge void*)r->buffer,static_cast<unsigned long long>(r->buffer.length),
                o.map?"map":"unmap",o.origin[0],o.size[0],(__bridge void*)native,static_cast<unsigned long long>(o.heap_tile));
        if(r->buffer){
            // Metal 對緩衝的 Unmap 沒有作用（macOS 27.3：解除後仍讀寫原本的 heap 磚；貼圖正常），只有改對映到別的磚才生效。
            // 程式解除對映後會把 heap 磚挪作他用，所以把原本有對映的磚改指向這個資源自己的全零磚，讀到 0 且不再碰到舊的磚。
            std::vector<MTL4UpdateSparseBufferMappingOperation> ops,zero;ops.reserve(operations.size());
            // 記下哪些磚有對映：之後若需要型別化檢視而改成一般緩衝（metal_commit_sparse_buffer），只複製已對映的磚。
            const auto tiles=static_cast<std::size_t>((r->buffer.length+65535)/65536);if(r->mapped_tiles.size()<tiles)r->mapped_tiles.resize(tiles,0);
            for(const auto& o:operations){
                if(o.map)ops.push_back({MTLSparseTextureMappingModeMap,NSMakeRange(o.origin[0],o.size[0]),static_cast<NSUInteger>(o.heap_tile)});
                for(std::uint64_t t=o.origin[0];t<std::uint64_t{o.origin[0]}+o.size[0] && t<tiles;++t){
                    if(!o.map && r->mapped_tiles[t])zero.push_back({MTLSparseTextureMappingModeMap,NSMakeRange(static_cast<NSUInteger>(t),1),0});
                    r->mapped_tiles[t]=o.map?1:0;}
            }
            if(!zero.empty()){
                if(!r->zero_tile){r->zero_tile=std::make_shared<MetalHeap>();r->zero_tile->size=65536;r->zero_tile->zeroed=false;} // 新配置的 GPU 記憶體內容為零
                const id<MTLHeap> blank=r->zero_tile->get(device_,MTLStorageModePrivate);if(!blank)throw std::bad_alloc{};
                metal_make_heap_resident(*r->zero_tile,blank);metal_commit_residency();
                [queue updateBufferMappings:r->buffer heap:blank operations:zero.data() count:zero.size()];
            }
            if(!ops.empty())[queue updateBufferMappings:r->buffer heap:native operations:ops.data() count:ops.size()];
        }else{
            std::vector<MTL4UpdateSparseTextureMappingOperation> ops;ops.reserve(operations.size());
            for(const auto& o:operations)ops.push_back({o.map?MTLSparseTextureMappingModeMap:MTLSparseTextureMappingModeUnmap,MTLRegionMake3D(o.origin[0],o.origin[1],o.origin[2],o.size[0],o.size[1],o.size[2]),o.level,o.slice,static_cast<NSUInteger>(o.heap_tile)});
            [queue updateTextureMappings:r->texture heap:native operations:ops.data() count:ops.size()];
        }
        sparse_wait_=++sparse_value_;[queue signalEvent:sparse_event_ value:sparse_wait_];
        static const bool trace=std::getenv("X64ARM_TRACE_D3D12")!=nullptr;
        if(trace)std::fprintf(stderr,"[metal_tiles] %s 操作 %zu 個 heap=%p 等待 %llu 送出 %llu\n",r->buffer?"緩衝":"貼圖",operations.size(),(__bridge void*)native,
            static_cast<unsigned long long>(before),static_cast<unsigned long long>(sparse_wait_));
        return;
    }
    throw std::runtime_error("分塊資源需要 macOS 26.4 以上");
}}
#include "metal_shader_translation.inc"
std::shared_ptr<GraphicsSampler> MetalGl::graphics_sampler(std::span<const std::uint8_t> bytes){@autoreleasepool{
    if(bytes.size()!=52)throw std::invalid_argument("取樣器結構長度不合法");auto d=[MTLSamplerDescriptor new];const auto filter=metal_word(bytes,0);d.minFilter=(filter&0x10)?MTLSamplerMinMagFilterLinear:MTLSamplerMinMagFilterNearest;d.magFilter=(filter&4)?MTLSamplerMinMagFilterLinear:MTLSamplerMinMagFilterNearest;d.mipFilter=(filter&1)?MTLSamplerMipFilterLinear:MTLSamplerMipFilterNearest;
    d.sAddressMode=metal_address(metal_word(bytes,4));d.tAddressMode=metal_address(metal_word(bytes,8));d.rAddressMode=metal_address(metal_word(bytes,12));d.maxAnisotropy=(filter&0x40)?std::clamp(metal_word(bytes,20),1U,16U):1;
    // 縮減類型在篩選器的第 7～8 位元：0 一般、1 比較、2 MINIMUM、3 MAXIMUM（D3D11／D3D12 相同）。MAXIMUM（0x180）也含 0x80，
    // 不能只看 0x80 判斷比較取樣器；MIN／MAX 對應 Metal 的取樣器縮減模式（macOS 26 起），用於 Hi-Z 等 min/max 金字塔。
    const auto reduction=(filter>>7)&3U;
    // 診斷：X64ARM_TRACE_SAMPLER_REDUCTION=1 列出前 32 個 MIN／MAX 取樣器的篩選器與定址模式。
    if(static const bool trace=std::getenv("X64ARM_TRACE_SAMPLER_REDUCTION")!=nullptr;trace && reduction>=2){
        static std::atomic<unsigned> seen{0};
        if(seen.fetch_add(1,std::memory_order_relaxed)<32)std::fprintf(stderr,"[sampler_reduction] filter=%#x address=%u,%u,%u lod=%g..%g\n",filter,metal_word(bytes,4),metal_word(bytes,8),metal_word(bytes,12),metal_float(bytes,44),metal_float(bytes,48));
    }
    if(reduction==1)d.compareFunction=static_cast<MTLCompareFunction>(metal_word(bytes,24)-1);
    // Metal 在 mipFilter 為 Nearest／NotMipmapped 時忽略縮減模式：MIP_POINT 的 MIN／MAX 取樣器改用線性 mip 篩選。
    // 明確整數 LOD（Hi-Z 等用法）結果相同；小數 LOD 時取相鄰兩層的 min／max，是保守的近似。
    if(reduction>=2){if(@available(macOS 26.0,*)){d.reductionMode=reduction==2?MTLSamplerReductionModeMinimum:MTLSamplerReductionModeMaximum;d.mipFilter=MTLSamplerMipFilterLinear;}}
    d.lodMinClamp=metal_float(bytes,44);d.lodMaxClamp=metal_float(bytes,48);
    if(@available(macOS 26.0,*))d.lodBias=metal_float(bytes,16);
    // macOS 26 以前沒有取樣器 LOD bias：忽略偏移照常建立（只影響選用的 mip 層級），不讓建立失敗。
    if(metal_float(bytes,28)==1 && metal_float(bytes,32)==1 && metal_float(bytes,36)==1 && metal_float(bytes,40)==1)d.borderColor=MTLSamplerBorderColorOpaqueWhite;else d.borderColor=metal_float(bytes,40)==0?MTLSamplerBorderColorTransparentBlack:MTLSamplerBorderColorOpaqueBlack;
    // 取樣器堆積鏡像以 gpuResourceID 引用取樣器，需要 argument buffer 可用的取樣器狀態。
    d.supportArgumentBuffers=YES;
    // 縮減模擬旗標：只有縮小與放大都是線性時 min／max 才與一般取樣不同（點取樣只取一個 texel）。
    const std::uint32_t flags=reduction>=2 && (filter&0x14U)==0x14U?reduction|((filter&1U)<<2)|((metal_word(bytes,4)&7U)<<4)|((metal_word(bytes,8)&7U)<<8)|((metal_word(bytes,12)&7U)<<12):0U;
    if(!flags)return cached_sampler(d,bytes);
    // 旗標不在 Metal 描述內：縮減取樣器另建物件，不與同描述的一般取樣器共用快取項目。
    d.label=@"x64arm-reduction";auto state=cached_sampler(d,bytes);state->reduction_flags=flags;metal_reduction_enable();return state;
}}
// Metal 沒有 RGB32 紋理；實體配置 RGBA32，客體仍保留緊密 RGB32 與原始位元。
std::vector<std::uint8_t> metal_rgb32_expand(std::span<const std::uint8_t> data,std::uint32_t row,std::uint32_t image,std::uint32_t w,std::uint32_t h,std::uint32_t z){
    std::vector<std::uint8_t> expanded(std::size_t{w}*h*z*16);
    for(std::uint32_t iz=0;iz<z;++iz)for(std::uint32_t iy=0;iy<h;++iy)for(std::uint32_t ix=0;ix<w;++ix)
        std::memcpy(expanded.data()+((std::size_t{iz}*h+iy)*w+ix)*16,data.data()+std::size_t{iz}*image+std::size_t{iy}*row+ix*12,12);
    return expanded;
}
bool MetalGl::graphics_upload_buffer(const std::shared_ptr<GraphicsResource>& destination,std::span<const std::uint8_t> data,std::uint32_t offset){
    static const bool enabled=[] {const auto* value=std::getenv("X64ARM_METAL_ASYNC_BUFFER_UPLOAD");return !value || std::string_view(value)=="1";}();
    // Private 儲存的緩衝（多塊磚的保留緩衝）沒有 CPU 位址：不論是否被命令使用，一律以 staging blit 依命令順序寫入。
    const bool private_storage=!metal_resource(destination).buffer.contents;
    if(data.empty() || offset%4 || data.size()%4 || (!enabled && !private_storage))return false;
    reap();
    if(!private_storage && !metal_batch_uses(graphics_pending_,destination) && std::none_of(flights_.begin(),flights_.end(),[&](const auto& flight){return metal_batch_uses(flight.objects,destination);}))return false;
    constexpr std::uint32_t chunk_size=1U<<20,chunk_limit=256U<<10;
    std::shared_ptr<GraphicsResource> staging;std::uint32_t source_offset=0;
    try{
        // X64ARM_METAL_UPLOAD_CHUNK=0 恢復每次上傳各自配置 staging（同執行檔 A/B 用）。
        static const bool chunked=[] {const auto* value=std::getenv("X64ARM_METAL_UPLOAD_CHUNK");return !value || std::string_view(value)!="0";}();
        if(chunked && data.size()<=chunk_limit){
            if(!upload_chunk_ || upload_chunk_used_+data.size()>chunk_size){
                GraphicsResourceDesc chunk;chunk.width=chunk_size;upload_chunk_=graphics_resource(chunk);upload_chunk_used_=0;
            }
            staging=upload_chunk_;source_offset=upload_chunk_used_;upload_chunk_used_+=static_cast<std::uint32_t>((data.size()+15U)&~std::size_t{15});
        }else{
            GraphicsResourceDesc descriptor;descriptor.width=static_cast<std::uint32_t>(data.size());staging=graphics_resource(descriptor);
        }
    }catch(const std::bad_alloc&){return false;}
    auto& source=metal_resource(staging);auto& target=metal_resource(destination);
    std::memcpy(static_cast<std::uint8_t*>(source.buffer.contents)+source_offset,data.data(),data.size());
    // CPU 來源先完成快照；在同一 queue 中排程複製，保留前次讀取及後續繪製的順序。
    // staging 和目的資源都保留至命令完成，局部更新不改寫範圍外的資料。
    // 可能共用實體儲存、使用顯式 fence 或逐筆同步計時的工作維持獨立編碼。
    static const bool coalesce=[] {const auto* value=std::getenv("X64ARM_METAL_UPLOAD_COALESCE");return !value || std::string_view(value)!="0";}();
    const bool allow=coalesce && !target.placement && !target.sparse && !target.host_owner && !encoder_chain_fence_ &&
                     !metal_encoder_chain && !target.residency && (!metal_gpu_profile() || metal_gpu_profile_async());
    uploads_.write(allow,target.buffer,offset,data.size(),[&]{
        begin_commands(true,"upload");
        return blit_encoder();
    },[&](id<MTLBlitCommandEncoder> encoder,bool first){
        // begin_commands 可能在 pass 邊界提交前一批，須在決定實際命令緩衝之後才登記持有者。
        graphics_pending_.push_back(staging);graphics_pending_.push_back(destination);
        if(first && metal_labels()){encoder.label=@"blit-upload";hang_note("blit-upload");}
        [encoder copyFromBuffer:source.buffer sourceOffset:source_offset toBuffer:target.buffer destinationOffset:offset size:data.size()];
        note_gpu_buffer_copy(target,offset,std::uint64_t{offset}+data.size());
    });
    ++pending_;batch_commit();return true;
}
static std::ofstream* metal_stencil_trace();
// 備妥一塊借給排入端的區塊：owners 先清成無人使用（排入端不寫，切片被採用時才填）。
std::shared_ptr<MetalConstantChunk> MetalGl::lend_constant_chunk(){
    auto current=std::move(constant_ring_.current);constant_ring_.current=nullptr;
    std::shared_ptr<MetalConstantChunk> chunk;
    if(next_constant_chunk())chunk=std::move(constant_ring_.current);
    constant_ring_.current=std::move(current);
    if(chunk)chunk->owners.fill(MetalConstantChunk::vacant);
    return chunk;
}
void MetalGl::close_constant_chunk(std::shared_ptr<MetalConstantChunk> chunk){chunk->closed_ns=clock_gettime_nsec_np(CLOCK_UPTIME_RAW);constant_ring_.closed.push_back(std::move(chunk));}
// 排入端已把整份內容寫進切片：資源改指向它。不符合條件時回傳否，由呼叫端以同一份內容走一般寫入。
bool MetalGl::adopt_constant_slice(GraphicsResource& object,const std::shared_ptr<MetalConstantChunk>& chunk,std::uint32_t at){
    auto* const resource=metal_cast<MetalResource>(&object);
    if(!resource || metal_stencil_trace())return false;
    if(!resource->slice){
        if(!constant_slice_allowed(*resource))return false;
        resource->slice_resident=constant_ring_.settle_in(object.shared_from_this(),resource->slice_home==constant_ring_.id?resource->slice_resident:MetalConstantChunk::vacant);
        resource->slice_serial=submissions_+1;resource->slice_home=constant_ring_.id;resource->constant_bytes_valid=false;
    }else if(resource->slice_home!=constant_ring_.id)return false;
    chunk->owners[at/MetalConstantChunk::unit]=resource->slice_resident;
    auto& entry=constant_ring_.residents[resource->slice_resident];entry.chunk=chunk.get();entry.offset=at;
    if(resource->slice!=chunk)resource->slice=chunk;
    resource->slice_offset=at;++constant_ring_.writes;++constant_ring_.adopted;
    const auto width=resource->desc.width;++constant_ring_.sizes[width<=256?0U:std::min<unsigned>(5U,static_cast<unsigned>(std::bit_width(width-1)-8))];
    return true;
}
// 取得下一塊共用區塊：先把 GPU 已用完的舊區塊收回（仍停在上面的內容搬回各自的緩衝），再取備用或新建。
bool MetalGl::next_constant_chunk(){
    auto& ring=constant_ring_;
    const auto now=clock_gettime_nsec_np(CLOCK_UPTIME_RAW);
    if(ring.current){ring.current->closed_ns=now;ring.closed.push_back(std::move(ring.current));}
    ring.current=nullptr;reap();
    const auto completed=submissions_-flights_.size();
    const auto rotate=[&]{ring.closed.push_back(std::move(ring.closed.front()));ring.closed.pop_front();};
    for(auto left=ring.closed.size();left;--left){
        if(ring.closed.front()->busy()){
            // 區塊大致依使用順序排列，最前面幾個都還在使用時通常就是在途批次。但個別批次可能很久才退役（例如另一個後端綁定過切片）：
            // 後面已有閒置區塊就把它移到最後，避免一個區塊擋住全部的回收；累積過多時每次也至少移動一個。
            constexpr std::size_t ahead=4;
            const auto last=std::min(ring.closed.size(),ahead+1);bool later=false;
            for(std::size_t n=1;n<last && !later;++n)later=!ring.closed[n]->busy();
            if(!later){if(ring.closed.size()>256 && ring.spare.empty())rotate();break;}
            ++ring.kept;rotate();continue;
        }
        if(metal_constant_hold_enabled() && ring.worth_holding(*ring.closed.front(),now)){++ring.held;break;}
        auto chunk=std::move(ring.closed.front());ring.closed.pop_front();bool kept=false;
        for(std::uint32_t unit=0;unit<chunk->used;++unit){
            const auto index=chunk->owners[unit];if(index==MetalConstantChunk::vacant)continue;
            auto& entry=ring.residents[index];if(entry.chunk!=chunk.get() || entry.offset!=unit*MetalConstantChunk::unit)continue;
            const auto object=entry.resource.lock();if(!object){ring.vacate(index);continue;}
            auto& resource=metal_resource(object);if(resource.slice!=chunk || resource.slice_offset!=entry.offset){entry.chunk=nullptr;continue;}
            // 資源自己的緩衝可能還被換到切片之前的批次讀取；很少發生，留到下一次。
            if(completed<resource.slice_serial){kept=true;continue;}
            const std::span<const std::uint8_t> data{resource.slice_bytes(),resource.desc.width};
            std::memcpy(resource.buffer.contents,data.data(),data.size());
            resource.slice=nullptr;entry.chunk=nullptr;resource.constant_bytes_valid=false;resource.remember_constant_bytes(data,0);++ring.moved_back;
        }
        if(kept){++ring.kept;ring.closed.push_back(std::move(chunk));continue;}
        chunk->used=0;ring.spare.push_back(std::move(chunk));
    }
    if(!ring.spare.empty()){ring.current=std::move(ring.spare.back());ring.spare.pop_back();ring.low=std::min(ring.low,ring.spare.size());++ring.reused;return true;}
    ring.low=0;
    try{
        constexpr auto length=std::size_t{MetalConstantChunk::unit}*MetalConstantChunk::units;
        auto chunk=std::make_shared<MetalConstantChunk>();
        chunk->use->lease=reserve_gpu_memory(length);
        chunk->buffer=[device_ newBufferWithLength:length options:MTLResourceStorageModeShared|MTLResourceHazardTrackingModeUntracked];
        if(!chunk->buffer)return false;
        chunk->use->buffer=chunk->buffer;chunk->bytes=static_cast<std::uint8_t*>(chunk->buffer.contents);
        ring.current=std::move(chunk);++ring.created;return true;
    }catch(const std::bad_alloc&){return false;}
}
// 資源可否換到共用切片（只看資源本身）。
bool MetalGl::constant_slice_allowed(const MetalResource& resource){
    return resource.desc.bind==4 && resource.desc.dimension==1 && resource.desc.width<=32768 && metal_constant_slices_enabled() &&
       !metal_backing_generation_enabled() && resource.buffer && !resource.sparse && !resource.placement && !resource.host_owner && !resource.residency && !resource.slice_pinned &&
       resource.buffer.storageMode==MTLStorageModeShared;
}
bool MetalGl::write_constant_slice(const std::shared_ptr<GraphicsResource>& object,std::span<const std::uint8_t> data,std::uint32_t offset){
    auto& resource=metal_resource(object);const auto width=resource.desc.width;
    if(!resource.slice && (offset || data.size()!=width || !constant_slice_allowed(resource)))return false;
    if(resource.slice && resource.slice_home!=constant_ring_.id){settle_constant_slice(object);return false;}
    const auto count=MetalConstantChunk::span(width);
    if((!constant_ring_.current || constant_ring_.current->used+count>MetalConstantChunk::units) && !next_constant_chunk()){settle_constant_slice(object);return false;}
    if(!resource.slice){
        resource.slice_resident=constant_ring_.settle_in(object,resource.slice_home==constant_ring_.id?resource.slice_resident:MetalConstantChunk::vacant);
        resource.slice_serial=submissions_+1;resource.slice_home=constant_ring_.id;resource.constant_bytes_valid=false;
    }
    fill_constant_slice(resource,data,offset);return true;
}
// 在目前區塊切出一片並寫入新內容；呼叫端已確認放得下，且資源已登記在 residents。
void MetalGl::fill_constant_slice(MetalResource& resource,std::span<const std::uint8_t> data,std::uint32_t offset){
    const auto width=resource.desc.width,count=MetalConstantChunk::span(width);
    auto& chunk=constant_ring_.current;const auto first=chunk->used;const auto at=first*MetalConstantChunk::unit;
    auto* const target=chunk->bytes+at;
    // 局部更新：先帶入目前內容（取得新區塊時可能已搬回自己的緩衝）。
    if(data.size()!=width)std::memcpy(target,resource.slice?resource.slice_bytes():static_cast<const std::uint8_t*>(resource.buffer.contents),width);
    std::memcpy(target+offset,data.data(),data.size());chunk->trim(first,width);
    chunk->owners[first]=resource.slice_resident;for(auto n=first+1;n<first+count;++n)chunk->owners[n]=MetalConstantChunk::vacant;
    chunk->used=first+count;
    auto& entry=constant_ring_.residents[resource.slice_resident];entry.chunk=chunk.get();entry.offset=at;
    if(resource.slice!=chunk)resource.slice=chunk;
    resource.slice_offset=at;++constant_ring_.writes;++constant_ring_.sizes[width<=256?0U:std::min<unsigned>(5U,static_cast<unsigned>(std::bit_width(width-1)-8))];
}
// 已在切片上的常數緩衝：內容相同就略過，否則直接切一片新的。不需要資源的共用指標，也不增減任何參照計數。
// 需要新區塊、換到切片、回報錯誤或追蹤時回傳否，由呼叫端走一般寫入。
bool MetalGl::write_resident_constant(GraphicsResource& object,std::span<const std::uint8_t> data,std::uint32_t first,std::uint32_t count,bool in_place){
    auto* const resource=metal_cast<MetalResource>(&object);
    if(!resource || !resource->slice || resource->slice_home!=constant_ring_.id || metal_stencil_trace())return false;
    const auto width=resource->desc.width;if(first>=width)return false;
    const auto size=count?count:width-first;if(size>width-first || data.size()<size)return false;
    data=data.first(size);
    if(resource->constant_bytes_match(data,first)){++constant_upload_skips_;constant_upload_saved_bytes_+=size;return true;}
    if(in_place){if(size!=width)return false;std::memcpy(resource->slice_bytes(),data.data(),size);return true;}
    const auto& chunk=constant_ring_.current;
    if(!chunk || chunk->used+MetalConstantChunk::span(width)>MetalConstantChunk::units)return false;
    fill_constant_slice(*resource,data,first);return true;
}
bool metal_write_resident_constant(NativeOpenGlContext& context,GraphicsResource& resource,std::span<const std::uint8_t> data,std::uint32_t first,std::uint32_t count,bool in_place){
    auto* const gl=metal_cast<MetalGl>(&context);return gl && gl->write_resident_constant(resource,data,first,count,in_place);
}
std::shared_ptr<MetalConstantChunk> metal_lend_constant_chunk(NativeOpenGlContext& context){auto* const gl=metal_cast<MetalGl>(&context);return gl?gl->lend_constant_chunk():nullptr;}
void metal_close_constant_chunk(NativeOpenGlContext& context,std::shared_ptr<MetalConstantChunk> chunk){if(auto* const gl=metal_cast<MetalGl>(&context))gl->close_constant_chunk(std::move(chunk));}
bool metal_adopt_constant_slice(NativeOpenGlContext& context,GraphicsResource& resource,const std::shared_ptr<MetalConstantChunk>& chunk,std::uint32_t at){
    auto* const gl=metal_cast<MetalGl>(&context);return gl && gl->adopt_constant_slice(resource,chunk,at);
}
// 其他使用者需要資源自己的緩衝：把切片內容依命令順序寫回。
void MetalGl::settle_constant_slice(const std::shared_ptr<GraphicsResource>& object){
    if(!object)return;
    auto& resource=metal_resource(object);if(!resource.slice)return;
    const auto chunk=std::move(resource.slice);resource.slice=nullptr;resource.constant_bytes_valid=false;++constant_ring_.settled;
    const std::span<const std::uint8_t> data{chunk->bytes+resource.slice_offset,resource.desc.width};
    if(!graphics_upload_buffer(object,data,0)){wait_resource(object);std::memcpy(resource.buffer.contents,data.data(),data.size());}
    resource.remember_constant_bytes(data,0);
}
void MetalGl::graphics_write_buffer(const std::shared_ptr<GraphicsResource>& resource,std::span<const std::uint8_t> data,std::uint32_t offset){
    auto& target=metal_resource(resource);
    if(target.constant_bytes_match(data,offset)){++constant_upload_skips_;constant_upload_saved_bytes_+=data.size();return;}
    if(write_constant_slice(resource,data,offset))return;
    static const bool rename=[] {const auto* value=std::getenv("X64ARM_METAL_CONSTANT_RENAME");return !value || std::string_view(value)=="1";}();
    // 整塊寫入且緩衝仍被排隊或在飛的命令使用：換一份新的儲存（舊的留給那些命令），不必以 blit 複製而結束開啟中的 render pass。
    // 原本只有常數緩衝（bind==4）這樣做；頂點、索引與 SRV 緩衝的整塊更新同樣適用（《崛起》地熱谷每幀 4 次上傳中斷）。
    // 可被 GPU 寫入的緩衝（UAV 0x80、串流輸出 0x10）維持原路徑。X64ARM_METAL_BUFFER_RENAME=0 恢復只處理常數緩衝。
    static const bool rename_all=[] {const auto* value=std::getenv("X64ARM_METAL_BUFFER_RENAME");return !value || std::string_view(value)!="0";}();
    // 保留緩衝（sparse）不換儲存：描述元鏡像已寫入原緩衝的 GPU 位址，換掉後那些描述元會指向舊記憶體。
    if(rename && !target.sparse && (target.desc.bind==4 || (rename_all && !(target.desc.bind&0x90U) && !target.gpu_written)) && !offset && data.size()==target.desc.width){
        reap();
        const bool used=metal_batch_uses(graphics_pending_,resource) || std::any_of(flights_.begin(),flights_.end(),[&](const auto& flight){return metal_batch_uses(flight.objects,resource);});
        if(used && graphics_replace_buffer(resource,data))return;
    }
    // 診斷：走到上傳路徑的寫入依（bind、整塊／局部）計數，隨 X64ARM_TRACE_GRAPHICS_STATS 輸出。
    ++upload_kinds_[(static_cast<std::uint32_t>(target.desc.bind)<<1)|((!offset && data.size()==target.desc.width)?1U:0U)];
    if(!graphics_upload_buffer(resource,data,offset)){
        if(!target.buffer.contents)throw std::invalid_argument("Private 緩衝寫入的位移與長度須為 4 的倍數");
        wait_resource(resource);std::memcpy(static_cast<std::uint8_t*>(target.buffer.contents)+offset,data.data(),data.size());
    }
    target.remember_constant_bytes(data,offset);
}
bool MetalGl::graphics_replace_buffer(const std::shared_ptr<GraphicsResource>& destination,std::span<const std::uint8_t> data){
    auto& resource=metal_resource(destination);
    // 沒有待提交或在飛命令使用此 backing 時，DISCARD 可以直接就地寫入：舊內容不會再被 GPU 讀到。
    if(!metal_backing_generation_enabled() && metal_discard_pool_enabled()){
        reap();
        const bool in_use=metal_batch_uses(graphics_pending_,destination) || std::any_of(flights_.begin(),flights_.end(),[&](const auto& flight){return metal_batch_uses(flight.objects,destination);});
        if(!in_use){
            std::memcpy(resource.buffer.contents,data.data(),resource.desc.width);
            resource.constant_bytes_valid=false;resource.remember_constant_bytes(data.first(resource.desc.width),0);
            ++discard_in_place_;return true;
        }
    }
    std::shared_ptr<GraphicsResource> replacement;std::shared_ptr<MetalResource> previous;
    try{
        if(!metal_backing_generation_enabled()){
            if(metal_discard_pool_enabled()){
                const auto length=static_cast<std::size_t>(resource.buffer.length);
                if(auto pooled=discard_pool_->take(length)){
                    // 池裡的 buffer 沒有額度：先重新保留，額度不足就讓它釋放、照常配置。
                    std::shared_ptr<GpuMemoryReservation> lease;
                    try{lease=reserve_gpu_memory(length);}catch(const std::bad_alloc&){lease=nullptr;}
                    if(lease){auto pooled_resource=std::make_shared<MetalResource>();pooled_resource->desc=resource.desc;pooled_resource->buffer=pooled;pooled_resource->lease=std::move(lease);replacement=pooled_resource;}
                }
            }
            // 別名緩衝（免複製更名）的記憶體屬於呼叫端：不進回收池，租約隨舊 backing 持有到在飛命令結束。
            previous=std::make_shared<MetalResource>();if(resource.host_owner){previous->host_owner=std::move(resource.host_owner);resource.recycle=nullptr;}else if(metal_discard_pool_enabled())previous->recycle=discard_pool_;
        }
        // 新 backing 隨即被整份覆寫：標成已初始化，不必先清零（Persona 5 Royal 標題的命令執行緒約一半時間在這次清零）。
        if(!replacement){auto desc=resource.desc;desc.initialized=desc.width;replacement=graphics_resource(desc);}
    }catch(const std::bad_alloc&){return false;}
    auto& next=metal_resource(replacement);std::memcpy(next.buffer.contents,data.data(),resource.desc.width);
    next.remember_constant_bytes(data.first(resource.desc.width),0);
    // 保持客體 resource／view 身分；已編碼命令使用舊 backing，後續綁定使用新 backing。
    if(previous){
        previous->desc=resource.desc;previous->buffer=resource.buffer;previous->lease=resource.lease;
        if(graphics_pending_.contains(&resource))graphics_pending_.push_back(previous);
        for(auto& flight:flights_)if(flight.objects.contains(&resource))flight.objects.push_back(previous);
    }
    resource.buffer=next.buffer;resource.lease=next.lease;resource.backing=next.backing;
    resource.constant_bytes=std::move(next.constant_bytes);resource.constant_bytes_valid=next.constant_bytes_valid;
    // 新 backing 已交給既有身分：清掉暫時替換資源的 buffer 與回收池，否則它解構時會把仍在使用的 buffer 交回池（之後被另一個
    // CreateBuffer 取走而兩個資源共用同一 buffer）。既有身分改以替換資源的回收契約釋放。
    if(next.recycle)resource.recycle=next.recycle;
    next.buffer=nil;next.recycle=nullptr;next.lease=nullptr;next.backing=nullptr;
    return true;
}
// 池空時在呼叫端新建：新 MTLBuffer 第一次寫入要逐頁缺頁配置，但仍只複製一次。2026-12-04 試過池空改走命令執行緒路徑
// （呼叫端複製進 vector、命令執行緒再複製一次）：Persona 5 Royal 場景 25.6～29 對 27.5，無效益，維持原做法。
// metal_discard_stage_hits／misses 隨 X64ARM_TRACE_GRAPHICS_STATS 輸出（P5R：池 64 MiB 被小緩衝占滿，大緩衝約 70% 未命中）。
id<MTLBuffer> MetalGl::discard_stage(std::size_t length){
    if(auto pooled=discard_pool_->take(length)){++discard_stage_hits_;return pooled;}
    ++discard_stage_misses_;return [device_ newBufferWithLength:length options:MTLResourceStorageModeShared];
}
id<MTLBuffer> metal_discard_stage(NativeOpenGlContext& context,const GraphicsView& view,std::span<const std::uint8_t> data){
    static const bool enabled=[] {const auto* text=std::getenv("X64ARM_METAL_DISCARD_STAGE");return (!text || std::string_view(text)!="0") && metal_discard_pool_enabled() && !metal_backing_generation_enabled();}();
    if(!enabled)return nil;
    auto* gl=dynamic_cast<MetalGl*>(&context);const auto* resource=dynamic_cast<const MetalResource*>(view.resource.get());
    // 只讀不可變的資源描述：backing 會被編碼執行緒替換，這裡不碰。緩衝的 backing 長度固定為頁對齊後的寬度（graphics_resource）。
    if(!gl || !resource || resource->desc.dimension!=1 || view.first || (view.count && view.count!=resource->desc.width) ||
       resource->desc.width<65536U || data.size()<resource->desc.width)return nil;
    @autoreleasepool{
        const auto length=(std::size_t{resource->desc.width}+4095U)&~std::size_t{4095};
        auto staged=gl->discard_stage(length);
        if(!staged || !staged.contents)return nil;
        std::memcpy(staged.contents,data.data(),resource->desc.width);
        return staged;
    }
}
void metal_adopt_discard(NativeOpenGlContext& context,const GraphicsView& view,id<MTLBuffer> staged){dynamic_cast<MetalGl&>(context).graphics_adopt_discard(view,staged);}
void MetalGl::graphics_adopt_discard(const GraphicsView& v,id<MTLBuffer> staged){@autoreleasepool{
    auto& resource=metal_resource(v.resource);
    const std::span<const std::uint8_t> data{static_cast<const std::uint8_t*>(staged.contents),resource.desc.width};
    // 資格在編碼執行緒重新確認（backing 長度、額度）；不符時以暫存內容走原本的整份寫入，暫存 buffer 交回池。
    std::shared_ptr<GpuMemoryReservation> lease;
    bool adopt=resource.buffer && staged.length==resource.buffer.length;
    if(adopt){try{lease=reserve_gpu_memory(static_cast<std::size_t>(staged.length));}catch(const std::bad_alloc&){lease=nullptr;}adopt=bool(lease);}
    if(!adopt){graphics_write_discard(v,data,65536,65536);discard_pool_->put(staged);return;}
    graphics_trace_upload("discard",v,data);
    MetalResource next;next.desc=resource.desc;next.remember_constant_bytes(data,0);
    auto previous=std::make_shared<MetalResource>();
    if(resource.host_owner){previous->host_owner=std::move(resource.host_owner);resource.recycle=nullptr;}else previous->recycle=discard_pool_;
    previous->desc=resource.desc;previous->buffer=resource.buffer;previous->lease=resource.lease;
    if(graphics_pending_.contains(&resource))graphics_pending_.push_back(previous);
    for(auto& flight:flights_)if(flight.objects.contains(&resource))flight.objects.push_back(previous);
    resource.slice=nullptr;resource.buffer=staged;resource.lease=std::move(lease);resource.backing=nullptr;
    resource.constant_bytes=std::move(next.constant_bytes);resource.constant_bytes_valid=next.constant_bytes_valid;
    ++discard_staged_;
}}
bool metal_alias_adoptable(const GraphicsView& view,const std::shared_ptr<GraphicsResource>& alias){
    const auto* resource=dynamic_cast<const MetalResource*>(view.resource.get());const auto* source=dynamic_cast<const MetalResource*>(alias.get());
    return resource && source && !metal_backing_generation_enabled() && resource->desc.dimension==1 && source->desc.dimension==1 && !view.first &&
           (!view.count || view.count==resource->desc.width) && source->desc.width>=resource->desc.width;
}
// DISCARD 免複製更名（見 NativeOpenGlContext::graphics_adopt_alias）：應用程式已把新內容直接寫進別名緩衝的記憶體，這裡只換手。
// 舊 backing 與 graphics_adopt_discard 相同交給仍使用它的待提交／在飛命令；舊 backing 若也是別名，租約跟著它走，
// 命令完成後釋放，呼叫端才會把那塊記憶體再交給應用程式。Persona 5 Royal 場景每幀約 182 次 64 KiB 以上的整份 DISCARD，
// 原本每次整份複製（且七成要新建緩衝逐頁缺頁）；不上傳的上限實驗 27→50～59 FPS。
bool MetalGl::graphics_adopt_alias(const GraphicsView& v,const std::shared_ptr<GraphicsResource>& alias,std::shared_ptr<void> lease){@autoreleasepool{
    if(!lease || !metal_alias_adoptable(v,alias))return false;
    auto& resource=metal_resource(v.resource);auto& source=metal_resource(alias);
    if(!resource.buffer || !source.buffer || resource.texture)return false;
    auto previous=std::make_shared<MetalResource>();
    if(resource.host_owner)previous->host_owner=std::move(resource.host_owner);else if(metal_discard_pool_enabled())previous->recycle=discard_pool_;
    previous->desc=resource.desc;previous->buffer=resource.buffer;previous->lease=resource.lease;
    if(graphics_pending_.contains(&resource))graphics_pending_.push_back(previous);
    for(auto& flight:flights_)if(flight.objects.contains(&resource))flight.objects.push_back(previous);
    resource.slice=nullptr;resource.buffer=source.buffer;resource.lease=nullptr;resource.backing=nullptr;resource.recycle=nullptr;resource.host_owner=std::move(lease);
    resource.constant_bytes.clear();resource.constant_bytes_valid=false;
    ++discard_alias_;return true;
}}
// DXGI B4G4R4A4 的低位是 B；Metal ABGR4 的低位是 A。
// 保留每列及每個 volume plane 的獨立列距，只轉換有效像素。
std::vector<std::uint8_t> metal_bgra4_transfer(std::span<const std::uint8_t> data,std::uint32_t row,std::uint32_t image,std::uint32_t w,std::uint32_t h,std::uint32_t z,bool upload){
    std::vector<std::uint8_t> result(std::size_t{w}*h*z*2);
    for(unsigned plane=0;plane<z;++plane)for(unsigned y=0;y<h;++y)for(unsigned x=0;x<w;++x){
        const auto at=std::size_t{plane}*image+std::size_t{y}*row+x*2;const unsigned value=data[at]|(unsigned{data[at+1]}<<8);
        const unsigned converted=upload?((value<<4)|(value>>12)):((value>>4)|(value<<12));
        const auto out=((std::size_t{plane}*h+y)*w+x)*2;result[out]=static_cast<std::uint8_t>(converted);result[out+1]=static_cast<std::uint8_t>(converted>>8);
    }
    return result;
}
// 僅碰觸尚未發布的資源。禁止在呼叫者執行緒存取命令佇列、在途清單與繪製狀態。
bool MetalGl::initialize_unpublished(const GraphicsView& v,std::span<const std::uint8_t> data,std::uint32_t row,std::uint32_t image){@autoreleasepool{
    auto& r=metal_resource(v.resource);
    if(r.buffer){
        if(v.first || data.size()!=r.desc.width || !r.buffer.contents)return false;
        std::memcpy(r.buffer.contents,data.data(),data.size());
        r.remember_constant_bytes(data,0);
        return true;
    }
    // 私有資源及深度格式上傳需要命令緩衝，沿用有序的後端路徑。
    if(!r.texture || r.texture.storageMode!=MTLStorageModeShared || r.desc.samples!=1 || metal_depth_format(r.texture.pixelFormat))return false;
    write_texture_unwaited(v,data,row,image);
    return true;
}}
// 未發布的緩衝可直接作為讀取目的地。共用紋理逐段借用完整列，只有橫跨映射
// 的單列才需暫存。先驗證包含列尾填充在內的整段，保留原有的故障位置。
static bool metal_initialize_split(const GraphicsView& v,const GuestMemory& memory,GuestAddress address,
                                   std::size_t size,std::uint32_t row){@autoreleasepool{
    auto& r=metal_resource(v.resource);
    static const bool trace=std::getenv("X64ARM_TRACE_SPLIT_UPLOAD")!=nullptr;
    if(r.buffer){
        if(v.first || size!=r.desc.width || !r.buffer.contents)return false;
        std::span destination{static_cast<std::uint8_t*>(r.buffer.contents),size};
        memory.read(address,destination);
        r.remember_constant_bytes(destination,0);
        if(trace)std::fprintf(stderr,"[split-upload] buffer bytes=%zu\n",size);
        return true;
    }
    // 體積紋理、需轉換格式及經過 GPU 佇列的寫入仍走完整上傳流程。
    if(!r.texture || r.texture.storageMode!=MTLStorageModeShared || r.desc.samples!=1 || r.desc.dimension==4 ||
       metal_depth_format(r.texture.pixelFormat) || (r.desc.format>=5 && r.desc.format<=8) || r.desc.format==115 ||
       v.level>=r.desc.levels || v.slice>=r.desc.layers)return false;
    const auto w=std::max(1U,r.desc.width>>v.level),h=std::max(1U,r.desc.height>>v.level);
    const auto format=graphics_view_plane_format(v.flags,r.desc.format);
    const auto [line,rows]=graphics_format_pitch(format,w,h);
    if(!line || row<line || size!=std::uint64_t{row}*(rows-1)+line)return false;
    memory.check(address,size,Access::Read);
    const auto block=graphics_format_bc_family(format)?4U:1U;
    std::vector<std::uint8_t> scratch;
    unsigned calls=0;
    for(std::size_t i=0;i<rows;){
        const auto offset=i*row;
        const GuestAddress at{address.value+offset};
        const auto bytes=memory.readable_prefix(at,size-offset);
        const auto* source=bytes.data();
        std::size_t count=1;
        if(bytes.size()>=line)count+=(bytes.size()-line)/row;
        else{
            scratch.resize(line);
            memory.read(at,scratch);
            source=scratch.data();
        }
        const auto y=i*block,height=std::min<std::size_t>(count*block,h-y);
        [r.texture replaceRegion:MTLRegionMake2D(0,y,w,height) mipmapLevel:v.level slice:v.slice
                       withBytes:source bytesPerRow:row bytesPerImage:0];
        i+=count;
        ++calls;
    }
    if(trace)std::fprintf(stderr,"[split-upload] texture bytes=%zu scratch=%zu calls=%u format=%u\n",size,scratch.size(),calls,format);
    return true;
}}
void MetalGl::graphics_write(const GraphicsView& v,std::span<const std::uint8_t> data,std::uint32_t row,std::uint32_t image){@autoreleasepool{
    graphics_trace_upload("write",v,data);
    auto& r=metal_resource(v.resource);if(r.buffer){const auto size=v.count?v.count:r.desc.width-v.first;if(std::uint64_t{v.first}+size>r.desc.width || data.size()<size)throw std::invalid_argument("緩衝區寫入越界");graphics_write_buffer(v.resource,data.first(size),v.first);return;}
    wait_resource(v.resource);
    write_texture_unwaited(v,data,row,image);
}}
// 紋理內容寫入（呼叫端已確認 GPU 不再使用目前 backing，或剛換上新 backing）。
void MetalGl::write_texture_unwaited(const GraphicsView& v,std::span<const std::uint8_t> data,std::uint32_t row,std::uint32_t image){
    auto& r=metal_resource(v.resource);
    const auto w=std::max(1U,r.desc.width>>v.level),h=std::max(1U,r.desc.height>>v.level),z=std::max(1U,r.desc.depth>>v.level);
    const auto pitch=graphics_format_pitch(graphics_view_plane_format(v.flags,r.desc.format),w,h);if(!row)row=pitch[0];if(!image)image=row*pitch[1];if(row<pitch[0] || image<row*pitch[1] || data.size()<std::uint64_t{image}*(z-1)+std::uint64_t{row}*(pitch[1]-1)+pitch[0])throw std::invalid_argument("紋理寫入越界");
    if(metal_depth_format(r.texture.pixelFormat)){std::vector<std::uint8_t> source(data.begin(),data.end());metal_depth_transfer(device_,queue_,v,source,row,{0,0,w,h},true);return;}
    if(r.texture.storageMode==MTLStorageModePrivate && r.desc.samples>1)throw std::invalid_argument("MSAA 紋理不能直接 CPU 寫入");
    std::vector<std::uint8_t> expanded;if(r.desc.format>=5 && r.desc.format<=8){expanded=metal_rgb32_expand(data,row,image,w,h,z);data=expanded;row=w*16;image=row*h;}
    else if(r.desc.format==115){expanded=metal_bgra4_transfer(data,row,image,w,h,z,true);data=expanded;row=w*2;image=row*h;}
    if(r.texture.storageMode==MTLStorageModePrivate){
        metal_private_color_transfer<true>(device_,queue_,r.texture,v.level,v.slice,data,row,z>1?image:0,
            MTLRegionMake3D(0,0,0,w,h,z),expanded.empty()?pitch[0]:row);return;
    }
    [r.texture replaceRegion:MTLRegionMake3D(0,0,0,w,h,z) mipmapLevel:v.level slice:v.slice withBytes:data.data() bytesPerRow:row bytesPerImage:z>1?image:0];
}
// D3D11 紋理 Map(WRITE_DISCARD)：舊內容作廢，GPU 仍在讀的版本不受影響。仍被待提交或在飛命令使用時換上同規格的新紋理，
// 舊紋理交給那些命令保活，不必等 GPU 完成（原本每次都 waitUntilCompleted，命令執行緒與客體送出端連鎖等待；
//《Tomb Raider》2013 1080p 細分曲面段命令執行緒約 9% 時間在此等待）。只處理單一 mip／層、可由 CPU 寫入的非 MSAA 色彩紋理。
// X64ARM_METAL_TEXTURE_DISCARD_RENAME=0 恢復等待後就地寫入。
bool MetalGl::graphics_replace_texture(const std::shared_ptr<GraphicsResource>& destination){
    static const bool enabled=[] {const auto* text=std::getenv("X64ARM_METAL_TEXTURE_DISCARD_RENAME");return !text || std::string_view(text)!="0";}();
    auto& resource=metal_resource(destination);
    if(!enabled || !resource.texture || resource.buffer || resource.desc.levels>1 || resource.desc.layers>1 || resource.desc.samples>1 ||
       resource.texture.storageMode==MTLStorageModePrivate || metal_depth_format(resource.texture.pixelFormat))return false;
    reap();
    const bool in_use=metal_batch_uses(graphics_pending_,destination) || std::any_of(flights_.begin(),flights_.end(),[&](const auto& flight){return metal_batch_uses(flight.objects,destination);});
    if(!in_use)return true;
    std::shared_ptr<GraphicsResource> replacement;
    try{replacement=graphics_resource(resource.desc);}catch(const std::bad_alloc&){return false;}
    auto& next=metal_resource(replacement);
    if(!next.texture || next.texture.storageMode==MTLStorageModePrivate || next.texture.pixelFormat!=resource.texture.pixelFormat)return false;
    auto previous=std::make_shared<MetalResource>();previous->desc=resource.desc;previous->texture=resource.texture;previous->lease=resource.lease;
    if(graphics_pending_.contains(&resource))graphics_pending_.push_back(previous);
    for(auto& flight:flights_)if(flight.objects.contains(&resource))flight.objects.push_back(previous);
    resource.texture=next.texture;resource.lease=next.lease;resource.shader_views.clear();
    next.texture=nil;next.lease=nullptr;
    ++texture_discard_renames_;
    return true;
}
void MetalGl::graphics_write_discard(const GraphicsView& v,std::span<const std::uint8_t> data,std::uint32_t row,std::uint32_t image){@autoreleasepool{
    graphics_trace_upload("discard",v,data);
    auto& resource=metal_resource(v.resource);
    if(!resource.buffer && v.level==0 && v.slice==0 && graphics_replace_texture(v.resource)){write_texture_unwaited(v,data,row,image);return;}
    if(!resource.buffer || v.first || (v.count && v.count!=resource.desc.width)){graphics_write(v,data,row,image);return;}
    if(data.size()<resource.desc.width)throw std::invalid_argument("Discard 緩衝區來源不足");
    if(resource.constant_bytes_match(data.first(resource.desc.width),0)){++constant_upload_skips_;constant_upload_saved_bytes_+=resource.desc.width;return;}
    if(write_constant_slice(v.resource,data.first(resource.desc.width),0))return;
    if(!graphics_replace_buffer(v.resource,data))graphics_write(v,data,row,image);
}}
void MetalGl::graphics_write_no_overwrite(const GraphicsView& v,std::span<const std::uint8_t> data,std::uint32_t row,std::uint32_t image){@autoreleasepool{
    graphics_trace_upload("no_overwrite",v,data);
    // D3D11 持久映射的 NO_OVERWRITE 上傳：客體保證不改寫 GPU 使用中的範圍，而這些範圍與上次上傳的位元組相同，
    // 所以直接寫入共享記憶體 buffer，不等待 GPU、不另建 staging。非整個 buffer 或私有儲存時沿用一般寫入。
    auto& resource=metal_resource(v.resource);
    if(!resource.buffer || !resource.buffer.contents || v.first || (v.count && v.count!=resource.desc.width) || data.size()<resource.desc.width){graphics_write(v,data,row,image);return;}
    const auto bytes=data.first(resource.desc.width);
    if(resource.constant_bytes_match(bytes,0)){++constant_upload_skips_;constant_upload_saved_bytes_+=resource.desc.width;return;}
    if(resource.slice){std::memcpy(resource.slice_bytes(),bytes.data(),bytes.size());return;}
    std::memcpy(resource.buffer.contents,bytes.data(),bytes.size());
    resource.remember_constant_bytes(bytes,0);
}}
std::uint8_t* MetalGl::graphics_shared_bytes(const std::shared_ptr<GraphicsResource>& object){
    if(!object)return nullptr;auto& resource=metal_resource(object);if(!resource.buffer || !resource.buffer.contents)return nullptr;
    settle_constant_slice(object);resource.slice_pinned=true; // 呼叫端會保留位址，之後不再換到切片。
    resource.constant_bytes_valid=false;return static_cast<std::uint8_t*>(resource.buffer.contents);
}
void MetalGl::graphics_write_unused(const GraphicsView& v,std::span<const std::uint8_t> data){
    auto& resource=metal_resource(v.resource);
    if(!resource.buffer || !resource.buffer.contents || std::uint64_t{v.first}+data.size()>resource.desc.width){
        graphics_write(v,data,static_cast<std::uint32_t>(data.size()),static_cast<std::uint32_t>(data.size()));return;
    }
    graphics_trace_upload("unused",v,data);settle_constant_slice(v.resource);
    std::memcpy(static_cast<std::uint8_t*>(resource.buffer.contents)+v.first,data.data(),data.size());
    resource.constant_bytes_valid=false; // 整份內容快照不再代表緩衝內容。
}
void MetalGl::graphics_write_region(const GraphicsView& v,std::span<const std::uint8_t> data,std::uint32_t row,std::uint32_t image,std::array<std::uint32_t,6> box){@autoreleasepool{
    if(box[0]>=box[3] || box[1]>=box[4] || box[2]>=box[5])return;
    graphics_trace_upload("region",v,data);
    auto& r=metal_resource(v.resource);const auto w=box[3]-box[0],h=box[4]-box[1],z=box[5]-box[2];
    if(r.buffer){
        if(box[3]>r.desc.width || box[1] || box[2] || box[4]!=1 || box[5]!=1 || data.size()<w)throw std::invalid_argument("緩衝區區域寫入越界");
        graphics_write_buffer(v.resource,data.first(w),box[0]);return;
    }
    if(v.level>=r.desc.levels || v.slice>=r.desc.layers || box[3]>std::max(1U,r.desc.width>>v.level) || box[4]>std::max(1U,r.desc.height>>v.level) || box[5]>std::max(1U,r.desc.depth>>v.level))throw std::invalid_argument("紋理區域寫入越界");
    if(graphics_format_bc_family(r.desc.format) && (box[0]%4 || box[1]%4 || (box[3]%4 && box[3]!=std::max(1U,r.desc.width>>v.level)) || (box[4]%4 && box[4]!=std::max(1U,r.desc.height>>v.level))))throw std::invalid_argument("BC 紋理區域必須對齊壓縮區塊或 mip 邊界");
    const auto pitch=graphics_format_pitch(graphics_view_plane_format(v.flags,r.desc.format),w,h);const auto line=pitch[0];if(!row)row=line;
    const auto plane=std::uint64_t{row}*pitch[1];if(!image && z>1){if(plane>UINT32_MAX)throw std::invalid_argument("紋理區域平面過大");image=static_cast<std::uint32_t>(plane);}
    if(row<line || (z>1 && image<plane) || data.size()<std::uint64_t{image}*(z-1)+std::uint64_t{row}*(pitch[1]-1)+line)throw std::invalid_argument("紋理區域來源資料不足");
    wait_resource(v.resource);
    if(metal_depth_format(r.texture.pixelFormat)){if(box[2] || z!=1)throw std::invalid_argument("深度紋理區域不合法");std::vector<std::uint8_t> source(data.begin(),data.end());metal_depth_transfer(device_,queue_,v,source,row,{box[0],box[1],w,h},true);return;}
    if(r.texture.storageMode==MTLStorageModePrivate && r.desc.samples>1)throw std::invalid_argument("MSAA 紋理不能直接 CPU 寫入");
    std::vector<std::uint8_t> expanded;if(r.desc.format>=5 && r.desc.format<=8){expanded=metal_rgb32_expand(data,row,image,w,h,z);data=expanded;row=w*16;image=row*h;}
    else if(r.desc.format==115){expanded=metal_bgra4_transfer(data,row,image,w,h,z,true);data=expanded;row=w*2;image=row*h;}
    if(r.texture.storageMode==MTLStorageModePrivate){
        metal_private_color_transfer<true>(device_,queue_,r.texture,v.level,v.slice,data,row,z>1?image:0,
            MTLRegionMake3D(box[0],box[1],box[2],w,h,z),expanded.empty()?pitch[0]:row);return;
    }
    [r.texture replaceRegion:MTLRegionMake3D(box[0],box[1],box[2],w,h,z) mipmapLevel:v.level slice:v.slice withBytes:data.data() bytesPerRow:row bytesPerImage:z>1?image:0];
}}
// 描述元表需要被間接引用的配置常駐：以 MTLResidencySet（macOS 15+）記錄，表綁定前提交變更。
void MetalGl::metal_make_resident(MetalResource* owner,id<MTLResource> allocation){
    // 已在 residency set 的資源（只有 macOS 15 路徑會設定）先返回，熱路徑不必每次經 @available 查系統版本。
    if(!allocation || (owner && owner->residency))return;
    // placed 資源：heap 內的資源不能個別加入，改加入整個 heap（每種儲存模式一次，heap 釋放時移除）。
    MetalHeap* heap=owner?owner->placement.get():nullptr;id<MTLHeap> native=nil;std::size_t index=0;
    // 以資源本體所屬的 heap 判斷（描述元表放的多半是 view，view 本身不一定回報 heap）；
    // 被 DISCARD 更換成獨立 backing 的 placed 緩衝已不在 heap 內，照一般資源加入。
    if(heap){native=owner->texture?owner->texture.heap:owner->buffer.heap;if(!native)heap=nullptr;else{index=native.storageMode==MTLStorageModeShared?1:0;if(heap->resident[index])return;}}
    if(@available(macOS 15.0,*)){
        const id set=metal_residency_set();
        if(heap){heap->residency=set;heap->resident[index]=true;[(id<MTLResidencySet>)set addAllocation:(id<MTLAllocation>)native];}
        else{if(owner)owner->residency=set;[(id<MTLResidencySet>)set addAllocation:(id<MTLAllocation>)allocation];}
        residency_dirty_=true;
    }else throw std::invalid_argument("描述元表需要 macOS 15 以上的 Metal residency set");
}
// 共用的 residency set（第一次使用時建立並掛到主佇列）；呼叫端已確認 macOS 15 以上。
id MetalGl::metal_residency_set(){
    if(@available(macOS 15.0,*)){
        if(!residency_set_){
            auto descriptor=[MTLResidencySetDescriptor new];descriptor.label=@"x64arm D3D12 descriptor tables";NSError* error=nil;
            residency_set_=[device_ newResidencySetWithDescriptor:descriptor error:&error];
            if(!residency_set_)throw std::runtime_error("無法建立 Metal residency set");[queue_ addResidencySet:(id<MTLResidencySet>)residency_set_];
        }
        return residency_set_;
    }
    throw std::invalid_argument("需要 macOS 15 以上的 Metal residency set");
}
// 整個 heap 常駐（每種儲存模式一次，heap 釋放時移除）：分塊資源的磚指向 heap 記憶體，任何使用該資源的命令都需要它。
void MetalGl::metal_make_heap_resident(MetalHeap& heap,id<MTLHeap> native){
    const std::size_t index=native.storageMode==MTLStorageModeShared?1:0;if(heap.resident[index])return;
    if(@available(macOS 15.0,*)){const id set=metal_residency_set();heap.residency=set;heap.resident[index]=true;[(id<MTLResidencySet>)set addAllocation:(id<MTLAllocation>)native];residency_dirty_=true;}
}
void MetalGl::metal_commit_residency(){
    if(!residency_dirty_)return;
    // 診斷：X64ARM_TRACE_METAL_HEAPS=1 印出耗時超過 1 ms 的 residency 提交（新加入的大 heap 可能在此常駐整塊記憶體）。
    static const bool trace=std::getenv("X64ARM_TRACE_METAL_HEAPS")!=nullptr;
    const auto begin=trace?std::chrono::steady_clock::now():std::chrono::steady_clock::time_point{};
    if(@available(macOS 15.0,*))[(id<MTLResidencySet>)residency_set_ commit];
    residency_dirty_=false;
    if(trace){const auto ms=std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-begin).count();if(ms>1)std::fprintf(stderr,"[metal_heap] residency_commit %.2f ms\n",ms);}
}
// 描述元寫入是熱路徑：@available 每次都經 __isPlatformVersionAtLeast 查系統版本（取樣約占命令執行緒 2.4%），結果只判斷一次。
// 受保護的 API 只在快取結果為真時執行，與 @available 等價，因此在本函式內略過 unguarded-availability 檢查。
static bool metal_descriptor_api_available(){static const bool value=[]{if(@available(macOS 13.0,*))return true;return false;}();return value;}
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wunguarded-availability"
#pragma clang diagnostic ignored "-Wunguarded-availability-new"
// 診斷（X64ARM_GRAPHICS_TRACE_CK_PRE）：緩衝描述元的 GPU 位址→資源對照，讓派送前追蹤能讀出描述元表指向的內容。
static bool metal_descriptor_address_trace(){static const bool value=std::getenv("X64ARM_GRAPHICS_TRACE_CK_PRE")!=nullptr;return value;}
static std::mutex metal_descriptor_address_lock;
static std::unordered_map<std::uint64_t,std::pair<std::weak_ptr<GraphicsResource>,std::uint64_t>> metal_descriptor_addresses;
static void metal_note_descriptor_address(std::uint64_t address,const std::shared_ptr<GraphicsResource>& resource,std::uint64_t first){
    const std::lock_guard lock(metal_descriptor_address_lock);if(metal_descriptor_addresses.size()>(1U<<20))metal_descriptor_addresses.clear();
    metal_descriptor_addresses[address]={resource,first};
}
static std::pair<std::shared_ptr<GraphicsResource>,std::uint64_t> metal_descriptor_resource(std::uint64_t address){
    const std::lock_guard lock(metal_descriptor_address_lock);const auto found=metal_descriptor_addresses.find(address);
    if(found==metal_descriptor_addresses.end())return {};return {found->second.first.lock(),found->second.second};
}
// 保留（placement sparse）緩衝改成一般的已配置緩衝：已對映的磚以 blit 依命令順序複製過去，未對映的磚為 0。
// 改成一般緩衝後不再支援與其他資源別名同一塊 heap 磚；只在程式以型別化檢視（Buffer<T>）使用這個緩衝時才轉換。
void MetalGl::metal_commit_sparse_buffer(MetalResource& r){@autoreleasepool{
    const auto length=r.buffer.length;
    if(metal_reserved_trace())std::fprintf(stderr,"[metal_reserved] 轉換 buffer=%p bytes=%llu 已對映磚=%zu／%zu\n",(__bridge void*)r.buffer,static_cast<unsigned long long>(length),
        static_cast<std::size_t>(std::count_if(r.mapped_tiles.begin(),r.mapped_tiles.end(),[](auto mapped){return mapped!=0;})),r.mapped_tiles.size());
    id<MTLBuffer> committed=[device_ newBufferWithLength:length options:MTLResourceStorageModeShared];if(!committed)throw std::bad_alloc{};
    r.lease=reserve_gpu_memory(static_cast<std::size_t>(length));
    if(std::any_of(r.mapped_tiles.begin(),r.mapped_tiles.end(),[](auto mapped){return mapped!=0;})){
        // 與其他複製相同：先結束沿用中的 render／compute encoder，blit encoder 用完即結束（否則下一個 encoder 建立時 Metal 斷言失敗）。
        begin_commands(true,"sparse_commit");auto e=blit_encoder();MetalEncoderScope scope{e};
        for(std::size_t t=0;t<r.mapped_tiles.size();++t)if(r.mapped_tiles[t]){
            const NSUInteger offset=t*65536,size=std::min<NSUInteger>(65536,length-offset);
            [e copyFromBuffer:r.buffer sourceOffset:offset toBuffer:committed destinationOffset:offset size:size];
        }
        // 舊的 sparse 緩衝要活到 blit 執行完：交給一個暫時的資源物件，隨這一批命令的參照一起釋放。
        auto holder=std::make_shared<MetalResource>();holder->desc=r.desc;holder->buffer=r.buffer;holder->sparse=true;holder->tile_heaps=r.tile_heaps;holder->zero_tile=r.zero_tile;
        graphics_pending_.push_back(std::shared_ptr<GraphicsResource>(std::move(holder)));
    }
    r.buffer=committed;r.committed_tiles=true;note_gpu_buffer_copy(r);
}}
bool MetalGl::graphics_descriptor(const GraphicsView& v,std::uint32_t type,std::array<std::uint64_t,2>& value,std::shared_ptr<void>& keep){@autoreleasepool{
    value={0,0};keep.reset();const bool buffer_entry=type==8 || type==9;
    if(metal_descriptor_api_available()){
        if(!v.resource){
            // 空描述元：貼圖指向 1×1 零貼圖；緩衝為長度 0 的空位址。
            if(buffer_entry)return true;
            if(!null_texture_){
                auto d=[MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatRGBA8Unorm width:1 height:1 mipmapped:NO];
                d.usage=MTLTextureUsageShaderRead|MTLTextureUsageShaderWrite;d.storageMode=MTLStorageModePrivate;null_texture_=[device_ newTextureWithDescriptor:d];
                if(!null_texture_)throw std::bad_alloc{};metal_make_resident(nullptr,null_texture_);
            }
            value[0]=null_texture_.gpuResourceID._impl;return true;
        }
        auto& r=metal_resource(v.resource);
        if(buffer_entry){
            if(!r.buffer)return false;
            const std::uint64_t first=v.first,length=v.count?v.count:(r.buffer.length>first?r.buffer.length-first:0);
            value={r.buffer.gpuAddress+first,length};keep=v.resource;metal_make_resident(&r,r.buffer);
            if(metal_descriptor_address_trace())metal_note_descriptor_address(value[0],v.resource,first);
            return true;
        }
        // placement sparse 緩衝不能建立 texture buffer 檢視：第一次需要型別化檢視時改成一般緩衝（內容照搬，之後的對映更新不需動作）。
        // X64ARM_METAL_SPARSE_COMMIT=0 關閉（對照用）。
        static const bool sparse_commit=[] {const auto* text=std::getenv("X64ARM_METAL_SPARSE_COMMIT");return !text || std::string_view(text)!="0";}();
        if(sparse_commit && r.buffer && r.sparse && !r.committed_tiles && !(r.desc.stride || v.stride || (v.flags&1)))metal_commit_sparse_buffer(r);
        // raw／structured 緩衝沒有貼圖形式（現代著色器以 storage buffer 存取）：貼圖鏡像改放空描述元。
        // D3D12 的結構大小在 view 上（v.stride），資源本身沒有 stride：只看資源會把結構化 SRV 當成型別化緩衝去建貼圖檢視，
        // 小緩衝建立失敗時丟出的例外曾讓同一批描述元都沒寫進鏡像（FINAL FANTASY VII REBIRTH 的場景緩衝）。
        if(r.buffer && (r.desc.stride || v.stride || (v.flags&1)))return false;
        std::uint64_t meta=0;id<MTLTexture> texture=r.buffer?metal_buffer_texture(v,true,&meta):metal_shader_texture(v);
        if(!texture)return false;
        value[0]=texture.gpuResourceID._impl;value[1]=meta; // 緩衝檢視：殘餘元素位移與元素數（型別化緩衝表項的後半）
        // view 淘汰後仍保留到描述元被覆寫或底層資源釋放；描述元不延長 D3D12 資源生命週期。
        // X64ARM_METAL_DESCRIPTOR_LIFETIME=0 僅供對照舊的無條件保留行為。
        static const bool resource_lifetime=[] {const auto* text=std::getenv("X64ARM_METAL_DESCRIPTOR_LIFETIME");return !text || std::string_view(text)!="0";}();
        if(resource_lifetime)keep=r.retain_descriptor_texture(texture);
        else keep=std::shared_ptr<void>((__bridge_retained void*)texture,[](void* object){CFRelease(object);});
        metal_make_resident(&r,r.texture?(id<MTLResource>)r.texture:(id<MTLResource>)r.buffer);
        return true;
    }
    return false;
}}
bool MetalGl::graphics_sampler_descriptor(const std::shared_ptr<GraphicsSampler>& object,std::uint64_t& value,std::shared_ptr<void>& keep){@autoreleasepool{
    value=0;keep.reset();if(!metal_descriptor_api_available())return false;
    if(!object){
        // 空取樣器項目：沿用預設取樣器（點取樣、夾住），讓越界或未寫入的索引不引用無效資源 ID。
        if(!null_sampler_){std::array<std::uint8_t,52> bytes{};const float max_lod=3.402823466e+38f;std::memcpy(bytes.data()+48,&max_lod,4);
            const std::uint32_t clamp=3;for(unsigned i=0;i<3;++i)std::memcpy(bytes.data()+4+i*4,&clamp,4);null_sampler_=graphics_sampler(bytes);}
        value=metal_as<MetalSampler>(*null_sampler_).sampler.gpuResourceID._impl;keep=null_sampler_;return true;
    }
    auto* sampler=metal_cast<MetalSampler>(object.get());if(!sampler || !sampler->sampler)return false;
    value=sampler->sampler.gpuResourceID._impl;keep=object;return true;
}}
#pragma clang diagnostic pop
std::vector<std::uint8_t> MetalGl::graphics_read(const GraphicsView& v){@autoreleasepool{
    // 切片寫好後不再變動，直接讀取，不必等 GPU。
    if(const auto& constant=metal_resource(v.resource);constant.slice){
        const auto count=v.count?v.count:constant.desc.width-v.first;if(std::uint64_t{v.first}+count>constant.desc.width)throw std::invalid_argument("緩衝區讀回越界");
        const auto* const p=constant.slice_bytes()+v.first;return {p,p+count};
    }
    wait_resource(v.resource);auto& r=metal_resource(v.resource);if(r.buffer){const auto count=v.count?v.count:r.desc.width-v.first;if(std::uint64_t{v.first}+count>r.desc.width)throw std::invalid_argument("緩衝區讀回越界");auto* p=static_cast<std::uint8_t*>(r.buffer.contents)+v.first;return {p,p+count};}
    return read_texture(v,r);
}}
// 紋理讀回本體：只讀資源描述與 Metal 物件；非 Private、非深度的紋理不觸及批次狀態（graphics_read_completed 由前端執行緒直接呼叫）。
std::vector<std::uint8_t> MetalGl::read_texture(const GraphicsView& v,const MetalResource& r){@autoreleasepool{
    const auto w=std::max(1U,r.desc.width>>v.level),h=std::max(1U,r.desc.height>>v.level),z=std::max(1U,r.desc.depth>>v.level);const auto pitch=graphics_format_pitch(graphics_view_plane_format(v.flags,r.desc.format),w,h);const auto row=pitch[0];std::vector<std::uint8_t> data(static_cast<std::size_t>(row)*pitch[1]*z);
    if(metal_depth_format(r.texture.pixelFormat)){metal_depth_transfer(device_,queue_,v,data,row,{0,0,w,h},false);return data;}
    if(r.texture.storageMode==MTLStorageModePrivate && r.desc.samples>1)throw std::invalid_argument("MSAA 讀回需要對應 resolve 格式");
    const bool private_color=r.texture.storageMode==MTLStorageModePrivate;
    const auto fetch=[&](std::span<std::uint8_t> target,std::uint32_t bytes_per_row,std::uint32_t bytes_per_image){
        if(private_color)metal_private_color_transfer<false>(device_,queue_,r.texture,v.level,v.slice,target,bytes_per_row,z>1?bytes_per_image:0,MTLRegionMake3D(0,0,0,w,h,z),bytes_per_row);
        else [r.texture getBytes:target.data() bytesPerRow:bytes_per_row bytesPerImage:z>1?bytes_per_image:0 fromRegion:MTLRegionMake3D(0,0,0,w,h,z) mipmapLevel:v.level slice:v.slice];
    };
    if(r.desc.format>=5 && r.desc.format<=8){
        std::vector<std::uint8_t> expanded(std::size_t{w}*h*z*16);fetch(expanded,w*16,w*h*16);
        for(std::size_t i=0;i<std::size_t{w}*h*z;++i)std::memcpy(data.data()+i*12,expanded.data()+i*16,12);return data;
    }fetch(data,row,row*pitch[1]);if(r.desc.format==115)return metal_bgra4_transfer(data,row,row*h,w,h,z,false);return data;
}}
// Shared 緩衝在完成旗標之後即可由 CPU 直接讀取；不經 wait_resource（它會提交目前批次並等待所有使用同一緩衝的批次）。
// 其他資源沿用 graphics_read。資格判斷見 metal_completed_readable。
std::vector<std::uint8_t> MetalGl::graphics_read_completed(const GraphicsView& v){
    if(!metal_completed_readable(v.resource))return graphics_read(v);
    const auto& r=metal_resource(v.resource);
    // CPU 可直接存取的紋理（staging 讀回）：最後一次 GPU 存取完成後內容已定，直接取位元組。
    if(!r.buffer)return read_texture(v,r);
    const auto count=v.count?v.count:r.desc.width-v.first;
    if(std::uint64_t{v.first}+count>r.desc.width)throw std::invalid_argument("緩衝區讀回越界");
    const auto* p=static_cast<const std::uint8_t*>(r.buffer.contents)+v.first;
    return std::vector<std::uint8_t>(p,p+count);
}
// 緩衝↔紋理 blit 的資格：只讀資源描述與 Metal 物件本身（D3D12 資源建立後不替換），不觸及 MetalGl 的批次狀態；
// 命令執行緒代理在呼叫端以它決定結果，再把複製排入編碼執行緒，前端不必等佇列清空。
// 深度／模板、MSAA 與 RGB32（實體為 RGBA32）不走此路徑，由呼叫端沿用讀寫路徑。
bool metal_copy_buffer_texture_eligible(const GraphicsView& texture,const GraphicsView& buffer,std::uint64_t offset,std::uint32_t row,std::uint32_t image,const std::array<std::uint32_t,6>& box){
    const auto* t=dynamic_cast<const MetalResource*>(texture.resource.get());const auto* b=dynamic_cast<const MetalResource*>(buffer.resource.get());
    if(!t || !b || !t->texture || !b->buffer || t->desc.samples!=1 || metal_depth_format(t->texture.pixelFormat) || t->desc.format==115 || (t->desc.format>=5 && t->desc.format<=8) ||
       texture.level>=t->desc.levels || texture.slice>=t->desc.layers)return false;
    const auto w=std::max(1U,t->desc.width>>texture.level),h=std::max(1U,t->desc.height>>texture.level),z=std::max(1U,t->desc.depth>>texture.level);
    if(box[0]>=box[3] || box[1]>=box[4] || box[2]>=box[5] || box[3]>w || box[4]>h || box[5]>z)return false;
    // 壓縮格式的範圍須對齊區塊或到達 mip 邊緣；位移與列距須為像素（區塊）大小的倍數。
    if(graphics_format_bc_family(t->desc.format) && (box[0]%4 || box[1]%4 || (box[3]%4 && box[3]!=w) || (box[4]%4 && box[4]!=h)))return false;
    const auto element=graphics_format_pitch(t->desc.format,1,1)[0];const auto pitch=graphics_format_pitch(t->desc.format,box[3]-box[0],box[4]-box[1]);
    const auto depth=box[5]-box[2];
    if(!element || offset%element || row%element || row<pitch[0] || (depth>1 && image<std::uint64_t{row}*pitch[1]))return false;
    const auto bytes=std::uint64_t{image}*(depth-1)+std::uint64_t{row}*(pitch[1]-1)+pitch[0];
    const std::uint64_t length=b->buffer.length;
    return offset<=length && bytes<=length-offset;
}
// 複製的存取範圍（見 MetalCopyBatch）：放置資源用堆積內位移，共享記憶體緩衝用宿主位址，其餘只與自己比較。
MetalCopyBatch::Access MetalGl::copy_access(const MetalResource& r,const GraphicsView& view,std::uint64_t first,std::uint64_t last,const std::array<std::uint32_t,6>& box,bool write)const{
    MetalCopyBatch::Access access;access.write=write;
    static constexpr char host_space{};
    if(r.buffer){
        if(auto* const contents=r.buffer.storageMode==MTLStorageModePrivate?nullptr:r.buffer.contents){const auto base=reinterpret_cast<std::uintptr_t>(contents);access.space=&host_space;access.first=base+first;access.last=base+last;}
        else if(const id<MTLHeap> heap=r.buffer.heap){const std::uint64_t base=r.buffer.heapOffset;access.space=(__bridge const void*)heap;access.first=base+first;access.last=base+last;}
        else{access.space=(__bridge const void*)r.buffer;access.first=first;access.last=last;}
        return access;
    }
    access.texture=(__bridge const void*)r.texture;access.level=view.level;access.slice=view.slice;access.box=box;
    if(const id<MTLHeap> heap=r.texture.heap){access.space=(__bridge const void*)heap;access.first=r.texture.heapOffset;access.last=access.first+r.texture.allocatedSize;}
    else{access.space=access.texture;access.last=1;}
    return access;
}
// 分塊資源的磚可能與其他資源共用實體頁面，範圍看不出來，不合併；還有必須先補做的清除時也不沿用。逐 encoder 計時的診斷保持各自獨立。
// X64ARM_METAL_COPY_COALESCE=0 恢復每次複製各開一個 encoder。
bool MetalGl::copy_joinable(const MetalResource& a,const MetalResource& b){
    static const bool coalesce=[] {const auto* text=std::getenv("X64ARM_METAL_COPY_COALESCE");return !text || std::string_view(text)!="0";}();
    return coalesce && !MetalAlternate::instance().on("copies",false) && !a.sparse && !b.sparse && (pending_clears_.empty() || !clears_due()) && (!metal_gpu_profile() || metal_gpu_profile_async());
}
bool MetalGl::graphics_copy_buffer_texture(const GraphicsView& texture,const GraphicsView& buffer,std::uint64_t offset,std::uint32_t row,std::uint32_t image,std::array<std::uint32_t,6> box,bool to_texture){@autoreleasepool{settle_clears(texture.resource.get());
    if(!metal_copy_buffer_texture_eligible(texture,buffer,offset,row,image,box))return false;
    auto& t=metal_resource(texture.resource);auto& b=metal_resource(buffer.resource);
    const auto depth=box[5]-box[2];
    const auto per_image=t.desc.dimension==4?static_cast<NSUInteger>(image):0;
    const auto rows=graphics_format_pitch(t.desc.format,box[3]-box[0],box[4]-box[1])[1];const auto extent=std::uint64_t{depth>1?image:0U}*(depth-1)+std::uint64_t{row}*rows;
    const bool join=copy_joinable(t,b);
    auto e=copies_.encoder(join,{copy_access(t,texture,0,0,box,to_texture),copy_access(b,buffer,offset,offset+extent,{},!to_texture)},[&]{
        begin_commands(true,to_texture?"copy_buffer_texture":"copy_texture_buffer");return blit_encoder();});
    if(auto* trace=metal_pass_trace())std::fprintf(trace,"B copy encoders=%llu joined=%llu\n",static_cast<unsigned long long>(copies_.encoders),static_cast<unsigned long long>(copies_.joined));
    // 不合併時離開即結束 encoder；合併時由下一個不相容的工作或提交結束（end_open_render）。
    struct Finish {MetalCopyBatch* batch;~Finish(){if(batch)batch->end();}} finish{join?nullptr:&copies_};
    if(metal_labels())hang_note(to_texture?"blit buffer-texture":"blit texture-buffer");
    if(to_texture)note_gpu_buffer_write(t);
    if(to_texture)[e copyFromBuffer:b.buffer sourceOffset:static_cast<NSUInteger>(offset) sourceBytesPerRow:row sourceBytesPerImage:per_image sourceSize:MTLSizeMake(box[3]-box[0],box[4]-box[1],depth)
                         toTexture:t.texture destinationSlice:texture.slice destinationLevel:texture.level destinationOrigin:MTLOriginMake(box[0],box[1],box[2])];
    else {[e copyFromTexture:t.texture sourceSlice:texture.slice sourceLevel:texture.level sourceOrigin:MTLOriginMake(box[0],box[1],box[2]) sourceSize:MTLSizeMake(box[3]-box[0],box[4]-box[1],depth)
                   toBuffer:b.buffer destinationOffset:static_cast<NSUInteger>(offset) destinationBytesPerRow:row destinationBytesPerImage:per_image];note_gpu_buffer_copy(b,offset,offset+extent);b.constant_bytes_valid=false;}
    graphics_pending_.push_back(texture.resource);graphics_pending_.push_back(buffer.resource);return true;
}}
#include "metal_depth24.inc"
void MetalGl::graphics_copy(const GraphicsView& dst,const GraphicsView& src,std::array<std::uint32_t,3> origin,std::array<std::uint32_t,6> box){@autoreleasepool{settle_clears(dst.resource.get());settle_clears(src.resource.get());
    graphics_trace_copy(dst,src);settle_constant_slice(dst.resource);settle_constant_slice(src.resource);
    auto& d=metal_resource(dst.resource);auto& s=metal_resource(src.resource);
    if(d.depth24.mode || s.depth24.mode)metal_depth24_copy(d.depth24,s.depth24);
    // D3D12 平面式深度模板的單一平面複製（深度平面 32 位元浮點、stencil 平面 8 位元）：Metal 的紋理間 blit 會一起搬兩個平面，
    // 改經 GPU 暫存緩衝兩次 blit（DepthFromDepthStencil／StencilFromDepthStencil），保持在命令流中，不讓 CPU 等待。
    constexpr std::uint32_t planes=graphics_view_depth_plane|graphics_view_stencil_plane;
    if(((dst.flags|src.flags)&planes) && d.texture && s.texture){
        const bool stencil=((src.flags|dst.flags)&graphics_view_stencil_plane)!=0;const unsigned bpp=stencil?1U:4U;
        const auto sw=std::max(1U,s.desc.width>>src.level),sh=std::max(1U,s.desc.height>>src.level);
        if(!box[3])box={0,0,0,sw,sh,1};
        const auto w=box[3]-box[0],h=box[4]-box[1];
        if(!w || !h || box[3]>sw || box[4]>sh || src.level>=s.desc.levels || dst.level>=d.desc.levels || src.slice>=s.desc.layers || dst.slice>=d.desc.layers)
            throw std::invalid_argument("深度模板平面複製的範圍不合法");
        const auto option=[&](id<MTLTexture> texture,std::uint32_t flags){
            if(texture.pixelFormat!=MTLPixelFormatDepth32Float_Stencil8)return MTLBlitOptionNone;
            return (flags&graphics_view_stencil_plane)?MTLBlitOptionStencilFromDepthStencil:(flags&graphics_view_depth_plane)?MTLBlitOptionDepthFromDepthStencil:MTLBlitOptionNone;};
        const std::uint64_t row=(std::uint64_t{w}*bpp+255U)&~UINT64_C(255),bytes=row*h;
        auto staging=graphics_scratch_buffer(bytes,false);if(!staging || !staging->buffer)throw std::bad_alloc{};
        begin_commands(true,"plane_copy");auto e=blit_encoder();MetalEncoderScope scope{e};note_gpu_buffer_write(d);if(metal_labels())hang_note("blit plane");
        // 選定實際使用的命令批次後才交付暫存物件，避免上一批完成時提早歸還池。
        graphics_pending_.push_back(staging);
        if(metal_labels())e.label=[NSString stringWithFormat:@"plane-copy %ux%u %s",w,h,stencil?"stencil":"depth"];
        [e copyFromTexture:s.texture sourceSlice:src.slice sourceLevel:src.level sourceOrigin:MTLOriginMake(box[0],box[1],0) sourceSize:MTLSizeMake(w,h,1)
                  toBuffer:staging->buffer destinationOffset:0 destinationBytesPerRow:row destinationBytesPerImage:bytes options:option(s.texture,src.flags)];
        [e copyFromBuffer:staging->buffer sourceOffset:0 sourceBytesPerRow:row sourceBytesPerImage:bytes sourceSize:MTLSizeMake(w,h,1)
                toTexture:d.texture destinationSlice:dst.slice destinationLevel:dst.level destinationOrigin:MTLOriginMake(origin[0],origin[1],0) options:option(d.texture,dst.flags)];
        scope.end();graphics_pending_.push_back(dst.resource);graphics_pending_.push_back(src.resource);return;
    }
    // D3D12 允許位元大小相同的未壓縮格式與 BC 區塊互拷（未壓縮的每個 texel 對應一個 4×4 區塊，例如 GPU 壓縮後
    // R32G32_UINT → BC4）。Metal 不能以 view 在兩者間轉換：經 GPU 暫存緩衝做兩次 blit，位元組原樣搬移。
    if(d.texture && s.texture && (graphics_format_bc_family(s.desc.format)!=0)!=(graphics_format_bc_family(d.desc.format)!=0)){
        const bool to_bc=graphics_format_bc_family(d.desc.format)!=0;const auto& bc=to_bc?d:s;const auto& plain=to_bc?s:d;
        const auto block=graphics_format_pitch(bc.desc.format,4,4)[0],bpp=graphics_format_bytes(plain.desc.format);
        if(block!=bpp || src.level>=s.desc.levels || dst.level>=d.desc.levels || src.slice>=s.desc.layers || dst.slice>=d.desc.layers || s.desc.samples!=1 || d.desc.samples!=1)
            throw std::invalid_argument("未壓縮與 BC 格式複製的位元大小或子資源不相容");
        const auto sw=std::max(1U,s.desc.width>>src.level),sh=std::max(1U,s.desc.height>>src.level),sz=std::max(1U,s.desc.depth>>src.level);
        const auto dw=std::max(1U,d.desc.width>>dst.level),dh=std::max(1U,d.desc.height>>dst.level),dz=std::max(1U,d.desc.depth>>dst.level);
        if(!box[3])box={0,0,0,sw,sh,sz};
        if(box[0]>=box[3] || box[1]>=box[4] || box[2]>=box[5] || box[3]>sw || box[4]>sh || box[5]>sz)throw std::invalid_argument("未壓縮與 BC 格式複製的來源範圍不合法");
        // 以區塊為單位的寬高：未壓縮端一個 texel＝一個區塊。
        const auto blocks_x=to_bc?box[3]-box[0]:(box[3]-box[0]+3)/4,blocks_y=to_bc?box[4]-box[1]:(box[4]-box[1]+3)/4,depth=box[5]-box[2];
        const auto row=std::uint64_t{blocks_x}*block,image=row*blocks_y;
        if(std::uint64_t{origin[2]}+depth>dz)throw std::invalid_argument("未壓縮與 BC 格式複製的目的範圍不合法");
        // 目的端尺寸：BC 端以像素計（邊緣不足 4 時裁到 mip 大小），未壓縮端以區塊數計。
        const auto out_x=to_bc?std::min<std::uint64_t>(std::uint64_t{blocks_x}*4,dw>origin[0]?dw-origin[0]:0):blocks_x;
        const auto out_y=to_bc?std::min<std::uint64_t>(std::uint64_t{blocks_y}*4,dh>origin[1]?dh-origin[1]:0):blocks_y;
        if(!out_x || !out_y || (!to_bc && (std::uint64_t{origin[0]}+out_x>dw || std::uint64_t{origin[1]}+out_y>dh)))throw std::invalid_argument("未壓縮與 BC 格式複製的目的範圍不合法");
        auto lease=reserve_gpu_memory(static_cast<std::size_t>(image*depth));
        auto staging=[device_ newBufferWithLength:static_cast<NSUInteger>(image*depth) options:MTLResourceStorageModePrivate];if(!staging)throw std::bad_alloc{};
        begin_texture_write("copy_bc_cast",d);auto e=[commands_ blitCommandEncoder];MetalEncoderScope e_scope{e};if(metal_labels()){e.label=@"blit";hang_note("blit");}
        pending_leases_.push_back(std::move(lease));
        [e copyFromTexture:s.texture sourceSlice:src.slice sourceLevel:src.level sourceOrigin:MTLOriginMake(box[0],box[1],box[2]) sourceSize:MTLSizeMake(box[3]-box[0],box[4]-box[1],depth)
                  toBuffer:staging destinationOffset:0 destinationBytesPerRow:static_cast<NSUInteger>(row) destinationBytesPerImage:static_cast<NSUInteger>(image)];
        [e copyFromBuffer:staging sourceOffset:0 sourceBytesPerRow:static_cast<NSUInteger>(row) sourceBytesPerImage:static_cast<NSUInteger>(image) sourceSize:MTLSizeMake(static_cast<NSUInteger>(out_x),static_cast<NSUInteger>(out_y),depth)
                 toTexture:d.texture destinationSlice:dst.slice destinationLevel:dst.level destinationOrigin:MTLOriginMake(origin[0],origin[1],origin[2])];
        e_scope.end();graphics_pending_.push_back(dst.resource);graphics_pending_.push_back(src.resource);return;
    }
    if(graphics_format_bc_family(s.desc.format)){
        if(src.level>=s.desc.levels || dst.level>=d.desc.levels || src.slice>=s.desc.layers || dst.slice>=d.desc.layers ||
           graphics_format_bc_family(s.desc.format)!=graphics_format_bc_family(d.desc.format))throw std::invalid_argument("BC 複製的格式或子資源不相容");
        const auto sw=std::max(1U,s.desc.width>>src.level),sh=std::max(1U,s.desc.height>>src.level),sz=std::max(1U,s.desc.depth>>src.level);
        const auto dw=std::max(1U,d.desc.width>>dst.level),dh=std::max(1U,d.desc.height>>dst.level),dz=std::max(1U,d.desc.depth>>dst.level);
        if(!box[3])box={0,0,0,sw,sh,sz};
        // 小於一個區塊的 mip 實體上仍佔完整 4×4 區塊，呼叫端常以區塊對齊的大小複製；範圍以實體大小判定，再裁回 mip 的邏輯大小。
        const auto block_size=[](std::uint32_t value){return (value+3U)&~3U;};
        if(box[0]>=box[3] || box[1]>=box[4] || box[2]>=box[5] || box[3]>block_size(sw) || box[4]>block_size(sh) || box[5]>sz ||
           std::uint64_t{origin[0]}+box[3]-box[0]>block_size(dw) || std::uint64_t{origin[1]}+box[4]-box[1]>block_size(dh) || std::uint64_t{origin[2]}+box[5]-box[2]>dz ||
           box[0]%4 || box[1]%4 || origin[0]%4 || origin[1]%4 || (box[3]%4 && box[3]!=sw) || (box[4]%4 && box[4]!=sh))
            throw std::invalid_argument("BC 複製的區塊範圍不合法：來源 "+std::to_string(s.desc.format)+" "+std::to_string(s.desc.width)+"x"+std::to_string(s.desc.height)+" mip"+std::to_string(src.level)+
                " 目的 "+std::to_string(d.desc.format)+" "+std::to_string(d.desc.width)+"x"+std::to_string(d.desc.height)+" mip"+std::to_string(dst.level)+
                " box="+std::to_string(box[0])+","+std::to_string(box[1])+","+std::to_string(box[3])+","+std::to_string(box[4])+" origin="+std::to_string(origin[0])+","+std::to_string(origin[1]));
        // 同一 BC 家族不同 typed view 保留原始壓縮位元，不進行色彩空間轉換。
        const auto block=graphics_format_pitch(s.desc.format,4,4)[0];
        // 同一實體格式且儲存不重疊的 BC 紋理直接在 GPU 搬移區塊。不同格式的 view、
        // 可能別名或邊緣裁切不同時經暫存緩衝逐位元搬移。兩條路都不需要同步讀回。
        // X64ARM_METAL_BC_COPY_GPU=0 回到讀回再寫入作對照。
        static const bool gpu_copy=[] {const auto* text=std::getenv("X64ARM_METAL_BC_COPY_GPU");return !text || std::string_view(text)!="0";}();
        if(gpu_copy && d.texture && s.texture && s.desc.samples==1 && d.desc.samples==1 && box[0]<sw && box[1]<sh && origin[0]<dw && origin[1]<dh){
            // 小 mip 的最後一塊未必有四個邏輯像素。兩端分別裁到其合法邊緣，
            // 避免把一端的非對齊長度用在另一端的區塊中間。
            const auto bw=block_size(box[3]-box[0]),bh=block_size(box[4]-box[1]),depth=box[5]-box[2];
            const auto swidth=std::min(bw,sw-box[0]),sheight=std::min(bh,sh-box[1]);
            const auto dwidth=std::min(bw,dw-origin[0]),dheight=std::min(bh,dh-origin[1]);
            const std::uint64_t row=std::uint64_t{bw/4}*block,image=row*(bh/4);
            static const bool direct=[] {const auto* text=std::getenv("X64ARM_METAL_BC_DIRECT");return !text || std::string_view(text)!="0";}();
            const bool native=direct && swidth==dwidth && sheight==dheight && s.texture!=d.texture &&
                s.texture.pixelFormat==d.texture.pixelFormat && s.desc.dimension==d.desc.dimension &&
                !s.sparse && !d.sparse && (!s.placement || s.placement!=d.placement) &&
                !((s.desc.misc|d.desc.misc)&(0x2U|0x100U|0x800U));
            std::shared_ptr<MetalPooledBuffer> staging;
            if(!native){staging=graphics_scratch_buffer(image*depth,false);if(!staging || !staging->buffer)throw std::bad_alloc{};}
            begin_texture_write("copy_bc",d);auto e=blit_encoder();MetalEncoderScope scope{e};if(metal_labels()){e.label=@"copy-bc";hang_note("blit bc");}
            const auto from=MTLOriginMake(box[0],box[1],box[2]),to=MTLOriginMake(origin[0],origin[1],origin[2]);
            const auto size=MTLSizeMake(swidth,sheight,depth);
            if(native){
                [e copyFromTexture:s.texture sourceSlice:src.slice sourceLevel:src.level sourceOrigin:from sourceSize:size
                        toTexture:d.texture destinationSlice:dst.slice destinationLevel:dst.level destinationOrigin:to];
                ++bc_direct_copies_;bc_direct_bytes_+=image*depth;
            }else{
                // begin_texture_write 可能提交上一批，暫存資源須留給實際引用它的批次。
                graphics_pending_.push_back(staging);
                [e copyFromTexture:s.texture sourceSlice:src.slice sourceLevel:src.level sourceOrigin:from sourceSize:size
                          toBuffer:staging->buffer destinationOffset:0 destinationBytesPerRow:row destinationBytesPerImage:image];
                [e copyFromBuffer:staging->buffer sourceOffset:0 sourceBytesPerRow:row sourceBytesPerImage:image sourceSize:MTLSizeMake(dwidth,dheight,depth)
                        toTexture:d.texture destinationSlice:dst.slice destinationLevel:dst.level destinationOrigin:to];
                ++bc_staged_copies_;
            }
            scope.end();graphics_pending_.push_back(dst.resource);graphics_pending_.push_back(src.resource);return;
        }
        auto pixels=graphics_read(src);const auto pitch=graphics_format_pitch(s.desc.format,sw,sh);
        const auto plane=pitch[0]*pitch[1];const auto offset=std::size_t{box[2]}*plane+std::size_t{box[1]/4}*pitch[0]+std::size_t{box[0]/4}*block;
        graphics_write_region(dst,std::span<const std::uint8_t>(pixels).subspan(offset),pitch[0],plane,
            {origin[0],origin[1],origin[2],std::min(origin[0]+box[3]-box[0],dw),std::min(origin[1]+box[4]-box[1],dh),origin[2]+box[5]-box[2]});return;
    }
    if(d.texture && s.texture && d.texture.pixelFormat!=s.texture.pixelFormat && (metal_depth_format(d.texture.pixelFormat) || metal_depth_format(s.texture.pixelFormat))){
        if(d.desc.samples!=1 || s.desc.samples!=1)throw std::invalid_argument("不同 Metal 深度實體格式不能複製 MSAA");
        const auto sw=std::max(1U,s.desc.width>>src.level),sh=std::max(1U,s.desc.height>>src.level),bpp=graphics_format_bytes(s.desc.format);
        if(!box[3])box={0,0,0,sw,sh,1};
        if(box[0]>=box[3] || box[1]>=box[4] || box[3]>sw || box[4]>sh || box[2] || box[5]!=1 || origin[2])throw std::invalid_argument("深度資源複製區域不合法");
        // 純深度格式（無模板平面）與同寬的色彩格式整張互拷（同一無型別家族，例如 D16／R16、D32／R32）：
        // 經 GPU 私有暫存緩衝兩次 blit，位元組原樣搬移，不讀回 CPU、不等 GPU。其餘組合沿用讀回路徑。
        const auto depth_only=[](MTLPixelFormat format){return format==MTLPixelFormatDepth16Unorm || format==MTLPixelFormatDepth32Float;};
        const auto dw=std::max(1U,d.desc.width>>dst.level),dh=std::max(1U,d.desc.height>>dst.level);
        if((!metal_depth_format(s.texture.pixelFormat) || depth_only(s.texture.pixelFormat)) && (!metal_depth_format(d.texture.pixelFormat) || depth_only(d.texture.pixelFormat)) &&
           (bpp==2 || bpp==4) && graphics_format_bytes(d.desc.format)==bpp && !box[0] && !box[1] && box[3]==sw && box[4]==sh && !origin[0] && !origin[1] && dw==sw && dh==sh &&
           src.slice<s.desc.layers && dst.slice<d.desc.layers){
            const auto row=std::uint64_t{sw}*bpp,image=row*sh;
            auto lease=reserve_gpu_memory(static_cast<std::size_t>(image));
            auto staging=[device_ newBufferWithLength:static_cast<NSUInteger>(image) options:MTLResourceStorageModePrivate];if(!staging)throw std::bad_alloc{};
            begin_texture_write("copy_depth_cast",d);auto e=[commands_ blitCommandEncoder];MetalEncoderScope e_scope{e};if(metal_labels()){e.label=@"blit";hang_note("blit");}
            pending_leases_.push_back(std::move(lease));
            [e copyFromTexture:s.texture sourceSlice:src.slice sourceLevel:src.level sourceOrigin:MTLOriginMake(0,0,0) sourceSize:MTLSizeMake(sw,sh,1)
                      toBuffer:staging destinationOffset:0 destinationBytesPerRow:static_cast<NSUInteger>(row) destinationBytesPerImage:static_cast<NSUInteger>(image)];
            [e copyFromBuffer:staging sourceOffset:0 sourceBytesPerRow:static_cast<NSUInteger>(row) sourceBytesPerImage:static_cast<NSUInteger>(image) sourceSize:MTLSizeMake(sw,sh,1)
                     toTexture:d.texture destinationSlice:dst.slice destinationLevel:dst.level destinationOrigin:MTLOriginMake(0,0,0)];
            e_scope.end();graphics_pending_.push_back(dst.resource);graphics_pending_.push_back(src.resource);return;
        }
        auto pixels=graphics_read(src);const auto offset=(std::size_t{box[1]}*sw+box[0])*bpp;
        graphics_write_region(dst,std::span<const std::uint8_t>(pixels).subspan(offset),sw*bpp,0,{origin[0],origin[1],0,origin[0]+box[3]-box[0],origin[1]+box[4]-box[1],1});return;
    }
    if(d.buffer && s.buffer){
        if(!box[3])box[3]=s.desc.width;
        if(box[0]>box[3] || box[3]>s.desc.width || std::uint64_t{origin[0]}+box[3]-box[0]>d.desc.width)throw std::invalid_argument("緩衝區複製越界");
    }else if(d.texture && s.texture){
        if(!box[3]){box[3]=std::max(1U,s.desc.width>>src.level);box[4]=std::max(1U,s.desc.height>>src.level);box[5]=std::max(1U,s.desc.depth>>src.level);}
        for(unsigned i=0;i<3;++i)if(box[i]>=box[i+3])throw std::invalid_argument("紋理複製區域不合法");
    }else throw std::invalid_argument("資源複製類型不符");
    id<MTLTexture> source_texture=s.texture;
    id<MTLTexture> target_texture=d.texture;
    if(d.texture && source_texture.pixelFormat!=d.texture.pixelFormat){
        // 通道配置不同時（例如 R32_UINT 與 RGB9E5），檢視要建在設有 PixelFormatView 的那一邊，見 metal_resource_texture_descriptor。
        const bool same=graphics_format_layout(d.desc.format)==graphics_format_layout(s.desc.format);
        if(!same && !(source_texture.usage&MTLTextureUsagePixelFormatView) && (target_texture.usage&MTLTextureUsagePixelFormatView))
            target_texture=[target_texture newTextureViewWithPixelFormat:source_texture.pixelFormat];
        else source_texture=[source_texture newTextureViewWithPixelFormat:d.texture.pixelFormat];
        if(!source_texture || !target_texture)throw std::invalid_argument("Metal 不能建立同格式家族的複製 view");
    }
    const auto length=box[3]-box[0];
    const std::array<std::uint32_t,6> target_box{origin[0],origin[1],origin[2],origin[0]+length,origin[1]+box[4]-box[1],origin[2]+box[5]-box[2]};
    const bool join=copy_joinable(d,s);
    auto e=copies_.encoder(join,{copy_access(d,dst,origin[0],std::uint64_t{origin[0]}+length,target_box,true),copy_access(s,src,box[0],box[3],box,false)},[&]{begin_commands(true,"copy");return blit_encoder();});
    if(auto* trace=metal_pass_trace())std::fprintf(trace,"B copy encoders=%llu joined=%llu\n",static_cast<unsigned long long>(copies_.encoders),static_cast<unsigned long long>(copies_.joined));
    // 不合併時離開即結束 encoder；合併時由下一個不相容的工作或提交結束（end_open_render）。
    struct Finish {MetalCopyBatch* batch;~Finish(){if(batch)batch->end();}} finish{join?nullptr:&copies_};
    if(metal_labels()){e.label=@"blit";hang_note("blit");}
    note_gpu_buffer_write(d);
    if(d.buffer){
        d.constant_bytes_valid=false;note_gpu_buffer_copy(d,origin[0],std::uint64_t{origin[0]}+length);
        [e copyFromBuffer:s.buffer sourceOffset:box[0] toBuffer:d.buffer destinationOffset:origin[0] size:length];
    }else [e copyFromTexture:source_texture sourceSlice:src.slice sourceLevel:src.level sourceOrigin:MTLOriginMake(box[0],box[1],box[2]) sourceSize:MTLSizeMake(length,box[4]-box[1],box[5]-box[2])
                   toTexture:target_texture destinationSlice:dst.slice destinationLevel:dst.level destinationOrigin:MTLOriginMake(origin[0],origin[1],origin[2])];
    graphics_pending_.push_back(dst.resource);graphics_pending_.push_back(src.resource);
}}
void MetalGl::graphics_resolve(const GraphicsView& dst,const GraphicsView& src,std::uint32_t format){@autoreleasepool{settle_clears(dst.resource.get());settle_clears(src.resource.get());
    auto& d=metal_resource(dst.resource);auto& s=metal_resource(src.resource);
    // 資源可以是同家族的 typeless 或另一種型別（例如 sRGB／UNORM），解析依指定的格式進行：建立時的像素格式不同就改用該格式的檢視。
    const auto wanted=metal_format(format);
    const auto reject=[&](const char* why){
        const auto describe=[](const MetalResource& r,const GraphicsView& v){
            return "format="+std::to_string(r.desc.format)+" pixel="+std::to_string(r.texture?static_cast<unsigned long>(r.texture.pixelFormat):0UL)+" dimension="+std::to_string(r.desc.dimension)+
                " size="+std::to_string(r.desc.width)+"x"+std::to_string(r.desc.height)+" samples="+std::to_string(r.desc.samples)+" level="+std::to_string(v.level)+"/"+std::to_string(r.desc.levels)+
                " slice="+std::to_string(v.slice)+"/"+std::to_string(r.desc.layers);};
        throw std::invalid_argument(std::string("Metal resolve 不相容（")+why+"）：格式="+std::to_string(format)+" 來源 "+describe(s,src)+" 目的 "+describe(d,dst));};
    if(!d.texture || !s.texture || d.desc.dimension!=3 || s.desc.dimension!=3)reject("資源種類");
    if(d.desc.samples!=1 || s.desc.samples<=1 || !graphics_samples_supported(format,s.desc.samples))reject("取樣數");
    if(dst.level>=d.desc.levels || src.level>=s.desc.levels || dst.slice>=d.desc.layers || src.slice>=s.desc.layers)reject("子資源");
    if(std::max(1U,d.desc.width>>dst.level)!=s.desc.width || std::max(1U,d.desc.height>>dst.level)!=s.desc.height)reject("尺寸");
    if(metal_depth_format(s.texture.pixelFormat) || metal_depth_format(d.texture.pixelFormat) || graphics_format_integer_msaa(format))reject("格式種類");
    const auto typed=[&](const GraphicsView& view,id<MTLTexture> whole,unsigned& level,unsigned& slice)->id<MTLTexture>{
        level=view.level;slice=view.slice;if(whole.pixelFormat==wanted)return whole;
        auto one=view;one.format=format;one.dimension=0;one.levels=one.slices=1;one.flags=0;one.swizzle=0;
        const auto made=metal_shader_texture(one);if(!made || made.pixelFormat!=wanted)reject("格式");
        level=slice=0;return made;};
    unsigned source_level{},source_slice{},target_level{},target_slice{};
    const auto source_texture=typed(src,s.texture,source_level,source_slice),target_texture=typed(dst,d.texture,target_level,target_slice);
    begin_texture_write("resolve",d);auto pass=[MTLRenderPassDescriptor renderPassDescriptor];auto color=pass.colorAttachments[0];
    color.texture=source_texture;color.level=source_level;color.slice=source_slice;color.loadAction=MTLLoadActionLoad;
    color.resolveTexture=target_texture;color.resolveLevel=target_level;color.resolveSlice=target_slice;
    // ResolveSubresource 不破壞來源；保留 MSAA samples，不能只用 discard resolve。
    color.storeAction=MTLStoreActionStoreAndMultisampleResolve;
    auto encoder=[commands_ renderCommandEncoderWithDescriptor:pass];MetalEncoderScope encoder_scope{encoder};if(metal_labels()){encoder.label=@"resolve-pass";hang_note("resolve-pass");}if(!encoder)throw std::runtime_error("Metal resolve encoder 建立失敗");
    encoder_scope.end();graphics_pending_.push_back(dst.resource);graphics_pending_.push_back(src.resource);
}}
// 清除 pass：單一層（volume 為深度平面）的色彩或深度／模板清除（flags：1 深度、2 模板，0 為色彩）。
void MetalGl::encode_clear(id<MTLTexture> texture,unsigned layer,bool volume,const std::array<float,4>& color,std::uint32_t flags){@autoreleasepool{
    end_open_render("clear");ensure_commands(true);adopt_encoder_chain();
    const auto attach=[&](MTLRenderPassAttachmentDescriptor* attachment){attachment.texture=texture;attachment.level=0;if(volume)attachment.depthPlane=layer;else attachment.slice=layer;};
    auto p=[MTLRenderPassDescriptor renderPassDescriptor];
    if(!flags){attach(p.colorAttachments[0]);p.colorAttachments[0].loadAction=MTLLoadActionClear;p.colorAttachments[0].storeAction=MTLStoreActionStore;p.colorAttachments[0].clearColor=MTLClearColorMake(color[0],color[1],color[2],color[3]);}
    else{attach(p.depthAttachment);p.depthAttachment.loadAction=(flags&1)?MTLLoadActionClear:MTLLoadActionLoad;p.depthAttachment.storeAction=MTLStoreActionStore;p.depthAttachment.clearDepth=color[0];
        if(texture.pixelFormat==MTLPixelFormatDepth32Float_Stencil8){attach(p.stencilAttachment);p.stencilAttachment.loadAction=(flags&2)?MTLLoadActionClear:MTLLoadActionLoad;p.stencilAttachment.storeAction=MTLStoreActionStore;p.stencilAttachment.clearStencil=static_cast<std::uint32_t>(color[1]);}}
    auto e=[commands_ renderCommandEncoderWithDescriptor:p];MetalEncoderScope e_scope{e};if(metal_labels()){e.label=@"clear-pass";hang_note("clear-pass");}if(!e)throw std::runtime_error("Metal clear encoder 建立失敗");e_scope.end();
}}
// 單層目標的清除先記下（pending_clears_），由下一個附加同一目標的 render pass 以 load action 完成，省去獨立清除 pass 的
// encoder 建立與 GPU 載入／寫回（電馭判客每幀約 45 次）。X64ARM_METAL_DEFER_CLEAR=0 恢復立即編碼。
void MetalGl::graphics_clear(const GraphicsView& v,std::array<float,4> color,std::uint32_t flags){@autoreleasepool{
    static const bool track=[] {const auto* text=std::getenv("X64ARM_METAL_CLEAR_TRACK");return !text || std::string_view(text)!="0";}();
    const bool implicit=track && (flags&graphics_clear_implicit)!=0;
    const bool tracked=implicit || (track && (flags&graphics_clear_tracked)!=0);
    flags&=~(graphics_clear_tracked|graphics_clear_implicit);
    const auto target=metal_render_target(v);note_gpu_write(v.resource);
    if(flags&1)metal_depth24_clear(metal_resource(v.resource).depth24);
    static const bool defer=[] {const auto* text=std::getenv("X64ARM_METAL_DEFER_CLEAR");return !text || std::string_view(text)!="0";}();
    if(defer && target.layers==1){
        end_open_render("clear");
        const unsigned plane=target.volume?target.depth_start:0U;
        // 同一附件尚未用掉的清除：新的涵蓋舊的面向就直接取代，否則先補編碼舊的（維持先後）。
        for(auto it=pending_clears_.begin();it!=pending_clears_.end();){
            if(it->texture!=target.texture || it->plane!=plane){
                // 同一子資源經另一個 view（例如 sRGB 與 UNORM）清除：先補做舊的，之後只剩最後一次清除。
                if(it->plane!=plane || !it->overlaps(v)){++it;continue;}
            }else if(!flags || (it->flags&~flags)==0){it=pending_clears_.erase(it);continue;}
            trace_clear("k",*it,"replaced");encode_clear(it->texture,it->plane,it->volume,it->values,it->flags);graphics_pending_.push_back(it->resource);++clears_encoded_;it=pending_clears_.erase(it);
        }
        const auto& desc=v.resource->desc;
        pending_clears_.push_back({v.resource,target.texture,plane,std::max(1U,desc.width>>v.level),std::max(1U,desc.height>>v.level),target.volume,color,flags,tracked,v.level,v.slice,implicit});
        trace_clear("K",pending_clears_.back());
        return;
    }
    settle_clears(v.resource.get());begin_commands(true,"clear");
    for(unsigned slice=0;slice<target.layers;++slice)encode_clear(target.texture,target.volume?target.depth_start+slice:slice,target.volume,color,flags);
    graphics_pending_.push_back(v.resource);++clears_encoded_;
}}
// D3D12 清除矩形：沿用 OpenGL 的剪裁清除管線（load 既有內容、以全螢幕三角形寫入各矩形）。有矩形涵蓋整個子資源時就是一般清除。
void MetalGl::graphics_clear_rects(const GraphicsView& v,std::array<float,4> color,std::uint32_t flags,std::span<const std::array<std::int32_t,4>> rects){@autoreleasepool{
    const auto& desc=v.resource->desc;const auto width=std::max(1U,desc.width>>v.level),height=std::max(1U,desc.height>>v.level);
    std::vector<MTLScissorRect> clips;clips.reserve(rects.size());
    for(const auto& r:rects){
        const auto x=static_cast<std::uint32_t>(std::clamp<std::int64_t>(r[0],0,width)),y=static_cast<std::uint32_t>(std::clamp<std::int64_t>(r[1],0,height));
        const auto right=static_cast<std::uint32_t>(std::clamp<std::int64_t>(r[2],0,width)),bottom=static_cast<std::uint32_t>(std::clamp<std::int64_t>(r[3],0,height));
        if(x>=right || y>=bottom)continue;
        if(!x && !y && right==width && bottom==height){graphics_clear(v,color,flags);return;}
        clips.push_back({x,y,right-x,bottom-y});
    }
    if(clips.empty())return;
    settle_clears(v.resource.get());flags&=~graphics_clear_tracked;
    const auto target=metal_render_target(v);const auto more=std::span<const MTLScissorRect>(clips).subspan(1);
    const auto planes=[&](MTLRenderPassAttachmentDescriptor* attachment,unsigned buffer,unsigned type,const std::array<std::uint32_t,4>& words){
        for(unsigned layer=0;layer<target.layers;++layer){
            attachment.texture=target.texture;attachment.level=0;if(target.volume)attachment.depthPlane=target.depth_start+layer;else attachment.slice=layer;
            gl_clear_surface(attachment,buffer,type,15,words,color[0],static_cast<unsigned>(color[1]),clips.front(),{},1,255,more);
        }
    };
    if(!flags){
        // 整數格式：D3D12 把浮點清除值轉成整數，不做正規化。
        std::array<std::uint32_t,4> words{};unsigned type=0x1406;
        if(const auto* integer=gl_integer_color(target.texture.pixelFormat)){
            type=integer->signed_values?0x1404U:0x1405U;
            for(unsigned i=0;i<4;++i)words[i]=integer->signed_values?static_cast<std::uint32_t>(static_cast<std::int32_t>(std::clamp<double>(color[i],INT32_MIN,INT32_MAX))):static_cast<std::uint32_t>(std::clamp<double>(color[i],0,UINT32_MAX));
        }else words=std::bit_cast<std::array<std::uint32_t,4>>(color);
        planes([MTLRenderPassColorAttachmentDescriptor new],0x1800,type,words);
    }else{
        if(flags&1)planes([MTLRenderPassDepthAttachmentDescriptor new],0x1801,0x1406,{});
        if((flags&2) && target.texture.pixelFormat==MTLPixelFormatDepth32Float_Stencil8)planes([MTLRenderPassStencilAttachmentDescriptor new],0x1802,0x1406,{});
    }
    note_gpu_write(v.resource);graphics_pending_.push_back(v.resource);++clears_encoded_;
}}
// 綁定影子（見 BindShadow）：X64ARM_METAL_BIND_SHADOW=0 關閉，供同一執行檔對照。
static bool metal_bind_shadow(){static const bool value=[] {const auto* text=std::getenv("X64ARM_METAL_BIND_SHADOW");return !text || std::string_view(text)!="0";}();return value;}
#include "metal_resource_min_lod.inc"
// 綁定來源鍵：buffer 索引的 Metal 狀態由資源目前的 backing 與位移決定；texture 索引另由 view 欄位決定（view 物件由 view 快取重建時
// 參數相同、內容等價）。只在來源與影子記錄相同時才讀 native：該物件由本批次保留，必為先前已驗證的 MetalResource。
MetalGl::BindEntry MetalGl::bind_key(const GraphicsResource* source,std::uint64_t offset,const GraphicsView* view,bool ranged)const{
    BindEntry key{bind_generation_,source};
    if(source){const auto& native=static_cast<const MetalResource&>(*source);key.buffer=(__bridge const void*)native.buffer;key.texture=(__bridge const void*)native.texture;key.backing=native.backing.get();}
    key.offset=offset;
    if(view)key.view={view->format,view->level,view->levels,view->slice,view->slices,view->first,view->count,view->flags,view->dimension,view->swizzle,ranged?1U:0U};
    return key;
}
// mesh 分支（setMesh*、MTLRenderStageMesh）只在 GS mesh 路徑使用，該路徑要求 mesh_supported_（@available macOS 13 且支援 Metal 3）。
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wunguarded-availability-new"
void MetalGl::graphics_bind(id<MTLRenderCommandEncoder> render,id<MTLComputeCommandEncoder> compute,const GraphicsStage& stage,bool vertex,bool mesh,const std::array<unsigned,3>* shift){
    if(!stage.shader)return;graphics_pending_.push_back(stage.shader);
    // mesh 階段併入 VS 時，VS 的 buffer／texture／sampler 槽位依 shift 排在 GS 之後。
    const unsigned shift_buffer=mesh && shift?(*shift)[0]:0U,shift_texture=mesh && shift?(*shift)[1]:0U,shift_sampler=mesh && shift?(*shift)[2]:0U;
    // 只有沿用中的 open_render_ 使用綁定影子；其他 render encoder 與 compute 每次照常設定。mesh 階段（GS 的 mesh 路徑）有自己的綁定表，不經影子。
    auto* const shadow=render && render==open_render_ && !mesh && metal_bind_shadow()?&bind_shadow_[vertex?0:1]:nullptr;
    const auto entry=[](BindShadow* owner,auto BindShadow::*list,std::uint32_t index)->BindEntry*{if(!owner)return nullptr;auto& items=owner->*list;return index<items.size()?&items[index]:nullptr;};
    const auto forget=[&](BindShadow* owner,auto BindShadow::*list,std::uint32_t index){if(auto* e=entry(owner,list,index))e->generation=0;};
    const auto set_bytes=[&](const void* data,std::size_t size,unsigned slot){
        if(compute)[compute setBytes:data length:size atIndex:slot];else if(mesh){if(bind_object_)[render setObjectBytes:data length:size atIndex:slot+shift_buffer];else [render setMeshBytes:data length:size atIndex:slot+shift_buffer];}else if(vertex)[render setVertexBytes:data length:size atIndex:slot];else [render setFragmentBytes:data length:size atIndex:slot];
        forget(shadow,&BindShadow::buffers,slot);
    };
    const auto sizes_slot=metal_as<MetalShader>(*stage.shader).buffer_sizes_slot;
    if(sizes_slot!=UINT32_MAX){
        // 索引為原生 buffer 槽位；位址表中的緩衝接在其後（graphics_spilled_buffer_base 起），沒有位址表時只傳前 31 筆。
        std::array<std::uint32_t,graphics_spilled_buffer_base+graphics_spilled_buffer_limit> sizes{};std::size_t used=31;
        const auto bytes=[](const GraphicsView& view)->std::uint32_t{
            if(!view.resource || view.resource->desc.dimension!=1)return 0;
            const auto width=view.resource->desc.width;
            if(view.first>width || view.count>width-view.first)throw std::invalid_argument("緩衝大小查詢的 view 範圍不合法");
            return static_cast<std::uint32_t>(std::min<std::uint64_t>(view.count?view.count:width-view.first,UINT32_MAX));
        };
        for(const auto& binding:stage.shader->bindings){
            if(binding.type==16)used=graphics_spilled_buffer_base+std::min(binding.count,graphics_spilled_buffer_limit);
            if(binding.native_slot>=sizes.size())continue;
            if(binding.type==3 && binding.slot<stage.resources.size())sizes[binding.native_slot]=bytes(stage.resources[binding.slot]);
            else if(binding.type==4 && binding.slot<stage.unordered.size())sizes[binding.native_slot]=bytes(stage.unordered[binding.slot]);
        }
        set_bytes(sizes.data(),used*sizeof(sizes[0]),sizes_slot);
    }
    const auto& native_shader=metal_as<const MetalShader>(*stage.shader);
    const auto views_slot=native_shader.buffer_views_slot;
    if(views_slot!=UINT32_MAX){
        std::array<std::array<std::uint32_t,4>,metal_buffer_view_limit> views;
        const unsigned count=native_shader.buffer_view_count;
        const unsigned resources=std::min(count,128U);
        for(unsigned i=0;i<resources;++i)views[i]=metal_buffer_view_info(stage.resources[i]);
        for(unsigned i=128;i<count;++i)views[i]=metal_buffer_view_info(stage.unordered[i-128]);
        set_bytes(views.data(),count*sizeof(views[0]),views_slot);
    }
    // 種類 15：離散型別化緩衝的殘餘元素位移與元素數（見 rewrite_typed_buffers）。有這張表的著色器，texture buffer 檢視一律以
    // 「對齊後的位移＋殘餘」建立（與表的內容一致）。
    if(native_shader.typed_ranges<0)native_shader.typed_ranges=std::any_of(stage.shader->bindings.begin(),stage.shader->bindings.end(),[](const auto& b){return b.type==15;})?1:0;
    const bool typed_ranges=native_shader.typed_ranges==1;const auto min_lod=stage_min_lod(stage);
    // 間接讀寫的資源（描述元表、緩衝位址表）：宣告使用，讓 Metal 依讀寫追蹤與前後 pass 的危害。宣告在整個 encoder 內有效：
    // 同一資源、同一階段與用途只宣告一次（記錄的資源已加入本批次，指標不會被重用）。
    const auto declare_use=[&](const std::shared_ptr<GraphicsResource>& resource,MTLResourceUsage usage){
        auto& native=metal_resource(resource);id<MTLResource> used=native.texture?(id<MTLResource>)native.texture:(id<MTLResource>)native.buffer;
        if(!used)return;
        if(draw_reuse_ && shadow){
            auto& declared=used_resources_[(reinterpret_cast<std::uintptr_t>(resource.get())>>5U)%used_resources_.size()];
            const std::uint8_t bit=static_cast<std::uint8_t>((usage&MTLResourceUsageWrite?2U:1U)<<(vertex?0U:2U));const void* const backing=(__bridge const void*)used;
            if(declared.generation!=bind_generation_ || declared.resource!=resource.get() || declared.backing!=backing)declared={bind_generation_,resource.get(),backing,0};
            if(declared.stages&bit){++uses_skipped_;return;}
            declared.stages|=bit;
        }
        graphics_pending_.push_back(resource);
        if(compute)[compute useResource:used usage:usage];else [render useResource:used usage:usage stages:mesh?(bind_object_?MTLRenderStageObject:MTLRenderStageMesh):vertex?MTLRenderStageVertex:MTLRenderStageFragment];
    };
    for(const auto& b:stage.shader->bindings){
        if(b.type==15){
            // 依原生貼圖槽（每筆 uint2：殘餘元素位移、元素數）；未綁定緩衝的槽元素數為 0，讀取回傳 0。
            std::array<std::array<std::uint32_t,2>,128> ranges{};const auto limit=std::min<std::uint32_t>(b.count?b.count:128U,128U);
            for(const auto& typed:stage.shader->bindings){
                if((typed.type!=1 && typed.type!=5) || typed.native_slot>=limit)continue;
                const bool uav=typed.type==5;if(typed.slot>=(uav?stage.unordered.size():stage.resources.size()))continue;
                const GraphicsView& bound=uav?stage.unordered[typed.slot]:stage.resources[typed.slot];if(!bound.resource)continue;
                if(!metal_resource(bound.resource).buffer)continue;
                std::uint64_t meta=0;metal_buffer_texture(bound,true,&meta,true);
                ranges[typed.native_slot]={static_cast<std::uint32_t>(meta),static_cast<std::uint32_t>(meta>>32)};
            }
            set_bytes(ranges.data(),limit*sizeof(ranges[0]),b.native_slot);continue;
        }
        if(b.type==14){
            // 離散取樣器的縮減模擬旗標：依原生取樣器槽（16 筆 uint4，x＝旗標），與種類 2 的綁定對應。
            std::array<std::array<std::uint32_t,4>,16> flags{};
            for(const auto& sampler:stage.shader->bindings)if(sampler.type==2 && sampler.native_slot<16 && sampler.slot<stage.samplers.size() && stage.samplers[sampler.slot])
                if(const auto* native=metal_cast<const MetalSampler>(stage.samplers[sampler.slot].get()))flags[sampler.native_slot][0]=native->reduction_flags;
            set_bytes(flags.data(),sizeof(flags),b.native_slot);continue;
        }
        if(b.type==16){
            // 緩衝位址表：種類 0／3 中編號自 graphics_spilled_buffer_base 起的唯讀緩衝，逐筆填入 GPU 位址；未綁定者指向全 0 緩衝。
            std::array<std::uint64_t,graphics_spilled_buffer_limit> addresses{};const auto limit=std::min(b.count,graphics_spilled_buffer_limit);
            const auto address=[](id<MTLBuffer> buffer)->std::uint64_t{if(@available(macOS 13.0,*))return buffer.gpuAddress;throw std::runtime_error("緩衝位址表需要 macOS 13");};
            for(const auto& moved:stage.shader->bindings){
                if((moved.type!=0 && moved.type!=3) || moved.native_slot<graphics_spilled_buffer_base || moved.native_slot-graphics_spilled_buffer_base>=limit)continue;
                const bool constant=moved.type==0;if(moved.slot>=(constant?stage.constants.size():stage.resources.size()))throw std::invalid_argument("位址表的緩衝超出範圍");
                const auto& resource=constant?stage.constants[moved.slot]:stage.resources[moved.slot].resource;auto& entry_address=addresses[moved.native_slot-graphics_spilled_buffer_base];
                if(!resource || !metal_resource(resource).buffer)continue;
                if(const auto& native=metal_resource(resource);constant && native.slice){
                    entry_address=address(native.slice->buffer)+native.slice_offset+stage.constant_offsets[moved.slot];graphics_pending_.push_back(native.slice->use);
                    if(compute)[compute useResource:native.slice->buffer usage:MTLResourceUsageRead];else [render useResource:native.slice->buffer usage:MTLResourceUsageRead stages:mesh?(bind_object_?MTLRenderStageObject:MTLRenderStageMesh):vertex?MTLRenderStageVertex:MTLRenderStageFragment];
                    continue;
                }
                entry_address=address(metal_resource(resource).buffer)+(constant?stage.constant_offsets[moved.slot]:stage.resources[moved.slot].first);
                declare_use(resource,MTLResourceUsageRead);
            }
            if(std::find(addresses.begin(),addresses.begin()+limit,0U)!=addresses.begin()+limit){
                const auto zero=gl_uniform_zero_buffer();std::replace(addresses.begin(),addresses.begin()+limit,std::uint64_t{0},address(zero));
                if(compute)[compute useResource:zero usage:MTLResourceUsageRead];else [render useResource:zero usage:MTLResourceUsageRead stages:mesh?(bind_object_?MTLRenderStageObject:MTLRenderStageMesh):vertex?MTLRenderStageVertex:MTLRenderStageFragment];
            }
            set_bytes(addresses.data(),limit*sizeof(addresses[0]),b.native_slot);continue;
        }
        if(b.type>=6 && b.type<=13){
            // D3D12 描述元表：綁定描述元堆積的 GPU 鏡像，著色器以執行期陣列讀取 MTLResourceID 或位址＋長度。
            const GraphicsDescriptorTable* table=nullptr;
            for(const auto& t:stage.tables)if(t.type==b.type && t.space==b.space && t.slot==b.slot){table=&t;break;}
            if(!table || !table->heap)throw std::invalid_argument("著色器描述元表缺少根簽章對應的範圍");
            if(!encoder_chain_fence_){encoder_chain_fence_=[device_ newFence];if(!encoder_chain_fence_)throw std::bad_alloc{};adopt_encoder_chain();}
            metal_commit_residency();auto& mirror=metal_resource(table->heap);graphics_pending_.tables=true;
            // 同一個堆積通常整個 pass 都不換，只換表的起點：沿用緩衝影子，只改位移。
            auto* const e=draw_reuse_?entry(shadow,&BindShadow::buffers,b.native_slot):nullptr;const auto key=e?bind_key(table->heap.get(),table->offset,nullptr,true):BindEntry{};
            const bool same=e && *e==key,moved=e && !same && e->generation==bind_generation_ && e->moved(key);
            if(!same && !moved)graphics_pending_.push_back(table->heap);
            if(same)++binds_skipped_;
            else if(moved){if(vertex)[render setVertexBufferOffset:table->offset atIndex:b.native_slot];else [render setFragmentBufferOffset:table->offset atIndex:b.native_slot];++binds_moved_;}
            else if(compute)[compute setBuffer:mirror.buffer offset:table->offset atIndex:b.native_slot];
            else if(mesh){if(bind_object_)[render setObjectBuffer:mirror.buffer offset:table->offset atIndex:b.native_slot+shift_buffer];else [render setMeshBuffer:mirror.buffer offset:table->offset atIndex:b.native_slot+shift_buffer];}
            else if(vertex)[render setVertexBuffer:mirror.buffer offset:table->offset atIndex:b.native_slot];
            else [render setFragmentBuffer:mirror.buffer offset:table->offset atIndex:b.native_slot];
            if(e)*e=key;else forget(shadow,&BindShadow::buffers,b.native_slot);
            // 有界小表的項目已逐項解析，逐一宣告使用。
            const MTLResourceUsage usage=b.type==7 || b.type==9 || b.type==12?MTLResourceUsageRead|MTLResourceUsageWrite:MTLResourceUsageRead;
            for(const auto& view:table->views)if(view.resource)declare_use(view.resource,usage);
            continue;
        }
        if(b.type==2){
            if(b.slot>=stage.samplers.size())throw std::invalid_argument("取樣器超出範圍：stage="+std::to_string(stage.shader->stage)+" slot="+std::to_string(b.slot)+" source="+std::to_string(b.source)+" space="+std::to_string(b.space)+" native="+std::to_string(b.native_slot));
            std::shared_ptr<GraphicsSampler> limited;
            if(b.native_slot<min_lod.samplers.size() && min_lod.samplers[b.native_slot]>0 && stage.samplers[b.slot])limited=min_lod_sampler(stage.samplers[b.slot],min_lod.samplers[b.native_slot]);
            const auto& object=limited?limited:stage.samplers[b.slot];auto* e=entry(shadow,&BindShadow::samplers,b.native_slot);
            if(e && e->generation==bind_generation_ && e->source==object.get()){++binds_skipped_;continue;}
            id<MTLSamplerState> sampler=nil;if(object){sampler=metal_as<MetalSampler>(*object).sampler;graphics_pending_.push_back(object);}
            if(compute)[compute setSamplerState:sampler atIndex:b.native_slot];else if(mesh){if(bind_object_)[render setObjectSamplerState:sampler atIndex:b.native_slot+shift_sampler];else [render setMeshSamplerState:sampler atIndex:b.native_slot+shift_sampler];}else if(vertex)[render setVertexSamplerState:sampler atIndex:b.native_slot];else [render setFragmentSamplerState:sampler atIndex:b.native_slot];
            if(e)*e=BindEntry{bind_generation_,object.get()};++binds_set_;continue;
        }
        if((b.type==0 || b.type==3) && b.native_slot>=graphics_spilled_buffer_base)continue; // 由種類 16 的位址表提供。
        static const GraphicsView none{};const GraphicsView* view=&none;const std::shared_ptr<GraphicsResource>* resource;
        if(b.type==0){if(b.slot>=stage.constants.size())throw std::invalid_argument("常數緩衝區超出範圍");resource=&stage.constants[b.slot];}
        else {const bool uav=b.type==4 || b.type==5;if(b.slot>=(uav?stage.unordered.size():stage.resources.size()))throw std::invalid_argument("著色器資源超出範圍");view=&(uav?stage.unordered[b.slot]:stage.resources[b.slot]);resource=&view->resource;}
        // Metal 的貼圖參數與視圖類型必須相同：Apple GPU 上 2DArray 視圖綁到 texture2d 參數時，sample／read 一律回傳 (0,0) 的像素。
        // D3D 硬體接受單層 TEXTURE2DARRAY SRV 配 Texture2D（UE5 的 TSR 歷史影像即如此），視圖類型一律跟隨著色器宣告。
        // X64ARM_METAL_VIEW_FOLLOWS_SHADER=0 關閉。
        static const bool view_follows_shader=[] {const auto* value=std::getenv("X64ARM_METAL_VIEW_FOLLOWS_SHADER");return !value || std::string_view(value)!="0";}();
        GraphicsView reshaped;
        // 同一家族只差有沒有陣列：1D／1D 陣列（2／3）、2D（4／5）、MSAA（6／7）、Cube（9／10）。TextureCube 宣告配 TextureCubeArray SRV 也常見，
        // 型別不符時取到的面是錯的。跨家族（例如 Cube 宣告配 2D 檢視）沒有對應的內容，維持檢視原樣。
        const auto family=[](std::uint32_t dimension){return dimension>=2 && dimension<=7?dimension/2:dimension==9 || dimension==10?5U:0U;};
        const auto arrayed=[](std::uint32_t dimension){return dimension==3 || dimension==5 || dimension==7 || dimension==10;};
        if(view_follows_shader && (b.type==1 || b.type==5) && view->resource && family(b.dimension) && (view->resource->desc.dimension==3 || view->resource->desc.dimension==2)){
            // dimension 0 的預設視圖依資源層數決定類型（單層 2D、多層 2DArray）；預設視圖不會是 Cube。
            const bool declared_array=arrayed(b.dimension);
            const bool view_array=view->dimension?arrayed(view->dimension):view->resource->desc.layers>1;
            if(declared_array!=view_array && (view->dimension?family(view->dimension)==family(b.dimension):family(b.dimension)!=5)){
                reshaped=*view;reshaped.dimension=b.dimension;if(!declared_array)reshaped.slices=family(b.dimension)==5?6U:1U;view=&reshaped;}
        }
        if(min_lod.shift_views && b.type==1)if(const auto skip=static_cast<std::uint32_t>(metal_view_min_lod(*view))){
            const auto levels=std::max(1U,view->resource->desc.levels),first=std::min(view->level,levels-1);
            const auto count=view->levels && view->levels<=levels-first?view->levels:levels-first;
            if(view!=&reshaped)reshaped=*view;reshaped.level=first+skip;reshaped.levels=count-skip;view=&reshaped;
        }
        if(b.type==0 && *resource)if(const auto& native=metal_resource(*resource);native.slice){
            // 共用區塊切片：同一區塊內只換位移；批次登記區塊而不是資源。
            const auto& chunk=*native.slice;const std::uint64_t at=std::uint64_t{native.slice_offset}+stage.constant_offsets[b.slot];
            auto* const e=entry(shadow,&BindShadow::buffers,b.native_slot);
            BindEntry key{bind_generation_,&chunk};key.buffer=(__bridge const void*)chunk.buffer;key.offset=at;
            if(e && *e==key){++binds_skipped_;continue;}
            if(draw_reuse_ && e && e->generation==bind_generation_ && e->moved(key)){
                if(vertex)[render setVertexBufferOffset:at atIndex:b.native_slot];else [render setFragmentBufferOffset:at atIndex:b.native_slot];
                e->offset=at;++binds_moved_;continue;
            }
            graphics_pending_.push_back(native.slice->use);
            if(compute)[compute setBuffer:chunk.buffer offset:at atIndex:b.native_slot];
            else if(mesh){if(bind_object_)[render setObjectBuffer:chunk.buffer offset:at atIndex:b.native_slot+shift_buffer];else [render setMeshBuffer:chunk.buffer offset:at atIndex:b.native_slot+shift_buffer];}
            else if(vertex)[render setVertexBuffer:chunk.buffer offset:at atIndex:b.native_slot];
            else [render setFragmentBuffer:chunk.buffer offset:at atIndex:b.native_slot];
            if(e)*e=key;++binds_set_;continue;
        }
        const auto& v=*view;const bool textured=b.type==1 || b.type==5,ranged=views_slot==UINT32_MAX;
        const std::uint64_t offset=!*resource?0:b.type==0?stage.constant_offsets[b.slot]:v.first;
        // 帶計數器的 UAV 另寫計數器索引，不記錄（並作廢兩個索引的舊紀錄）。
        auto* e=b.counter_slot!=UINT32_MAX?nullptr:textured?entry(shadow,&BindShadow::textures,b.native_slot):entry(shadow,&BindShadow::buffers,b.native_slot);
        // 有範圍常數表的著色器，緩衝檢視的建立方式與其他著色器不同（同一個 view 可能對應不同的 texture）：不沿用去重紀錄。
        const bool typed_view=typed_ranges && textured && *resource && metal_resource(*resource).buffer;
        if(!typed_view && e && e->generation==bind_generation_ && e->source==resource->get()){
            const auto key=bind_key(resource->get(),offset,textured?&v:nullptr,ranged);
            if(*e==key){++binds_skipped_;continue;}
            // 同一個緩衝只換位移（D3D12 每次繪製在上傳堆積中前進的常數緩衝）：不必重新登記資源。
            if(draw_reuse_ && !textured && e->moved(key)){
                if(vertex)[render setVertexBufferOffset:offset atIndex:b.native_slot];else [render setFragmentBufferOffset:offset atIndex:b.native_slot];
                e->offset=offset;++binds_moved_;continue;
            }
        }
        id<MTLBuffer> buffer=nil;id<MTLTexture> texture=nil;if(*resource){auto& native=metal_resource(*resource);buffer=native.buffer;texture=native.texture?metal_shader_texture(v):nil;graphics_pending_.push_back(*resource);}
        if(textured){if(buffer){std::uint64_t typed_meta=0;texture=metal_buffer_texture(v,ranged,typed_view?&typed_meta:nullptr,typed_view);}
            if(static const char* const trace=std::getenv("X64ARM_TRACE_TEXTURE_BIND_TYPES");trace && compute && texture){
                char key[17];std::snprintf(key,sizeof key,"%016llx",static_cast<unsigned long long>(metal_as<const MetalShader>(*stage.shader).content_key));
                if(std::string_view(trace)=="1" || std::string_view(trace)=="*" || std::string_view(trace).find(key)!=std::string_view::npos)
                std::fprintf(stderr,"metal_texture_bind ck=%s shader_ptr=%p stage=%u type=%u slot=%u source=%u native=%u view_format=%u view_flags=%u view_dimension=%u first=%u count=%u resource_format=%u resource_dimension=%u size=%ux%u metal_format=%lu metal_type=%lu\n",
                    key,static_cast<void*>(stage.shader.get()),stage.shader->stage,b.type,b.slot,b.source,b.native_slot,
                    v.format,v.flags,v.dimension,v.first,v.count,(*resource)->desc.format,(*resource)->desc.dimension,(*resource)->desc.width,(*resource)->desc.height,
                    static_cast<unsigned long>(texture.pixelFormat),static_cast<unsigned long>(texture.textureType));
            }
            if(compute)[compute setTexture:texture atIndex:b.native_slot];else if(mesh){if(bind_object_)[render setObjectTexture:texture atIndex:b.native_slot+shift_texture];else [render setMeshTexture:texture atIndex:b.native_slot+shift_texture];}else if(vertex)[render setVertexTexture:texture atIndex:b.native_slot];else [render setFragmentTexture:texture atIndex:b.native_slot];}
        else {if(compute)[compute setBuffer:buffer offset:offset atIndex:b.native_slot];else if(mesh){if(bind_object_)[render setObjectBuffer:buffer offset:offset atIndex:b.native_slot+shift_buffer];else [render setMeshBuffer:buffer offset:offset atIndex:b.native_slot+shift_buffer];}else if(vertex)[render setVertexBuffer:buffer offset:offset atIndex:b.native_slot];else [render setFragmentBuffer:buffer offset:offset atIndex:b.native_slot];
            if(b.counter_slot!=UINT32_MAX){
                forget(shadow,&BindShadow::buffers,b.native_slot);
                if(*resource){if(!v.counter)throw std::invalid_argument("著色器需要具有計數器的 UAV view");auto counter=metal_resource(v.counter).buffer;graphics_pending_.push_back(v.counter);
                    if(compute)[compute setBuffer:counter offset:v.counter_offset atIndex:b.counter_slot];else if(mesh){if(bind_object_)[render setObjectBuffer:counter offset:v.counter_offset atIndex:b.counter_slot+shift_buffer];else [render setMeshBuffer:counter offset:v.counter_offset atIndex:b.counter_slot+shift_buffer];}else if(vertex)[render setVertexBuffer:counter offset:v.counter_offset atIndex:b.counter_slot];else [render setFragmentBuffer:counter offset:v.counter_offset atIndex:b.counter_slot];
                    forget(shadow?&bind_shadow_[1]:nullptr,&BindShadow::buffers,b.counter_slot);}
            }}
        if(e){if(typed_view)*e=BindEntry{};else *e=bind_key(resource->get(),offset,textured?&v:nullptr,ranged);}++binds_set_;
    }
}
#pragma clang diagnostic pop
#include "metal_tessellation.inc"
// 診斷：提交追蹤（X64ARM_TRACE_D3D12_SUBMIT）或 X64ARM_TRACE_METAL_DRAW_TIME 開啟時，累計每次繪製各段時間（statistics 的 metal_draw_ns）。
static bool metal_draw_timing(){static const bool value=std::getenv("X64ARM_TRACE_D3D12_SUBMIT") || std::getenv("X64ARM_TRACE_METAL_DRAW_TIME");return value;}
static std::uint64_t metal_now_ns(){return clock_gettime_nsec_np(CLOCK_UPTIME_RAW);}
// D3D12 PSO 快速路徑（見 graphics_draw）：X64ARM_METAL_FAST_PIPELINE_KEY=0 關閉快速管線鍵（連同繪製計畫）；X64ARM_METAL_FAST_DRAW_PLAN=0
// 只關閉繪製計畫與頂點輸入解析快取（每次繪製照常組管線與頂點描述，管線仍以快速鍵查找）。兩者皆供同一執行檔對照。
static bool metal_fast_pipeline_key(){static const bool value=[] {const auto* text=std::getenv("X64ARM_METAL_FAST_PIPELINE_KEY");return !text || std::string_view(text)!="0";}();return value;}
static bool metal_fast_draw_plan(){static const bool value=metal_fast_pipeline_key() && [] {const auto* text=std::getenv("X64ARM_METAL_FAST_DRAW_PLAN");return !text || std::string_view(text)!="0";}();return value;}
static bool metal_pipeline_fifo(){
    static const bool enabled=[] {
        const auto* value=std::getenv("X64ARM_METAL_PIPELINE_FIFO");
        return !value || std::string_view(value)!="0";
    }();
    return enabled;
}
// 管線可重建。只在未命中時維護插入順序，達上限先移除最早的一筆。
template<class Cache,class Order,class Key,class Value>
static void metal_cache_pipeline(Cache& cache,Order& order,const Key& key,Value&& value){
    static const auto limit=metal_cache_entries("X64ARM_METAL_D3D_PIPELINE_CACHE_ENTRIES",2048);
    if(!limit)return;
    if(cache.size()>=limit){
        cache.erase(order.front());
        order.pop_front();
    }
    try{
        order.push_back(key);
        try{
            if(!cache.emplace(order.back(),std::forward<Value>(value)).second)order.pop_back();
        }catch(...){
            order.pop_back();
            throw;
        }
    }catch(const std::bad_alloc&){}
}
static bool metal_d3d11_fast_pipeline(){
    static const bool enabled=[] {const auto* value=std::getenv("X64ARM_D3D11_FAST_PIPELINE_KEY");return !value || std::string_view(value)!="0";}();
    return enabled;
}
const MetalPipelineInputs* MetalGl::pipeline_inputs(const GraphicsDraw& d){
    if(!metal_fast_draw_plan())return nullptr;
    MetalPipelineInputKey key{d.pipeline_serial,0};
    if(!key.serial){
        static const bool enabled=[] {const auto* value=std::getenv("X64ARM_METAL_D3D11_INPUT_PLAN");return !value || std::string_view(value)!="0";}();
        if(!d.pipeline_layout_serial || !enabled || !metal_d3d11_fast_pipeline())return nullptr;
        const auto* shader=metal_cast<const MetalShader>(d.stages[0].shader.get());
        if(!shader || !shader->serial)return nullptr;
        key={shader->serial,d.pipeline_layout_serial};
    }
    if(const auto found=pipeline_inputs_.find(key);found!=pipeline_inputs_.end()){
        if(!found->second.valid){++input_plan_fallbacks_;return nullptr;}
        ++input_plan_hits_;return &found->second;
    }
    // 解析完成才入表。缺少語意時沿用補零與修正佈局的流程，錯誤的 attribute 交給完整驗證。
    ++input_plan_misses_;
    MetalPipelineInputs result;
    const auto& inputs=d.stages[0].shader->inputs;
    result.inputs.reserve(std::min<std::size_t>(inputs.size(),31));
    std::uint32_t used=0;
    for(const auto& input:inputs){
        const auto it=std::find_if(d.layout.begin(),d.layout.end(),[&](const auto& e){return metal_semantic_equal(e.semantic,input.semantic) && e.index==input.index;});
        if(input.attribute>=31 || ((used>>input.attribute)&1U) || it==d.layout.end() || it->slot>=32){
            result.inputs.clear();result.valid=false;break;
        }
        used|=1U<<input.attribute;result.slots|=1U<<it->slot;
        result.inputs.push_back({input.attribute,static_cast<std::uint32_t>(it-d.layout.begin())});
    }
    if(pipeline_inputs_.size()>=4096)pipeline_inputs_.clear();
    const auto& saved=pipeline_inputs_.emplace(key,std::move(result)).first->second;
    if(!saved.valid){++input_plan_fallbacks_;return nullptr;}
    return &saved;
}
// D3D11 允許像素著色器讀前一階段（VS／DS／GS）沒有寫、或分量數不同的輸入（未寫的值未定義），Metal 則拒絕建立管線
//（3DMark Fire Strike GT2 同一個 PS 搭配沒有該輸出的 VS）。產生 PS 變體：缺少的輸入移出 stage_in 結構並以 0 取代；
// 分量數或基本型別不同的輸入改用前一階段的型別宣告，進入函式時轉成 PS 原本的型別。回傳空字串表示不需要變體。
// SPIRV-Cross 以暫存器與起始分量命名 user(locnN[_C])；跨轉譯器及不同簽章排列須還原成 D3D 語意。
const GraphicsShaderSemantic* metal_location_semantic(const std::string& name,const std::vector<GraphicsShaderSemantic>& signature){
    static const std::regex location(R"(^locn([0-9]+)(?:_([0-3]))?$)");std::smatch match;
    if(!std::regex_match(name,match,location))return nullptr;
    const auto slot=std::stoul(match[1].str()),component=match[2].matched?std::stoul(match[2].str()):0UL;
    const GraphicsShaderSemantic* result=nullptr;
    for(const auto& v:signature)if(v.location==slot && v.mask && static_cast<unsigned long>(std::countr_zero(v.mask))==component){if(result)return nullptr;result=&v;}
    return result;
}
std::string metal_link_fragment(const std::string& source,const std::vector<MetalVarying>& outputs,const std::vector<GraphicsShaderSemantic>& produced_signature,const std::vector<GraphicsShaderSemantic>& signature,std::string& key){
    const auto function=source.find("fragment ");if(function==std::string::npos)return {};
    const auto opening=source.find('{',function);if(opening==std::string::npos)return {};
    static const std::regex stage_in(R"(\b(\w+)\s+(\w+)\s*\[\[\s*stage_in\s*\]\])");std::smatch input;
    const auto parameters=source.substr(function,opening-function);if(!std::regex_search(parameters,input,stage_in))return {};
    const auto input_type=input[1].str(),input_name=input[2].str();
    std::smatch structure;if(!std::regex_search(source,structure,std::regex("\\bstruct\\s+"+input_type+"\\s*\\{")))return {};
    const auto begin=static_cast<std::size_t>(structure.position()),end=source.find("};",begin);if(end==std::string::npos)return {};
    static const std::regex member(R"(\b(float|half|int|uint|short|ushort)([234]?)(\s+)(\w+)(\s*\[\[\s*user\((\w+)\)[^\]]*\]\](?:\s*\[\[[^\]]*\]\])*\s*;))");
    const auto lower=[](std::string value){for(auto& c:value)if(c>='A' && c<='Z')c=static_cast<char>(c-'A'+'a');return value;};
    // 一個 locn 向量可能同時容納數個語意，不能只拿第一個簽章或只改 user() 名稱。
    // 以 (語意＋索引、語意內分量) 對應實際的前一階段欄位與分量，保留封裝／拆包的順序。
    const auto semantic_component=[&](const std::string& user,unsigned component,const std::vector<GraphicsShaderSemantic>& values,const std::string& fallback){
        static const std::regex location(R"(^locn([0-9]+)(?:_([0-3]))?$)");std::smatch match;
        if(!values.empty() && std::regex_match(user,match,location)){
            const auto slot=std::stoul(match[1].str()),absolute=component+(match[2].matched?std::stoul(match[2].str()):0UL);
            if(absolute<4)for(const auto& v:values)if(v.location==slot && (v.mask&(1U<<absolute)))
                return std::pair<std::string,unsigned>{lower(v.semantic+std::to_string(v.index)),static_cast<unsigned>(std::popcount(v.mask&((1U<<absolute)-1U)))};
            return std::pair<std::string,unsigned>{"",0};
        }
        return std::pair<std::string,unsigned>{lower(fallback.empty()?user:fallback),component};
    };
    const auto base_type=[](const MetalVarying& v)->std::string{return v.type==INOUT_COMPONENT_UINT32?"uint":v.type==INOUT_COMPONENT_SINT32?"int":"float";};
    struct NativeInput {std::string name,attribute,type;std::size_t output{};};std::vector<NativeInput> native;
    std::string block=source.substr(begin,end-begin),rewritten,declarations;std::vector<std::string> names;
    std::size_t last=0;bool changed=false;
    for(std::sregex_iterator it(block.begin(),block.end(),member),done;it!=done;++it){
        const auto& m=*it;const auto base=m[1].str();const unsigned count=m[2].length()?static_cast<unsigned>(m[2].str()[0]-'0'):1U;
        const auto name=m[4].str(),user=m[6].str(),ps_type=base+(count>1?std::to_string(count):"");
        rewritten+=block.substr(last,static_cast<std::size_t>(m.position(0))-last);last=static_cast<std::size_t>(m.position(0)+m.length(0));
        names.push_back(name);std::string value=ps_type+"(";key+=user+":";
        std::optional<std::size_t> direct;
        for(unsigned component=0;component<count;++component){
            const auto wanted=semantic_component(user,component,signature,{});std::size_t found=outputs.size();unsigned from=0;
            if(!wanted.first.empty())for(std::size_t j=0;j<outputs.size() && found==outputs.size();++j){const auto& out=outputs[j];if(out.clip_count)continue;
                for(unsigned c=0;c<std::clamp(out.components,1U,4U);++c){
                    const auto available=semantic_component(out.name,c,produced_signature,out.semantic.empty()?out.name:out.semantic+std::to_string(out.index));
                    if(available==wanted || (signature.empty() && lower(out.name)==lower(user) && c==component)){found=j;from=c;break;}
                }
            }
            if(component)value+=",";
            if(found==outputs.size()){value+="0";key+="0,";changed=true;continue;}
            const auto& out=outputs[found];const auto out_base=base_type(out);const unsigned out_count=std::clamp(out.components,1U,4U);
            const bool same_base=base==out_base || (base=="half" && out_base=="float");
            if(component==0)direct=found;
            if(!direct || *direct!=found || out.name!=user || from!=component || out_count!=count || !same_base)changed=true;
            auto attribute=m[5].str();const auto at=attribute.find("user("+user+")");if(at!=std::string::npos)attribute.replace(at+5,user.size(),out.name);
            auto slot=std::find_if(native.begin(),native.end(),[&](const NativeInput& v){return v.output==found && v.attribute==attribute;});
            if(slot==native.end()){
                NativeInput n;n.name="x64Stage_"+std::to_string(native.size());n.attribute=attribute;n.output=found;n.type=out_base+(out_count>1?std::to_string(out_count):"");
                native.push_back(std::move(n));slot=std::prev(native.end());
            }
            std::string part=input_name+"."+slot->name;if(out_count>1)part+="."+std::string(1,"xyzw"[from]);
            if(!same_base)part=(base=="half" || base=="short" || base=="ushort")?base+"("+part+")":"as_type<"+base+">("+part+")";
            value+=part;key+=out.name+"."+std::to_string(from)+out_base+std::to_string(out_count)+",";
        }
        value+=")";key+=";";declarations+="    const "+ps_type+" x64Linked_"+name+" = "+value+";\n";
    }
    if(!changed)return {};
    rewritten+=block.substr(last);
    for(const auto& v:native)rewritten+="    "+v.type+" "+v.name+v.attribute+"\n";
    std::string body=source.substr(end);
    for(const auto& name:names)body=std::regex_replace(body,std::regex("\\b"+input_name+"\\."+name+"(?!\\w)"),"x64Linked_"+name);
    std::string result=source.substr(0,begin)+rewritten+body;
    // 沒有任何 user 或系統值輸入時移除空的 stage_in；保留 SV_Position 等原生屬性。
    const auto struct_end=result.find("};",begin);
    if(result.substr(begin,struct_end-begin).find("[[")==std::string::npos){
        const auto parameter=input_type+"\\s+"+input_name+R"(\s*\[\[\s*stage_in\s*\]\])";
        result=std::regex_replace(result,std::regex(",\\s*"+parameter),"");
        result=std::regex_replace(result,std::regex(parameter+"\\s*,?"),"");
    }
    const auto result_function=result.find("fragment ");const auto result_opening=result_function==std::string::npos?result_function:result.find('{',result_function);
    if(result_opening==std::string::npos)return {};
    result.insert(result_opening+1,"\n"+declarations);return result;
}
// 前一階段 MSL 輸出結構裡實際存在的 user 輸出（簽章可列出未產生的欄位）；找不到結構時回傳 nullopt。
// 前一階段的輸出結構：VS 為 Mtl_VertexOut，DS（細分後頂點函式）為 Mtl_VertexOutPostTess。名稱須完整比對：
// DS 原始碼同時含有 HS 輸入控制點沿用的 Mtl_VertexOut，前綴比對會抓到錯的結構，讓 PS 輸入被當成缺少而補 0。
std::optional<std::vector<MetalVarying>> metal_struct_outputs(const std::string& source,unsigned stage,const std::vector<GraphicsShaderSemantic>& signature){
    std::string name=stage==4?"Mtl_VertexOutPostTess":"Mtl_VertexOut";std::size_t begin=std::string::npos;
    static const std::regex entry(R"(\bvertex\s+(\w+)\s+\w+\s*\()");std::smatch vertex;
    // HLSLcc 的 DS 輸出結構固定為 Mtl_VertexOutPostTess；現代路徑（SPIRV-Cross）的 DS 與 VS 相同，依入口的回傳型別找。
    if((stage!=4 || source.find("struct Mtl_VertexOutPostTess")==std::string::npos) && std::regex_search(source,vertex,entry))name=vertex[1].str();
    const auto find_struct=[&](const std::string& wanted)->std::size_t{
        for(auto at=source.find("struct "+wanted);at!=std::string::npos;at=source.find("struct "+wanted,at+1)){
            const auto next=at+7+wanted.size();const char c=next<source.size()?source[next]:' ';
            if((c>='0' && c<='9') || (c>='A' && c<='Z') || (c>='a' && c<='z') || c=='_')continue;return at;
        }
        return std::string::npos;
    };
    std::string block;
    if(stage==7){
        // mesh shader（SPIRV-Cross）：頂點屬性在 spvPerVertex、primitive 屬性在 spvPerPrimitive，PS 兩者都可讀。
        for(const char* part:{"spvPerVertex","spvPerPrimitive"}){
            const auto at=find_struct(part);if(at==std::string::npos)continue;
            const auto end=source.find("};",at);if(end==std::string::npos)return std::nullopt;
            block+=source.substr(at,end-at);begin=at;
        }
        if(begin==std::string::npos)return std::nullopt;
    }else{
        begin=find_struct(name);
        if(begin==std::string::npos)return std::nullopt;
        const auto end=source.find("};",begin);if(end==std::string::npos)return std::nullopt;
        block=source.substr(begin,end-begin);
    }
    static const std::regex member(R"(\b(float|half|int|uint|short|ushort)([234]?)\s+\w+\s*\[\[\s*user\((\w+)\))");
    std::vector<MetalVarying> result;
    for(std::sregex_iterator it(block.begin(),block.end(),member),done;it!=done;++it){
        MetalVarying v;v.name=(*it)[3].str();v.components=(*it)[2].length()?static_cast<unsigned>((*it)[2].str()[0]-'0'):1U;
        const auto base=(*it)[1].str();v.type=base=="uint" || base=="ushort"?INOUT_COMPONENT_UINT32:base=="int" || base=="short"?INOUT_COMPONENT_SINT32:INOUT_COMPONENT_FLOAT32;
        if(const auto* semantic=metal_location_semantic(v.name,signature)){v.semantic=semantic->semantic;v.index=semantic->index;}
        else{v.semantic=v.name;const auto suffix=v.semantic.find_last_not_of("0123456789");if(suffix!=std::string::npos && suffix+1<v.semantic.size()){v.index=static_cast<unsigned>(std::stoul(v.semantic.substr(suffix+1)));v.semantic.resize(suffix+1);}}
        result.push_back(std::move(v));
    }
    return result;
}
static void metal_pipeline_trace(const char* action){
    static const bool trace=std::getenv("X64ARM_TRACE_METAL_PIPELINE_QUEUE")!=nullptr;
    if(trace)std::fprintf(stderr,"[metal_pipeline_queue] %s\n",action);
}
// 等到一條管線時：等了多久、送出到完成多久、同時在途幾條、往後看了幾筆工作。
static void metal_pipeline_trace_wait(const char* action,std::uint64_t waited_ns,std::uint64_t created_ns,std::size_t running,std::size_t ahead){
    static const bool trace=std::getenv("X64ARM_TRACE_METAL_PIPELINE_QUEUE")!=nullptr;
    if(trace)std::fprintf(stderr,"[metal_pipeline_queue] wait %s waited_us=%llu created_us=%llu running=%zu ahead=%zu\n",action,
        static_cast<unsigned long long>(waited_ns/1000),static_cast<unsigned long long>(created_ns/1000),running,ahead);
}
static bool metal_pipeline_queue_enabled(){
    static const bool enabled=[] {const char* value=std::getenv("X64ARM_METAL_PIPELINE_QUEUE");return !value || std::string_view(value)!="0";}();
    return enabled;
}
static bool metal_pipeline_during_shader_wait(){
    static const bool enabled=[] {const char* value=std::getenv("X64ARM_METAL_PIPELINE_SHADER_WAIT");return !value || std::string_view(value)!="0";}();
    return enabled && metal_pipeline_queue_enabled();
}
// 第一次用到的管線以非同步建立，並在編譯期間準備後面的繪製。X64ARM_METAL_PIPELINE_OVERLAP=0 恢復逐條同步建立。
static bool metal_pipeline_overlap(){
    static const bool enabled=[] {const char* value=std::getenv("X64ARM_METAL_PIPELINE_OVERLAP");return !value || std::string_view(value)!="0";}();
    return enabled;
}
static bool metal_pipeline_visibility(){
    static const bool enabled=[] {const char* value=std::getenv("X64ARM_METAL_PIPELINE_VISIBILITY");return !value || std::string_view(value)!="0";}();
    return enabled;
}
// 等管線期間同時編譯的條數。X64ARM_METAL_PIPELINE_AHEAD=<1～16> 調整。
static unsigned metal_pipeline_ahead(){
    static const unsigned value=[] {const char* text=std::getenv("X64ARM_METAL_PIPELINE_AHEAD");
        return text && *text?static_cast<unsigned>(std::clamp<unsigned long>(std::strtoul(text,nullptr,10),1UL,16UL)):8U;}();
    return value;
}
// 命令執行緒停在編譯時，替已經排入的後續繪製先送出管線編譯。from：從目前工作之後第幾筆開始看；回傳下次續看的位置。
std::size_t MetalGl::prepare_queued_pipelines(const MetalShader* waiting,std::size_t from){
    std::erase_if(queued_pipelines_,[&](const auto& e){
        return e.second->expires<draws_ && e.second->done.load(std::memory_order_acquire);
    });
    // 借用已排入的快照。只準備普通 VS／PS 路徑，不在這裡統計、讀回、建立替代資源、執行清除或送出繪製。
    // 同時編譯的條數有上限；已完成而還沒用到的只持有管線物件，另設總數上限。
    const auto full=[&]{
        const auto running=std::ranges::count_if(queued_pipelines_,[](const auto& e){return !e.second->warm && !e.second->done.load(std::memory_order_acquire);});
        return running>=metal_pipeline_ahead() || queued_pipelines_.size()>=128;
    };
    std::array<MetalCommandThread::FollowingDraw,32> draws;
    for(bool first=true;;first=false){
        const auto count=MetalCommandThread::following_draws(*this,from,draws);
        if(!count)return from;
        // 正在等著色器：接下來的繪製多半也要用到還在低優先權佇列的著色器，一併升級，不要逐份等待。
        if(waiting && first)for(unsigned i=0;i<count;++i)for(const auto& stage:draws[i].draw->stages)
            if(const auto* native=metal_cast<const MetalShader>(stage.shader.get());native && native!=waiting)metal_urge_library(native->pending);
        for(unsigned i=0;i<count;++i){
            if(full())return from;
            const auto& d=*draws[i].draw;
            if(waiting){
                // 當前程式由外層解析，不能在預備時提早取走它的 pending 或重建函式。
                if(d.stages[0].shader.get()==waiting || d.stages[1].shader.get()==waiting){from=draws[i].next;continue;}
                std::unique_lock guard(waiting->pending->mutex,std::try_to_lock);
                if(!guard || waiting->pending->done)return from;
            }
            from=draws[i].next;
            // 遮蔽查詢的緩衝區、偏移與計數模式只在實際編碼繪製時綁定，不影響管線。第 5 階段在一般繪製是當時綁著的運算著色器
            //（只有 mesh 繪製才是放大著色器），與這條管線無關，不能因此略過。
            if(d.mesh || d.indirect || !d.instances || !d.count || !d.stages[0].shader ||
               d.topology<1 || d.topology>5 || d.alpha_function || (d.visibility && !metal_pipeline_visibility()) ||
               d.stages[2].shader || d.stages[3].shader || d.stages[4].shader ||
               (!d.depth.resource && std::none_of(d.targets.begin(),d.targets.end(),[](const auto& v){return bool(v.resource);})))continue;
            // 預備失敗仍由原本那一筆命令在原順序驗證及回報。
            const auto before=queued_pipelines_.size();
            try{graphics_draw_impl<true>(d);}catch(const std::exception&){metal_pipeline_trace("fallback");}
            if(d.visibility && queued_pipelines_.size()>before)metal_pipeline_trace("visibility");
            if(waiting && queued_pipelines_.size()>before)metal_pipeline_trace("shader_overlap");
        }
    }
}
// 等一條已送出的管線。系統快取命中時很快就完成；超過 3 毫秒才視為真正編譯，之後邊等邊準備後面的管線，
// 並讓前端知道可以繼續排入（見 MetalCommandThread::compiling）。
void MetalGl::await_pipeline(QueuedPipeline& result,std::size_t& from){
    struct Trace {MetalGl& self;QueuedPipeline& result;std::size_t& from;std::uint64_t begin{clock_gettime_nsec_np(CLOCK_UPTIME_RAW)};std::size_t running{};
        ~Trace(){metal_pipeline_trace_wait(result.expires==UINT64_MAX?"own":"queued",clock_gettime_nsec_np(CLOCK_UPTIME_RAW)-begin,result.created.load(std::memory_order_acquire),running,from);}} trace{*this,result,from};
    const auto wait=[&](std::int64_t ns){
        while(!result.done.load(std::memory_order_acquire))if(dispatch_semaphore_wait(result.finished,dispatch_time(DISPATCH_TIME_NOW,ns)))return false;
        return true;
    };
    if(wait(3000000))return;
    struct Scope {MetalGl& self;~Scope(){MetalCommandThread::compiling(self,false);}} scope{*this};
    MetalCommandThread::compiling(*this,true);
    do{
        from=prepare_queued_pipelines(nullptr,from);
        trace.running=std::max(trace.running,static_cast<std::size_t>(std::ranges::count_if(queued_pipelines_,[](const auto& e){return !e.second->done.load(std::memory_order_acquire);})));
    }while(!wait(1000000));
}
// RT0 開啟混色且任一係數取自第二來源（D3D_BLEND_SRC1_COLOR～INV_SRC1_ALPHA）。
static bool metal_dual_source_blend(std::span<const std::uint8_t> blend){
    if(blend.empty() || !metal_word(blend,8))return false;
    for(const auto offset:{12U,16U,24U,28U})if(const auto factor=metal_word(blend,offset);factor>=16 && factor<=19)return true;
    return false;
}
// D3D12 建立管線時附件格式、混色與頂點佈局都已確定：先在背景建一次 Metal 管線讓系統快取留下原生碼，再丟掉管線物件。
// 第一次繪製仍照原本的流程建立，但不必停住編碼執行緒等編譯。
// 頂點跨距要到繪製時才知道，這裡以佈局推算；猜錯只需重編頂點端。沒有 GS／HS／DS 與串流輸出的管線才預熱。
// 只由排入命令執行緒的工作推進（建立管線與提交時各一次，見 MetalCommandThread）；同時最多 2 條，完成後於下一步釋放。
// X64ARM_METAL_PIPELINE_WARM=0 關閉。
void MetalGl::graphics_warm_step(GraphicsPipelineWarm* added){
    static const bool enabled=[] {const char* value=std::getenv("X64ARM_METAL_PIPELINE_WARM");return !value || std::string_view(value)!="0";}();
    // 系統快取每個程式約 1 GiB，超過會互相淘汰：預熱總數設上限。
    // 超過上限的管線不再預熱，但雙來源混色的 PS 變體仍先編好（原生碼量很小，第一次繪製才編會停住編碼執行緒）。
    if(added && enabled && metal_pipeline_queue_enabled() && added->vertex){
        const bool room=warm_accepted_<8192;
        if(room)++warm_accepted_;else metal_pipeline_trace("limit");
        if(room || (added->pixel && metal_dual_source_blend(added->blend))){warm_queue_.push_back({std::move(*added),{},!room});warm_pending_=true;}
    }
    // 每次最多看 4 筆：有些管線不需要或不能預熱，不能只看一筆就停。
    for(unsigned budget=4;budget && warm_pending_;--budget){
    std::erase_if(queued_pipelines_,[](const auto& e){return e.second->warm && e.second->done.load(std::memory_order_acquire);});
    const auto running=std::ranges::count_if(queued_pipelines_,[](const auto& e){return e.second->warm;});
    if(running>=2)return;
    const auto ready=[](const std::shared_ptr<GraphicsShader>& shader){
        const auto* native=metal_cast<const MetalShader>(shader.get());if(!native || !native->pending)return true;
        std::unique_lock lock(native->pending->mutex,std::try_to_lock);return lock && native->pending->done;
    };
    std::erase_if(warm_queue_,[&](const auto& e){return warm_drawn_.contains(e.item.serial);});warm_drawn_.clear();
    const auto last=warm_queue_.begin()+static_cast<std::ptrdiff_t>(std::min<std::size_t>(warm_queue_.size(),32));
    const auto found=std::find_if(warm_queue_.begin(),last,[&](const auto& e){
        return (!e.variant || metal_library_done(e.variant)) && ready(e.item.vertex) && ready(e.item.pixel) && ready(e.item.amplification);});
    if(found==last){warm_pending_=!warm_queue_.empty() || running;return;}
    GraphicsPipelineWarm item=std::move(found->item);warm_variant_only_=found->variant_only;warm_queue_.erase(found);
    try{
        const auto target=[&](std::uint32_t format,std::uint32_t bind){
            auto& resource=warm_targets_[{format,item.samples,item.quality,bind}];
            if(!resource){GraphicsResourceDesc desc;desc.dimension=3;desc.width=desc.height=4;desc.format=format;desc.samples=item.samples;desc.sample_quality=item.quality;desc.bind=bind;resource=graphics_resource(desc);}
            return GraphicsView{resource,format};
        };
        auto draw=std::make_unique<GraphicsDraw>();auto& d=*draw;
        d.stages.edit(0).shader=std::move(item.vertex);d.stages.edit(1).shader=std::move(item.pixel);d.stages.edit(5).shader=std::move(item.amplification);
        d.mesh=item.mesh;d.mesh_groups={1,1,1};d.topology=item.topology;d.count=3;d.blend=std::move(item.blend);d.layout=std::move(item.layout);d.pipeline_serial=item.serial;
        for(unsigned i=0;i<item.targets.size();++i)if(item.targets[i])d.targets[i]=target(item.targets[i],0x20);
        if(item.depth)d.depth=target(item.depth,0x40);
        for(const auto& e:d.layout)if(e.slot<d.vertices.size()){
            if(!zero_vertices_){GraphicsResourceDesc zero;zero.dimension=1;zero.width=4096;zero.bind=1;zero_vertices_=graphics_resource(zero);}
            auto& buffer=d.vertices[e.slot];buffer.resource=zero_vertices_;buffer.stride=std::max(buffer.stride,(e.offset+graphics_format_bytes(e.format)+3U)&~3U);
        }
        warm_variant_.reset();warming_=true;graphics_draw_impl<true>(d);warming_=false;
        // 需要另外編譯的變體已排入背景：完成後再回來預熱管線。
        if(warm_variant_ && !warm_variant_only_){
            item.vertex=std::move(d.stages[0].shader);item.pixel=std::move(d.stages[1].shader);item.amplification=std::move(d.stages[5].shader);
            item.blend=std::move(d.blend);item.layout=std::move(d.layout);
            warm_queue_.push_back({std::move(item),std::move(warm_variant_)});metal_pipeline_trace("variant");
        }
    }catch(const std::exception&){warming_=false;metal_pipeline_trace("warm_fallback");} // 失敗由真正的繪製回報
    }
}
// 綁到 MIN／MAX 取樣器時使用的模擬版：第一次需要時由本體複製並以啟用模擬的原始碼編譯，之後重用。
std::shared_ptr<MetalShader> MetalGl::reduction_variant(const GraphicsStage& stage){
    if(!metal_needs_reduction(stage))return nullptr;
    auto& shader=metal_as<MetalShader>(*stage.shader);
    if(!shader.reduction_shader){
        metal_resolve_shader_pending(device_,shader);
        auto copy=std::make_shared<MetalShader>(shader);copy->serial=++shader_serial_;copy->reduction_by_sampler=false;
        metal_refresh_reduction(device_,*copy);
        copy->alpha_functions.clear();shader.reduction_shader=std::move(copy);++reduction_shaders_;
    }
    ++reduction_uses_;return shader.reduction_shader;
}
void MetalGl::graphics_draw(const GraphicsDraw& original){
    // 細分繪製的 VS 由細分管線依連結重新轉譯，不在這裡替換；mesh 繪製的 stages[0] 是 MS，一律整支啟用。
    auto pixel=reduction_variant(original.stages[1]);
    auto vertex=original.mesh || original.stages[3].shader?nullptr:reduction_variant(original.stages[0]);
    unsigned depth24=0;
    if(original.depth.format==45){
        std::shared_ptr<MetalShader> quantized;depth24=depth24_prepare(original,pixel?pixel:original.stages[1].shader,quantized);
        if(quantized)pixel=std::move(quantized);
    }
    if(!pixel && !vertex && !depth24){graphics_draw_impl<false>(original);return;}
    const auto draw=std::make_unique<GraphicsDraw>(original);
    if(depth24==3){const std::uint32_t compare=metal_resource(original.depth.resource).depth24.mode==1?7:4;std::memcpy(draw->depth_state.data()+8,&compare,sizeof(compare));}
    // 序號由 1 遞增，最高四位元不會用到：模擬版的管線與一般版分開快取。
    if(draw->pipeline_serial)draw->pipeline_serial|=(pixel?UINT64_C(1)<<63:0U)|(vertex?UINT64_C(1)<<62:0U)|std::uint64_t{depth24}<<60;
    if(pixel)draw->stages.edit(1).shader=std::move(pixel);
    if(vertex)draw->stages.edit(0).shader=std::move(vertex);
    graphics_draw_impl<false>(*draw);
}
// 著色器變體（PS 輸入對齊、雙來源混色、頂點輸入型別）的函式：由 source() 產生的原文編譯。預熱與預備時只在背景排入編譯並回傳 nil，
// 這一筆預備隨即放棄（預熱會等它完成後再試，見 graphics_warm_step）；真正繪製時取用背景結果，還沒完成就升級後等待，沒有排過才同步編譯。
// 在第一次繪製才同步編譯會讓編碼執行緒停住一幀以上。
template<bool prepare,class Source> id<MTLFunction> MetalGl::shader_variant(MetalShader& shader,const std::string& key,const char* name,const char* label,Source&& source){
    auto found=shader.variants.find(key);id<MTLLibrary> library=nil;std::string failure;
    if constexpr(prepare){
        if(found==shader.variants.end())found=shader.variants.emplace(key,metal_queue_variant(device_,source(),metal_d3d_compile_options(shader.modern_math))).first;
        if(!metal_library_done(found->second)){if(warming_)warm_variant_=found->second;else metal_urge_library(found->second);return nil;}
        library=found->second->library;if(!library)return nil; // 失敗由真正的繪製回報
    }else{
        MetalStallScope timing(name,shader.serial,shader.stage);
        if(found!=shader.variants.end()){
            const auto pending=found->second;metal_urge_library(pending);
            std::unique_lock lock(pending->mutex);pending->ready.wait(lock,[&]{return pending->done;});
            library=pending->library;failure=pending->error;
        }else{
            const auto text=source();NSError* error=nil;
            library=metal_library_with_source(device_,text,metal_d3d_compile_options(shader.modern_math),&error);
            if(!library)failure=std::string(error.localizedDescription.UTF8String)+"\n"+text;
        }
        if(!library)throw std::invalid_argument("Metal "+std::string(label)+"編譯失敗："+failure);
    }
    id<MTLFunction> function=[library newFunctionWithName:@"xlatMtlMain"];
    if(!function)throw std::invalid_argument("Metal "+std::string(label)+"沒有入口");
    if(found!=shader.variants.end())shader.variants.erase(found);
    return function;
}
#include "metal_draw_reuse.inc"
template<bool prepare> void MetalGl::graphics_draw_impl(const GraphicsDraw& original){@autoreleasepool{
    std::uint64_t timing_start=0;
    // 長幀診斷：繪製各段超過 X64ARM_TRACE_STALLS 門檻時分別記錄；未開啟時不讀時鐘。
    MetalStallScope phase("draw_setup",original.stages[0].shader?metal_as<const MetalShader>(*original.stages[0].shader).serial:0,original.stages[1].shader?static_cast<unsigned>(metal_as<const MetalShader>(*original.stages[1].shader).serial):0U);
    if constexpr(!prepare){
    // 圖元拓撲不是 D3D 定義的值（未設定的 0，或程式設了列舉以外的值）：沒有可組出的圖元，這次繪製不產生任何結果。
    // IASetPrimitiveTopology 沒有回傳值，執行階段照樣記下狀態；仁王在某些批次設成 32（控制點數 0 的 patch list）後照常呼叫繪製。
    // D3D12 DispatchMesh 不用 IA 拓撲（圖元種類由 mesh shader 宣告）。
    if(const auto topology=original.topology;!original.mesh && !((topology>=1 && topology<=5) || (topology>=10 && topology<=13) || (topology>=33 && topology<=64))){
        if(static const bool trace=std::getenv("X64ARM_TRACE_GRAPHICS_ERRORS")!=nullptr;trace){static std::uint64_t seen{};
            ++seen;if((seen&(seen-1))==0)std::fprintf(stderr,"[graphics] 略過拓撲無效的繪製 topology=%u count=%u 輸入=%zu 累計=%llu\n",topology,original.count,original.layout.size(),static_cast<unsigned long long>(seen));}
        return;
    }
    if(!pending_clears_.empty())settle_shader_clears(original.stages,original.mesh?6:5);
    // MIN／MAX 縮減取樣器第一次出現：已建立的管線用的是未啟用模擬的函式，清除一次讓之後的繪製以重編後的著色器重建。
    if(!reduction_pipelines_flushed_ && metal_reduction_stale().load(std::memory_order_acquire) && metal_reduction_flag().load(std::memory_order_acquire)){
        reduction_pipelines_flushed_=true;clear_fast_pipelines();graphics_pipelines_.clear();tessellation_pipelines_.clear();queued_pipelines_.clear();}
    timing_start=metal_draw_timing()?metal_now_ns():0;
    // D3D11 管線統計（命令執行緒、依提交順序）：輸入組合與頂點著色器以繪製參數計算（不扣除頂點快取重用，規格允許）；
    // 有 HS 時每個 patch 一次 HS；有 GS 時每個輸入 primitive 一次 GS；沒有 GS 與細分時送進裁剪器的 primitive 等於輸入 primitive。
    // 間接繪製的參數在 GPU 上，GS 輸出、細分後的 primitive 與 DS 呼叫數由 GPU 產生，這些不在 CPU 端累計。
    if(original.pipeline_statistics && !original.indirect && !original.mesh && original.stages[0].shader){
        auto& statistics=*original.pipeline_statistics;
        const std::uint64_t instances=std::max(1U,original.instances),vertices=std::uint64_t{original.count}*instances;
        const bool patches=original.topology>=33 && original.topology<=64;
        const std::uint64_t primitives=(patches?original.count/(original.topology-32U):metal_input_primitives(original.topology,original.count).first)*instances;
        const bool tessellated=original.stages[3].shader && original.stages[4].shader,geometry=bool(original.stages[2].shader);
        statistics.ia_vertices+=vertices;statistics.ia_primitives+=primitives;statistics.vs_invocations+=vertices;
        if(tessellated)statistics.hs_invocations+=primitives;
        if(geometry && !tessellated)statistics.gs_invocations+=primitives;
        if(!geometry && !tessellated){statistics.c_invocations+=primitives;statistics.c_primitives+=primitives;}
    }
    // 診斷（關鍵路徑敏感度）：X64ARM_DEBUG_ENCODER_DELAY_NS=<奈秒> 每次繪製在編碼端忙等。
    if(static const auto delay=[] {const auto* text=std::getenv("X64ARM_DEBUG_ENCODER_DELAY_NS");return text?std::strtoull(text,nullptr,10):0ULL;}();delay){
        const auto until=std::chrono::steady_clock::now()+std::chrono::nanoseconds(delay);while(std::chrono::steady_clock::now()<until){}
    }
    // 診斷（X64ARM_TRACE_CUBE_RT=<邊長>，0 為任意正方）：渲染到指定邊長 6 層以上 2D 陣列目標的繪製，於 stderr 列出 VS／PS 內容雜湊與各 VS 常數緩衝開頭 4 個值（每組著色器前 3 次），不限追蹤視窗。
    if(static const char* const cube_text=std::getenv("X64ARM_TRACE_CUBE_RT");cube_text && original.targets[0].resource && original.stages[0].shader && original.stages[1].shader){
        static const auto edge=std::strtoul(cube_text,nullptr,10);const auto& d=original.targets[0].resource->desc;
        if(d.dimension==3 && (edge ? d.width==edge && d.height==edge : d.width==d.height && d.width>=16) && d.layers>=6){
            static std::mutex mutex;static std::map<std::pair<std::uint64_t,std::uint64_t>,unsigned> seen;
            const auto vk=metal_as<const MetalShader>(*original.stages[0].shader).content_key,pk=metal_as<const MetalShader>(*original.stages[1].shader).content_key;
            const std::lock_guard lock(mutex);
            if(++seen[{vk,pk}]<=3){
                std::string values;
                for(unsigned st=0;st<2;++st)for(unsigned i=0;i<original.stages[st].constants.size();++i)if(const auto& constant=original.stages[st].constants[i]){
                    try{const auto bytes=graphics_read(GraphicsView{constant});const std::size_t base=original.stages[st].constant_offsets[i];char text[160];float v[4]{};
                        for(unsigned k=0;k<4 && base+4*k+4<=bytes.size();++k)std::memcpy(&v[k],bytes.data()+base+4*k,4);
                        std::snprintf(text,sizeof text," %s%u=%g,%g,%g,%g",st?"pc":"vc",i,v[0],v[1],v[2],v[3]);values+=text;}catch(const std::exception&){}
                }
                std::fprintf(stderr,"metal_cube_rt vk=%016llx pk=%016llx slice=%u level=%u fmt=%u%s\n",static_cast<unsigned long long>(vk),static_cast<unsigned long long>(pk),original.targets[0].slice,original.targets[0].level,d.format,values.c_str());
            }
        }
    }
    }else{
        if(original.depth.format==45 && original.depth.resource && metal_resource(original.depth.resource).depth24.mode)return; // 實際繪製會換著色器
        for(unsigned i=0;i<2;++i)if(original.stages[i].shader){
            auto& shader=metal_as<MetalShader>(*original.stages[i].shader);
            if(!shader.serial || shader.compile_failure || (shader.reduction_marker && !shader.reduction_enabled && !shader.reduction_by_sampler && metal_reduction_flag().load(std::memory_order_acquire)))return;
            if(metal_needs_reduction(original.stages[i]))return;
            if(i && !original.depth.resource && shader.writes_depth)return;
            if(auto pending=shader.pending){
                std::unique_lock lock(pending->mutex,std::try_to_lock);
                if(!lock || !pending->done || !pending->library)return;
            }
        }
    }
    const bool vertex_cull= !original.mesh && !original.stages[2].shader && !original.stages[3].shader && !original.stages[4].shader && original.stages[0].shader &&
        metal_vertex_cull_needed(metal_as<MetalShader>(*original.stages[0].shader));
    if constexpr(prepare)if(vertex_cull || original.indirect)return;
    if(original.indirect && !original.mesh){
        const auto size=original.indexed?20U:16U;auto& arguments=metal_resource(original.indirect);
        const auto records=std::max<std::uint32_t>(1,original.indirect_count);
        if(!arguments.buffer || (original.indirect_offset&3U) || (records>1 && (!original.indirect_stride || (original.indirect_stride&3U))) ||
           std::uint64_t{original.indirect_offset}+std::uint64_t{records-1}*original.indirect_stride+size>arguments.desc.width)throw std::invalid_argument("間接繪製參數越界或未對齊");
        if(records>1 && (vertex_cull || original.stages[2].shader || original.stages[3].shader || original.stages[4].shader ||
           std::any_of(original.stream_targets.begin(),original.stream_targets.end(),[](const auto& target){return bool(target);}))){
            // 需要逐筆處理的管線（讀回、mesh 幾何）：拆成單筆間接繪製依序執行。
            auto single=std::make_unique<GraphicsDraw>(original);single->indirect_count=1;single->indirect_stride=0;
            for(std::uint32_t n=0;n<records;++n){single->indirect_offset=original.indirect_offset+n*original.indirect_stride;graphics_draw(*single);}
            return;
        }
        // 細分、幾何／SO 需要 CPU 端數量：等 GPU 寫完後讀回參數，轉成一般繪製。SO 統計只在 GS 路徑累計；
        // 每個 context 都持有統計物件，不能以其存在判斷（否則每次間接繪製都同步等待 GPU）。
        // 走 GS mesh 路徑的繪製由 object 階段直接讀參數緩衝，不讀回（管線統計與其他間接繪製相同，不在 CPU 端累計）。
        if((vertex_cull || original.stages[2].shader || original.stages[3].shader || original.stages[4].shader ||
           std::any_of(original.stream_targets.begin(),original.stream_targets.end(),[](const auto& target){return bool(target);})) && !graphics_geometry_mesh(original) &&
           !graphics_modern_tessellation_indirect_ready(original)){ // 現代細分可由 GPU 直接讀參數（graphics_modern_tessellation_indirect），不必等 GPU 讀回。
            GraphicsView view;view.resource=original.indirect;view.first=original.indirect_offset;view.count=size;
            const auto bytes=graphics_read(view);std::array<std::uint32_t,5> values{};std::memcpy(values.data(),bytes.data(),size);
            // 診斷：X64ARM_TRACE_INDIRECT_SYNC=1 依組合（GS／細分／SO、VS 輸出數、拓樸、索引）統計需要讀回的間接繪製，每 4096 次在 stderr 列出。
            if(static const bool trace=std::getenv("X64ARM_TRACE_INDIRECT_SYNC")!=nullptr;trace){
                static std::mutex mutex;static std::map<std::string,std::uint64_t> seen;static std::uint64_t total=0;
                const auto* vs=metal_cast<const MetalShader>(original.stages[0].shader.get());const auto* gs=metal_cast<const MetalShader>(original.stages[2].shader.get());
                char key[200];std::snprintf(key,sizeof key,"gs=%d gsstage=%d gsmax=%u hs=%d ds=%d so=%d indexed=%d topo=%u vsout=%zu gsout=%zu count=%u inst=%u",gs?1:0,gs?static_cast<int>(gs->stage):-1,gs?gs->geometry_max:0U,original.stages[3].shader?1:0,original.stages[4].shader?1:0,
                    std::any_of(original.stream_targets.begin(),original.stream_targets.end(),[](const auto& target){return bool(target);})?1:0,original.indexed?1:0,original.topology,vs?vs->output_varyings.size():0,gs?gs->output_varyings.size():0,values[0]>65536?65537U:values[0],values[1]>65536?65537U:values[1]);
                const std::lock_guard lock(mutex);++seen[key];
                if(!(++total&4095U)){std::fprintf(stderr,"[indirect_sync] total=%llu\n",static_cast<unsigned long long>(total));for(const auto& [k,n]:seen)std::fprintf(stderr,"[indirect_sync]   %llu %s\n",static_cast<unsigned long long>(n),k.c_str());}
            }
            // 副本放堆積：GraphicsDraw 約 62 KB，放在堆疊會讓每次繪製的框架都多出這段空間。
            auto resolved=std::make_unique<GraphicsDraw>(original);resolved->indirect={};resolved->indirect_offset=0;resolved->count=values[0];resolved->instances=values[1];resolved->start=values[2];
            if(original.indexed){resolved->base_vertex=static_cast<std::int32_t>(values[3]);resolved->start_instance=values[4];}else resolved->start_instance=values[3];
            graphics_draw(*resolved);return;
        }
    }
    std::unique_ptr<GraphicsDraw> raster;
    if(vertex_cull){
        // 沿用 SO 的 VS 直通圖元流程：擷取頂點結果、依原 topology 組圖元，再在光柵化前剔除。
        // 常數零平面在建立路徑時已證明不會剔除，仍走原本的單一頂點階段。
        raster=std::make_unique<GraphicsDraw>(original);raster->stages.edit(2).shader=original.stages[0].shader;
    }
    if(metal_stream_output_gpu_enabled() && original.stages[2].shader && !original.stages[2].shader->stream_output.empty() &&
       original.stages[2].shader->stage==0 && original.stages[2].shader->rasterized_stream!=UINT32_MAX &&
       !original.stages[3].shader && !original.stages[4].shader &&
       std::none_of(original.stream_targets.begin(),original.stream_targets.end(),[](const auto& target){return bool(target);}) &&
       (original.depth.resource || std::any_of(original.targets.begin(),original.targets.end(),[](const auto& target){return bool(target.resource);}))){
        // SO 簽章沒有可執行的 GS；未綁定 SO buffer 時直接使用目前 VS 光柵化。
        // 保留原始 draw 供診斷，並維持既有 SO 所需圖元統計。
        raster=std::make_unique<GraphicsDraw>(original);raster->stages.reset(2);
    }
    const auto& d=raster?*raster:original;
    if(d.mesh?!d.indirect && (!d.mesh_groups[0] || !d.mesh_groups[1] || !d.mesh_groups[2]):!d.indirect && (!d.count || !d.instances)){
        if(static const bool trace=std::getenv("X64ARM_TRACE_GRAPHICS_ERRORS")!=nullptr;trace){static std::uint64_t seen{};
            ++seen;if((seen&(seen-1))==0)std::fprintf(stderr,"[graphics] 略過零元素的繪製 mesh=%d count=%u instances=%u 輸入=%zu 累計=%llu\n",d.mesh?1:0,d.count,d.instances,d.layout.size(),static_cast<unsigned long long>(seen));}
        return;
    }
    // D3D11 沒有綁定頂點著色器時，執行階段捨棄這次繪製（只有除錯層報錯），不終止程式；
    // 常見於程式建立著色器失敗後仍照常送出繪製。這裡同樣略過，避免整個程序以內部錯誤結束。
    if(!d.stages[0].shader){
        static const bool trace=std::getenv("X64ARM_TRACE_GRAPHICS_ERRORS")!=nullptr;
        if(trace)std::fprintf(stderr,"[graphics] 略過沒有頂點著色器的繪製\n");
        return;
    }
    if constexpr(!prepare){draw_reuse_=metal_draw_reuse();if(draw_reuse_ && !raster && graphics_draw_reuse(d,phase,timing_start))return;}
    const auto* const inputs=prepare?nullptr:pipeline_inputs(d);
    {
        // D3D 規則的寬容處理，以修正後的副本重入（只有少數繪製，電馭判客 Benchmark 每秒約十餘次；原本拋錯會中止整次
        // ExecuteCommandLists 的其餘命令）：(1) 雙來源混色時只有 RT0 有效，RT1～7 忽略；(2) 輸入佈局引用未綁定的
        // 頂點緩衝時讀到 0，改綁全零緩衝、stride 0；(3) 頂點著色器要的輸入不在佈局裡（只有除錯層會報錯，繪製照常），同樣讀到 0。
        const bool dual=[&]{if(!d.stages[1].shader || d.blend.empty() || !metal_word(d.blend,8))return false;for(const auto offset:{12U,16U,24U,28U}){const auto factor=metal_word(d.blend,offset);if(factor>=16 && factor<=19)return true;}return false;}();
        // 對照開關：X64ARM_METAL_DUAL_SOURCE_LENIENT=0、X64ARM_METAL_ZERO_VERTEX=0 恢復拋錯。
        static const bool lenient_dual=[] {const auto* value=std::getenv("X64ARM_METAL_DUAL_SOURCE_LENIENT");return !value || std::string_view(value)!="0";}();
        // 診斷：=skip 時多綁目標的雙來源繪製整個略過（其餘命令照常），用來判斷過曝是否來自這些繪製。
        static const bool skip_dual=[] {const auto* value=std::getenv("X64ARM_METAL_DUAL_SOURCE_LENIENT");return value && std::string_view(value)=="skip";}();
        static const bool zero_vertex=[] {const auto* value=std::getenv("X64ARM_METAL_ZERO_VERTEX");return !value || std::string_view(value)!="0";}();
        const bool extra_targets=lenient_dual && dual && std::any_of(d.targets.begin()+1,d.targets.end(),[](const auto& view){return bool(view.resource);});
        std::uint32_t unbound=0;std::vector<GraphicsElement> missing;
        if(zero_vertex && inputs)for(auto mask=inputs->slots;mask;mask&=mask-1){
            const auto slot=static_cast<unsigned>(std::countr_zero(mask));
            if(!d.vertices[slot].resource)unbound|=1U<<slot;
        }
        else if(zero_vertex)for(const auto& input:d.stages[0].shader->inputs){
            const auto it=std::find_if(d.layout.begin(),d.layout.end(),[&](const auto& e){return metal_semantic_equal(e.semantic,input.semantic) && e.index==input.index;});
            if(it!=d.layout.end() && it->slot<32 && !d.vertices[it->slot].resource)unbound|=1U<<it->slot;
            // DXGI 格式：R32G32B32A32 的 FLOAT／UINT／SINT，須與著色器宣告的型別相容。
            if(it==d.layout.end())missing.push_back({input.semantic,input.index,input.component==1?3U:input.component==2?4U:2U,0,0,0,0});
        }
        // 診斷：X64ARM_TRACE_DUAL_SOURCE=1 列出多綁目標的雙來源繪製（著色器內容雜湊、RT0 混色因子、各目標格式），每組只列一次。
        static const bool trace_dual=std::getenv("X64ARM_TRACE_DUAL_SOURCE")!=nullptr;
        if(extra_targets && trace_dual){
            static std::set<std::pair<std::uint64_t,std::uint64_t>> seen;
            const auto vs=metal_as<MetalShader>(*d.stages[0].shader).content_key,ps=metal_as<MetalShader>(*d.stages[1].shader).content_key;
            if(seen.emplace(vs,ps).second){
                std::fprintf(stderr,"[dual_source] vs=%016llx ps=%016llx enable=%u src=%u dst=%u op=%u srcA=%u dstA=%u opA=%u formats=",static_cast<unsigned long long>(vs),static_cast<unsigned long long>(ps),
                    metal_word(d.blend,8),metal_word(d.blend,12),metal_word(d.blend,16),metal_word(d.blend,20),metal_word(d.blend,24),metal_word(d.blend,28),metal_word(d.blend,32));
                for(const auto& view:d.targets)std::fprintf(stderr,"%u,",view.resource?view.resource->desc.format:0U);
                std::fprintf(stderr," independent=%u rt1_enable=%u rt1_src=%u rt1_dst=%u\n",metal_word(d.blend,4),metal_word(d.blend,40),metal_word(d.blend,44),metal_word(d.blend,48));
            }
        }
        if(extra_targets && skip_dual)return;
        if(extra_targets || unbound || !missing.empty()){
            if constexpr(prepare)return;
            auto fixed=std::make_unique<GraphicsDraw>(d);
            if(extra_targets)for(unsigned i=1;i<fixed->targets.size();++i)fixed->targets[i]={};
            if(unbound || !missing.empty()){
                if(!zero_vertices_){GraphicsResourceDesc zero;zero.dimension=1;zero.width=4096;zero.bind=1;zero_vertices_=graphics_resource(zero);}
                for(unsigned slot=0;slot<32;++slot)if(unbound&(1U<<slot))fixed->vertices[slot]=GraphicsVertexBuffer{zero_vertices_,0,0};
                // 缺少的輸入接到一個佈局與緩衝都沒用到的槽。
                for(auto& element:missing){
                    unsigned slot=31;
                    while(slot && (fixed->vertices[slot].resource || std::any_of(fixed->layout.begin(),fixed->layout.end(),[&](const auto& e){return e.slot==slot;})))--slot;
                    element.slot=slot;fixed->vertices[slot]=GraphicsVertexBuffer{zero_vertices_,0,0};fixed->layout.push_back(std::move(element));
                }
                if(!missing.empty()){
                    fixed->pipeline_serial=0;
                    fixed->pipeline_layout_serial=0;
                }
            }
            graphics_draw(*fixed);return;
        }
    }const bool tessellated=bool(d.stages[3].shader || d.stages[4].shader);
    if(tessellated && (!d.stages[3].shader || !d.stages[4].shader))throw std::invalid_argument("細分繪製缺少 HS 或 DS");
    const bool streaming=d.stages[2].shader && !d.stages[2].shader->stream_output.empty();
    const bool stream_only=streaming && (d.stages[2].shader->rasterized_stream==UINT32_MAX || (!d.depth.resource && std::none_of(d.targets.begin(),d.targets.end(),[](const auto& v){return bool(v.resource);})));
    const bool isoline=tessellated && metal_as<const MetalShader>(*d.stages[3].shader).isoline;
    // mesh 繪製的圖元種類來自 MS 的輸出拓撲（1 線→線列、其餘→三角形列）。
    const auto raster_topology=d.mesh?(d.stages[0].shader->mesh_info[2]==1?2U:4U):isoline?2U:tessellated?4U:d.stages[2].shader && d.stages[2].shader->stage==2?[&]{const auto& shader=metal_as<MetalShader>(*d.stages[2].shader);return shader.geometry_output==1?1U:shader.geometry_output==3?2U:4U;}():d.topology;
    // render pass 與附件格式先建立（快速管線鍵要用）；其餘管線描述與頂點描述只在繪製計畫未命中時組。
    MetalPipelineSpec desc;desc.sampleCount=1;
    MetalPassSpec pass;unsigned width=0,height=0,layers=0,sample_count=0;bool center_samples=false;
    const auto sample_pattern=[&](const GraphicsResourceDesc& resource){
        const bool center=resource.samples>1 && resource.sample_quality==UINT32_MAX-1U;
        if(sample_count && (sample_count!=resource.samples || center_samples!=center))throw std::invalid_argument("Render-target／depth 的取樣數與品質模式不相容");
        sample_count=resource.samples;center_samples=center;
    };
    const auto target_extent=[&](unsigned w,unsigned h){width=width?std::min(width,w):w;height=height?std::min(height,h):h;};
    // 各 view 層數不同時取最小值：超出較短 view 的層 D3D 視為捨棄，Metal 的 renderTargetArrayLength 也不得超過任一 attachment。
    const auto target_layers=[&](unsigned count){if(!count)throw std::invalid_argument("Render-target／depth view 沒有層");layers=layers?std::min(layers,count):count;};
    for(const auto& target:d.targets)if(target.resource)sample_pattern(target.resource->desc);
    if(d.depth.resource)sample_pattern(d.depth.resource->desc);
    if(sample_count>1){
        std::array<MTLSamplePosition,8> positions{};
        if(center_samples)std::fill_n(positions.begin(),sample_count,MTLSamplePosition{0.5F,0.5F});
        else [device_ getDefaultSamplePositions:positions.data() count:sample_count];
        pass.setSamplePositions(positions.data(),sample_count);
    }
    for(unsigned i=0;i<8;++i)if(d.targets[i].resource){const auto& v=d.targets[i];const auto target=metal_render_target(v);target_layers(target.layers);auto texture=target.texture;desc.colorAttachments[i].pixelFormat=texture.pixelFormat;desc.sampleCount=texture.sampleCount;metal_attach_target(pass.colorAttachments[i],target);pass.colorAttachments[i].loadAction=MTLLoadActionLoad;pass.colorAttachments[i].storeAction=MTLStoreActionStore;target_extent(std::max(1U,v.resource->desc.width>>v.level),std::max(1U,v.resource->desc.height>>v.level));if constexpr(!prepare)graphics_pending_.push_back(v.resource);
    }
    if(d.depth.resource){const auto target=metal_render_target(d.depth);target_layers(target.layers);auto texture=target.texture;desc.depthAttachmentPixelFormat=texture.pixelFormat;metal_attach_target(pass.depthAttachment,target);pass.depthAttachment.loadAction=MTLLoadActionLoad;pass.depthAttachment.storeAction=MTLStoreActionStore;target_extent(std::max(1U,d.depth.resource->desc.width>>d.depth.level),std::max(1U,d.depth.resource->desc.height>>d.depth.level));desc.sampleCount=texture.sampleCount;if constexpr(!prepare)graphics_pending_.push_back(d.depth.resource);if(texture.pixelFormat==MTLPixelFormatDepth32Float_Stencil8){desc.stencilAttachmentPixelFormat=texture.pixelFormat;metal_attach_target(pass.stencilAttachment,target);pass.stencilAttachment.loadAction=MTLLoadActionLoad;pass.stencilAttachment.storeAction=MTLStoreActionStore;}}
    if constexpr(!prepare)if(d.visibility){pass.visibilityResultBuffer=metal_resource(d.visibility).buffer;graphics_pending_.push_back(d.visibility);}
    // 沒有附件、只寫 UAV 的繪製以視埠決定大小；寫入者不限像素著色器（例如以 GS 擷取頂點、不需要光柵化輸出的管線）。
    const auto writes_unordered=[&](const auto& stage){return stage.shader && std::any_of(stage.unordered.begin(),stage.unordered.end(),[](const auto& view){return bool(view.resource);});};
    if((!width || !height) && std::any_of(d.stages.begin(),d.stages.end(),writes_unordered)){for(const auto& viewport:d.viewports){width=std::max(width,static_cast<unsigned>(std::max(0.0F,std::ceil(viewport[0]+viewport[2]))));height=std::max(height,static_cast<unsigned>(std::max(0.0F,std::ceil(viewport[1]+viewport[3]))));}pass.renderTargetWidth=width;pass.renderTargetHeight=height;pass.defaultRasterSampleCount=1;}
    // D3D 未綁定 DSV 時忽略 SV_Depth；Metal 仍要求匹配的 attachment。只有 UAV 輸出的繪製要先由視埠決定大小（上一行）才能補。
    // 私有暫存深度不測試、不寫入、不保存，且不暴露給客體。
    if(!d.depth.resource && width && height && d.stages[1].shader && metal_as<MetalShader>(*d.stages[1].shader).writes_depth){
        if constexpr(prepare)return;
        const std::array<unsigned,4> size{width,height,static_cast<unsigned>(desc.sampleCount),std::max(1U,layers)};
        auto found=discard_depth_.find(size);if(found==discard_depth_.end()){if(discard_depth_.size()>=8)discard_depth_.clear();GraphicsResourceDesc resource;resource.dimension=3;resource.width=width;resource.height=height;resource.format=40;resource.bind=0x40;resource.samples=size[2];resource.layers=size[3];found=discard_depth_.emplace(size,graphics_resource(resource)).first;}
        auto texture=metal_resource(found->second).texture;desc.depthAttachmentPixelFormat=texture.pixelFormat;pass.depthAttachment.texture=texture;pass.depthAttachment.loadAction=MTLLoadActionDontCare;pass.depthAttachment.storeAction=MTLStoreActionDontCare;graphics_pending_.push_back(found->second);
    }
    // 診斷：X64ARM_TRACE_METAL_VIEWPORTS=1 時列出每種「附件尺寸＋viewport＋scissor」組合第一次出現的時間點，用來核對視口與附件是否一致。
    {static const bool trace_viewports=std::getenv("X64ARM_TRACE_METAL_VIEWPORTS")!=nullptr;
        if(!prepare && trace_viewports){static std::set<std::array<float,10>> seen;std::array<float,10> tuple{static_cast<float>(width),static_cast<float>(height),static_cast<float>(desc.sampleCount),static_cast<float>(d.viewports.size())};
            if(!d.viewports.empty()){tuple[4]=d.viewports[0][0];tuple[5]=d.viewports[0][1];tuple[6]=d.viewports[0][2];tuple[7]=d.viewports[0][3];}
            if(!d.scissors.empty()){tuple[8]=static_cast<float>(d.scissors[0][2]);tuple[9]=static_cast<float>(d.scissors[0][3]);}
            if(seen.size()<256 && seen.insert(tuple).second)std::fprintf(stderr,"[metal_viewport] target=%.0fx%.0f samples=%.0f count=%.0f viewport=%.1f,%.1f,%.1f,%.1f scissor_br=%.0f,%.0f tess=%d gs=%d\n",tuple[0],tuple[1],tuple[2],tuple[3],tuple[4],tuple[5],tuple[6],tuple[7],tuple[8],tuple[9],d.stages[3].shader?1:0,d.stages[2].shader?1:0);}}
    // D3D12 PSO 與 D3D11 不可變狀態共用快速鍵，另比對實際附件格式、取樣數、圖元類別及頂點跨距。
    // 未命中仍以完整鍵查找或建立。
    // 細分與幾何路徑需要完整鍵，不走快速鍵。命中時也沿用繪製計畫（MetalFastPipeline），略過著色器解析、混色／頂點描述重建與頂點槽位指派；
    // 開關見 metal_fast_pipeline_key／metal_fast_draw_plan。
    const bool immutable_d3d11=metal_d3d11_fast_pipeline() && d.pipeline_layout_serial && (d.blend.empty() || d.pipeline_blend_serial);
    const bool fast=metal_fast_pipeline_key() && (d.pipeline_serial || immutable_d3d11) &&
        !tessellated && !d.stages[2].shader && !d.mesh;
    MetalFastPipelineKey fast_key;id<MTLRenderPipelineState> pipeline=nil;const MetalFastPipeline* plan=nullptr;
    if(fast){
        fast_key.serial=d.pipeline_serial;
        if(!fast_key.serial){
            fast_key.serial=metal_as<const MetalShader>(*d.stages[0].shader).serial;
            fast_key.layout_serial=d.pipeline_layout_serial;
            fast_key.blend_serial=d.pipeline_blend_serial;
            if(d.stages[1].shader)fast_key.pixel_serial=metal_as<const MetalShader>(*d.stages[1].shader).serial;
        }
        for(unsigned i=0;i<fast_key.colors.size();++i)fast_key.colors[i]=static_cast<std::uint32_t>(desc.colorAttachments[i].pixelFormat);
        fast_key.depth=static_cast<std::uint32_t>(desc.depthAttachmentPixelFormat);fast_key.stencil=static_cast<std::uint32_t>(desc.stencilAttachmentPixelFormat);
        fast_key.samples=static_cast<std::uint32_t>(desc.sampleCount);fast_key.topology=raster_topology;fast_key.alpha={d.alpha_function,d.alpha_reference};
        for(const auto& e:d.layout)if(e.slot<fast_key.strides.size())fast_key.strides[e.slot]=d.vertices[e.slot].stride;
        if(const auto found=fast_pipelines_.find(fast_key);found!=fast_pipelines_.end()){if(metal_fast_draw_plan())plan=&found->second;else pipeline=found->second.pipeline;}
    }
    if constexpr(prepare)if(plan || pipeline || !width || !height)return;
    // PS 輸入對齊（見 metal_link_fragment）；X64ARM_METAL_LINK_FRAGMENT=0 關閉（對照用），X64ARM_TRACE_FRAGMENT_LINK=1 印出產生的變體。
    // producer：前一階段實際的 MSL。細分繪製的 DS 要在細分管線建立時才和 HS 一起翻譯（d.stages[4] 的物件此時沒有原始碼），
    // 因此細分繪製在 graphics_tessellation 之後以管線內翻譯好的 DS 呼叫；其餘繪製在這裡呼叫。
    static const bool link_fragment=[] {const auto* value=std::getenv("X64ARM_METAL_LINK_FRAGMENT");return !value || std::string_view(value)!="0";}();
    const auto link_pixel=[&](const MetalShader& raster){
        if(!link_fragment || !d.stages[1].shader)return;
        auto& pixel=metal_as<MetalShader>(*d.stages[1].shader);
        if(desc.fragmentFunction!=pixel.function)return;
        // 前一階段的實際輸出：真正的 GS 用它的反射（展開的繪製函式依反射完整產生）；GS 槽位放的是 VS 位元組碼（串流輸出的直通，stage 0）時，
        // 直通程式的輸出等於繪製所用 VS 的輸出；其餘情況解析 VS／DS 的 MSL 輸出結構。
        const bool geometry_stage=d.stages[2].shader && raster.stage==2;
        const auto& producer_shader=d.stages[2].shader && !geometry_stage?metal_as<const MetalShader>(*d.stages[0].shader):raster;
        // 對齊結果依前一階段快取（序號 0 的臨時著色器不快取）；X64ARM_METAL_LINK_CACHE=0 每次重新解析（對照用）。
        static const bool link_cache=[] {const auto* value=std::getenv("X64ARM_METAL_LINK_CACHE");return !value || std::string_view(value)!="0";}();
        const auto producer_key=producer_shader.serial*2+(geometry_stage?1U:0U);const bool cacheable=link_cache && producer_shader.serial;
        if(cacheable)if(const auto cached=pixel.linked_by_producer.find(producer_key);cached!=pixel.linked_by_producer.end()){if(cached->second)desc.fragmentFunction=cached->second;return;}
        if constexpr(prepare)if(const auto it=pixel.link_waiting.find(producer_key);it!=pixel.link_waiting.end() && !metal_library_done(it->second)){
            if(warming_)warm_variant_=it->second;
            desc.fragmentFunction=nil;return; // 這個組合的變體還在背景編譯，不重新解析原文
        }
        const auto remember=[&](id<MTLFunction> value){if(cacheable){if(pixel.linked_by_producer.size()>=256)pixel.linked_by_producer.clear();pixel.linked_by_producer[producer_key]=value;}};
        const auto producer_text=producer_shader.text();
        const auto produced=geometry_stage?std::optional<std::vector<MetalVarying>>{}:metal_struct_outputs(producer_text,producer_shader.stage,producer_shader.signature_outputs);
        // 前一階段的輸出無從得知（沒有原始碼也沒有反射）時不做對齊，避免把 PS 輸入全部當成缺少而補 0。
        if(!produced && producer_text.empty() && producer_shader.output_varyings.empty()){remember(nil);return;}
        std::string link_key;const auto linked=metal_link_fragment(pixel.text(),produced?*produced:producer_shader.output_varyings,producer_shader.signature_outputs,pixel.signature_inputs,link_key);
        if(linked.empty()){remember(nil);return;}
        auto& function=pixel.linked_functions[link_key];
        if(!function && std::getenv("X64ARM_TRACE_FRAGMENT_LINK")){
            std::string outputs;for(const auto& v:produced?*produced:producer_shader.output_varyings)outputs+=v.name+"/"+std::to_string(v.components)+" ";
            std::fprintf(stderr,"[fragment-link] ps=%llu raster_stage=%u key=%s producer=%s\n",static_cast<unsigned long long>(pixel.serial),raster.stage,link_key.c_str(),outputs.c_str());
        }
        if(!function){
            const auto variant_key="link:"+link_key;
            function=shader_variant<prepare>(pixel,variant_key,"fragment_link_compile","PS 輸入對齊",[&]{return linked;});
            if constexpr(prepare)if(!function){
                if(cacheable)if(const auto it=pixel.variants.find(variant_key);it!=pixel.variants.end())pixel.link_waiting[producer_key]=it->second;
                desc.fragmentFunction=nil;return;
            }
            pixel.link_waiting.erase(producer_key);
        }
        desc.fragmentFunction=function;remember(function);
    };
    std::array<int,32> slots;slots.fill(-1);std::vector<std::array<std::uint32_t,3>> shifted;MetalVertexSpec vertex;bool layered=false; // shifted：Metal buffer index、D3D slot、額外 offset。
    if(plan){
        pipeline=plan->pipeline;slots=plan->slots;shifted=plan->shifted;layered=plan->layered;
        for(unsigned i=0;i<32;++i)if(slots[i]>=0 && !d.vertices[i].resource)throw std::invalid_argument("頂點緩衝區未綁定");
    }else{
    phase.next("draw_shaders");
    // 這筆繪製的各階段先一起升級再逐一等待，VS 與 PS 才會同時編譯。
    if constexpr(!prepare)for(const auto& stage:d.stages)if(const auto* metal=metal_cast<const MetalShader>(stage.shader.get()))metal_urge_library(metal->pending);
    for(const auto& stage:d.stages)if(stage.shader)if(auto* metal=metal_cast<MetalShader>(stage.shader.get())){
        if constexpr(prepare)metal_resolve_shader_pending(device_,*metal);
        else if(metal->pending && metal->stage<=1 && metal_pipeline_during_shader_wait()){
            __block std::size_t from=0;__block bool traced=false;
            struct Scope {MetalGl& self;~Scope(){MetalCommandThread::compiling(self,false);}} scope{*this};
            metal_resolve_shader(device_,*metal,^{
                if(!traced)metal_pipeline_trace("shader_wait");
                traced=true;MetalCommandThread::compiling(*this,true);
                from=prepare_queued_pipelines(metal,from);
            });
        }
        else metal_resolve_shader(device_,*metal);
    }
    desc.vertexFunction=metal_as<MetalShader>(*d.stages[0].shader).function;desc.fragmentFunction=d.stages[1].shader?metal_as<MetalShader>(*d.stages[1].shader).function:nil;desc.alphaToCoverageEnabled=!d.blend.empty() && metal_word(d.blend,0);
    if(d.alpha_function && d.alpha_function!=8){
        if(d.alpha_function>8 || !d.stages[1].shader)throw std::invalid_argument("Alpha test 需要有效比較函數及像素著色器");
        auto& shader=metal_as<MetalShader>(*d.stages[1].shader);const unsigned key=d.alpha_function*256+(d.alpha_reference&255);
        auto& function=shader.alpha_functions[key];
        if(!function){
            std::smatch color;const std::regex declaration(R"((?:float|half)4\s+(\w+)\s*\[\[\s*color\s*\(\s*0\s*\)\s*\]\])");
            auto source=shader.text();
            if(!std::regex_search(std::as_const(source),color,declaration))throw std::invalid_argument("Alpha test 找不到 RT0 輸出");
            const std::string target=color[1].str();const auto begin=source.find("fragment ");const auto opening=source.find('{',begin);if(begin==source.npos || opening==source.npos)throw std::invalid_argument("Alpha test 找不到像素入口");
            unsigned depth=1;std::size_t closing=opening+1;for(;closing<source.size() && depth;++closing){if(source[closing]=='{')++depth;else if(source[closing]=='}')--depth;}if(depth)throw std::invalid_argument("Alpha test 像素入口不完整");
            const std::regex returns(R"(return\s+(\w+)\s*;)");auto body=source.substr(opening,closing-opening);if(!std::regex_search(body,returns))throw std::invalid_argument("Alpha test 找不到像素回傳");
            constexpr const char* comparisons[]{"","","<","==","<=",">","!=",">="};
            const std::string condition=d.alpha_function==1?"true":"!($1."+target+".a "+comparisons[d.alpha_function]+" ("+std::to_string(d.alpha_reference&255)+".0f/255.0f))";
            body=std::regex_replace(body,returns,"if ("+condition+") discard_fragment(); return $1;");source.replace(opening,closing-opening,body);source=std::regex_replace(source,std::regex(R"(\[\[early_fragment_tests\]\])"),"");
            MetalStallScope alpha_timing("alpha_test_compile",shader.serial,1);
            NSError* error=nil;auto options=metal_d3d_compile_options(shader.modern_math);auto library=metal_library_with_source(device_,source,options,&error);
            if(!library)throw std::invalid_argument("Metal Alpha test 編譯失敗："+std::string(error.localizedDescription.UTF8String));function=[library newFunctionWithName:@"xlatMtlMain"];if(!function)throw std::invalid_argument("Metal Alpha test 沒有入口");
        }
        desc.fragmentFunction=function;
    }
    const auto& raster_shader=metal_as<MetalShader>(*d.stages[tessellated?4:d.stages[2].shader?2:0].shader);
    phase.next("draw_link");
    if(!tessellated)link_pixel(raster_shader);
    phase.next("draw_descriptor");
    if constexpr(prepare)if(!desc.vertexFunction || (d.stages[1].shader && !desc.fragmentFunction))return;
    desc.inputPrimitiveTopology=metal_primitive_class(raster_topology);
    if(auto& shader=metal_as<MetalShader>(*d.stages[0].shader);shader.plain_function && !tessellated && !d.stages[2].shader && !d.mesh){
        // function 已不含點大小；只有畫點時需要原本的版本。
        if(raster_topology==1){
            if(!shader.point_function){
                if constexpr(prepare)return;
                MetalStallScope point_timing("point_compile",shader.serial,0);
                NSError* error=nil;auto library=metal_library_with_source(device_,shader.text(),metal_d3d_compile_options(shader.modern_math),&error);
                if(!library)throw std::invalid_argument("Metal 點圖元著色器編譯失敗："+std::string(error.localizedDescription.UTF8String));
                shader.point_function=[library newFunctionWithName:shader.function.name];
                if(!shader.point_function)throw std::invalid_argument("Metal 點圖元著色器沒有入口");
            }
            desc.vertexFunction=shader.point_function;
        }
    }else if(!tessellated && !d.stages[2].shader && !d.mesh && raster_topology!=1){
        // 原始碼在著色器建立後不變；同時保存「不需替換」的結果，避免每次 draw 掃描。
        // 關閉快取僅供同一引擎二進位的效能與畫面 A/B 比對。
        static const bool cache_analysis=[] {const auto* value=std::getenv("X64ARM_METAL_SHADER_ANALYSIS_CACHE");return !value || std::string_view(value)!="0";}();
        if(!cache_analysis || !shader.non_point_checked){
            const auto text=shader.text();const auto source=metal_nonpoint_source(text);
            if(source!=text && !shader.non_point_function){
                if constexpr(prepare)return;
                MetalStallScope nonpoint_timing("nonpoint_compile",shader.serial,0);
                NSError* error=nil;auto options=metal_d3d_compile_options(shader.modern_math);
                auto library=metal_library_with_source(device_,source,options,&error);
                if(!library)throw std::invalid_argument("Metal 非點圖元著色器編譯失敗："+std::string(error.localizedDescription.UTF8String));
                shader.non_point_function=[library newFunctionWithName:@"xlatMtlMain"];
                if(!shader.non_point_function)throw std::invalid_argument("Metal 非點圖元著色器沒有入口");
            }
            shader.non_point_checked=true;
        }
        if(shader.non_point_function)desc.vertexFunction=shader.non_point_function;
    }
    layered=std::any_of(raster_shader.output_varyings.begin(),raster_shader.output_varyings.end(),[](const auto& v){return v.system==NAME_RENDER_TARGET_ARRAY_INDEX;});
    // 雙來源混色只作用於 RT0。命令列表可能仍綁著管線沒有宣告的其他 render target（例如接在 G-buffer 之後的貼花），那些附件保持原內容。
    const bool dual_source=d.stages[1].shader && d.targets[0].resource && metal_dual_source_blend(d.blend);
    if(dual_source){
        // D3D 的 o1 在雙來源混色時是 RT0 的第二來源；一般模式仍是 MRT1。
        // 同一份 PS 可切換兩種 blend state，保留原入口並快取各自的實際 Metal function。
        auto& shader=metal_as<MetalShader>(*d.stages[1].shader);
        if(!shader.dual_source_function){
            shader.dual_source_function=shader_variant<prepare>(shader,"dual","dual_source_compile","雙來源著色器",[&]{
                auto source=metal_dual_source(shader.text());if(source.empty())throw std::invalid_argument("雙來源混色缺少像素著色器 o1");return source;});
            if constexpr(prepare)if(!shader.dual_source_function)return;
        }
        desc.fragmentFunction=shader.dual_source_function;
    }
    for(unsigned i=0;i<8;++i)if(d.targets[i].resource){
        if(!d.blend.empty()){const auto off=8+32*(metal_word(d.blend,4)?i:0);auto& a=desc.colorAttachments[i];a.blendingEnabled=metal_word(d.blend,off) && !metal_integer_color_format(a.pixelFormat);if(a.blendingEnabled){a.sourceRGBBlendFactor=metal_d3d_blend(metal_word(d.blend,off+4));a.destinationRGBBlendFactor=metal_d3d_blend(metal_word(d.blend,off+8));a.rgbBlendOperation=static_cast<MTLBlendOperation>(metal_word(d.blend,off+12)-1);a.sourceAlphaBlendFactor=metal_d3d_blend(metal_word(d.blend,off+16));a.destinationAlphaBlendFactor=metal_d3d_blend(metal_word(d.blend,off+20));a.alphaBlendOperation=static_cast<MTLBlendOperation>(metal_word(d.blend,off+24)-1);}const auto mask=d.blend[off+28];a.writeMask=static_cast<MTLColorWriteMask>(((mask&1)?MTLColorWriteMaskRed:0)|((mask&2)?MTLColorWriteMaskGreen:0)|((mask&4)?MTLColorWriteMaskBlue:0)|((mask&8)?MTLColorWriteMaskAlpha:0));}}
    if(!d.stages[1].shader || metal_as<const MetalShader>(*d.stages[1].shader).depth24_only)for(unsigned i=0;i<8;++i)desc.colorAttachments[i].writeMask=MTLColorWriteMaskNone;
    if(dual_source)for(unsigned i=1;i<8;++i){desc.colorAttachments[i].blendingEnabled=NO;desc.colorAttachments[i].writeMask=MTLColorWriteMaskNone;}
    // 已占用的 Metal buffer index：指派只查詢 0–30，用位元遮罩代替每次繪製配置的 std::set。
    struct {std::uint64_t bits{};void insert(unsigned v){if(v<64)bits|=std::uint64_t{1}<<v;}bool contains(unsigned v)const{return v<64 && ((bits>>v)&1U);}} occupied;
    for(const auto& b:d.stages[0].shader->bindings)if(b.type==0 || b.type==3 || b.type==4 || (b.type>=6 && b.type<=16)){occupied.insert(b.native_slot);if(b.counter_slot!=UINT32_MAX)occupied.insert(b.counter_slot);}const auto views_slot=metal_as<MetalShader>(*d.stages[0].shader).buffer_views_slot;if(views_slot!=UINT32_MAX)occupied.insert(views_slot);const auto sizes_slot=metal_as<MetalShader>(*d.stages[0].shader).buffer_sizes_slot;if(sizes_slot!=UINT32_MAX)occupied.insert(sizes_slot);int next=30;
    std::uint32_t input_attributes=0;const auto first_use=[&](unsigned attribute){const auto bit=1U<<attribute;const bool fresh=!(input_attributes&bit);input_attributes|=bit;return fresh;};std::vector<std::array<std::uint32_t,4>> fetched; // attribute、D3D slot、offset、大小。
    std::uint32_t constant_slots=0; // 步進率 0 的逐實例資料：所有實例共用同一筆，對應 Metal 常數步進。
    // 以 VS 原始碼實際宣告的類別判斷（不依賴轉譯器回報的輸入型別；D3D9 舊路徑沒有填）：轉成 metal_vertex_format_for_component 的
    // component（0 浮點、1 無號、2 有號；9＝宣告找不到，不處理）。
    std::array<std::uint8_t,32> input_components{};input_components.fill(9);
    if(auto* vertex_shader=metal_cast<MetalShader>(d.stages[0].shader.get())){
        if(!vertex_shader->attribute_kinds_known){vertex_shader->attribute_kinds=metal_attribute_kinds(vertex_shader->text());vertex_shader->attribute_kinds_known=true;}
        // 只處理宣告為整數的輸入（DXBC 的整數暫存器讀浮點或另一號性格式）；宣告為浮點者維持原本的格式對應，不改既有行為（D3D9 的 UBYTE4 等）。
        for(unsigned i=0;i<32;++i){const auto kind=vertex_shader->attribute_kinds[i];if(kind==1 || kind==2)input_components[i]=kind;}
    }
    std::array<std::uint8_t,32> input_declared{};bool input_variant=false; // 要由著色器變體改用格式類別宣告的 attribute（1 無號、2 有號、3 浮點）。
    const auto add_input=[&](std::uint32_t attribute,const GraphicsElement& e){
        if(e.slot>=32 || !d.vertices[e.slot].resource)throw std::invalid_argument("頂點緩衝區未綁定");if(slots[e.slot]<0){while(next>=0 && occupied.contains(static_cast<unsigned>(next)))--next;if(next<0)throw std::invalid_argument("Metal 頂點與常數 buffer binding 配額不足");slots[e.slot]=next--;}
        const auto s=static_cast<unsigned>(slots[e.slot]);unsigned declared=0;vertex.attributes[attribute].format=metal_vertex_format_for_component(metal_vertex_format(e.format),attribute<32?input_components[attribute]:3U,declared);if(declared && attribute<32){input_declared[attribute]=static_cast<std::uint8_t>(declared);input_variant=true;}vertex.attributes[attribute].offset=e.offset;vertex.attributes[attribute].bufferIndex=s;vertex.layouts[s].stride=d.vertices[e.slot].stride;vertex.layouts[s].stepFunction=e.classification?MTLVertexStepFunctionPerInstance:MTLVertexStepFunctionPerVertex;vertex.layouts[s].stepRate=e.classification?std::max(1U,e.step):1;if(e.classification && !e.step)constant_slots|=1U<<e.slot;
        fetched.push_back({attribute,e.slot,e.offset,graphics_format_bytes(e.format)});
    };
    // PSO 的頂點輸入解析（pipeline_inputs）可用時直接取對應的佈局項；否則逐項比對語意並檢查 attribute。
    if(inputs)for(const auto& [attribute,index]:inputs->inputs)add_input(attribute,d.layout[index]);
    else for(const auto& input:d.stages[0].shader->inputs){if(input.attribute>=31 || !first_use(input.attribute))throw std::invalid_argument("Metal 頂點 attribute 位置越界或重複");auto it=std::find_if(d.layout.begin(),d.layout.end(),[&](const auto& e){return metal_semantic_equal(e.semantic,input.semantic) && e.index==input.index;});if(it==d.layout.end())throw std::invalid_argument("頂點 layout 缺少 semantic："+input.semantic);add_input(input.attribute,*it);}
    if(input_variant){
        // 同一份 VS 可搭配不同版面：各組合的變體各編譯一次。底稿沿用目前選定的函式（一般或非點圖元來源）。
        auto& shader=metal_as<MetalShader>(*d.stages[0].shader);
        const bool non_point=(shader.non_point_function && desc.vertexFunction==shader.non_point_function) ||
                             (shader.plain_function && desc.vertexFunction==shader.function);
        std::string key(reinterpret_cast<const char*>(input_declared.data()),input_declared.size());key.push_back(non_point?'1':'0');
        auto& function=shader.input_type_functions[key];
        if(!function){
            function=shader_variant<prepare>(shader,"input:"+key,"input_type_compile","頂點輸入型別變體",[&]{
                return metal_input_type_source(non_point?metal_nonpoint_source(shader.text()):shader.text(),input_declared);});
            if constexpr(prepare)if(!function)return;
        }
        desc.vertexFunction=function;
    }
    // D3D11 允許 stride 0（每個頂點讀同一筆；UE4 沒有頂點色的網格綁定 stride 0 的空顏色緩衝）與 offset＋大小超出 stride 的
    // attribute；Metal 頂點描述兩者都在建 pipeline 時驗證失敗並直接 abort。stride 0 改為常數步進，以 attribute 涵蓋範圍
    // （4 位元組對齊）當 stride；超出 stride 的 attribute 改綁到另一個 buffer index，offset 併入該 binding 的 buffer offset。
    // 步進率 0 的逐實例資料同樣不前進，走相同的常數步進；D3D11 的 stride 在這條路徑不參與讀取位置。
    {
        std::array<std::uint32_t,32> extent{};for(const auto& a:fetched)extent[a[1]]=std::max(extent[a[1]],a[2]+a[3]);
        for(unsigned i=0;i<32;++i)if(slots[i]>=0 && (!d.vertices[i].stride || (constant_slots>>i)&1U)){auto& layout=vertex.layouts[static_cast<unsigned>(slots[i])];layout.stepFunction=MTLVertexStepFunctionConstant;layout.stepRate=0;layout.stride=std::max(4U,(extent[i]+3U)&~3U);}
        std::array<bool,32> kept{};
        for(const auto& a:fetched){
            const auto stride=d.vertices[a[1]].stride;if(!stride || (constant_slots>>a[1])&1U || a[2]+a[3]<=stride){kept[a[1]]=true;continue;}
            auto found=std::find_if(shifted.begin(),shifted.end(),[&](const auto& b){return b[1]==a[1] && b[2]==a[2];});
            if(found==shifted.end()){
                while(next>=0 && occupied.contains(static_cast<unsigned>(next)))--next;if(next<0)throw std::invalid_argument("Metal 頂點與常數 buffer binding 配額不足");
                const auto index=static_cast<std::uint32_t>(next--);const auto source=vertex.layouts[static_cast<unsigned>(slots[a[1]])];auto& layout=vertex.layouts[index];
                layout.stride=stride;layout.stepFunction=source.stepFunction;layout.stepRate=source.stepRate;found=shifted.insert(shifted.end(),{index,a[1],a[2]});
            }
            vertex.attributes[a[0]].bufferIndex=(*found)[0];vertex.attributes[a[0]].offset=0;
        }
        // 原 binding 沒有剩下任何 attribute 時，Metal 不接受仍設 stride 的 layout：恢復為未使用。
        for(unsigned i=0;i<32;++i)if(slots[i]>=0 && !kept[i]){auto& layout=vertex.layouts[static_cast<unsigned>(slots[i])];layout.stride=0;layout.stepFunction=MTLVertexStepFunctionPerVertex;layout.stepRate=1;}
    }
    if(!d.stages[0].shader->inputs.empty())desc.vertexDescriptor=&vertex;
    }
    if(layered || layers>1)pass.renderTargetArrayLength=std::max(1U,layers);
    if(stream_only){width=height=1;}
    // 沒有任何輸出（RTV、DSV、UAV 都未綁定，或 viewport 為空）在 D3D11 合法，沒有可見效果；Metal 無法開這樣的 pass，直接略過。
    if(!width || !height){
        if(static const bool trace=std::getenv("X64ARM_TRACE_GRAPHICS_ERRORS")!=nullptr;trace){static std::uint64_t seen{};++seen;
            if((seen&(seen-1))==0 || seen%20000<4)std::fprintf(stderr,"[graphics] 略過沒有輸出目標的繪製 count=%u instances=%u indexed=%d 輸入=%zu ps=%d 管線=%llu 累計=%llu\n",d.count,d.instances,d.indexed?1:0,d.layout.size(),d.stages[1].shader?1:0,static_cast<unsigned long long>(d.pipeline_serial),static_cast<unsigned long long>(seen));}
        ++draws_;return;}
    const auto timing_prep=timing_start?metal_now_ns():0;
    // 已有完整管線時不用建立長鍵，省去每次命中的堆積配置。
    MetalPipelineKey key{!pipeline};
    if(!pipeline){
    key<<metal_as<MetalShader>(*d.stages[0].shader).serial<<':'<<(d.stages[1].shader?metal_as<MetalShader>(*d.stages[1].shader).serial:0)<<':'<<desc.sampleCount<<':'<<desc.depthAttachmentPixelFormat;
    for(unsigned i=0;i<d.targets.size();++i)key<<':'<<desc.colorAttachments[i].pixelFormat;key<<":alpha:"<<d.alpha_function<<':'<<d.alpha_reference;key<<":stencil:"<<desc.stencilAttachmentPixelFormat<<":input-topology:"<<metal_primitive_class(raster_topology);for(const auto& e:d.layout)key<<e.semantic<<':'<<e.index<<':'<<e.format<<':'<<e.slot<<':'<<e.offset<<':'<<e.classification<<':'<<e.step;{std::array<std::uint32_t,32> strides{};for(std::size_t i=0;i<strides.size();++i)strides[i]=d.vertices[i].stride;key<<':';key.raw(strides.data(),sizeof strides);}key<<':'<<d.blend.size();key.raw(d.blend.data(),d.blend.size());
    }
    MetalTessellationDraw tessellation;
    // 診斷：X64ARM_METAL_SKIP_TESSELLATION=1 略過細分繪製（畫面會缺細分的幾何），只用來估計細分造成的 render pass 拆分占多少 GPU 時間。
    static const bool skip_tessellation=[] {const auto* value=std::getenv("X64ARM_METAL_SKIP_TESSELLATION");return value && std::string_view(value)=="1";}();
    if(tessellated && skip_tessellation)return;
    phase.next("draw_expand");
    if(tessellated){
        key<<":tess:"<<metal_as<MetalShader>(*d.stages[3].shader).serial<<':'<<metal_as<MetalShader>(*d.stages[4].shader).serial<<':'<<d.topology;
        // SM5.1／DXIL 的 HS 走現代路徑（vkd3d→SPIR-V→SPIRV-Cross 的三個階段）；SM5.0 先用 HLSLcc 合成的細分 kernel，不支援時改走現代路徑。
        tessellation=metal_modern_code(metal_as<MetalShader>(*d.stages[3].shader))?graphics_modern_tessellation(d):graphics_legacy_tessellation(d,key.str());
        if(!tessellation.count){
            if(static const bool trace=std::getenv("X64ARM_TRACE_GRAPHICS_ERRORS")!=nullptr;trace){static std::uint64_t seen{};++seen;
                if((seen&(seen-1))==0)std::fprintf(stderr,"[graphics] 略過細分結果為空的繪製 count=%u indirect=%d topology=%u 累計=%llu\n",d.count,d.indirect?1:0,d.topology,static_cast<unsigned long long>(seen));}
            return;
        }
        const auto& p=*tessellation.pipeline;if(!pipeline)link_pixel(*p.stages[2]);desc.vertexFunction=p.domain;desc.vertexDescriptor=nullptr;desc.vertexDescriptorObject=p.descriptor;desc.tessellation=!p.isoline;
        if(p.isoline)key<<":isoline";else{
        desc.tessellationPartitionMode=static_cast<MTLTessellationPartitionMode>(p.settings[0]);desc.tessellationOutputWindingOrder=static_cast<MTLWinding>(p.settings[1]);desc.maxTessellationFactor=std::clamp(p.settings[2],1U,64U);
        desc.tessellationFactorFormat=MTLTessellationFactorFormatHalf;desc.tessellationFactorStepFunction=MTLTessellationFactorStepFunctionPerPatch;desc.tessellationControlPointIndexType=MTLTessellationControlPointIndexTypeNone;}
    }
    MetalGeometryDraw geometry;std::shared_ptr<const MetalGeometryMesh> mesh;
    if(d.stages[2].shader && !stream_only && (mesh=graphics_geometry_mesh(d)))key<<":mesh:"<<metal_as<MetalShader>(*d.stages[2].shader).serial;
    else if(d.mesh)key<<":dmesh:"<<(d.stages[5].shader?metal_as<MetalShader>(*d.stages[5].shader).serial:0);
    else if(d.stages[2].shader){geometry=graphics_geometry(d,vertex.make(),slots,shifted,key.str());if(stream_only || !geometry.function){++draws_;graphics_capture(original);return;}if(!geometry.count)return;desc.vertexFunction=geometry.function;desc.vertexDescriptor=nullptr;desc.vertexDescriptorObject=nil;key<<":geometry:"<<metal_as<MetalShader>(*d.stages[2].shader).serial;}
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wunguarded-availability-new"
    // 只寫深度的 mesh 繪製（沒有像素著色器，例如陰影／深度預先繪製）：Metal 的 mesh 管線必須有片段函式，缺少時驗證直接中止程序
    // 執行。補一支不輸出顏色的片段函式；編不出來就當成管線建立失敗、略過這次繪製。
    const auto depth_only_fragment=[&]{
        static std::mutex empty_lock;static id<MTLDevice> empty_device=nil;static id<MTLFunction> empty_function=nil;
        const std::lock_guard lock(empty_lock);
        if(empty_device!=device_){
            NSError* empty_error=nil;
            id<MTLLibrary> library=[device_ newLibraryWithSource:@"#include <metal_stdlib>\nusing namespace metal;\nfragment void x64arm_depth_only_fragment(){}\n" options:nil error:&empty_error];
            empty_function=library?[library newFunctionWithName:@"x64arm_depth_only_fragment"]:nil;empty_device=device_;
            if(!empty_function && std::getenv("X64ARM_TRACE_GRAPHICS_ERRORS"))std::fprintf(stderr,"[metal_mesh] 深度專用片段函式編譯失敗：%s\n",empty_error?empty_error.localizedDescription.UTF8String:"");
        }
        return empty_function;
    };
    // D3D12 mesh 管線：AS（可省略）與 MS 的函式、兩者的執行緒群組大小與 payload（16 位元組對齊）。
    // 沒有 object 函式時 object 執行緒上限要留 0（未指定），否則 Metal 判定與著色器不符。
    const auto mesh_descriptor=[&]()->MTLMeshRenderPipelineDescriptor*{
        auto value=desc;if(!value.fragmentFunction)value.fragmentFunction=depth_only_fragment();
        if(!value.fragmentFunction)return nil;
        const auto& ms=metal_as<MetalShader>(*d.stages[0].shader);
        const auto* as=d.stages[5].shader?&metal_as<MetalShader>(*d.stages[5].shader):nullptr;
        const auto threads=[](const MetalShader& shader){return NSUInteger{shader.threads[0]}*shader.threads[1]*shader.threads[2];};
        const NSUInteger payload=as?(NSUInteger{std::max(ms.mesh_info[3],as->mesh_info[3])}+15U)&~NSUInteger{15}:0U;
        return value.make_mesh(as?as->function:nil,ms.function,threads(ms),payload,as?threads(*as):0U);
    };
#pragma clang diagnostic pop
    phase.next("draw_pipeline");
    if(!pipeline){
    key<<":samples:"<<desc.sampleCount<<":topology:"<<desc.inputPrimitiveTopology;
    const auto& k=key.str();
    if constexpr(prepare){
        if((warming_ && warm_variant_only_) || graphics_pipelines_.contains(k) || queued_pipelines_.contains(k))return;
        auto result=std::make_shared<QueuedPipeline>();result->warm=warming_;
        result->vertex=desc.vertexFunction;result->fragment=desc.fragmentFunction;
        result->expires=draws_+1024;
        const auto started=clock_gettime_nsec_np(CLOCK_UPTIME_RAW);
        void (^finish)(id<MTLRenderPipelineState>)=^(id<MTLRenderPipelineState> state){
            result->pipeline=state;
            const auto created=clock_gettime_nsec_np(CLOCK_UPTIME_RAW)-started;result->created.store(created,std::memory_order_release);
            result->slow=created>=metal_pipeline_delay_ns;
            result->done.store(true,std::memory_order_release);
            dispatch_semaphore_signal(result->finished);
        };
        id<MTLDevice> device=device_;
        dispatch_block_t start=nil;
        if(d.mesh){
            auto descriptor=mesh_descriptor();if(!descriptor)return;
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wunguarded-availability-new"
            start=^{[device newRenderPipelineStateWithMeshDescriptor:descriptor options:MTLPipelineOptionNone
                completionHandler:^(id<MTLRenderPipelineState> state,MTLRenderPipelineReflection*,NSError*){finish(state);}];};
#pragma clang diagnostic pop
        }else{
            auto descriptor=desc.make();
            start=^{[device newRenderPipelineStateWithDescriptor:descriptor completionHandler:^(id<MTLRenderPipelineState> state,NSError*){finish(state);}];};
        }
        queued_pipelines_.emplace(k,result);
        // 編譯服務沿用送出者的優先權：預熱不急，讓給遊戲執行緒與真正要用的編譯。
        if(warming_)dispatch_async(dispatch_get_global_queue(QOS_CLASS_USER_INITIATED,0),start);else start();
        metal_pipeline_trace(warming_?"warm":"start");
        return;
    }
    // 建立失敗的 mesh 管線只回報一次：同一組合之後的繪製直接略過，不再每次重新建立（Metal 編譯與驗證很貴）。
    static std::mutex failed_mesh_lock;static std::unordered_set<std::string> failed_mesh;
    // 診斷：X64ARM_TRACE_D3D12_MESH_INPUTS=1 時每條 D3D12 mesh 管線印一次對應（PSO 序號 → MS／PS 的著色器序號，與 X64ARM_DUMP_MSL 的檔名相同）
    // 以及是否因管線建立失敗而被略過。
    if(d.mesh){
        const std::lock_guard lock(failed_mesh_lock);const bool skipped=failed_mesh.contains(k);
        if(static const bool trace_map=std::getenv("X64ARM_TRACE_D3D12_MESH_INPUTS")!=nullptr;trace_map){
            static std::unordered_set<std::uint64_t> reported;
            if(reported.insert(d.pipeline_serial*2+(skipped?1:0)).second)
                std::fprintf(stderr,"[metal_mesh_map] pipeline=%llu ms=%llu ps=%llu as=%llu skipped=%d\n",static_cast<unsigned long long>(d.pipeline_serial),
                    static_cast<unsigned long long>(metal_as<MetalShader>(*d.stages[0].shader).serial),
                    static_cast<unsigned long long>(d.stages[1].shader?metal_as<MetalShader>(*d.stages[1].shader).serial:0),
                    static_cast<unsigned long long>(d.stages[5].shader?metal_as<MetalShader>(*d.stages[5].shader).serial:0),skipped?1:0);
        }
        if(skipped){++draws_;return;}
    }
    bool refill=false;std::size_t refill_from=0;
    if(const auto found=graphics_pipelines_.find(k);found!=graphics_pipelines_.end())pipeline=found->second;else {
        MetalStallScope pipeline_timing("render_pipeline_create",metal_as<MetalShader>(*d.stages[0].shader).serial,0);
        // 未命中才記錄（建立失敗時 Metal 可能直接 abort，用量快照留下最後一個嘗試的頂點佈局）。
        {std::string text="vs="+std::to_string(metal_as<MetalShader>(*d.stages[0].shader).serial)+" topology="+std::to_string(d.topology);for(const auto& e:d.layout)text+=" "+e.semantic+std::to_string(e.index)+":f"+std::to_string(e.format)+"@"+std::to_string(e.slot)+"+"+std::to_string(e.offset)+(e.classification?"i"+std::to_string(e.step):"")+"/s"+std::to_string(e.slot<32?d.vertices[e.slot].stride:0);set_diagnostic("metal_pipeline_last",text);record_diagnostic("metal_pipelines_created");}
        NSError* error=nil;
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wunguarded-availability-new"
        const auto start=metal_pipeline_queue_enabled()?clock_gettime_nsec_np(CLOCK_UPTIME_RAW):0;
        bool slow=false;
        if(auto queued=queued_pipelines_.find(k);queued!=queued_pipelines_.end()){
            // 除了完整管線鍵，再核對真正選用的函式，避免誤用舊變體。等待期間留在表內，後面相同的組合不會重複送出。
            if(const auto result=queued->second;result->vertex==desc.vertexFunction && result->fragment==desc.fragmentFunction){
                await_pipeline(*result,refill_from);
                pipeline=result->pipeline;slow=result->slow;
                metal_pipeline_trace(pipeline?"hit":"retry");
            }
            queued_pipelines_.erase(k);
        }else if(start && !mesh && !d.mesh && !d.indirect && !d.stages[2].shader && !tessellated && metal_pipeline_overlap()){
            // 沒有先準備到的管線也以非同步建立，編譯期間同時準備後面的繪製；失敗時照下方同步建立以取得錯誤內容。
            const auto result=std::make_shared<QueuedPipeline>();result->vertex=desc.vertexFunction;result->fragment=desc.fragmentFunction;result->expires=UINT64_MAX;
            const auto begun=clock_gettime_nsec_np(CLOCK_UPTIME_RAW);
            [device_ newRenderPipelineStateWithDescriptor:desc.make() completionHandler:^(id<MTLRenderPipelineState> state,NSError*){
                result->created.store(clock_gettime_nsec_np(CLOCK_UPTIME_RAW)-begun,std::memory_order_release);
                result->pipeline=state;result->done.store(true,std::memory_order_release);dispatch_semaphore_signal(result->finished);}];
            queued_pipelines_.emplace(k,result);
            await_pipeline(*result,refill_from);
            pipeline=result->pipeline;metal_pipeline_trace(pipeline?"own":"retry");
            queued_pipelines_.erase(k);
        }
        auto mesh_desc=desc;if(mesh && !mesh_desc.fragmentFunction)mesh_desc.fragmentFunction=depth_only_fragment();
        if(mesh){
            if(mesh_desc.fragmentFunction)pipeline=[device_ newRenderPipelineStateWithMeshDescriptor:mesh_desc.make_mesh(mesh->object,mesh->mesh,mesh->per_mesh,32) options:MTLPipelineOptionNone reflection:nil error:&error];
            // mesh 管線建立失敗（例如輸出超過裝置上限）：這個 GS 改走 compute 展開，重新處理這次繪製。
            if(!pipeline){const auto serial=metal_as<MetalShader>(*d.stages[2].shader).serial;
                std::fprintf(stderr,"[metal_geometry_mesh] gs=%llu 管線建立失敗，改走 compute 展開：%s\n",static_cast<unsigned long long>(serial),error.localizedDescription.UTF8String);
                for(auto& [cached,value]:geometry_meshes_)if(value==mesh)value=nullptr;graphics_draw(original);return;}
        }else if(d.mesh){
            const auto& ms=metal_as<MetalShader>(*d.stages[0].shader);
            const auto* as=d.stages[5].shader?&metal_as<MetalShader>(*d.stages[5].shader):nullptr;
            const NSUInteger payload=as?(NSUInteger{std::max(ms.mesh_info[3],as->mesh_info[3])}+15U)&~NSUInteger{15}:0U;
            if(!pipeline)if(auto descriptor=mesh_descriptor())pipeline=[device_ newRenderPipelineStateWithMeshDescriptor:descriptor options:MTLPipelineOptionNone reflection:nil error:&error];
            if(!pipeline){const std::lock_guard lock(failed_mesh_lock);failed_mesh.insert(k);}
            if(!pipeline && std::getenv("X64ARM_TRACE_GRAPHICS_ERRORS"))
                std::fprintf(stderr,"[metal_mesh] 管線建立失敗 ms=%llu threads=%u,%u,%u as=%llu threads=%u,%u,%u payload=%lu：%s\n",static_cast<unsigned long long>(ms.serial),
                    ms.threads[0],ms.threads[1],ms.threads[2],static_cast<unsigned long long>(as?as->serial:0),as?as->threads[0]:0U,as?as->threads[1]:0U,as?as->threads[2]:0U,static_cast<unsigned long>(payload),
                    error?error.localizedDescription.UTF8String:"");
        }else{
            if(!pipeline)pipeline=[device_ newRenderPipelineStateWithDescriptor:desc.make() error:&error];
            refill=start && pipeline && (slow || clock_gettime_nsec_np(CLOCK_UPTIME_RAW)-start>=metal_pipeline_delay_ns);
        }
#pragma clang diagnostic pop
        if(!pipeline){
            // 失敗訊息附上輸入配置與著色器輸入，供判斷是哪個語意對不上。
            std::string detail=" 配置=";for(const auto& e:d.layout)detail+=e.semantic+std::to_string(e.index)+":"+std::to_string(e.format)+":"+std::to_string(e.slot)+",";
            detail+=" 著色器輸入=";if(d.stages[0].shader)for(const auto& input:d.stages[0].shader->inputs)detail+=input.semantic+std::to_string(input.index)+"@"+std::to_string(input.attribute)+",";
            throw std::invalid_argument("Metal D3D pipeline："+std::string(error.localizedDescription.UTF8String)+detail);
        }
        if(metal_pipeline_fifo())metal_cache_pipeline(graphics_pipelines_,graphics_pipeline_order_,k,pipeline);
        else {
            if(graphics_pipelines_.size()>2048){graphics_pipelines_.clear();clear_fast_pipelines();}
            graphics_pipelines_[k]=pipeline;
        }
    }
    if(refill)(void)prepare_queued_pipelines(nullptr,refill_from);
    if(d.pipeline_serial && warm_pending_)warm_drawn_.insert(d.pipeline_serial); // 已由繪製建立，不必再預熱
    if(fast){
        fast_plan_slots_.fill(nullptr); // 加入新計畫可能淘汰最早的一筆
        MetalFastPipeline value{pipeline,slots,shifted,layered};
        if(metal_pipeline_fifo())metal_cache_pipeline(fast_pipelines_,fast_pipeline_order_,fast_key,std::move(value));
        else {
            if(fast_pipelines_.size()>2048)clear_fast_pipelines();
            fast_pipelines_.emplace(fast_key,std::move(value));
        }
    }
    }
    phase.next("draw_encoder");
    const auto timing_pipeline=timing_start?metal_now_ns():0;
    // 附件設定相同的連續繪製沿用同一個 render encoder：每個新 pass 在 TBDR GPU 上都要重新載入／寫回附件，
    // CPU 端也省去建立 encoder。細分、幾何擷取另有編碼，不合併。沿用時前一次繪製的固定功能狀態會殘留，下面一律重設。X64ARM_METAL_RENDER_COALESCE=0 關閉。
    // 像素 UAV：D3D11 保證 draw 間 UAV 依序，有讀取、原子操作或 ROV 的著色器不合併。只寫的 UAV（UE 的虛擬貼圖回饋等）沒有可觀察的讀取順序，
    // 可留在同一 encoder，否則每個 draw 都載入／寫回整張 G-buffer（33 號遠征隊每幀約 800 次）；encoder 內其他 draw 若要讀它，由下方 uav_hazard 換 pass。
    // 例外是多個 draw 寫同一位置時，最後寫入者不再保證依 draw 順序。X64ARM_METAL_UAV_WRITE_COALESCE=0 恢復每個 draw 一個 encoder。
    static const bool coalesce_enabled=[] {const auto* value=std::getenv("X64ARM_METAL_RENDER_COALESCE");return !value || std::string_view(value)!="0";}();
    static const bool uav_write_coalesce=[] {const auto* value=std::getenv("X64ARM_METAL_UAV_WRITE_COALESCE");return !value || std::string_view(value)!="0";}();
    std::array<const GraphicsResource*,8> draw_uavs{};unsigned draw_uav_count=0;
    for(const auto& view:d.stages[1].unordered)if(view.resource)draw_uavs[draw_uav_count++]=view.resource.get();
    const auto uav_write_only=[&]{
        auto* pixel=metal_cast<MetalShader>(d.stages[1].shader.get());if(!pixel)return false;
        if(pixel->uav_write_only<0)pixel->uav_write_only=metal_dxbc_uav_write_only(pixel->code())?1:0;
        return pixel->uav_write_only==1;
    };
    // D3D12 的 draw 間 UAV 不保證順序（應用程式以 UAV barrier 指定，barrier 會結束含 UAV 的 encoder），有讀取或原子操作的像素 UAV
    // 也可留在同一 encoder：《暗影》遮擋剔除每幀約 80 個 240×135 的 UAV draw 原本各開一個 pass。X64ARM_METAL_EXPLICIT_UAV_COALESCE=0 關閉。
    static const bool explicit_uav_coalesce=[] {const auto* value=std::getenv("X64ARM_METAL_EXPLICIT_UAV_COALESCE");return !value || std::string_view(value)!="0";}();
    // 像素階段寫 UAV 的繪製也算主命令緩衝的 GPU 寫入（之後的細分 compute 不可排到它前面，見 side_commands_）。
    if(draw_uav_count)++main_uav_writes_;
    // 細分繪製可併入開啟中的 encoder（X64ARM_METAL_TESSELLATION_COALESCE=0 關閉）：控制點與細分因子緩衝直接設在 encoder 上，
    // 繪製後讓頂點綁定影子失效。幾何著色器的 compute 展開路徑仍獨占 encoder；mesh 路徑沒有 compute，可併入（GS 階段讀取的資源一併核對 UAV 危害）。
    const bool coalesce=coalesce_enabled && (!tessellated || tessellation_coalesce()) && (!geometry.function || geometry.side) &&
        (!draw_uav_count || (uav_write_coalesce && uav_write_only()) || (explicit_uav_coalesce && d.explicit_uav_order));
    std::vector<std::uintptr_t> pass_key;
    if(coalesce){
        const auto object=[](id value){return reinterpret_cast<std::uintptr_t>((__bridge void*)value);};
        pass_key.reserve(48);
        for(unsigned i=0;i<8;++i){auto a=pass.colorAttachments[i];pass_key.insert(pass_key.end(),{object(a.texture),a.level,a.slice,a.depthPlane});}
        pass_key.insert(pass_key.end(),{object(pass.depthAttachment.texture),pass.depthAttachment.level,pass.depthAttachment.slice,static_cast<std::uintptr_t>(pass.depthAttachment.loadAction),
            object(pass.stencilAttachment.texture),pass.stencilAttachment.level,pass.stencilAttachment.slice,object(pass.visibilityResultBuffer),
            pass.renderTargetArrayLength,pass.renderTargetWidth,pass.renderTargetHeight,pass.defaultRasterSampleCount,sample_count,center_samples?1U:0U});
    }
    // 不計數的繪製可沿用已掛遮蔽查詢可見度緩衝（pass_key[39]）的 encoder：附件相同時只把可見度模式設為 Disabled。
    // 反向（開著的 encoder 沒有可見度緩衝、這次需要）仍須換 pass。X64ARM_METAL_VISIBILITY_REUSE=0 關閉。
    const bool visibility_reuse=metal_visibility_reuse();
    const auto compatible=[&]{
        if(pass_key==open_render_key_)return true;
        if(!visibility_reuse || d.visibility || pass_key.size()!=open_render_key_.size() || pass_key.size()<=39 || pass_key[39] || !open_render_key_[39])return false;
        for(std::size_t i=0;i<pass_key.size();++i)if(i!=39 && pass_key[i]!=open_render_key_[i])return false;
        return true;
    };
    // 開啟中的 encoder 已有只寫 UAV 時：新出現的 UAV（先前 draw 可能讀過它）或本次要讀已寫入的資源，都要換 pass，順序才符合 D3D11。
    const auto uav_hazard=[&]{
        const auto written=[&](const GraphicsResource* resource){return resource && std::find(open_render_uavs_.begin(),open_render_uavs_.end(),resource)!=open_render_uavs_.end();};
        for(unsigned i=0;i<draw_uav_count;++i)if(!written(draw_uavs[i]))return true;
        if(open_render_uavs_.empty())return false;
        for(unsigned stage=0;stage<(mesh?3U:2U);++stage){
            for(const auto& view:d.stages[stage].resources)if(written(view.resource.get()))return true;
            for(const auto& constant:d.stages[stage].constants)if(written(constant.get()))return true;
        }
        for(const auto& vertex:d.vertices)if(written(vertex.resource.get()))return true;
        return written(d.indices.get()) || written(d.indirect.get());
    };
    std::string pass_break_detail;
    if(metal_pass_trace() && open_render_){
        if(!coalesce)pass_break_detail=draw_uav_count?"uncoalesced_uav_read":"uncoalesced";
        else if(clears_due())pass_break_detail="pending_clear";
        else if(!compatible()){
            pass_break_detail="key";
            if(pass_key.size()!=open_render_key_.size())pass_break_detail+="_size";
            else for(std::size_t i=0;i<pass_key.size();++i)if(pass_key[i]!=open_render_key_[i]){pass_break_detail+="@"+std::to_string(i);break;}
        }else{
            const auto open_uav=[&](const GraphicsResource* resource){return resource && std::find(open_render_uavs_.begin(),open_render_uavs_.end(),resource)!=open_render_uavs_.end();};
            for(unsigned i=0;i<draw_uav_count && pass_break_detail.empty();++i)if(!open_uav(draw_uavs[i]))pass_break_detail="uav_new";
            for(unsigned stage=0;stage<2 && pass_break_detail.empty();++stage){
                for(const auto& view:d.stages[stage].resources)if(open_uav(view.resource.get())){pass_break_detail="uav_read_srv"+std::to_string(stage);break;}
                for(const auto& constant:d.stages[stage].constants)if(pass_break_detail.empty() && open_uav(constant.get()))pass_break_detail="uav_read_cb"+std::to_string(stage);
            }
            if(pass_break_detail.empty())for(const auto& bound:d.vertices)if(open_uav(bound.resource.get()))pass_break_detail="uav_read_vb";
            if(pass_break_detail.empty() && (open_uav(d.indices.get()) || open_uav(d.indirect.get())))pass_break_detail="uav_read_ib";
        }
    }
    if(pass_break_detail.empty())pass_break_detail=open_render_?"reuse":"none";
    // 診斷：X64ARM_METAL_DRAW_COMMIT=1（搭配 X64ARM_METAL_DRAW_REUSE=0、ENCODER_COMMIT=1）在追蹤期間讓每次繪製各自一個 pass，取得逐繪製的 GPU 時間。
    static const bool draw_commit=[] {const auto* value=std::getenv("X64ARM_METAL_DRAW_COMMIT");return value && std::string_view(value)=="1";}();
    id<MTLRenderCommandEncoder> enc=nil;const bool reused=coalesce && open_render_ && !(draw_commit && metal_pass_trace()) && !clears_due() && compatible() && !uav_hazard();
    if(reused){enc=open_render_;++coalesced_draws_;}
    else{
        // 診斷分類：附件相同、只有遮蔽查詢可見度緩衝（pass_key[39]）不同而換 encoder 的次數另記。
        const char* why=coalesce?"draw_pass_change":"draw_uncoalesced";
        if(coalesce && open_render_ && pass_key.size()==open_render_key_.size() && pass_key.size()>39 && pass_key[39]!=open_render_key_[39]){
            bool only_visibility=true;
            for(std::size_t i=0;only_visibility && i<pass_key.size();++i)if(i!=39 && pass_key[i]!=open_render_key_[i])only_visibility=false;
            if(only_visibility)why="draw_visibility_change";
        }
        const bool keep_discarded=MetalAlternate::instance().on("discard",false);
        for(unsigned i=0;i<d.targets.size();++i)if(d.targets[i].resource){++target_loads_;if((d.targets[i].flags&graphics_view_discarded) && !keep_discarded){pass.colorAttachments[i].loadAction=MTLLoadActionDontCare;++target_loads_skipped_;}}
        if(d.depth.resource){++target_loads_;if((d.depth.flags&graphics_view_discarded) && !keep_discarded){pass.depthAttachment.loadAction=MTLLoadActionDontCare;if(pass.stencilAttachment.texture)pass.stencilAttachment.loadAction=MTLLoadActionDontCare;++target_loads_skipped_;}}
        // 延後的清除：附加同一目標、單層 pass 且 pass 範圍等於目標尺寸時改用 load action（其餘由 begin_commands 先補編碼）。
        if(!pending_clears_.empty() && pass.renderTargetArrayLength<=1)for(auto it=pending_clears_.begin();it!=pending_clears_.end();){
            bool folded=false;const auto plane_of=[&](const MetalPassSpec::Attachment& a){return it->volume?a.depthPlane:a.slice;};
            if(it->width==width && it->height==height){
                if(!it->flags){
                    for(auto& a:pass.colorAttachments)if(a.texture==it->texture && plane_of(a)==it->plane){
                        a.loadAction=MTLLoadActionClear;a.clearColor=MTLClearColorMake(it->values[0],it->values[1],it->values[2],it->values[3]);folded=true;break;}
                }else if(pass.depthAttachment.texture==it->texture && plane_of(pass.depthAttachment)==it->plane &&
                         (!(it->flags&2) || (pass.stencilAttachment.texture==it->texture && plane_of(pass.stencilAttachment)==it->plane))){
                    if(it->flags&1){pass.depthAttachment.loadAction=MTLLoadActionClear;pass.depthAttachment.clearDepth=it->values[0];}
                    if(it->flags&2){pass.stencilAttachment.loadAction=MTLLoadActionClear;pass.stencilAttachment.clearStencil=static_cast<std::uint32_t>(it->values[1]);}
                    folded=true;
                }
            }
            if(folded){trace_clear("f",*it);++clears_folded_;it=pending_clears_.erase(it);}else ++it;
        }
        // 追蹤中的清除沒能併入、但這次附加了同一子資源（尺寸不同、分層 pass 等）：必須在這個 pass 之前補做。
        for(auto& clear:pending_clears_)if(clear.tracked){
            if(clear.overlaps(d.depth))clear.tracked=false;
            for(const auto& target:d.targets)if(clear.overlaps(target))clear.tracked=false;
        }
        begin_commands(true,why);auto pass_descriptor=pass.make();
        if(const auto base=profile_reserve(false)){auto attachment=pass_descriptor.sampleBufferAttachments[0];attachment.sampleBuffer=profile_buffer_;
            attachment.startOfVertexSampleIndex=*base;attachment.endOfVertexSampleIndex=*base+1;attachment.startOfFragmentSampleIndex=*base+2;attachment.endOfFragmentSampleIndex=*base+3;}
        else if(metal_gpu_profile() && !metal_gpu_profile_async() && (hang_samples_=gpu_profile_samples())){auto attachment=pass_descriptor.sampleBufferAttachments[0];attachment.sampleBuffer=hang_samples_;attachment.startOfVertexSampleIndex=0;attachment.endOfVertexSampleIndex=1;attachment.startOfFragmentSampleIndex=2;attachment.endOfFragmentSampleIndex=3;}
        enc=[commands_ renderCommandEncoderWithDescriptor:pass_descriptor];if(!enc)throw std::runtime_error("Metal draw encoder 建立失敗");++render_encoders_;
        for(const auto& target:d.targets)note_gpu_write(target.resource);note_gpu_write(d.depth.resource);if(coalesce)metal_chain_wait(enc);
        if(auto* trace=metal_pass_trace()){
            // 換 pass 的細項：key 第幾欄不同，或 UAV 的哪個條件。診斷用，只在追蹤時計算（open_render_key_ 已在 begin_commands 清空，故用入口保存的副本）。
            std::fprintf(trace,"X %s",pass_break_detail.c_str());
            for(unsigned i=0;i<8;++i){const auto& a=pass.colorAttachments[i];
                std::fprintf(trace," %llx/%u",static_cast<unsigned long long>(reinterpret_cast<std::uintptr_t>((__bridge void*)a.texture)%0x1000000U),a.texture?static_cast<unsigned>(a.texture.pixelFormat):0U);}
            std::fprintf(trace," pipeline_uav=");
            for(unsigned i=0;i<draw_uav_count;++i)std::fprintf(trace,"%llx,",static_cast<unsigned long long>(reinterpret_cast<std::uintptr_t>(draw_uavs[i])%0x1000000U));
            std::fprintf(trace,"\n");
            const auto tag=[](id<MTLTexture> value){const auto bits=reinterpret_cast<std::uintptr_t>((__bridge void*)value);return static_cast<unsigned long long>(bits%0x1000000U);};
            const auto& c0=pass.colorAttachments[0];const auto& c1=pass.colorAttachments[1];const auto& dp=pass.depthAttachment;
            std::fprintf(trace,"R why=%s draws=%llu c0=%llx:%lux%lu:f%u:ld%u c1=%llx d=%llx:%lux%lu:ld%u s=%llx coalesce=%u uavs=%u vis=%u ps=%016llx vs=%016llx\n",why,static_cast<unsigned long long>(coalesced_draws_),
                tag(c0.texture),c0.texture?static_cast<unsigned long>(c0.texture.width):0UL,c0.texture?static_cast<unsigned long>(c0.texture.height):0UL,c0.texture?static_cast<unsigned>(c0.texture.pixelFormat):0U,static_cast<unsigned>(c0.loadAction),
                tag(c1.texture),tag(dp.texture),dp.texture?static_cast<unsigned long>(dp.texture.width):0UL,dp.texture?static_cast<unsigned long>(dp.texture.height):0UL,static_cast<unsigned>(dp.loadAction),
                tag(pass.stencilAttachment.texture),coalesce?1U:0U,draw_uav_count,d.visibility?1U:0U,
                static_cast<unsigned long long>(d.stages[1].shader?metal_as<const MetalShader>(*d.stages[1].shader).content_key:0U),
                static_cast<unsigned long long>(d.stages[0].shader?metal_as<const MetalShader>(*d.stages[0].shader).content_key:0U));
            // 取樣數、圖元與第一個目標的混合狀態（D3D 編號：啟用、來源、目的、運算、alpha 來源、目的、運算、寫入遮罩）。
            std::fprintf(trace,"r ms=%lu topo=%u count=%u inst=%u indirect=%u hs=%u mask=%x blend=",c0.texture?static_cast<unsigned long>(c0.texture.sampleCount):0UL,d.topology,d.count,d.instances,d.indirect?1U:0U,d.stages[3].shader?1U:0U,d.sample_mask);
            for(std::size_t i=0;i<8 && 8+4*i+4<=d.blend.size();++i)std::fprintf(trace,"%u,",metal_word(d.blend,8+4*i));
            for(const auto& view:d.viewports)std::fprintf(trace," vp=%g,%g,%g,%g",double(view[0]),double(view[1]),double(view[2]),double(view[3]));
            std::fprintf(trace,"\n");
        }
        if(metal_gpu_profile()){const auto attachment=[](id<MTLTexture> t){return t?std::to_string(t.width)+"x"+std::to_string(t.height)+"f"+std::to_string(static_cast<unsigned>(t.pixelFormat)):std::string("-");};
            hang_note("pass c0="+attachment(pass.colorAttachments[0].texture)+" d="+attachment(pass.depthAttachment.texture));}
        if(metal_labels()){
            NSMutableString* label=[NSMutableString stringWithString:@"draw"];
            for(const auto& item:d.stages)if(const auto* shader=metal_cast<const MetalShader>(item.shader.get()))
                [label appendFormat:@" s%u:%016llx",static_cast<unsigned>(shader->stage),static_cast<unsigned long long>(shader->content_key)];
            id<MTLTexture> target=pass.colorAttachments[0].texture?pass.colorAttachments[0].texture:pass.depthAttachment.texture;
            if(target)[label appendFormat:@" %ux%u fmt%u",static_cast<unsigned>(target.width),static_cast<unsigned>(target.height),static_cast<unsigned>(target.pixelFormat)];
            enc.label=label;
        }
        if(coalesce){open_render_=enc;open_render_key_=std::move(pass_key);open_render_uavs_.assign(draw_uavs.begin(),draw_uavs.begin()+draw_uav_count);}}
    if(coalesce)remember_open_targets(d,desc,pass,width,height,layers);
    std::optional<MetalEncoderScope> enc_scope;if(!coalesce)enc_scope.emplace(enc);
    phase.next("draw_state");
    const auto timing_encoder=timing_start?metal_now_ns():0;
    // X64ARM_METAL_STATE_SHADOW=0：每次都重設記錄、全部重送。
    if(!reused || !metal_state_shadow()){
        const auto visibility=render_shadow_.visibility;render_shadow_=RenderShadow{};++bind_generation_;
        if(reused)render_shadow_.visibility=visibility; // 停用計數需要目前 pass 最後一次計數的位移
    }
    encode_draw_state(enc,d,pipeline,cached_depth_state(metal_depth_spec(d,desc.stencilAttachmentPixelFormat!=MTLPixelFormatInvalid)),width,height,reused);
    phase.next("draw_bind");
    const auto timing_state=timing_start?metal_now_ns():0;
    if(tessellated){auto stage=d.stages[4];stage.shader=tessellation.pipeline->stages[2];graphics_bind(enc,nil,stage,true);}
    else if(mesh){graphics_bind(enc,nil,d.stages[2],false,true);if(mesh->vertex)graphics_bind(enc,nil,d.stages[0],false,true,&mesh->vertex_offsets);}
    else if(d.mesh){
        graphics_bind(enc,nil,d.stages[0],false,true);
        if(d.stages[5].shader){struct Reset{bool& flag;~Reset(){flag=false;}} reset{bind_object_};bind_object_=true;graphics_bind(enc,nil,d.stages[5],false,true);}
    }
    else if(geometry.function)[enc setVertexBuffer:geometry.vertices offset:0 atIndex:0];else graphics_bind(enc,nil,d.stages[0],true);graphics_bind(enc,nil,d.stages[1],false);
    if(!tessellated && !geometry.function && !mesh && !d.mesh)encode_draw_vertices(enc,d,slots,shifted);
    phase.next("draw_emit");
    const auto timing_bind=timing_start?metal_now_ns():0;
    const auto primitive=metal_draw_primitive(raster_topology);
    if(metal_labels()){
        std::string hang_name="draw";char hang_key[32];
        for(const auto& hang_item:d.stages)if(const auto* hang_shader=metal_cast<const MetalShader>(hang_item.shader.get())){std::snprintf(hang_key,sizeof hang_key," s%u:%016llx",static_cast<unsigned>(hang_shader->stage),static_cast<unsigned long long>(hang_shader->content_key));hang_name+=hang_key;}
        hang_note(hang_name);hang_labels_.back().vertices=std::uint64_t{d.count}*std::max(1U,d.instances);
    }
    if(tessellated && tessellation.pipeline->isoline){
        // 等值線：所有實例的 patch 已連續展開，patch 編號即全域位置，控制點、patch 常數與係數都從起點綁定。
        const auto& p=*tessellation.pipeline;graphics_pending_.insert(graphics_pending_.end(),tessellation.holders.begin(),tessellation.holders.end());
        [enc setVertexBuffer:tessellation.controls offset:0 atIndex:p.domain_control_slot];[enc setVertexBuffer:tessellation.patches offset:0 atIndex:p.domain_patch_slot];
        if(tessellation.raw_factors)[enc setVertexBuffer:tessellation.raw_factors offset:0 atIndex:p.domain_raw_factor_slot];
        [enc setVertexBuffer:tessellation.isoline_vertices offset:0 atIndex:p.domain_isoline_slot];
        [enc drawPrimitives:MTLPrimitiveTypeLine indirectBuffer:tessellation.isoline_arguments indirectBufferOffset:0];
        ++bind_generation_;}
    else if(tessellated && tessellation.indirect_args){
        // GPU 驅動的間接細分：patch 總數由參數 kernel 寫在 drawPatches 間接參數（位移 80），緩衝從起點綁定。
        const auto& p=*tessellation.pipeline;graphics_pending_.insert(graphics_pending_.end(),tessellation.holders.begin(),tessellation.holders.end());
        [enc setVertexBuffer:tessellation.controls offset:0 atIndex:p.domain_control_slot];[enc setVertexBuffer:tessellation.patches offset:0 atIndex:p.domain_patch_slot];
        if(tessellation.raw_factors)[enc setVertexBuffer:tessellation.raw_factors offset:0 atIndex:p.domain_raw_factor_slot];
        [enc setTessellationFactorBuffer:tessellation.factors offset:0 instanceStride:0];
        [enc drawPatches:p.control_count patchIndexBuffer:nil patchIndexBufferOffset:0 indirectBuffer:tessellation.indirect_args indirectBufferOffset:80];
        ++bind_generation_;}
    else if(tessellated && tessellation.pipeline->flat_instances && d.instances>1){
        // 攤平的實例：HS 已依全域 patch 編號連續輸出，DS 的 patch_id 即全域位置，所有緩衝從起點綁定、一次繪製。
        const auto& p=*tessellation.pipeline;graphics_pending_.insert(graphics_pending_.end(),tessellation.holders.begin(),tessellation.holders.end());
        [enc setVertexBuffer:tessellation.controls offset:0 atIndex:p.domain_control_slot];[enc setVertexBuffer:tessellation.patches offset:0 atIndex:p.domain_patch_slot];
        if(tessellation.raw_factors)[enc setVertexBuffer:tessellation.raw_factors offset:0 atIndex:p.domain_raw_factor_slot];
        [enc setTessellationFactorBuffer:tessellation.factors offset:0 instanceStride:0];
        [enc drawPatches:p.control_count patchStart:0 patchCount:std::uint64_t{tessellation.count}*d.instances patchIndexBuffer:nil patchIndexBufferOffset:0 instanceCount:1 baseInstance:d.start_instance];
        ++bind_generation_;}
    else if(tessellated){const auto& p=*tessellation.pipeline;graphics_pending_.insert(graphics_pending_.end(),tessellation.holders.begin(),tessellation.holders.end());for(unsigned instance=0;instance<d.instances;++instance){
        const std::uint64_t first=std::uint64_t{instance}*tessellation.count;
        [enc setVertexBuffer:tessellation.controls offset:first*p.control_count*p.control_stride atIndex:p.domain_control_slot];
        [enc setVertexBuffer:tessellation.patches offset:first*p.patch_stride atIndex:p.domain_patch_slot];
        if(tessellation.raw_factors)[enc setVertexBuffer:tessellation.raw_factors offset:first*p.raw_factor_stride atIndex:p.domain_raw_factor_slot];
        [enc setTessellationFactorBuffer:tessellation.factors offset:first*p.factor_stride instanceStride:0];
        [enc drawPatches:p.control_count patchStart:0 patchCount:tessellation.count patchIndexBuffer:nil patchIndexBufferOffset:0 instanceCount:1 baseInstance:std::uint64_t{d.start_instance}+instance];
    }
    // 上面的頂點緩衝沒有經過綁定影子：併入開啟中的 encoder 時，之後的繪製要重新綁定。
    ++bind_generation_;}
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wunguarded-availability-new"
    else if(mesh){
        // object 階段的參數：間接繪製讀參數緩衝（Metal 依資源追蹤排在寫入它的 GPU 工作之後），object 群組數取處理上限；直接繪製依實際 GS 呼叫數。
        const std::array<std::uint32_t,12> args{d.indirect?1U:0U,d.count,d.instances,d.topology,mesh->per_object,mesh->per_mesh,mesh->limit,d.start,d.start_instance,d.indexed?1U:0U,0U,0U};
        std::uint64_t groups=0;
        if(d.indirect){auto& arguments=metal_resource(d.indirect);[enc setObjectBuffer:arguments.buffer offset:d.indirect_offset atIndex:0];graphics_pending_.push_back(d.indirect);groups=(std::uint64_t{mesh->limit}+mesh->per_object-1)/mesh->per_object;}
        else {[enc setObjectBytes:args.data() length:sizeof(args) atIndex:0];const auto total=std::min<std::uint64_t>(std::uint64_t{metal_input_primitives(d.topology,d.count).first}*d.instances,mesh->limit);groups=(total+mesh->per_object-1)/mesh->per_object;}
        [enc setObjectBytes:args.data() length:sizeof(args) atIndex:1];
        ++geometry_mesh_draws_;
        if(groups)[enc drawMeshThreadgroups:MTLSizeMake(groups,1,1) threadsPerObjectThreadgroup:MTLSizeMake(1,1,1) threadsPerMeshThreadgroup:MTLSizeMake(mesh->per_mesh,1,1)];
    }
    else if(d.mesh){
        // DispatchMesh：有 AS 時群組數是 object 群組，AS 以 set_threadgroups_per_grid 決定 mesh 群組；沒有 AS 時直接是 mesh 群組。
        const auto& ms=metal_as<MetalShader>(*d.stages[0].shader);
        const auto* as=d.stages[5].shader?&metal_as<MetalShader>(*d.stages[5].shader):nullptr;
        const auto size=[](const MetalShader& shader){return MTLSizeMake(shader.threads[0],shader.threads[1],shader.threads[2]);};
        // 診斷（X64ARM_TRACE_MESH_DRAWS=<筆數>）：前 N 次 mesh 繪製的群組數、間接參數與著色器序號。
        static const unsigned trace_mesh=[] {const auto* text=std::getenv("X64ARM_TRACE_MESH_DRAWS");return text?static_cast<unsigned>(std::strtoul(text,nullptr,10)):0U;}();
        static std::atomic<unsigned> traced_mesh{0};
        if(trace_mesh && traced_mesh.fetch_add(1,std::memory_order_relaxed)<trace_mesh)
            std::fprintf(stderr,"[metal_mesh_draw] ms=%llu as=%llu ps=%llu groups=%u,%u,%u indirect=%d+%u targets=%ux%u\n",static_cast<unsigned long long>(ms.serial),
                static_cast<unsigned long long>(as?as->serial:0),static_cast<unsigned long long>(d.stages[1].shader?metal_as<const MetalShader>(*d.stages[1].shader).serial:0),
                d.mesh_groups[0],d.mesh_groups[1],d.mesh_groups[2],d.indirect?1:0,d.indirect_offset,width,height);
        // 診斷（預設關閉、會改變結果）：X64ARM_METAL_MESH_MAX_GROUPS=<N> 略過總群組數超過 N 的直接 mesh 繪製，用來判斷 GPU 卡住是否來自超大派送。
        static const std::uint64_t debug_max_groups=[] {const auto* text=std::getenv("X64ARM_METAL_MESH_MAX_GROUPS");return text?std::strtoull(text,nullptr,10):0ULL;}();
        if(debug_max_groups && !d.indirect && std::uint64_t{d.mesh_groups[0]}*d.mesh_groups[1]*d.mesh_groups[2]>debug_max_groups){++draws_;}
        else if(d.indirect){
            // ExecuteIndirect 的 DISPATCH_MESH：D3D12_DISPATCH_MESH_ARGUMENTS 與 Metal 的間接群組數同為三個 uint32，參數留在 GPU。
            auto& arguments=metal_resource(d.indirect);
            if(!arguments.buffer || (d.indirect_offset&3U) || std::uint64_t{d.indirect_offset}+12>arguments.desc.width)throw std::invalid_argument("間接 mesh 繪製參數越界或未對齊");
            graphics_pending_.push_back(d.indirect);
            [enc drawMeshThreadgroupsWithIndirectBuffer:arguments.buffer indirectBufferOffset:d.indirect_offset
                            threadsPerObjectThreadgroup:as?size(*as):MTLSizeMake(1,1,1) threadsPerMeshThreadgroup:size(ms)];
        }else
        [enc drawMeshThreadgroups:MTLSizeMake(d.mesh_groups[0],d.mesh_groups[1],d.mesh_groups[2])
              threadsPerObjectThreadgroup:as?size(*as):MTLSizeMake(1,1,1) threadsPerMeshThreadgroup:size(ms)];
    }
#pragma clang diagnostic pop
    else if(geometry.function){[enc drawPrimitives:geometry.primitive vertexStart:0 vertexCount:geometry.count];++bind_generation_;} // 頂點緩衝 0 未經綁定影子直接設定
    else encode_draw_call(enc,d,primitive);
    if(enc_scope)enc_scope->end();++draws_;++pending_;batch_commit();
    finish_draw_timing({timing_start,timing_prep,timing_pipeline,timing_encoder,timing_state,timing_bind});
    if(raster && original.stream_statistics)original.stream_statistics->needed+=std::uint64_t{metal_input_primitives(original.topology,original.count).first}*original.instances;
    graphics_capture(original);
}}
// 診斷：X64ARM_METAL_DISPATCH_SYNC=1 時每次 compute dispatch 後提交並等待完成，用來判斷 compute 寫入與後續讀取間的順序問題。
static bool metal_dispatch_sync(){static const bool value=[] {const auto* text=std::getenv("X64ARM_METAL_DISPATCH_SYNC");return (text && std::string_view(text)=="1") || (metal_gpu_profile() && !metal_gpu_profile_async());}();return value;}
// 診斷：X64ARM_METAL_DISPATCH_COMMIT=1 每個 dispatch 後提交但不等待，GPU 卡住時最前面的批次只含一個 dispatch。
// 非同步剖析（X64ARM_METAL_GPU_PROFILE_ASYNC）不改變提交結構：逐 dispatch 提交與同步等待只用於同步剖析，否則每幀被拆成兩百多個
// 命令緩衝（2026-11-12《33 號遠征隊》非同步剖析 2.9 fps、每幀 223 個命令緩衝，數字不能代表正常執行）。
static bool metal_dispatch_commit(){static const int value=[] {const auto* text=std::getenv("X64ARM_METAL_DISPATCH_COMMIT");
    return (text && std::string_view(text)=="1") || (metal_gpu_profile() && !metal_gpu_profile_async())?1:text && std::string_view(text)=="trace"?2:0;}();return value==1 || (value==2 && metal_pass_trace());}
// 診斷：X64ARM_METAL_SKIP_3D_UAV=1 略過寫入 3D 紋理 UAV 的 compute（體積霧／雲等 froxel pass），用來判斷畫面異常是否來自這些 pass。
// X64ARM_METAL_SKIP_KERNELS=<內容雜湊,…>：略過指定 compute 著色器（雜湊同追蹤檔的 ck=）。
static bool metal_skip_volume_dispatch(const GraphicsStage& stage){
    static const bool enabled=std::getenv("X64ARM_METAL_SKIP_3D_UAV")!=nullptr;
    static const char* const kernels=std::getenv("X64ARM_METAL_SKIP_KERNELS");
    if(kernels && stage.shader){
        char key[17];std::snprintf(key,sizeof key,"%016llx",static_cast<unsigned long long>(metal_as<const MetalShader>(*stage.shader).content_key));
        if(std::string_view(kernels).find(key)!=std::string_view::npos)return true;
    }
    // X64ARM_TRACE_UAV_WIDTH=<位元組>：任何寫入該寬度緩衝 UAV 的 compute 於 stderr 列出內容雜湊（每個著色器前 4 次），不限追蹤視窗。
    if(static const char* const width_text=std::getenv("X64ARM_TRACE_UAV_WIDTH");width_text && stage.shader){
        static const auto width=std::strtoull(width_text,nullptr,10);
        if(std::any_of(stage.unordered.begin(),stage.unordered.end(),[](const auto& view){return view.resource && view.resource->desc.dimension==1 && view.resource->desc.width==width;})){
            static std::mutex mutex;static std::map<std::uint64_t,unsigned> seen;const auto key=metal_as<const MetalShader>(*stage.shader).content_key;
            const std::lock_guard lock(mutex);if(++seen[key]<=4)std::fprintf(stderr,"metal_uav_width ck=%016llx 次數=%u\n",static_cast<unsigned long long>(key),seen[key]);
        }
    }
    return enabled && std::any_of(stage.unordered.begin(),stage.unordered.end(),[](const auto& view){return view.resource && view.resource->desc.dimension==4;});
}
// D3D11：沒有綁定 compute shader 時 Dispatch／DispatchIndirect 由執行環境丟棄（除錯層只發警告），不是致命錯誤。
// X64ARM_TRACE_GRAPHICS_ERRORS 時各印一次，方便確認是程式本身未綁定而非綁定遺失。
inline void metal_note_unbound_dispatch(const char* name){
    static std::atomic<unsigned> reported{0};
    if(std::getenv("X64ARM_TRACE_GRAPHICS_ERRORS") && reported.fetch_add(1,std::memory_order_relaxed)<4)std::fprintf(stderr,"[metal] %s 未綁定 compute shader，依 D3D11 規則略過\n",name);
}
bool MetalGl::compute_conflict(const GraphicsStage& stage,const GraphicsResource* extra,bool record){
    if(!stage.tables.empty())return true;
    bool conflict=false;
    const auto visit=[&](const std::shared_ptr<GraphicsResource>& item,bool write){
        if(!item)return;auto& native=metal_resource(item);
        if(record){(write?native.compute_write_epoch:native.compute_read_epoch)=compute_epoch_;return;}
        if(native.placement || native.sparse || native.compute_write_epoch==compute_epoch_ || (write && native.compute_read_epoch==compute_epoch_))conflict=true;
    };
    for(const auto& b:stage.shader->bindings){
        if(b.type==0){if(b.slot<stage.constants.size())visit(stage.constants[b.slot],false);}
        else if(b.type==1 || b.type==3){if(b.slot<stage.resources.size())visit(stage.resources[b.slot].resource,false);}
        else if(b.type==4 || b.type==5){if(b.slot<stage.unordered.size()){visit(stage.unordered[b.slot].resource,true);visit(stage.unordered[b.slot].counter,true);}}
        else if(b.type>=6 && b.type<=13)return true;
    }
    if(extra){const auto& native=dynamic_cast<const MetalResource&>(*extra);
        if(record)const_cast<MetalResource&>(native).compute_read_epoch=compute_epoch_;
        else if(native.placement || native.sparse || native.compute_write_epoch==compute_epoch_)conflict=true;}
    return conflict;
}
void MetalGl::graphics_dispatch_indirect(const GraphicsStage& stage,const std::shared_ptr<GraphicsResource>& arguments,std::uint32_t offset){@autoreleasepool{
    if(metal_skip_volume_dispatch(stage))return;
    if(!pending_clears_.empty())settle_shader_clears(std::span(&stage,1),1);
    graphics_trace_dispatch_pre(stage);
    if(!stage.shader){metal_note_unbound_dispatch("DispatchIndirect");return;}auto& args=metal_resource(arguments);
    if(!args.buffer || (offset&3U) || std::uint64_t{offset}+12>args.desc.width)throw std::invalid_argument("間接運算參數越界或未對齊");
    const auto variant=reduction_variant(stage);auto& shader=variant?*variant:metal_as<MetalShader>(*stage.shader);metal_resolve_shader(device_,shader);auto e=compute_encoder();compute_order(e,&stage,arguments.get());[e setComputePipelineState:shader.compute];graphics_bind(nil,e,stage,false);
    if(metal_labels()){e.label=[NSString stringWithFormat:@"cs-indirect %016llx",static_cast<unsigned long long>(shader.content_key)];hang_note(e.label.UTF8String,args.buffer,offset,3);}[e dispatchThreadgroupsWithIndirectBuffer:args.buffer indirectBufferOffset:offset threadsPerThreadgroup:MTLSizeMake(shader.threads[0],shader.threads[1],shader.threads[2])];
    graphics_pending_.push_back(arguments);graphics_trace_dispatch(stage,{0,0,0},arguments,offset);if(metal_dispatch_sync())flush(true,"dispatch_sync");else if(metal_dispatch_commit())flush(false,"dispatch_commit");else ++pending_;batch_commit();
}}
void MetalGl::graphics_dispatch(const GraphicsStage& stage,std::array<std::uint32_t,3> groups){@autoreleasepool{
    if(metal_skip_volume_dispatch(stage))return;
    if(!pending_clears_.empty())settle_shader_clears(std::span(&stage,1),1);
    graphics_trace_dispatch_pre(stage);if(!stage.shader){metal_note_unbound_dispatch("Dispatch");return;}const auto variant=reduction_variant(stage);auto& shader=variant?*variant:metal_as<MetalShader>(*stage.shader);metal_resolve_shader(device_,shader);auto e=compute_encoder();compute_order(e,&stage);
    if(metal_labels()){
        e.label=[NSString stringWithFormat:@"cs %016llx %ux%ux%u",static_cast<unsigned long long>(shader.content_key),groups[0],groups[1],groups[2]];hang_note(e.label.UTF8String);
        auto& note=hang_labels_.back();
        const auto remember=[&](const char* tag,unsigned index,const GraphicsView& v){if(!v.resource)return;auto& native=metal_resource(v.resource);if(!native.buffer)return;note.bindings.push_back({std::string(tag)+std::to_string(index),native.buffer,v.first,v.count,v.format});};
        for(unsigned i=0;i<stage.unordered.size();++i)remember("u",i,stage.unordered[i]);
        for(unsigned i=0;i<stage.resources.size() && i<8;++i)remember("t",i,stage.resources[i]);
        for(unsigned i=0;i<stage.constants.size() && i<2;++i)if(stage.constants[i]){auto& native=metal_resource(stage.constants[i]);if(native.buffer)note.bindings.push_back({"c"+std::to_string(i),native.slice?native.slice->buffer:native.buffer,std::uint64_t{native.slice?native.slice_offset:0U}+stage.constant_offsets[i],64,0});}
    }[e setComputePipelineState:shader.compute];graphics_bind(nil,e,stage,false);[e dispatchThreadgroups:MTLSizeMake(groups[0],groups[1],groups[2]) threadsPerThreadgroup:MTLSizeMake(shader.threads[0],shader.threads[1],shader.threads[2])];if(stage.statistics)stage.statistics->cs_invocations+=std::uint64_t{groups[0]}*groups[1]*groups[2]*shader.threads[0]*shader.threads[1]*shader.threads[2];graphics_trace_dispatch(stage,groups,{},0);if(metal_dispatch_sync())flush(true,"dispatch_sync");else if(metal_dispatch_commit())flush(false,"dispatch_commit");else ++pending_;batch_commit();}}
void MetalGl::graphics_mips(const GraphicsView& v){@autoreleasepool{settle_clears(v.resource.get());begin_texture_write("mips",metal_resource(v.resource));auto e=[commands_ blitCommandEncoder];MetalEncoderScope e_scope{e};if(metal_labels()){auto t=metal_texture(v);e.label=[NSString stringWithFormat:@"mips %ux%u levels%u fmt%u",static_cast<unsigned>(t.width),static_cast<unsigned>(t.height),static_cast<unsigned>(t.mipmapLevelCount),static_cast<unsigned>(t.pixelFormat)];hang_note(e.label.UTF8String);}[e generateMipmapsForTexture:metal_texture(v)];e_scope.end();graphics_pending_.push_back(v.resource);}}
void MetalGl::graphics_handoff(NativeGraphics& consumer,const GraphicsView& view){@autoreleasepool{
    // 命令執行緒代理：先清空其佇列，再交接給底層後端。
    NativeGraphics* target=&consumer;
    if(auto* proxy=dynamic_cast<MetalCommandThread*>(target)){proxy->graphics_sync();target=&proxy->inner();}
    auto* next=dynamic_cast<MetalGl*>(target);
    if(next==this)return;
    if(!next || next->device_.registryID!=device_.registryID){flush(true);return;}
    if(!handoff_event_ || handoff_value_==UINT64_MAX){flush(true);handoff_event_=[device_ newEvent];handoff_value_=0;}
    if(!handoff_event_){flush(true);return;}
    // 僅可消費最後呈現批次同一資源的訊號一次。新工作、不同 backing 或已退役的批次沿用完整交接。
    const bool signaled=view.resource && !commands_ && !side_commands_ && !side_capture_commands_ &&
        pending_clears_.empty() && !sparse_signal_ && sparse_wait_<=sparse_waited_ && !flights_.empty() &&
        flights_.back().return_signal && flights_.back().return_signal==metal_resource_use_identity(view.resource);
    if(signaled)flights_.back().return_signal=nullptr;
    else{
        begin_commands(false);if(view.resource)graphics_pending_.push_back(view.resource);
        const auto signal=++handoff_value_;[commands_ encodeSignalEvent:handoff_event_ value:signal];flush(false,"handoff");
    }
    const auto value=handoff_value_;
    next->begin_commands(false);
    // 將待交接資源納入一般 CPU read/write 等待與 GPU 生命週期追蹤。
    // 只依賴此資源的 CPU 存取會等待事件；無關的 discard buffer 可繼續準備。
    if(view.resource){next->graphics_pending_.push_back(view.resource);next->note_gpu_write(view.resource);} // 等事件後才可讀：讀它的細分不排到側邊緩衝。
    [next->commands_ encodeWaitForEvent:handoff_event_ value:value];
    next->pending_handoff_=view.resource?metal_resource_use_identity(view.resource):nullptr;
}}
void MetalGl::graphics_present(const GraphicsView& v){@autoreleasepool{
    metal_pass_trace_present();
    auto texture=metal_texture(v);if(texture.width!=width_ || texture.height!=height_)throw std::invalid_argument("交換鏈尺寸與共用呈現表面不符");begin_commands(true,"present");
    // 呈現保留交換鏈已編碼的 sRGB 值；格式轉換取樣不可再次解碼成線性值。
    if(texture.pixelFormat==MTLPixelFormatRGBA8Unorm_sRGB)texture=[texture newTextureViewWithPixelFormat:MTLPixelFormatRGBA8Unorm];
    else if(texture.pixelFormat==MTLPixelFormatBGRA8Unorm_sRGB)texture=[texture newTextureViewWithPixelFormat:MTLPixelFormatBGRA8Unorm];
    if(!texture)throw std::invalid_argument("無法建立交換鏈呈現 view");
    // 遊戲的 XeSS／FSR 與內建補幀、2 倍放大互斥。
    sync_external_upscaler();
    // 畫面內插：把這張畫面交給內插器，取得「上一張與這一張中間」的生成畫面，由 swap 先行呈現。
    interpolated_=nil;
    if(metal_frame_interpolation_wanted() && !external_upscaler_ && layer_){
        if(!interpolation_tried_){
            interpolation_tried_=true;interpolation_=metal_frame_interpolation_create(device_,width_,height_,color_.pixelFormat);
            // 只有內插器建立成功的表面才強制垂直同步並停用立即呈現；不支援時維持程式原本的呈現間隔。
            if(interpolation_){finish_immediate_present();interpolation_active_.store(true,std::memory_order_release);layer_.displaySyncEnabled=YES;}
        }
        interpolation_drop_=interpolation_skip();
        if(interpolation_ && !interpolation_drop_){
            // 診斷：X64ARM_PRESENT_INTERPOLATION_SYNC=1 時先等來源平面在 GPU 上完成，再編入內插（分辨內插器是否在命令緩衝執行前就讀取來源）。
            static const bool sync=[] {const char* text=std::getenv("X64ARM_PRESENT_INTERPOLATION_SYNC");return text && std::string_view(text)=="1";}();
            if(!sync)interpolated_=interpolation_->encode(commands_,texture);
            else if(interpolation_->convert(commands_,texture)){flush(true);begin_commands(true,"present");interpolated_=interpolation_->interpolate(commands_,texture);}
        }
    }
    if(texture.pixelFormat==color_.pixelFormat){auto e=[commands_ blitCommandEncoder];MetalEncoderScope e_scope{e};if(metal_labels()){e.label=@"blit";hang_note("blit");}[e copyFromTexture:texture sourceSlice:v.slice sourceLevel:v.level sourceOrigin:MTLOriginMake(0,0,0) sourceSize:MTLSizeMake(width_,height_,1) toTexture:color_ destinationSlice:0 destinationLevel:0 destinationOrigin:MTLOriginMake(0,0,0)];e_scope.end();}
    else {
        // 以 D3D9／OpenGL 既有的紋理管線做格式轉換，避免另建呈現 renderer。
        const auto saved=state_;const auto transforms=matrices_;const unsigned temporary=UINT32_MAX-1;
        // 取樣端（sample_gl_texture_2d）以 formats 的基底層判斷紋理完整；缺少時視為不完整而取到黑色後備紋理。
        Texture t;t.created=true;t.target=0xde1;t.native=texture;t.formats[0]=0x8058;t.min=t.mag=0x2600;t.s=t.t=0x812f;textures_[temporary]=t;
        state_=State{};state_.viewports[0].box={0,0,static_cast<double>(width_),static_cast<double>(height_)};state_.binding=temporary;state_.enabled.insert(0xde1);state_.texture_color_op=state_.texture_alpha_op=2;for(auto& stack:matrices_)stack={identity()};
        std::array<Vertex,6> quad{};const std::array<Vec,6> positions{{{-1,-1,0,1},{1,-1,0,1},{-1,1,0,1},{-1,1,0,1},{1,-1,0,1},{1,1,0,1}}};for(unsigned i=0;i<6;++i){quad[i].position=positions[i];quad[i].color={1,1,1,1};quad[i].texcoord={(positions[i][0]+1)*.5F,(1-positions[i][1])*.5F,0,1};}
        try{draw(quad,MTLPrimitiveTypeTriangle);}catch(...){state_=saved;matrices_=transforms;textures_.erase(temporary);throw;}state_=saved;matrices_=transforms;textures_.erase(temporary);
    }
    interpolation_fed_=true;
    graphics_pending_.push_back(v.resource);if(!swap())throw std::runtime_error("Metal drawable 無法呈現");graphics_capture_present(v);
}}

void MetalGl::graphics_export_frame(const GraphicsView& view,void* bytes,std::size_t length,std::uint32_t stride,std::shared_ptr<void> owner){@autoreleasepool{
    auto texture=metal_texture(view);
    auto buffer=exported_frame_.buffer(device_,bytes,length,owner);
    begin_commands(true,"blit");auto encoder=[commands_ blitCommandEncoder];MetalEncoderScope scope{encoder};
    const auto width=std::max(1U,view.resource->desc.width>>view.level),height=std::max(1U,view.resource->desc.height>>view.level);
    [encoder copyFromTexture:texture sourceSlice:view.slice sourceLevel:view.level sourceOrigin:MTLOriginMake(0,0,0) sourceSize:MTLSizeMake(width,height,1) toBuffer:buffer destinationOffset:0 destinationBytesPerRow:stride destinationBytesPerImage:static_cast<NSUInteger>(stride)*height];
    scope.end();graphics_pending_.push_back(view.resource);
    // 影格鎖釋放前完成寫入；消費端讀完才允許下一幀覆寫。
    flush(true);
}}
#include "metal_temporal_upscale.inc"
