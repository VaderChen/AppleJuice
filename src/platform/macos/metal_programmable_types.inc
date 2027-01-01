// 每批命令只保留一次資源所有權；雜湊查詢避免每次寫入都線性掃描全部 draw 的重複綁定。
bool metal_backing_generation_enabled(){static const bool value=[] {const auto* text=std::getenv("X64ARM_METAL_BACKING_GENERATION");return text && std::string_view(text)=="1";}();return value;}
// Direct3D 的語意名稱不分大小寫（輸入配置寫 POSITION、著色器簽章寫 Position 仍須對上）；所有語意比對共用這個函式。
inline bool metal_semantic_equal(std::string_view a,std::string_view b){
    const auto upper=[](char c){return c>='a' && c<='z'?static_cast<char>(c-'a'+'A'):c;};
    return a.size()==b.size() && std::equal(a.begin(),a.end(),b.begin(),[&](char x,char y){return upper(x)==upper(y);});
}
// 後端物件的型別都是 final：動態型別相同即可確定，省去 dynamic_cast 逐層比對（每次繪製十多次）。結果與 dynamic_cast 相同。
template<class T,class Base> T* metal_cast(Base* value) noexcept {
    static_assert(std::is_final_v<std::remove_cv_t<T>>);
    return value && typeid(*value)==typeid(T)?static_cast<T*>(value):nullptr;
}
template<class T,class Base> T& metal_as(Base& value){
    if(auto* native=metal_cast<T>(&value))return *native;
    throw std::bad_cast{};
}
struct MetalBufferBacking final:GraphicsObject {
    id<MTLBuffer> buffer;
    std::shared_ptr<GpuMemoryReservation> lease;
};
// D3D11 pipeline 狀態的快取鍵：以固定寬度的二進位欄位串接，取代每次繪圖的 ostringstream 格式化（DQ3 每次 DrawIndexed 約 42 µs 的主要成分）。
// 鍵只作 map 查找與串接，不被解析；相同欄位序列產生相同位元組。
// serial 為 D3D12 PSO 序號，或 D3D11 頂點著色器序號（另有佈局、混色與像素著色器序號）。
// strides 只填輸入佈局用到的槽位。
struct MetalFastPipelineKey {
    std::uint64_t serial{},layout_serial{},blend_serial{},pixel_serial{};
    std::array<std::uint32_t,8> colors{};std::uint32_t depth{},stencil{},samples{},topology{};std::array<std::uint32_t,2> alpha{};
    std::array<std::uint32_t,32> strides{};
    bool operator==(const MetalFastPipelineKey&)const=default;
};
struct MetalFastPipelineHash {
    std::size_t operator()(const MetalFastPipelineKey& key)const noexcept{
        std::uint64_t hash=key.serial*0x9E3779B97F4A7C15ULL;const auto mix=[&](std::uint64_t value){hash^=value+0x9E3779B97F4A7C15ULL+(hash<<6)+(hash>>2);};
        if(key.layout_serial){mix(key.layout_serial);mix(key.blend_serial);mix(key.pixel_serial);}
        for(const auto value:key.colors)mix(value);mix(key.depth);mix(key.stencil);mix(key.samples);mix(key.topology);mix(key.alpha[0]);mix(key.alpha[1]);
        for(const auto value:key.strides)mix(value);
        return static_cast<std::size_t>(hash);
    }
};
// 快速管線鍵命中時沿用的繪製計畫：管線、D3D 頂點槽對應的 Metal buffer index、超出 stride 改綁的額外 binding 與分層輸出旗標，
// 都只由 PSO（著色器、輸入佈局）與鍵內的附件格式／頂點跨距決定。
struct MetalFastPipeline {
    id<MTLRenderPipelineState> pipeline;std::array<int,32> slots;std::vector<std::array<std::uint32_t,3>> shifted;bool layered{};
    // 最近一次搭配的深度狀態（見 MetalGl::plan_depth_state）。
    mutable id<MTLDepthStencilState> depth{};mutable std::uint32_t depth_view{};mutable std::vector<std::uint8_t> depth_bytes{};
};
// D3D12 以不可變 PSO 識別輸入，layout 為零。D3D11 需同時核對 VS 和不可變輸入佈局，
// 保留完整序號以區分不同裝置物件與重用的客體位址。快取不持有著色器或緩衝區。
struct MetalPipelineInputKey {
    std::uint64_t serial{},layout{};
    bool operator==(const MetalPipelineInputKey&)const=default;
    struct Hash {
        std::size_t operator()(const MetalPipelineInputKey& key)const noexcept {
            return static_cast<std::size_t>(key.serial*0x9E3779B97F4A7C15ULL+key.layout);
        }
    };
};
// 只保存 attribute 對應的索引與用到的槽。緩衝、跨距與位移仍由每次繪製提供。
struct MetalPipelineInputs {
    std::vector<std::array<std::uint32_t,2>> inputs;
    std::uint32_t slots{};bool valid{true};
};
struct MetalPipelineKey {
    std::string bytes;
    explicit MetalPipelineKey(bool needed=true){if(needed)bytes.reserve(512);}
    template<class T> requires (std::is_integral_v<T> || std::is_enum_v<T>) && (!std::is_same_v<T,char>)
    MetalPipelineKey& operator<<(T value){const auto raw=static_cast<std::uint64_t>(static_cast<std::int64_t>(value));bytes.append(reinterpret_cast<const char*>(&raw),sizeof raw);return *this;}
    MetalPipelineKey& operator<<(char value){bytes.push_back(value);return *this;}
    MetalPipelineKey& operator<<(const char* text){bytes.append(text);bytes.push_back('\0');return *this;}
    MetalPipelineKey& operator<<(const std::string& text){bytes.append(text);bytes.push_back('\0');return *this;}
    MetalPipelineKey& operator<<(float value){bytes.append(reinterpret_cast<const char*>(&value),sizeof value);return *this;}
    MetalPipelineKey& operator<<(double value){bytes.append(reinterpret_cast<const char*>(&value),sizeof value);return *this;}
    // 固定格式的原始位元組（呼叫端負責長度前綴）；blend 描述等逐位元組展開會讓鍵膨脹約九倍。
    MetalPipelineKey& raw(const void* data,std::size_t size){bytes.append(static_cast<const char*>(data),size);return *this;}
    const std::string& str()const{return bytes;}
};
// 繪圖管線／頂點／render pass 描述的純值版本：欄位名稱與 Metal 描述物件相同，繪圖時先填這些值並據以組管線快取鍵，
// 只在快取未命中（或需要新的 render encoder）時才建立 Metal 描述物件；每次繪製不再配置與釋放數個 Objective-C 物件。
// 預設值與 Metal 描述物件的預設值相同。
struct MetalVertexSpec {
    struct Attribute {MTLVertexFormat format{MTLVertexFormatInvalid};NSUInteger offset{},bufferIndex{};};
    struct Layout {NSUInteger stride{};MTLVertexStepFunction stepFunction{MTLVertexStepFunctionPerVertex};NSUInteger stepRate{1};};
    std::array<Attribute,31> attributes;std::array<Layout,31> layouts;
    MTLVertexDescriptor* make()const{
        auto vertex=[MTLVertexDescriptor vertexDescriptor];
        for(unsigned i=0;i<attributes.size();++i)if(const auto& a=attributes[i];a.format!=MTLVertexFormatInvalid || a.offset || a.bufferIndex){auto out=vertex.attributes[i];out.format=a.format;out.offset=a.offset;out.bufferIndex=a.bufferIndex;}
        for(unsigned i=0;i<layouts.size();++i)if(const auto& l=layouts[i];l.stride || l.stepFunction!=MTLVertexStepFunctionPerVertex || l.stepRate!=1){auto out=vertex.layouts[i];out.stride=l.stride;out.stepFunction=l.stepFunction;out.stepRate=l.stepRate;}
        return vertex;
    }
};
struct MetalPipelineSpec {
    struct Color {
        MTLPixelFormat pixelFormat{MTLPixelFormatInvalid};BOOL blendingEnabled{NO};
        MTLBlendFactor sourceRGBBlendFactor{MTLBlendFactorOne},destinationRGBBlendFactor{MTLBlendFactorZero};MTLBlendOperation rgbBlendOperation{MTLBlendOperationAdd};
        MTLBlendFactor sourceAlphaBlendFactor{MTLBlendFactorOne},destinationAlphaBlendFactor{MTLBlendFactorZero};MTLBlendOperation alphaBlendOperation{MTLBlendOperationAdd};
        MTLColorWriteMask writeMask{MTLColorWriteMaskAll};
    };
    id<MTLFunction> vertexFunction,fragmentFunction;NSUInteger sampleCount{1};BOOL alphaToCoverageEnabled{NO};
    MTLPrimitiveTopologyClass inputPrimitiveTopology{MTLPrimitiveTopologyClassUnspecified};
    std::array<Color,8> colorAttachments;MTLPixelFormat depthAttachmentPixelFormat{MTLPixelFormatInvalid},stencilAttachmentPixelFormat{MTLPixelFormatInvalid};
    // 頂點描述：vertexDescriptor 指向本次繪製的純值描述；細分改用其管線的描述物件（vertexDescriptorObject）。
    const MetalVertexSpec* vertexDescriptor{};MTLVertexDescriptor* vertexDescriptorObject{};
    bool tessellation{};MTLTessellationPartitionMode tessellationPartitionMode{MTLTessellationPartitionModePow2};MTLWinding tessellationOutputWindingOrder{MTLWindingClockwise};
    NSUInteger maxTessellationFactor{16};MTLTessellationFactorFormat tessellationFactorFormat{MTLTessellationFactorFormatHalf};
    MTLTessellationFactorStepFunction tessellationFactorStepFunction{MTLTessellationFactorStepFunctionConstant};MTLTessellationControlPointIndexType tessellationControlPointIndexType{MTLTessellationControlPointIndexTypeNone};
    MTLRenderPipelineDescriptor* make()const{
        auto desc=[MTLRenderPipelineDescriptor new];desc.vertexFunction=vertexFunction;desc.fragmentFunction=fragmentFunction;desc.sampleCount=sampleCount;
        desc.alphaToCoverageEnabled=alphaToCoverageEnabled;desc.inputPrimitiveTopology=inputPrimitiveTopology;
        for(unsigned i=0;i<colorAttachments.size();++i){
            const auto& c=colorAttachments[i];auto a=desc.colorAttachments[i];a.pixelFormat=c.pixelFormat;a.blendingEnabled=c.blendingEnabled;
            a.sourceRGBBlendFactor=c.sourceRGBBlendFactor;a.destinationRGBBlendFactor=c.destinationRGBBlendFactor;a.rgbBlendOperation=c.rgbBlendOperation;
            a.sourceAlphaBlendFactor=c.sourceAlphaBlendFactor;a.destinationAlphaBlendFactor=c.destinationAlphaBlendFactor;a.alphaBlendOperation=c.alphaBlendOperation;a.writeMask=c.writeMask;
        }
        desc.depthAttachmentPixelFormat=depthAttachmentPixelFormat;desc.stencilAttachmentPixelFormat=stencilAttachmentPixelFormat;
        if(vertexDescriptor)desc.vertexDescriptor=vertexDescriptor->make();else if(vertexDescriptorObject)desc.vertexDescriptor=vertexDescriptorObject;
        if(tessellation){
            desc.tessellationPartitionMode=tessellationPartitionMode;desc.tessellationOutputWindingOrder=tessellationOutputWindingOrder;desc.maxTessellationFactor=maxTessellationFactor;
            desc.tessellationFactorFormat=tessellationFactorFormat;desc.tessellationFactorStepFunction=tessellationFactorStepFunction;desc.tessellationControlPointIndexType=tessellationControlPointIndexType;
        }
        return desc;
    }
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wunguarded-availability-new"
    // mesh 管線（GS 的 mesh 路徑）：附件、混色與取樣設定與一般管線相同，頂點與細分設定不適用。
    MTLMeshRenderPipelineDescriptor* make_mesh(id<MTLFunction> object,id<MTLFunction> mesh,NSUInteger per_mesh,NSUInteger payload,NSUInteger per_object=1)const{
        auto desc=[MTLMeshRenderPipelineDescriptor new];desc.objectFunction=object;desc.meshFunction=mesh;desc.fragmentFunction=fragmentFunction;
        desc.rasterSampleCount=sampleCount;desc.alphaToCoverageEnabled=alphaToCoverageEnabled;
        for(unsigned i=0;i<colorAttachments.size();++i){
            const auto& c=colorAttachments[i];auto a=desc.colorAttachments[i];a.pixelFormat=c.pixelFormat;a.blendingEnabled=c.blendingEnabled;
            a.sourceRGBBlendFactor=c.sourceRGBBlendFactor;a.destinationRGBBlendFactor=c.destinationRGBBlendFactor;a.rgbBlendOperation=c.rgbBlendOperation;
            a.sourceAlphaBlendFactor=c.sourceAlphaBlendFactor;a.destinationAlphaBlendFactor=c.destinationAlphaBlendFactor;a.alphaBlendOperation=c.alphaBlendOperation;a.writeMask=c.writeMask;
        }
        desc.depthAttachmentPixelFormat=depthAttachmentPixelFormat;desc.stencilAttachmentPixelFormat=stencilAttachmentPixelFormat;
        desc.payloadMemoryLength=payload;desc.maxTotalThreadsPerObjectThreadgroup=per_object;desc.maxTotalThreadsPerMeshThreadgroup=per_mesh;desc.maxTotalThreadgroupsPerMeshGrid=1024;
        return desc;
    }
#pragma clang diagnostic pop
};
// 深度／stencil 狀態的純值版本：未設定的 stencil 面與 Metal 預設相同（Always、Keep、遮罩全開），快取鍵與描述物件版本一致。
struct MetalDepthSpec {
    struct Stencil {
        MTLCompareFunction stencilCompareFunction{MTLCompareFunctionAlways};
        MTLStencilOperation stencilFailureOperation{MTLStencilOperationKeep},depthFailureOperation{MTLStencilOperationKeep},depthStencilPassOperation{MTLStencilOperationKeep};
        std::uint32_t readMask{UINT32_MAX},writeMask{UINT32_MAX};bool set{};
    };
    MTLCompareFunction depthCompareFunction{MTLCompareFunctionAlways};BOOL depthWriteEnabled{NO};Stencil frontFaceStencil,backFaceStencil;
    void stencil(bool back,MTLCompareFunction compare,MTLStencilOperation fail,MTLStencilOperation depth_fail,MTLStencilOperation pass,std::uint32_t read_mask,std::uint32_t write_mask){
        auto& face=back?backFaceStencil:frontFaceStencil;face={compare,fail,depth_fail,pass,read_mask,write_mask,true};
    }
    MTLDepthStencilDescriptor* make()const{
        auto depth=[MTLDepthStencilDescriptor new];depth.depthCompareFunction=depthCompareFunction;depth.depthWriteEnabled=depthWriteEnabled;
        for(unsigned i=0;i<2;++i)if(const auto& f=i?backFaceStencil:frontFaceStencil;f.set){
            auto stencil=make_metal_stencil(f.stencilCompareFunction,f.stencilFailureOperation,f.depthFailureOperation,f.depthStencilPassOperation,f.readMask,f.writeMask);
            if(i)depth.backFaceStencil=stencil;else depth.frontFaceStencil=stencil;
        }
        return depth;
    }
};
struct MetalPassSpec {
    struct Attachment {id<MTLTexture> texture;NSUInteger level{},slice{},depthPlane{};MTLLoadAction loadAction{MTLLoadActionDontCare};MTLStoreAction storeAction{MTLStoreActionStore};
        // loadAction 為 Clear 時的清除值（延後清除併入 pass 時設定）。
        MTLClearColor clearColor{0,0,0,0};double clearDepth{1};std::uint32_t clearStencil{};};
    std::array<Attachment,8> colorAttachments;Attachment depthAttachment,stencilAttachment;
    id<MTLBuffer> visibilityResultBuffer;NSUInteger renderTargetArrayLength{},renderTargetWidth{},renderTargetHeight{},defaultRasterSampleCount{};
    std::array<MTLSamplePosition,8> samplePositions{};NSUInteger samplePositionCount{};
    void setSamplePositions(const MTLSamplePosition* positions,NSUInteger count){samplePositionCount=std::min<NSUInteger>(count,samplePositions.size());std::copy_n(positions,samplePositionCount,samplePositions.begin());}
    MTLRenderPassDescriptor* make()const{
        auto pass=[MTLRenderPassDescriptor renderPassDescriptor];
        const auto copy=[](MTLRenderPassAttachmentDescriptor* out,const Attachment& a){out.texture=a.texture;out.level=a.level;out.slice=a.slice;out.depthPlane=a.depthPlane;out.loadAction=a.loadAction;out.storeAction=a.storeAction;};
        for(unsigned i=0;i<colorAttachments.size();++i)if(colorAttachments[i].texture){copy(pass.colorAttachments[i],colorAttachments[i]);pass.colorAttachments[i].clearColor=colorAttachments[i].clearColor;}
        if(depthAttachment.texture){copy(pass.depthAttachment,depthAttachment);pass.depthAttachment.clearDepth=depthAttachment.clearDepth;}
        if(stencilAttachment.texture){copy(pass.stencilAttachment,stencilAttachment);pass.stencilAttachment.clearStencil=stencilAttachment.clearStencil;}
        pass.visibilityResultBuffer=visibilityResultBuffer;
        if(renderTargetArrayLength)pass.renderTargetArrayLength=renderTargetArrayLength;
        if(renderTargetWidth)pass.renderTargetWidth=renderTargetWidth;if(renderTargetHeight)pass.renderTargetHeight=renderTargetHeight;
        if(defaultRasterSampleCount)pass.defaultRasterSampleCount=defaultRasterSampleCount;
        if(samplePositionCount)[pass setSamplePositions:samplePositions.data() count:samplePositionCount];
        return pass;
    }
};
// DISCARD 更換 backing 時回收舊 buffer：舊 buffer 在 GPU 用完（flight 退役）後進入池，下一次同長度的更換直接取用，
// 省掉 newBufferWithLength＋整段清零＋額度保留。池上限 64 MiB，超出即照常釋放。
// 池只保留 MTLBuffer，不保留 GPU 額度：入池即釋放額度（否則 Steam GPU 程序 256 MiB 額度會被池吃掉 64 MiB），
// 取用時重新保留，失敗就改走一般配置。X64ARM_METAL_DISCARD_POOL=0 關閉就地寫入與回收池，回到每次更換新 buffer。
bool metal_discard_pool_enabled(){static const bool value=[] {const auto* text=std::getenv("X64ARM_METAL_DISCARD_POOL");return !text || std::string_view(text)!="0";}();return value;}
#include "metal_buffer_pool.inc"
// 在途期間保活、批次完成時歸還池的暫存 buffer（幾何階段的輸入／輸出／計數）。
struct MetalPooledBuffer final:GraphicsObject {
    id<MTLBuffer> buffer;std::shared_ptr<MetalBufferPool> pool;
    ~MetalPooledBuffer() override {if(pool && buffer)pool->put(buffer);}
};
// CreateBuffer 建立的緩衝釋放後也交回同一個池，下一次同長度（頁對齊後）的 CreateBuffer 直接取用並清零，省掉 IOGPU 配置與釋放
// （雙人成行每幀約 40 次 CreateBuffer／Release，協調者約 5% 時間在 IOGPUResourceCreate／Finalize）。X64ARM_METAL_CREATE_POOL=0 關閉。
bool metal_create_pool_enabled(){static const bool value=[] {const auto* text=std::getenv("X64ARM_METAL_CREATE_POOL");return (!text || std::string_view(text)!="0") && metal_discard_pool_enabled() && !metal_backing_generation_enabled();}();return value;}
class MetalPendingObjects {
    static bool indexed(){static const bool value=[] {const auto* text=std::getenv("X64ARM_METAL_RESOURCE_INDEX");return !text || std::string_view(text)!="0";}();return value;}
    static std::uint64_t next_batch() noexcept {static std::atomic<std::uint64_t> next{0};return next.fetch_add(1,std::memory_order_relaxed)+1;}
    std::vector<std::shared_ptr<GraphicsObject>> objects_;
    // 每個批次（清單實例；清空或被移走後換新）有唯一編號，加入時寫入物件的 pending_stamp：同批重複加入只比對編號，
    // 不查雜湊表、不配置節點（每次繪製都重複加入同一批目標、著色器與常數緩衝）。不同後端同時加入同一物件時
    // 編號互相覆寫，最多造成重複項目，不會漏加。contains 很少呼叫（等資源閒置、更換 backing），第一次查詢時才建立索引。
    std::uint64_t batch_{next_batch()};
    mutable std::unordered_set<const GraphicsObject*> index_;mutable bool index_valid_{};
    template<class T> void append(const std::shared_ptr<T>& object){
        GraphicsObject* raw=object.get();
        if(!indexed()){objects_.push_back(object);return;}
        if(!raw)return;
        std::atomic_ref<std::uint64_t> stamp(raw->pending_stamp);
        if(stamp.load(std::memory_order_relaxed)==batch_)return;
        objects_.push_back(object);stamp.store(batch_,std::memory_order_relaxed);
        if(index_valid_)index_.insert(raw);
    }
public:
    MetalPendingObjects()=default;
    MetalPendingObjects(const MetalPendingObjects&)=delete;MetalPendingObjects& operator=(const MetalPendingObjects&)=delete;
    MetalPendingObjects(MetalPendingObjects&& other) noexcept {*this=std::move(other);}
    MetalPendingObjects& operator=(MetalPendingObjects&& other) noexcept {
        objects_=std::move(other.objects_);index_=std::move(other.index_);index_valid_=other.index_valid_;batch_=other.batch_;tables=other.tables;
        other.objects_.clear();other.index_.clear();other.index_valid_=false;other.batch_=next_batch();other.tables=false;return *this;
    }
    template<class T> void push_back(const std::shared_ptr<T>& object);
    auto end(){return objects_.end();}
    template<class Iterator> void insert(std::vector<std::shared_ptr<GraphicsObject>>::iterator,Iterator first,Iterator last){for(;first!=last;++first)push_back(*first);}
    bool contains(const GraphicsObject* object)const{
        if(!indexed())return std::any_of(objects_.begin(),objects_.end(),[&](const auto& value){return value.get()==object;});
        if(!index_valid_){index_.clear();index_.reserve(objects_.size());for(const auto& value:objects_)index_.insert(value.get());index_valid_=true;}
        return index_.contains(object);
    }
    // 本批次綁定過 D3D12 描述元表：表內資源不在清單中，曾被表引用的資源一律視為可能使用中。
    bool tables{};
    void clear(){objects_.clear();index_.clear();index_valid_=false;batch_=next_batch();tables=false;}
};
// 與固定管線共用 MetalGl；本檔只提供資源與可程式化管線的共用資料。
// D3D12 heap 的 Metal 對應：每種儲存模式（Private／Shared）一個 placement heap，第一次需要時才配置整個 heap 大小，
// placed 資源依偏移建立而共用記憶體（別名）。hazard tracking 設為 tracked：Metal 以 heap 為單位保守追蹤，
// 別名資源之間的先後順序不會因為是不同的 MTLResource 而被重疊執行。
// 診斷：X64ARM_TRACE_METAL_HEAPS=2 逐筆記錄 placed 資源的建立與釋放範圍，供離線模擬堆積的實際使用量。
static bool metal_place_trace(){static const bool enabled=[] {const auto* text=std::getenv("X64ARM_TRACE_METAL_HEAPS");return text && std::string_view(text)=="2";}();return enabled;}
struct MetalHeap final:GraphicsHeap {
    std::mutex mutex;
    std::array<id<MTLHeap>,2> heaps{};std::array<std::shared_ptr<GpuMemoryReservation>,2> leases{};std::array<bool,2> failed{};
    // 被描述元表引用時加入 residency set 的是整個 heap（heap 內資源不能個別加入）。
    id residency;std::array<bool,2> resident{};
    // 分段：Metal 的 placement heap 只要有任何資源被 GPU 使用，整塊就占用實體記憶體。遊戲的貼圖池常以 64 MiB 為單位建立、實際只放一部分，
    // 所以貼圖第一次放到某個範圍時只配置那個範圍（對齊 64 KiB、不與既有分段重疊），
    // 之後放在同一範圍內的資源共用該分段，維持別名；分段內最後一個資源釋放時一併釋放記憶體。與既有分段只有部分重疊的資源另建分段：
    // 兩者不共用記憶體，D3D12 規定別名資源啟用後內容未定義，須先初始化。分段總和會超過 heap 大小時改回整塊。
    // 緩衝（可能依賴別名後的內容）與分塊對映一律使用整塊。X64ARM_METAL_HEAP_SEGMENTS=0 關閉，其他數值為對齊單位（位元組）。
    struct Segment {std::uint64_t begin{},end{};std::weak_ptr<MetalHeap> heap;};
    std::vector<Segment> segments;std::uint64_t origin{};bool segmented{}; // origin／segmented：這個物件本身是分段時，在原 heap 內的起點。
    std::shared_ptr<MetalHeap> segment(std::uint64_t offset,std::uint64_t length,std::uint64_t align,MTLStorageMode mode){
        static const std::uint64_t unit=[] {const auto* text=std::getenv("X64ARM_METAL_HEAP_SEGMENTS");const auto value=text?std::strtoull(text,nullptr,0):UINT64_C(65536);
            return value && (value<65536 || (value&(value-1)))?UINT64_C(65536):static_cast<std::uint64_t>(value);}();
        if(!unit || mode!=MTLStorageModePrivate || !length)return nullptr;
        const std::lock_guard lock(mutex);
        if(heaps[0] || failed[0])return nullptr;
        std::erase_if(segments,[](const Segment& s){return s.heap.expired();});
        const auto limit=offset+length;auto first=offset&~(unit-1),last=std::min((limit+unit-1)&~(unit-1),size);std::uint64_t used=0;
        for(const auto& s:segments){
            if(s.begin<=offset && limit<=s.end && !((offset-s.begin)%align))if(auto live=s.heap.lock())return live;
            used+=s.end-s.begin;
            if(s.end<=offset)first=std::max(first,s.end);else if(s.begin>=limit)last=std::min(last,s.begin);
        }
        if((offset-first)%align)first=offset;
        if(used+(last-first)>size || last-first==size)return nullptr;
        auto part=std::make_shared<MetalHeap>();part->size=last-first;part->zeroed=false;part->origin=first;part->segmented=true; // 新配置的 GPU 記憶體內容為零，不需另外清除。
        segments.push_back({first,last,part});return part;
    }
    id<MTLHeap> get(id<MTLDevice> device,MTLStorageMode mode){
        const std::size_t index=mode==MTLStorageModeShared?1:0;const std::lock_guard lock(mutex);
        if(heaps[index] || failed[index])return heaps[index];
        try{
            auto descriptor=[MTLHeapDescriptor new];descriptor.type=MTLHeapTypePlacement;descriptor.storageMode=mode;
            // 分塊（placement sparse）資源的磚可對映到這個 heap：D3D12 的磚是 64 KiB（只對 64 KiB 倍數大小的 heap 設定，不改變其他 heap 的配置條件）。
            if(!segmented && !(size%65536))if(@available(macOS 26.0,*))descriptor.maxCompatiblePlacementSparsePageSize=MTLSparsePageSize64;
            descriptor.cpuCacheMode=MTLCPUCacheModeDefaultCache;descriptor.hazardTrackingMode=MTLHazardTrackingModeTracked;descriptor.size=static_cast<NSUInteger>(size);
            static const bool trace=std::getenv("X64ARM_TRACE_METAL_HEAPS")!=nullptr;  // 診斷：每次實際配置的大小、模式與耗時
            const auto begin=std::chrono::steady_clock::now();
            leases[index]=reserve_gpu_memory(static_cast<std::size_t>(size));heaps[index]=[device newHeapWithDescriptor:descriptor];
            // D3D12 heap 建立時內容為零：配置後以涵蓋整個 heap 的緩衝清零（共享以 CPU、私有以 GPU blit 同步完成），
            // 之後放進來的 placed 資源第一次使用前讀到的是 0，與 Windows 相同（再次別名時的殘留內容由應用程式負責初始化）。
            if(heaps[index] && zeroed){
                constexpr auto options_tracked=MTLResourceHazardTrackingModeTracked;
                NSUInteger length=static_cast<NSUInteger>(size);
                const auto need=[device heapBufferSizeAndAlignWithLength:length options:(index?MTLResourceStorageModeShared:MTLResourceStorageModePrivate)|options_tracked];
                if(need.size>heaps[index].size)length=static_cast<NSUInteger>(heaps[index].size)&~static_cast<NSUInteger>(std::max<NSUInteger>(need.align,1)-1);
                if(id<MTLBuffer> span=[heaps[index] newBufferWithLength:length options:(index?MTLResourceStorageModeShared:MTLResourceStorageModePrivate)|options_tracked offset:0]){
                    if(index)std::memset(span.contents,0,span.length);
                    else{
                        static id<MTLCommandQueue> queue=[device newCommandQueue];
                        id<MTLCommandBuffer> command=[queue commandBuffer];id<MTLBlitCommandEncoder> blit=[command blitCommandEncoder];
                        [blit fillBuffer:span range:NSMakeRange(0,span.length) value:0];[blit endEncoding];[command commit];[command waitUntilCompleted];
                    }
                }
            }
            if(trace)std::fprintf(stderr,"[metal_heap] allocate %llu MiB %s heap=%p both=%d zeroed=%d %.2f ms\n",static_cast<unsigned long long>(size>>20),index?"shared":"private",
                static_cast<const void*>(this),heaps[0] && heaps[1]?1:0,zeroed?1:0,
                std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-begin).count());
        }catch(const std::bad_alloc&){}
        if(!heaps[index]){leases[index].reset();failed[index]=true;}
        return heaps[index];
    }
    ~MetalHeap() override {
        if(static const bool trace=std::getenv("X64ARM_TRACE_METAL_HEAPS")!=nullptr;trace && (heaps[0] || heaps[1]))
            std::fprintf(stderr,"[metal_heap] release %llu MiB heap=%p private=%d shared=%d\n",static_cast<unsigned long long>(size>>20),static_cast<const void*>(this),heaps[0]?1:0,heaps[1]?1:0);
        if(residency){if(@available(macOS 15.0,*))for(std::size_t i=0;i<2;++i)if(resident[i] && heaps[i])[(id<MTLResidencySet>)residency removeAllocation:(id<MTLAllocation>)heaps[i]];}
    }
};
// 診斷（X64ARM_METAL_ALTERNATE=<項目>:<幀數>）：同一輪執行內每隔固定幀數交替開關一項設定，分別累計 GPU 時間。
// 主機上其他 GPU 工作的干擾平均落在兩邊，以相鄰區塊成對比較即可判斷差異，不必等主機閒置。
// 項目 reduction＝所有離散取樣器著色器改用 MIN／MAX 模擬版（相當於整個程序啟用）；tiles＝連續的分塊對映更新不合併；
// flights＝在途上限 16；idle＝提早提交門檻 48；stages＝頂點階段不等前一個 pass 的片段階段。以 + 連接多個項目時各占區塊序號的一個位元，一輪即可分別比較。
class MetalAlternate {
    std::string name_;std::vector<std::string> items_;std::uint64_t period_{},frame_{};std::atomic<std::uint64_t> published_{};
    std::mutex mutex_;std::uint64_t block_{},frames_{},gpu_ns_{},buffers_{};double last_end_{};
    std::uint64_t phase(std::uint64_t block) const noexcept {return block&((std::uint64_t{1}<<items_.size())-1);}
public:
    MetalAlternate(){
        const auto* value=std::getenv("X64ARM_METAL_ALTERNATE");if(!value)return;
        const std::string_view text=value;const auto colon=text.find(':');if(colon==std::string_view::npos)return;
        name_=text.substr(0,colon);
        for(std::size_t at=0;at<=name_.size();){const auto end=std::min(name_.find('+',at),name_.size());items_.push_back(name_.substr(at,end-at));at=end+1;}
        period_=std::strtoull(std::string(text.substr(colon+1)).c_str(),nullptr,10);
    }
    static MetalAlternate& instance(){static MetalAlternate value;return value;}
    bool active() const noexcept {return period_!=0;}
    bool has(std::string_view name) const noexcept {return period_ && std::find(items_.begin(),items_.end(),name)!=items_.end();}
    // 以下兩個函式只在編碼執行緒使用。
    bool on(std::string_view name,bool fallback) const noexcept {
        if(period_)for(std::size_t i=0;i<items_.size();++i)if(items_[i]==name)return (phase(frame_/period_)>>i&1U)!=0;
        return fallback;
    }
    std::uint64_t submitted(bool presenting) noexcept {const auto block=frame_/period_;if(presenting)published_.store(++frame_/period_,std::memory_order_relaxed);return block;}
    // 任何執行緒：以最近一次 Present 之後的區塊判斷。
    bool shared_on(std::string_view name,bool fallback) const noexcept {
        if(period_)for(std::size_t i=0;i<items_.size();++i)if(items_[i]==name)return (phase(published_.load(std::memory_order_relaxed))>>i&1U)!=0;
        return fallback;
    }
    // 命令緩衝完成（同一佇列依序）：重疊的部分只算一次；換區塊時印出前一個完整區塊。
    void completed(std::uint64_t block,double start,double end,bool presenting){
        const std::lock_guard lock(mutex_);
        if(block!=block_){
            if(frames_)std::fprintf(stderr,"[metal_alternate] %s block=%llu on=%llu frames=%llu buffers=%llu gpu_ms=%.3f end=%.6f\n",name_.c_str(),static_cast<unsigned long long>(block_),
                static_cast<unsigned long long>(phase(block_)),static_cast<unsigned long long>(frames_),static_cast<unsigned long long>(buffers_),static_cast<double>(gpu_ns_)/1e6/static_cast<double>(frames_),last_end_);
            block_=block;frames_=gpu_ns_=buffers_=0;
        }
        if(end>std::max(start,last_end_))gpu_ns_+=static_cast<std::uint64_t>((end-std::max(start,last_end_))*1e9);
        last_end_=std::max(last_end_,end);++buffers_;frames_+=presenting;
    }
};
// 診斷（X64ARM_TRACE_GRAPHICS_STATS）：graphics_resource 建立、尚未釋放的資源依實際大小分級的個數、應用程式要求的位元組與實際配置的位元組。
struct MetalResourceCensus {
    static constexpr std::array<std::uint64_t,8> limits{256,1024,4096,16384,65536,1U<<20,16U<<20,UINT64_MAX};
    struct Class {std::atomic<std::int64_t> count{},wanted{},stored{};};
    std::array<std::array<Class,8>,2> classes; // [貼圖][大小級距]
    std::array<std::atomic<std::uint64_t>,4> small{}; // 建立過的 4 KiB 以下緩衝：常數、頂點／索引等、SRV／UAV、無用途旗標。
    static MetalResourceCensus* instance(){static MetalResourceCensus* const value=std::getenv("X64ARM_TRACE_GRAPHICS_STATS")?new MetalResourceCensus:nullptr;return value;}
    void add(bool texture,std::uint64_t wanted,std::uint64_t stored,int sign) noexcept {
        std::size_t at=0;while(wanted>limits[at])++at;auto& c=classes[texture][at];
        c.count+=sign;c.wanted+=sign*static_cast<std::int64_t>(wanted);c.stored+=sign*static_cast<std::int64_t>(stored);
    }
    std::string text()const{
        std::string out;for(unsigned kind=0;kind<2;++kind){out+=kind?" metal_live_textures=":" metal_live_buffers=";
            for(std::size_t i=0;i<limits.size();++i)if(const auto& c=classes[kind][i];c.count)
                out+="<="+(i+1==limits.size()?std::string("max"):std::to_string(limits[i]))+":"+std::to_string(c.count)+"/"+std::to_string(c.wanted)+"/"+std::to_string(c.stored)+",";}
        out+=" metal_small_buffers_created=";for(const auto& n:small)out+=std::to_string(n)+"/";
        return out;
    }
};
#include "metal_constant_slices.inc"
// D24 深度目標的量化狀態（見 metal_depth24.inc）：mode 為這一輪採用的方向（0 不量化、1 往小、2 往大），prepared 為正在準備的方向，
// 其餘是上次清除以來看到的繪製。blocked 一旦成立就不再嘗試。
struct MetalDepth24 {std::uint8_t mode{},prepared{};bool equal{},down{},up{},waiting{},raw{},blocked{};std::uint16_t draws{};};
struct MetalResource final:GraphicsResource {
    MetalDepth24 depth24;
    std::array<std::uint64_t,2> census{}; // 已計入統計的要求與配置位元組；0 表示未計入。
    // 零複製緩衝的宿主記憶體擁有者：宣告在 buffer 之前，解構時最後釋放（buffer 先放掉對記憶體的引用）。
    std::shared_ptr<void> host_owner;
    // placed 資源所屬的 heap：宣告在 buffer／texture 之前，資源物件先釋放、heap 最後才釋放。
    std::shared_ptr<MetalHeap> placement;
    std::uint64_t placed_offset{},placed_size{}; // placed 資源在 heap 內的範圍（Metal 的實際需求大小）。
    // 分塊資源（placement sparse）：曾對映過的 heap 保留到資源釋放（磚仍指向它們的記憶體）。
    std::vector<std::shared_ptr<MetalHeap>> tile_heaps;bool sparse{};
    std::vector<std::uint8_t> mapped_tiles; // 保留緩衝各磚是否已對映。
    std::shared_ptr<MetalHeap> zero_tile; // 稀疏緩衝解除對映的磚改指向這塊全零的磚（見 graphics_update_tile_mappings）。
    bool committed_tiles{}; // 小型保留緩衝：以一般緩衝承載全部磚，對映更新不需動作（見 graphics_resource_reserved）。
    id<MTLBuffer> buffer;id<MTLTexture> texture;
    std::shared_ptr<GpuMemoryReservation> lease;
    std::shared_ptr<MetalBufferBacking> backing;
    // 自上次全部等待以來，這個緩衝是否可能有 GPU 複製寫入尚未完成（CPU 直接寫入不算）。
    // CPU 需要讀取內容的路徑（幾何著色器的索引範圍）只在此時才等 GPU；UAV／串流輸出目標另依 bind 判斷。
    bool gpu_written{};
    // 最後一次被 GPU 寫入（上傳、複製）時的主命令緩衝序號＋1；等於目前序號＋1 表示寫入就在尚未提交的主命令緩衝內。
    // 細分因子的 compute 只有在它讀的緩衝都沒有這種寫入時，才可以排到主命令緩衝之前（見 MetalGl::side_commands_）。
    std::uint64_t gpu_write_mark{};
    // 最近的 GPU 寫入（上傳、複製）位元組範圍與同一種標記：CPU 讀取前只等與讀取範圍重疊、尚未完成的寫入。
    // 大塊共用的緩衝每幀都有別處被複製，只看整塊旗標會讓每次讀取都等 GPU 排空。
    // 筆數固定；滿了先丟已完成的，再把最舊的兩筆合併（範圍取聯集、標記取較新者），因此只可能多等，不會少等。
    struct GpuWrite {std::uint64_t begin,end,mark;};
    std::vector<GpuWrite> gpu_writes;
    void note_write(std::uint64_t begin,std::uint64_t end,std::uint64_t mark,std::uint64_t completed){
        if(!gpu_writes.empty()){auto& last=gpu_writes.back();
            if(last.mark==mark && begin<=last.end && last.begin<=end){last.begin=std::min(last.begin,begin);last.end=std::max(last.end,end);return;}}
        if(gpu_writes.size()>=16)std::erase_if(gpu_writes,[&](const auto& write){return write.mark<=completed;});
        if(gpu_writes.size()>=16){
            auto& second=gpu_writes[1];const auto& first=gpu_writes[0];
            second={std::min(first.begin,second.begin),std::max(first.end,second.end),std::max(first.mark,second.mark)};gpu_writes.erase(gpu_writes.begin());
        }
        gpu_writes.push_back({begin,end,mark});
    }
    // 與 [begin,end) 重疊的寫入中最晚的標記；0 表示沒有。
    std::uint64_t write_mark(std::uint64_t begin,std::uint64_t end)const{
        std::uint64_t mark=0;for(const auto& write:gpu_writes)if(write.begin<end && begin<write.end)mark=std::max(mark,write.mark);return mark;}
    // 依序語義（D3D11）的 dispatch 重疊判斷：最後一次被 dispatch 讀取、寫入時的屏障世代（見 MetalGl::compute_order_implicit）。
    std::uint64_t compute_read_epoch{},compute_write_epoch{};
    // 被 DISCARD 更換下來的舊 backing：最後一個持有者（flight 或更換點）釋放時交回池。
    std::shared_ptr<MetalBufferPool> recycle;
    // 被 D3D12 描述元表引用時加入的 residency set；資源釋放時一併移除。
    id residency;
    // D3D12 描述元不擁有資源。view 可在 shader view 快取淘汰後繼續供描述元使用，
    // 但最後一個資源引用釋放時，也必須放掉描述元保留的宿主 texture／buffer view。
    // 描述元副本共用同一個 token；資源只保留弱引用，避免形成循環。
    struct DescriptorTexture {id<MTLTexture> texture;explicit DescriptorTexture(id<MTLTexture> value):texture(value){}};
    std::map<const void*,std::weak_ptr<DescriptorTexture>> descriptor_textures;
    std::size_t descriptor_prune_at{64};
    std::shared_ptr<void> retain_descriptor_texture(id<MTLTexture> value){
        const auto key=(__bridge const void*)value;
        auto& weak=descriptor_textures[key];
        if(auto live=weak.lock())return live;
        auto live=std::make_shared<DescriptorTexture>(value);weak=live;
        // 按倍增門檻回收失效索引，避免反覆更新描述元時累積弱引用，也不逐次掃描大表。
        if(descriptor_textures.size()>=descriptor_prune_at){
            std::erase_if(descriptor_textures,[](const auto& entry){return entry.second.expired();});
            descriptor_prune_at=std::max<std::size_t>(64,descriptor_textures.size()*2);
        }
        return live;
    }
    ~MetalResource() override {
        if(census[0])if(auto* c=MetalResourceCensus::instance())c->add(desc.dimension!=1,census[0],census[1],-1);
        if(placement && metal_place_trace())std::fprintf(stderr,"[metal_place] - heap=%p offset=%llu size=%llu\n",static_cast<const void*>(placement.get()),
            static_cast<unsigned long long>(placed_offset),static_cast<unsigned long long>(placed_size));
        for(auto& [key,weak]:descriptor_textures){(void)key;if(auto live=weak.lock())live->texture=nil;}
        if(residency){if(@available(macOS 15.0,*))[(id<MTLResidencySet>)residency removeAllocation:(id<MTLAllocation>)(texture?(id)texture:(id)buffer)];}
        if(recycle && buffer && !texture)recycle->put(buffer);
    }
    // shader 用的 texture view／typed buffer view：每次繪製重建約占綁定成本四成。鍵含目前 backing 的位址，
    // backing 更換（DISCARD、重新配置）後整批丟棄；同一 backing 物件上的 view 內容與 backing 共用，可跨命令重用。
    struct ShaderView {const void* base{};std::array<std::uint32_t,6> key{};id<MTLTexture> view;};
    std::vector<ShaderView> shader_views;
    template<class Make> id<MTLTexture> shader_view(const void* base,const std::array<std::uint32_t,6>& key,Make&& make){
        static const bool enabled=[] {const auto* text=std::getenv("X64ARM_METAL_VIEW_CACHE");return !text || std::string_view(text)!="0";}();
        if(!enabled)return make();
        for(const auto& entry:shader_views)if(entry.base==base && entry.key==key)return entry.view;
        std::erase_if(shader_views,[&](const auto& entry){return entry.base!=base;});
        auto view=make();
        if(shader_views.size()>=16)shader_views.erase(shader_views.begin());
        shader_views.push_back({base,key,view});return view;
    }
    // 常數 buffer 不允許 GPU 寫入綁定；保存最後排程的 CPU 內容，GPU copy 目的端必須失效。
    std::vector<std::uint8_t> constant_bytes;
    bool constant_bytes_valid{};
    // 目前內容所在的共用區塊切片（見 metal_constant_slices.inc）；有切片時 buffer 內是舊內容，只由編碼執行緒存取。
    // slice_serial：換到切片當下的批次序號，該批次完成後 GPU 即不再使用 buffer。slice_home：建立切片的後端編號；
    // slice_resident：在該後端 residents 表的位置。
    std::shared_ptr<MetalConstantChunk> slice;std::uint32_t slice_offset{};std::uint64_t slice_serial{},slice_home{};std::uint32_t slice_resident{UINT32_MAX};bool slice_pinned{};
    [[nodiscard]] std::uint8_t* slice_bytes()const noexcept {return slice->bytes+slice_offset;}
    static bool constant_snapshot_enabled(){static const bool value=[] {const auto* text=std::getenv("X64ARM_METAL_CONSTANT_UPLOAD_SNAPSHOT");return !text || std::string_view(text)=="1";}();return value;}
    bool constant_snapshot_eligible()const{return constant_snapshot_enabled() && buffer && desc.dimension==1 && desc.bind==4 && desc.width<=65536;}
    bool constant_bytes_match(std::span<const std::uint8_t> data,std::uint32_t offset)const{
        if(slice)return constant_snapshot_enabled() && offset<=desc.width && data.size()<=desc.width-offset && !std::memcmp(data.data(),slice_bytes()+offset,data.size());
        return constant_snapshot_eligible() && constant_bytes_valid && offset<=constant_bytes.size() &&
            data.size()<=constant_bytes.size()-offset && std::equal(data.begin(),data.end(),constant_bytes.begin()+offset);
    }
    void remember_constant_bytes(std::span<const std::uint8_t> data,std::uint32_t offset){
        if(!constant_snapshot_eligible())return;
        if(!constant_bytes_valid){
            if(offset || data.size()!=desc.width)return;
            try{constant_bytes.assign(data.begin(),data.end());constant_bytes_valid=true;}catch(const std::bad_alloc&){constant_bytes_valid=false;}
        }else std::copy(data.begin(),data.end(),constant_bytes.begin()+offset);
    }
};
template<class T> void MetalPendingObjects::push_back(const std::shared_ptr<T>& object){
    // 捕捉實際編碼時的不可變 backing，避免後續更換 buffer 後依邏輯身分誤判使用範圍。
    // 先保存 backing；即使後續配置節點失敗，已編碼工作的實體額度仍有所有者。
    if(metal_backing_generation_enabled())if(auto* resource=dynamic_cast<MetalResource*>(static_cast<GraphicsObject*>(object.get()));resource && resource->backing)append(resource->backing);
    append(object);
}
const GraphicsObject* metal_resource_use_identity(const std::shared_ptr<GraphicsResource>& resource){
    if(metal_backing_generation_enabled())if(auto* native=dynamic_cast<MetalResource*>(resource.get());native && native->backing)return native->backing.get();
    return resource.get();
}
// 批次是否使用資源：明確綁定，或批次用過描述元表且資源曾被描述元表引用（residency set 成員）。
bool metal_batch_uses(const MetalPendingObjects& objects,const std::shared_ptr<GraphicsResource>& resource){
    if(objects.contains(metal_resource_use_identity(resource)))return true;
    if(!objects.tables)return false;
    const auto* native=dynamic_cast<const MetalResource*>(resource.get());return native && native->residency;
}
struct MetalVarying {
    std::string name,semantic;
    unsigned index{},components{},type{},system{};
    unsigned clip_offset{},clip_count{};
};
// 非同步編譯中的 Metal 函式庫：完成回呼只寫入這個共享狀態；第一次用到著色器時（命令執行緒的繪製／運算）才等待。
struct MetalPendingLibrary {
    std::mutex mutex;std::condition_variable ready;bool done{};
    std::optional<detail::ShaderCacheKey> warm_key;
    id<MTLLibrary> library;std::string error;NSString* entry;
    detail::CompactBytes compute_source; // 編譯期間保留錯誤診斷（壓縮），成功後立即釋放。
    // 運算著色器：函式庫完成後立即在背景建立 compute pipeline（每個約 100 ms），第一次運算時直接取用，不在命令執行緒同步建立。
    // compute_pending 表示背景建立已排入；compute_done 後 compute 為結果（nil 時改走同步建立以取得錯誤訊息）。
    bool compute_pending{},compute_done{};id<MTLComputePipelineState> compute;
    // 管線建好後不再需要函式庫：每個運算函式庫留住約 60 KB 的 Metal 中間碼。keep_library 用於同一函式庫還有其他入口的情形。
    bool keep_library{};
    // 低優先權送出的編譯（見 metal_queue_shader_library）：urgent 以呼叫者的優先權重做同一份（運算著色器做到管線），先完成者生效；
    // 不再需要時立即釋放（它持有 MSL 原文，也反過來持有這個物件）。
    bool low{},urged{};dispatch_block_t urgent;
    std::vector<dispatch_block_t> finished; // 編譯完成（成功或失敗）後各呼叫一次，見 metal_when_library_done
};
// 發布編譯結果（先完成者生效），喚醒等待者並執行登記的完成工作；完成工作在鎖外執行。
inline void metal_publish_library(const std::shared_ptr<MetalPendingLibrary>& pending,id<MTLLibrary> library,NSError* failure){
    std::vector<dispatch_block_t> finished;
    {const std::lock_guard lock(pending->mutex);
        if(pending->done)return;
        pending->library=library;
        if(!library)pending->error=failure?std::string(failure.localizedDescription.UTF8String):std::string("未知錯誤");
        else pending->compute_source.clear();
        pending->done=true;pending->ready.notify_all();finished.swap(pending->finished);}
    for(dispatch_block_t work:finished)work();
}
inline void metal_when_library_done(const std::shared_ptr<MetalPendingLibrary>& pending,dispatch_block_t work){
    {const std::lock_guard lock(pending->mutex);if(!pending->done){pending->finished.push_back(work);return;}}
    work();
}
// 有人要用尚未完成的低優先權編譯：以目前執行緒的優先權另外送出一次。呼叫端不得持 pending->mutex。
inline void metal_urge_library(const std::shared_ptr<MetalPendingLibrary>& pending){
    if(!pending)return;
    dispatch_block_t run=nil;
    {const std::lock_guard lock(pending->mutex);if(!pending->low || pending->urged || !pending->urgent)return;pending->urged=true;run=pending->urgent;}
    run();
}
// 運算著色器的 compute pipeline 背景建立（X64ARM_METAL_ASYNC_COMPUTE_PIPELINE=0 關閉）。呼叫端不得持 pending->mutex：
// 已快取的 pipeline 可能在同一執行緒同步呼叫完成回呼，回呼內會取同一把鎖。函式庫完成與排入之間若已被第一次使用取走，
// 使用端改走同步建立，這次背景結果只是多做的工作。
// urgent：升級後的函式庫，不論低優先權的那次是否已排入都另外建立一次，先完成者生效。
// slot：低優先權編譯的在途名額（見 MetalCompileGate），管線完成才歸還。
inline void metal_prebuild_compute(id<MTLDevice> device,const std::shared_ptr<MetalPendingLibrary>& pending,id<MTLLibrary> library,bool urgent=false,
                                   const std::shared_ptr<void>& slot={}){
    static const bool enabled=[] {const auto* value=std::getenv("X64ARM_METAL_ASYNC_COMPUTE_PIPELINE");return !value || std::string_view(value)!="0";}();
    if(!enabled || !library)return;
    id<MTLFunction> function=[library newFunctionWithName:pending->entry];if(!function)return;
    {std::lock_guard lock(pending->mutex);if(pending->compute_done || (pending->compute_pending && !urgent))return;pending->compute_pending=true;}
    // block 擷取 C++ 參照時不複製物件：先複製 shared_ptr，回呼持有自己的所有權（參數是參照，函式返回後即懸空）。
    auto owner=pending;auto held=slot;
    [device newComputePipelineStateWithFunction:function completionHandler:^(id<MTLComputePipelineState> state,NSError*){
        (void)held;std::lock_guard lock(owner->mutex);if(owner->compute_done)return;
        owner->compute=state;owner->compute_done=true;owner->urgent=nil;
        if(state && !owner->keep_library)owner->library=nil; // 失敗時保留，讓第一次使用者同步重建並取得錯誤訊息
        owner->ready.notify_all();
    }];
}
// 診斷：X64ARM_METAL_LABELS=1 時以著色器內容雜湊標記 encoder（Metal System Trace 可依標籤彙總 GPU 時間）。
inline bool metal_labels() noexcept {static const bool enabled=std::getenv("X64ARM_METAL_LABELS")!=nullptr;return enabled;}
// 診斷 X64ARM_METAL_GPU_PROFILE=<檔案>（須同時設 X64ARM_METAL_LABELS=1）：每個 encoder 一個命令緩衝，依標籤累計 GPU 時間，每 5 秒附加一份累計表到檔案。
// 診斷 X64ARM_METAL_PASS_TRACE=<檔案>：依序記錄 encoder（X 換 pass 細項、R 繪製、C 運算、E 結束原因、P 呈現），用來分析哪些 pass 能合併。
// X64ARM_METAL_PASS_TRACE_FROM=<第幾次呈現> 之後才記錄，上限約 40 萬行。
// X64ARM_METAL_PASS_TRACE_TRIGGER=<檔案>：該檔案出現後才開始記錄（每 64 次呈現檢查一次），用於幀號不固定的場景（例如內建 Benchmark）。
inline unsigned& metal_pass_trace_frames() noexcept {static unsigned value=0;return value;}
// 診斷（X64ARM_TRACE_METAL_TIMESTAMP=1）：每個時間戳的延後、編入與所在提交序號，stderr 最多 40 萬行。
inline std::FILE* metal_timestamp_trace(){
    static const bool enabled=std::getenv("X64ARM_TRACE_METAL_TIMESTAMP")!=nullptr;static std::atomic<std::uint32_t> lines{};
    return enabled && lines.fetch_add(1,std::memory_order_relaxed)<400000U?stderr:nullptr;
}
inline bool& metal_pass_trace_armed() noexcept {static bool value=std::getenv("X64ARM_METAL_PASS_TRACE_TRIGGER")==nullptr;return value;}
inline std::FILE* metal_pass_trace() noexcept {
    static std::FILE* const file=[]()->std::FILE* {const auto* path=std::getenv("X64ARM_METAL_PASS_TRACE");return path?std::fopen(path,"w"):nullptr;}();
    if(!file)return nullptr;
    static const unsigned from=[] {const auto* text=std::getenv("X64ARM_METAL_PASS_TRACE_FROM");return text?static_cast<unsigned>(std::strtoul(text,nullptr,10)):0U;}();
    static unsigned lines=0;
    return metal_pass_trace_armed() && metal_pass_trace_frames()>=from && ++lines<400000?file:nullptr;
}
// 每次呈現記一行 P 並推進幀號（交換鏈 graphics_present 與 D3D9／OpenGL 的 swap 共用；原本只有前者計數，D3D9 永遠不會開始記錄）。
inline void metal_pass_trace_present() noexcept {
    if(auto* trace=metal_pass_trace()){std::fprintf(trace,"P\n");std::fflush(trace);}
    if(!metal_pass_trace_armed() && !(metal_pass_trace_frames()&63U)){
        static const char* const trigger=std::getenv("X64ARM_METAL_PASS_TRACE_TRIGGER");
        if(trigger && ::access(trigger,F_OK)==0)metal_pass_trace_armed()=true;
    }
    ++metal_pass_trace_frames();
}
inline const char* metal_gpu_profile_path() noexcept {static const char* path=std::getenv("X64ARM_METAL_GPU_PROFILE");return path;}
inline bool metal_gpu_profile() noexcept {return metal_gpu_profile_path()!=nullptr && metal_labels();}
// 非同步剖析（X64ARM_METAL_GPU_PROFILE_ASYNC=1，搭配 X64ARM_METAL_GPU_PROFILE）：不逐 encoder 提交與等待，命令緩衝內每個繪製／運算
// encoder 各取階段邊界時間戳，完成時依 encoder 標籤歸屬。FPS 接近一般執行，可剖析長場景；TBDR 的頂點與片段跨 pass 重疊，總和可能大於實際。
inline bool metal_gpu_profile_async() noexcept {static const bool value=std::getenv("X64ARM_METAL_GPU_PROFILE_ASYNC")!=nullptr;return value && metal_gpu_profile();}
inline void metal_gpu_profile_add(const std::string& key,double seconds,std::uint64_t vertices,std::uint64_t vertex_ticks,std::uint64_t fragment_ticks){
    struct Entry {double seconds{};std::uint64_t count{},vertices{},vertex_ticks{},fragment_ticks{};};
    static std::mutex mutex;static std::map<std::string,Entry> totals;static double last_dump=0;
    const std::lock_guard lock(mutex);auto& entry=totals[key];entry.seconds+=seconds;++entry.count;entry.vertices+=vertices;entry.vertex_ticks+=vertex_ticks;entry.fragment_ticks+=fragment_ticks;
    const double now=CFAbsoluteTimeGetCurrent();if(now-last_dump<5)return;last_dump=now;
    if(auto* file=std::fopen(metal_gpu_profile_path(),"a")){std::fprintf(file,"=== %.3f\n",now+kCFAbsoluteTimeIntervalSince1970);for(const auto& [name,value]:totals)std::fprintf(file,"%.6f %llu %llu %llu %llu %s\n",value.seconds,static_cast<unsigned long long>(value.count),static_cast<unsigned long long>(value.vertices),static_cast<unsigned long long>(value.vertex_ticks),static_cast<unsigned long long>(value.fragment_ticks),name.c_str());std::fclose(file);}
}
#include "metal_buffer_view_prefix.inc"
struct MetalShader final:GraphicsShader {
    // 原文中（貼圖槽, 取樣器槽）的配對，見 metal_sampled_pairs。運算著色器在丟棄原文前取得，其餘第一次需要時才取。
    std::optional<std::vector<std::array<std::uint8_t,2>>> sampled_pairs;
    mutable std::int8_t typed_ranges{-1}; // 是否有種類 15 的範圍常數表（第一次綁定時判定，只由編碼執行緒讀寫）。
    std::vector<std::uint8_t> bytecode; // 只在建立期間存在；發布後由 identity 比對、code() 取回（見 metal_cache_shader_source）。
    std::shared_ptr<MetalPendingLibrary> pending;
    std::exception_ptr compile_failure;
    std::array<unsigned,4> tessellation{}; // 分割、繞序、最大係數、每群 patch 數。
    bool isoline{}; // 現代路徑的 HS 宣告等值線 domain（繪製時改走線段展開，見 graphics_modern_tessellation）。
    // plain_function：function 是由去掉點大小輸出的原文編譯（VS 的預設）；畫點時才另編含點大小的 point_function。
    bool plain_function{};
    id<MTLFunction> function,dual_source_function,non_point_function,point_function;id<MTLComputePipelineState> compute;
    std::map<unsigned,id<MTLFunction>> alpha_functions;
    // 頂點輸入型別與版面格式類別不同時的 VS 變體（鍵：各 attribute 改用的宣告類別＋是否以非點圖元來源為底），見 metal_input_type_source。
    std::map<std::string,id<MTLFunction>> input_type_functions;
    // 各 stage_in attribute 在 MSL 中宣告的類別（0 未知、1 無號、2 有號、3 浮點），由原始碼解析一次（metal_attribute_kinds）。
    std::array<std::uint8_t,32> attribute_kinds{};bool attribute_kinds_known{};
    // 與前一階段輸出對齊後的 PS 變體（鍵：缺少或改型別的輸入清單），見 metal_link_fragment。
    std::map<std::string,id<MTLFunction>> linked_functions;
    // 依前一階段（序號×2＋是否為 GS）快取對齊結果：值為實際使用的 PS 函式，nil 表示不需要變體。原始碼建立後不變，
    // 不必每次繪製都以 regex 重新解析兩邊的結構（Fire Strike 命令執行緒原本約兩成時間耗在這裡）。
    std::unordered_map<std::uint64_t,id<MTLFunction>> linked_by_producer;
    // 背景編譯中或已完成但還沒取用的變體（鍵見 MetalGl::shader_variant），以及各前一階段正在等的對齊變體。
    std::map<std::string,std::shared_ptr<MetalPendingLibrary>> variants;
    std::unordered_map<std::uint64_t,std::shared_ptr<MetalPendingLibrary>> link_waiting;
    std::string source,geometry_original; // 建立期間的原文；發布後改由 text()、geometry_text() 取回。
    detail::CompactBytes packed_code,packed_source,packed_geometry;
    // 原文與跨程序快取的記錄相同時只留位置，讀取時由共享記憶體展開；否則保存於 packed_source。
    std::optional<detail::ShaderCacheKey> shared_key;detail::SharedShaderText shared_source;
    std::array<unsigned char,CC_SHA256_DIGEST_LENGTH> identity{};std::size_t code_size{}; // 發布後的位元組碼摘要與長度
    [[nodiscard]] std::string text() const {
        if(!source.empty())return source;
        return shared_source?detail::shader_memory_cache_text(shared_source):packed_source.text();
    }
    [[nodiscard]] std::string geometry_text() const {return geometry_original.empty()?packed_geometry.text():geometry_original;}
    // 只有細分會依連結重新轉譯的階段（VS、HS、DS）保留位元組碼；其他階段發布後回傳空內容。
    [[nodiscard]] std::vector<std::uint8_t> code() const {return bytecode.empty()?packed_code.bytes():bytecode;}
    [[nodiscard]] bool same_code(std::span<const std::uint8_t> bytes) const {
        if(!bytecode.empty() || !code_size)return std::ranges::equal(bytecode,bytes);
        return code_size==bytes.size() && identity==metal_library_digest({reinterpret_cast<const char*>(bytes.data()),bytes.size()});
    }
    // 重新編譯後換掉原文，沿用目前的保存方式。
    void replace_text(std::string value){
        if(packed_source.empty() && !shared_source)source=std::move(value);
        else{packed_source.assign(value);shared_source={};}
    }
    std::uint64_t serial{};
    std::uint64_t content_key{}; // 著色器位元組內容雜湊（快取鍵）；X64ARM_METAL_LABELS=1 時作為 encoder 標籤。
    bool writes_depth{};
    bool non_point_checked{};
    signed char uav_write_only{-1}; // 首次需要或發布時由 bytecode 判定（見 metal_dxbc_uav_write_only）。
    signed char modern_code{-1},modern_vertex{-1}; // 首次需要時判定並記住（metal_modern_code、metal_modern_vertex），繪製時不必展開內容。
    signed char primitive_cull{-1}; // 首次使用時證明 CullDistance 是否恆為零；其餘值由 GPU 依整個圖元判斷。
    std::vector<MetalVarying> input_varyings,output_varyings;
    std::vector<GraphicsShaderSemantic> signature_inputs,signature_outputs;
    unsigned geometry_input{},geometry_output{},geometry_max{},geometry_instances{1};
    unsigned buffer_views_slot{UINT32_MAX};
    unsigned buffer_sizes_slot{UINT32_MAX}; // SPIRV-Cross OpArrayLength；索引為著色器的原生 buffer 槽位。
    std::uint8_t buffer_view_count{metal_buffer_view_limit};
    bool reduction_marker{},reduction_enabled{}; // 含 MIN／MAX 模擬的閘門巨集；是否已以啟用模擬的原始碼編譯。
    // 取樣器全是離散綁定的 VS／PS／CS：本體不含模擬分支，綁到 MIN／MAX 取樣器的繪製改用 reduction_shader（見 MetalGl::reduction_variant）。
    bool reduction_by_sampler{};std::shared_ptr<MetalShader> reduction_shader;
    // D24 深度量化版（往小、往大），與無法改寫的記號；depth24_only：原本沒有像素著色器，不寫任何顏色。
    std::array<std::shared_ptr<MetalShader>,2> depth24;bool depth24_unsupported{},depth24_only{};
    bool modern_math{}; // 使用 relaxed 數學模式（metal_d3d_compile_options）：現代路徑（SM5.1／DXIL）與 HLSLcc 轉譯的 SM4／5；各編譯變體共用。D3D9 舊路徑為 false。
};
bool metal_dxbc_uav_write_only(std::span<const std::uint8_t> bytes);
inline bool metal_modern_code(MetalShader& shader){
    if(shader.modern_code<0)shader.modern_code=graphics_modern_shader_required(shader.code())?1:0;
    return shader.modern_code!=0;
}
inline const std::vector<std::array<std::uint8_t,2>>& metal_sampled_pairs(MetalShader& shader){
    if(shader.sampled_pairs)return *shader.sampled_pairs;
    const auto text=shader.text();const std::string_view source=text;auto& pairs=shader.sampled_pairs.emplace();
    const auto word=[](char c){return std::isalnum(static_cast<unsigned char>(c)) || c=='_';};
    const auto before=[&](std::size_t end){while(end && source[end-1]==' ')--end;auto begin=end;while(begin && word(source[begin-1]))--begin;return source.substr(begin,end-begin);};
    const auto skip=[&](std::size_t at){while(at<source.size() && source[at]==' ')++at;return at;};
    std::map<std::string_view,unsigned> textures,samplers;
    for(auto at=source.find("[[");at!=source.npos;at=source.find("[[",at+2)){
        auto next=skip(at+2);const bool texture=source.substr(next,7)=="texture";if(!texture && source.substr(next,7)!="sampler")continue;
        next=skip(next+7);if(next>=source.size() || source[next]!='(')continue;
        next=skip(next+1);unsigned slot=0;bool digits=false;for(;next<source.size() && source[next]>='0' && source[next]<='9' && slot<1000;++next){slot=slot*10+static_cast<unsigned>(source[next]-'0');digits=true;}
        if(digits && slot<128)(texture?textures:samplers).try_emplace(before(at),slot);
    }
    if(textures.empty() || samplers.empty())return pairs;
    for(const std::string_view method:{".sample",".gather"})for(auto at=source.find(method);at!=source.npos;at=source.find(method,at+method.size())){
        const auto texture=textures.find(before(at));if(texture==textures.end())continue;
        auto next=at+1;while(next<source.size() && word(source[next]))++next;
        if(next>=source.size() || source[next]!='(')continue;
        next=skip(next+1);auto end=next;while(end<source.size() && word(source[end]))++end;
        if(const auto sampler=samplers.find(source.substr(next,end-next));sampler!=samplers.end()){
            const std::array pair{static_cast<std::uint8_t>(texture->second),static_cast<std::uint8_t>(sampler->second)};
            if(std::ranges::find(pairs,pair)==pairs.end())pairs.push_back(pair);
        }
    }
    pairs.shrink_to_fit();return pairs;
}
// 只在內容快取發布前整理一次。繪圖變體、縮減模擬和擷取仍要讀取原文。
// 一般 CS 在管線建立時只需要 library 和入口名稱，未派送的快取項也能回收原文。
inline void metal_cache_shader_source(MetalShader& shader){
    static const bool enabled=[] {
        const auto* value=std::getenv("X64ARM_METAL_COMPACT_SHADER_SOURCE");
        return !value || std::string_view(value)!="0";
    }();
    if(!enabled)return;
    auto& source=shader.source;
    const auto before=source.capacity(),length=source.size();
    static const bool capture=[] {
        const auto* dir=std::getenv("X64ARM_GRAPHICS_CAPTURE_DIR");
        return dir && *dir;
    }();
    if(shader.stage==5 && !capture && !shader.reduction_marker){
        (void)metal_sampled_pairs(shader);
        if(const auto& pending=shader.pending){
            // 完成回呼可能先於此處。失敗保留原文，尚未完成則將其所有權交給回呼。
            std::lock_guard lock(pending->mutex);
            if(!pending->done){pending->compute_source.assign(source);std::string{}.swap(source);}
            else if(pending->library || pending->compute)std::string{}.swap(source);
        }else if(shader.compute)std::string{}.swap(source);
    }
    // 其餘原文與位元組碼在發布後只有建立管線變體時才讀：壓縮保存。遊戲通常把數千個著色器留到結束，
    // 兩者合計可達數百 MiB。
    const auto pack=[](std::string& text,detail::CompactBytes& packed){
        if(text.empty())return;
        packed.assign(text);std::string{}.swap(text);
    };
    const bool dropped=length && source.empty();
    // 同一份原文已在跨程序快取，不必再保存副本。X64ARM_METAL_SHARED_SHADER_SOURCE=0 恢復各自保存。
    static const bool share=[] {
        const auto* value=std::getenv("X64ARM_METAL_SHARED_SHADER_SOURCE");
        return !value || std::string_view(value)!="0";
    }();
    if(share && shader.shared_key && !source.empty())
        if((shader.shared_source=detail::shader_memory_cache_share(*shader.shared_key,source)))std::string{}.swap(source);
    shader.shared_key.reset();
    pack(source,shader.packed_source);pack(shader.geometry_original,shader.packed_geometry);
    if(auto& code=shader.bytecode;!code.empty()){
        shader.identity=metal_library_digest({reinterpret_cast<const char*>(code.data()),code.size()});shader.code_size=code.size();
        if(shader.stage==1 && shader.uav_write_only<0)shader.uav_write_only=metal_dxbc_uav_write_only(code)?1:0;
        if(shader.stage==0 || shader.stage==3 || shader.stage==4)shader.packed_code.assign(std::span<const std::uint8_t>(code));
        std::vector<std::uint8_t>{}.swap(code);
    }
    static const bool trace=std::getenv("X64ARM_TRACE_METAL_SHADER_STORAGE")!=nullptr;
    if(trace)std::fprintf(stderr,"[metal-shader-storage] stage=%u bytes=%zu capacity=%zu stored=%zu shared=%u dropped=%u code=%zu code_stored=%zu\n",
        shader.stage,length,before,shader.packed_source.stored_size(),shader.shared_source.size,unsigned(dropped),shader.code_size,shader.packed_code.stored_size());
}
// 一般繪製只觀察首次真正阻塞的等候。關閉個別程式快取、擷取原始碼或診斷停用時不預熱。
std::uint64_t metal_warm_wait_us(){
    static const auto threshold=[]()->std::uint64_t {
        const auto* app=std::getenv("X64ARM_APPLICATION_CACHE_KEY");
        if(!app || !*app || std::getenv("X64ARM_METAL_LIBRARY_CAPTURE_DIR"))return 0;
        for(auto name:{"X64ARM_METAL_LIBRARY_CACHE","X64ARM_METAL_ASYNC_SHADER"})
            if(const auto* value=std::getenv(name);value && std::string_view(value)=="0")return 0;
        if(@available(macOS 15.0,*)){}else return 0;
        if(const auto* setting=std::getenv("X64ARM_METAL_WARM_WAIT_US"))return std::strtoull(setting,nullptr,10);
        return 6000;
    }();
    return threshold;
}
void metal_warm_trace(const char* action){
    static const bool enabled=std::getenv("X64ARM_TRACE_METAL_WARM")!=nullptr;
    if(enabled)std::fprintf(stderr,"[metal-warm] %s\n",action);
}
bool metal_warm_compute(){
    static const bool enabled=[]{
        for(auto name:{"X64ARM_METAL_WARM_COMPUTE","X64ARM_METAL_ASYNC_COMPUTE_PIPELINE"})
            if(const auto* value=std::getenv(name);value && std::string_view(value)=="0")return false;
        // 迴圈壓縮會在取出共用原文後改寫來源，讓該診斷模式完全沿用原本的編譯路徑。
        const auto* compact=std::getenv("X64ARM_METAL_COMPUTE_LOOP_COMPACTION");
        return !compact || std::string_view(compact)!="1";
    }();
    return enabled;
}
struct MetalWarmLibraries {
    struct Entry {
        detail::ShaderCacheKey digest{};
        std::shared_ptr<MetalPendingLibrary> prepared;
        bool slow{};
    };
    std::mutex lock;
    std::array<Entry,detail::ShaderWarmHints{}.size()> entries{};
    std::shared_ptr<MetalPendingLibrary> take(const MetalLibraryCacheRequest& request,const detail::ShaderCacheKey& key,NSString* entry){
        std::lock_guard guard(lock);
        for(auto& item:entries)if(item.prepared && item.digest==request.digest && [item.prepared->entry isEqualToString:entry]){
            // 只有這次仍昂貴且確實使用的項目才交給下次啟動。系統快取已命中則自然退出。
            if(item.slow)detail::shader_memory_cache_hint(key);
            return std::move(item.prepared);
        }
        return {};
    }
};
std::string metal_nonpoint_source(const std::string& source);
// 轉譯出的 VS 一律帶點大小輸出，但 Metal 的線／三角形管線不接受它。遊戲幾乎不畫點：直接編譯去掉點大小的版本，
// 不必先編一份、第一次繪製再停下來整份重編。X64ARM_METAL_PLAIN_VERTEX=0 恢復原作法（對照用）。
inline bool metal_plain_vertex(){
    static const bool enabled=[] {const auto* value=std::getenv("X64ARM_METAL_PLAIN_VERTEX");return !value || std::string_view(value)!="0";}();
    return enabled;
}
inline bool metal_library_done(const std::shared_ptr<MetalPendingLibrary>& pending){const std::lock_guard lock(pending->mutex);return pending->done;}
// 低優先權編譯的在途名額。系統的編譯服務最多同時跑約 12 份，其餘只是在 Metal 內排隊，每份卻握著原文與請求的副本
//（運算著色器還要握著函式庫等管線）。遊戲啟動時預先建立數萬份著色器，積壓可達數千份：小型配置的高峰多出約 2 GiB，
// 而配置器不會把這種頁面還給系統。因此只送出少量，其餘在這裡排隊並只留壓縮原文；完成一份補一份，呼叫端不會被擋住，
// 繪製真的要用時由 metal_urge_library 另外送出，也不受名額限制。
// X64ARM_METAL_COMPILE_INFLIGHT=<份數>（預設 48），0 為不限制（對照用）。
struct MetalCompileGate {
    using Start=void(^)(const std::shared_ptr<void>&);
    std::mutex lock;std::deque<Start> waiting;unsigned running{};
    static MetalCompileGate& shared(){static auto* const gate=new MetalCompileGate;return *gate;} // 結束程序時仍可能有完成回呼：不解構
    static unsigned limit(){
        static const unsigned value=[] {const auto* text=std::getenv("X64ARM_METAL_COMPILE_INFLIGHT");return text?static_cast<unsigned>(std::max(0,std::atoi(text))):48U;}();
        return value;
    }
    static void launch(Start start){
        dispatch_async(dispatch_get_global_queue(QOS_CLASS_UTILITY,0),^{
            // 名額由最後一個持有者（完成回呼或管線回呼）釋放時歸還；沒有送出的工作在這裡就歸還。
            const std::shared_ptr<void> slot(nullptr,[](void*){shared().finished();});
            start(slot);
        });
    }
    void submit(Start start){
        {const std::lock_guard guard(lock);if(limit() && running>=limit()){waiting.push_back(start);return;}++running;}
        launch(start);
    }
    void finished(){
        Start next=nil;
        {const std::lock_guard guard(lock);if(waiting.empty()){--running;return;}next=std::move(waiting.front());waiting.pop_front();}
        launch(next);
    }
};
// 以低優先權送出，並登記升級方法（metal_urge_library）。publish 的第三個參數表示是否為升級後的那一份，第四個為在途名額。
using MetalPublishLibrary=void(^)(id<MTLLibrary>,NSError*,bool,const std::shared_ptr<void>&);
inline void metal_submit_low(id<MTLDevice> device,const std::shared_ptr<MetalPendingLibrary>& owner,const std::string& text,MTLCompileOptions* options,
                             MetalPublishLibrary publish){
    const auto pending=owner; // block 擷取參照時不複製物件：先持有自己的所有權。
    detail::CompactBytes packed;packed.assign(text);
    const auto code=^NSString*(const char* tail){
        const auto source=packed.text()+tail;
        return [[NSString alloc] initWithBytes:source.data() length:source.size() encoding:NSUTF8StringEncoding];
    };
    {const std::lock_guard lock(pending->mutex);pending->low=true;
        // Metal 會把相同的請求（原文相同的函式庫、同一函式的管線）併入還在排隊的那一筆，等於沒有升級：
        // 尾端加註解成為獨立的函式庫，再由它建立管線，產生的程式相同。
        pending->urgent=^{metal_new_library_async(device,code("\n// urgent\n"),options,^(id<MTLLibrary> library,NSError* failure){publish(library,failure,true,nullptr);});};}
    MetalCompileGate::shared().submit(^(const std::shared_ptr<void>& given){
        {const std::lock_guard lock(pending->mutex);if(pending->done || pending->urged)return;} // 送出前已被升級
        const auto slot=given;
        metal_new_library_async(device,code(""),options,^(id<MTLLibrary> library,NSError* failure){publish(library,failure,false,slot);});
    });
}
// 著色器變體的背景編譯（見 MetalGl::shader_variant）：與本體相同的編譯選項與快取，完成前保留升級方法。
inline std::shared_ptr<MetalPendingLibrary> metal_queue_variant(id<MTLDevice> device,const std::string& source,MTLCompileOptions* options){
    const auto pending=std::make_shared<MetalPendingLibrary>();pending->entry=@"xlatMtlMain";
    const auto compilation=metal_library_compilation(source,options);const auto& text=compilation.source.empty()?source:compilation.source;
    if(!compilation.source.empty())options=compilation.options;
    if(auto library=metal_library_cached(device,metal_library_request(text,options))){pending->library=library;pending->done=true;return pending;}
    metal_submit_low(device,pending,text,options,
        ^(id<MTLLibrary> library,NSError* failure,bool,const std::shared_ptr<void>&){
            metal_publish_library(pending,library,failure);
            const std::lock_guard lock(pending->mutex);pending->urgent=nil;
        });
    return pending;
}
// 現代與傳統著色器共用編譯完成狀態；首次使用由 metal_resolve_shader 等待並承接錯誤。
bool metal_queue_shader_library(id<MTLDevice> device,MetalShader& shader,const std::string& source,NSString* entry,
                                MTLCompileOptions* options,dispatch_semaphore_t slots=nullptr,
                                const detail::ShaderCacheKey* warm_key=nullptr,MetalWarmLibraries* warm=nullptr){
    static const bool enabled=[] {const auto* value=std::getenv("X64ARM_METAL_ASYNC_SHADER");return !value || std::string_view(value)!="0";}();
    if(!enabled)return false;
    std::string plain;
    if(metal_plain_vertex() && shader.stage==0){plain=metal_nonpoint_source(source);shader.plain_function=plain!=source;}
    const auto& original=shader.plain_function?plain:source;
    const auto compilation=metal_library_compilation(original,options);
    const auto& text=compilation.source.empty()?original:compilation.source;
    if(!compilation.source.empty())options=compilation.options;
    const auto request=metal_library_request(text,options);
    const bool compute=shader.stage==5;
    if(warm_key && request && warm)if(auto prepared=warm->take(request,*warm_key,entry)){
        metal_warm_trace("hit");
        if(compute)metal_warm_trace("compute_hit");
        shader.pending=std::move(prepared);return true;
    }
    auto pending=std::make_shared<MetalPendingLibrary>();pending->entry=entry;shader.pending=pending;
    if(warm_key && request)pending->warm_key=*warm_key;
    if(auto library=metal_library_cached(device,request)){
        {std::lock_guard lock(pending->mutex);pending->library=library;pending->done=true;}
        if(compute)metal_prebuild_compute(device,pending,library);return true;}
    metal_library_capture(request,text);
    // 僅未命中快取的工作占用額度。回呼無需編譯鎖或繪製執行緒，著色器提早釋放或編譯失敗也會歸還。
    if(slots){
        MetalStallScope timing("shader_library_admission",shader.serial,shader.stage);
        dispatch_semaphore_wait(slots,DISPATCH_TIME_FOREVER);
    }
    // 同時最多 2 份以原本的優先權編譯，其餘改用低優先權：載入時一次建立數百份會占滿所有核心，遊戲執行緒與著色器轉譯反而排不到
    //（4 條執行緒建立 240 個 D3D12 管線：3.1 秒降到約 0.9 秒，全部可用的時間多約一成）。低優先權的工作在核心滿載時可能很晚才完成，所以繪製真的要用時由 metal_urge_library
    // 另外送出高優先權編譯，不必等前面的工作。slots 的呼叫端自己限量並會等額度，維持原優先權。
    // X64ARM_METAL_FOREGROUND_COMPILES=<份數>：0 為全部使用原優先權（對照用），-1 為全部低優先權（測試升級路徑用）。
    static const int foreground_limit=[] {const auto* value=std::getenv("X64ARM_METAL_FOREGROUND_COMPILES");return value?std::atoi(value):2;}();
    static std::atomic<int> foreground{0};
    const bool counted=foreground_limit!=0 && !slots,low=counted && foreground.fetch_add(1,std::memory_order_relaxed)>=foreground_limit;
    if(low)foreground.fetch_sub(1,std::memory_order_relaxed);
    MetalPublishLibrary publish=^(id<MTLLibrary> library,NSError* failure,bool urgent,const std::shared_ptr<void>& slot){
        metal_publish_library(pending,library,failure);
        if(library && compute)metal_prebuild_compute(device,pending,library,urgent,slot);
        // 圖形著色器到這裡就完成；運算著色器要留到管線建立完成才釋放（見 metal_prebuild_compute）。
        std::lock_guard lock(pending->mutex);if(!pending->compute_pending || pending->compute_done)pending->urgent=nil;
    };
    if(!low){
        NSString* code=[[NSString alloc] initWithBytes:text.data() length:text.size() encoding:NSUTF8StringEncoding];
        metal_new_library_async(device,code,options,^(id<MTLLibrary> library,NSError* failure){
            if(counted)foreground.fetch_sub(1,std::memory_order_relaxed);
            if(slots)dispatch_semaphore_signal(slots);
            publish(library,failure,false,nullptr);
        });
        return true;
    }
    metal_submit_low(device,pending,text,options,publish);
    return true;
}
// 取得非同步編譯的結果：建立 function（運算著色器再建立 compute pipeline）。失敗時沿用同步路徑的錯誤訊息。
// MIN／MAX 縮減取樣器的著色器模擬（d3d12_shader.cpp）：程序建立過這類取樣器後設定旗標，含閘門巨集的著色器改以 1 編譯。
// 這個程式以前建立過 MIN／MAX 取樣器的紀錄：每程式快取目錄（scope_host_caches_to_application）內的標記檔。有紀錄時旗標在啟動時就設定，
// 著色器一開始便以啟用模擬的原始碼編譯；否則旗標在遊戲中途才翻轉，先前建立的著色器第一次繪製時要在命令執行緒同步重編一次，
// 已建立的管線也要全部重建（Forza Horizon 6 第一次進入新場景時命令執行緒 38% 的時間花在這項重編，整個遊戲卡在它後面）。
// 沒有每程式快取範圍（X64ARM_APPLICATION_CACHE_SCOPE=0）時不記錄；X64ARM_METAL_REDUCTION_HINT=0 關閉（對照用）。清除該程式快取即移除。
inline std::filesystem::path metal_reduction_hint_path(){
    static const bool enabled=[] {const auto* value=std::getenv("X64ARM_METAL_REDUCTION_HINT");return !value || std::string_view(value)!="0";}();
    const auto* key=std::getenv("X64ARM_APPLICATION_CACHE_KEY");if(!enabled || !key || !*key)return {};
    const auto base=host_user_directory(true);if(base.empty())return {};
    return base/("x64arm-app-"+std::string(key))/"x64arm-sampler-reduction-v1";
}
inline std::atomic<bool>& metal_reduction_flag() noexcept {
    static std::atomic<bool> value{[]() noexcept {
        try{const auto path=metal_reduction_hint_path();std::error_code error;return !path.empty() && std::filesystem::exists(path,error);}catch(...){return false;}}()};
    return value;
}
// 第一次建立 MIN／MAX 取樣器時設定旗標並留下紀錄（已設定時不做任何事）。
inline void metal_reduction_enable() noexcept {
    if(metal_reduction_flag().exchange(true,std::memory_order_acq_rel))return;
    try{
        const auto path=metal_reduction_hint_path();if(path.empty())return;
        if(const int fd=::open(path.c_str(),O_WRONLY|O_CREAT|O_CLOEXEC|O_NOFOLLOW,0600);fd>=0)::close(fd);
    }catch(...){} // 紀錄失敗只影響下次啟動是否提前設定旗標。
}
constexpr std::string_view metal_reduction_marker="#define SPV_REDUCTION_ENABLED 0";
// 執行期判斷旗標的分支與模擬函式會讓所有取樣變慢，而遊戲只有少數 Hi-Z 類著色器真的使用 MIN／MAX 取樣器。
// 離散取樣器在繪製時已知，因此只替那些繪製另編模擬版；以描述元陣列動態選取樣器的著色器（綁定種類 13）仍整支啟用。
// X64ARM_METAL_REDUCTION_VARIANTS=0 恢復整個程序一律啟用（對照用）。
inline bool metal_reduction_by_sampler(const MetalShader& shader){
    static const bool enabled=[] {const auto* value=std::getenv("X64ARM_METAL_REDUCTION_VARIANTS");return !value || std::string_view(value)!="0";}();
    return enabled && shader.reduction_marker && (shader.stage<=1 || shader.stage==5) &&
        std::none_of(shader.bindings.begin(),shader.bindings.end(),[](const auto& b){return b.type==13;});
}
// 旗標設定之前建立過需要整支啟用的著色器：只有這種情形才要清除已建立的管線。
inline std::atomic<bool>& metal_reduction_stale() noexcept {static std::atomic<bool> value{false};return value;}
inline void metal_reduction_publish(const MetalShader& shader) noexcept {
    if(shader.reduction_marker && !shader.reduction_by_sampler && !shader.reduction_enabled)metal_reduction_stale().store(true,std::memory_order_release);
}
inline std::string metal_reduction_source(std::string source){
    if(!metal_reduction_flag().load(std::memory_order_acquire))return source;
    if(const auto at=source.find(metal_reduction_marker);at!=std::string::npos)source[at+metal_reduction_marker.size()-1]='1';
    return source;
}
// 旗標在著色器編譯後才設定時：以啟用模擬的原始碼重編，並清掉由舊原始碼衍生的函式（管線快取由 graphics_draw 在旗標翻轉時清除）。
void metal_refresh_reduction(id<MTLDevice> device,MetalShader& shader){
    if(!shader.reduction_marker || shader.reduction_enabled || !metal_reduction_flag().load(std::memory_order_acquire))return;
    const auto source=metal_reduction_source(shader.text());shader.replace_text(source);shader.reduction_enabled=true;
    if(shader.stage!=0 && shader.stage!=1 && shader.stage!=5)return; // HS／DS 由細分管線依來源重新建立；GS 只做驗證編譯。
    MetalStallScope timing("shader_reduction_recompile",shader.serial,shader.stage);
    NSError* error=nil;auto library=metal_library_with_source(device,shader.plain_function?metal_nonpoint_source(source):source,metal_d3d_compile_options(shader.modern_math),&error);
    if(!library)throw std::invalid_argument("Metal 著色器（縮減模擬）編譯失敗："+std::string(error.localizedDescription.UTF8String));
    shader.function=[library newFunctionWithName:@"xlatMtlMain"];if(!shader.function)throw std::invalid_argument("Metal 著色器（縮減模擬）沒有入口");
    if(shader.stage==5){shader.compute=[device newComputePipelineStateWithFunction:shader.function error:&error];if(!shader.compute)throw std::invalid_argument("Metal compute pipeline（縮減模擬）建立失敗："+std::string(error.localizedDescription.UTF8String));shader.function=nil;}
    shader.non_point_function=nil;shader.non_point_checked=false;shader.point_function=nil;shader.dual_source_function=nil;shader.input_type_functions.clear();shader.attribute_kinds_known=false;shader.linked_functions.clear();shader.linked_by_producer.clear();shader.variants.clear();shader.link_waiting.clear();
}
constexpr auto metal_pipeline_delay=std::chrono::milliseconds(6);
constexpr auto metal_pipeline_delay_ns=static_cast<std::uint64_t>(std::chrono::nanoseconds(metal_pipeline_delay).count());
void metal_resolve_shader_pending(id<MTLDevice> device,MetalShader& shader,dispatch_block_t on_delay=nullptr);
void metal_resolve_shader(id<MTLDevice> device,MetalShader& shader,dispatch_block_t on_delay=nullptr){
    metal_resolve_shader_pending(device,shader,on_delay);
    if(shader.reduction_marker && !shader.reduction_enabled && !shader.reduction_by_sampler)metal_refresh_reduction(device,shader);
}
void metal_resolve_shader_pending(id<MTLDevice> device,MetalShader& shader,dispatch_block_t on_delay){
    if(shader.compile_failure)std::rethrow_exception(shader.compile_failure);
    if(!shader.pending)return;
    try{
    const auto pending=shader.pending;
    bool hinted=false;id<MTLLibrary> library=nil;
    metal_urge_library(pending);
    {MetalStallScope timing("shader_library_wait",shader.serial,shader.stage);
        std::unique_lock lock(pending->mutex);
        const auto begin=pending->warm_key && !pending->done?clock_gettime_nsec_np(CLOCK_UPTIME_RAW):0;
        // 只在真正阻塞時讓編碼執行緒利用這次等待。先釋放鎖讓 Metal 發布完成，
        // 等待期間每隔一段再呼叫一次（前端會繼續排入後面的繪製），完成條件不變。
        while(on_delay && !pending->done && !pending->ready.wait_for(lock,metal_pipeline_delay,[&]{return pending->done;})){
            lock.unlock();
            on_delay();
            lock.lock();
        }
        pending->ready.wait(lock,[&]{return pending->done;});
        library=pending->library;const bool usable=library || pending->compute; // 管線已建好時函式庫已經釋放
        if(begin && usable && (clock_gettime_nsec_np(CLOCK_UPTIME_RAW)-begin)/1000>=metal_warm_wait_us()){
            lock.unlock();
            detail::shader_memory_cache_hint(*pending->warm_key);
            hinted=true;
            metal_warm_trace("wait");
        }
        if(!usable)throw std::invalid_argument("Metal 著色器編譯失敗："+pending->error+"\n"+
            (pending->compute_source.empty()?shader.text():pending->compute_source.text()));}
    // 背景已建立 compute pipeline：等它完成（通常早已完成）並直接取用；失敗（nil）時落到同步建立以回報錯誤。
    if(shader.stage==5){
        std::unique_lock lock(pending->mutex);
        if(pending->compute_pending){
            if(!pending->compute_done){
                MetalStallScope timing("compute_pipeline_wait",shader.serial,shader.stage);
                const auto begin=pending->warm_key && !hinted?clock_gettime_nsec_np(CLOCK_UPTIME_RAW):0;
                pending->ready.wait(lock,[&]{return pending->compute_done;});
                if(begin && pending->compute && (clock_gettime_nsec_np(CLOCK_UPTIME_RAW)-begin)/1000>=metal_warm_wait_us()){
                    detail::shader_memory_cache_hint(*pending->warm_key);
                    metal_warm_trace("compute_wait");
                }
            }
            if(pending->compute){shader.compute=pending->compute;lock.unlock();shader.pending.reset();return;}
        }
    }
    {MetalStallScope timing("shader_function_create",shader.serial,shader.stage);
        shader.function=[library newFunctionWithName:pending->entry];}
    if(!shader.function)throw std::invalid_argument("Metal 著色器沒有入口");
    if(shader.stage==5){MetalStallScope timing("compute_pipeline_create",shader.serial,shader.stage);
        NSError* error=nil;shader.compute=[device newComputePipelineStateWithFunction:shader.function error:&error];
        if(!shader.compute)throw std::invalid_argument("Metal compute pipeline 建立失敗："+std::string(error.localizedDescription.UTF8String));
        shader.function=nil;}
    shader.pending.reset();
    }catch(const std::exception& failure){
        // 使用這支著色器的繪製會全部略過，畫面因此少東西：固定留下一行，不必開啟診斷才看得到。
        // 完整原始碼只隨第一次的例外回報；之後每次繪製都會再丟一次，沿用簡短訊息，不重複複製整份原始碼。
        const std::string_view text=failure.what();
        std::fprintf(stderr,"[metal] 著色器無法使用，相關繪製略過 stage=%u serial=%llu：%.*s\n",shader.stage,
            static_cast<unsigned long long>(shader.serial),static_cast<int>(std::min<std::size_t>(text.substr(0,text.find('\n')).size(),300)),text.data());
        shader.compile_failure=std::make_exception_ptr(std::invalid_argument("Metal 著色器先前已編譯失敗 stage="+std::to_string(shader.stage)+" serial="+std::to_string(shader.serial)));
        shader.pending.reset();throw;
    }catch(...){shader.compile_failure=std::current_exception();shader.pending.reset();throw;}
}
struct MetalTessellationPipeline {
    std::array<std::shared_ptr<MetalShader>,3> stages;
    id<MTLComputePipelineState> compute;
    id<MTLFunction> domain;
    MTLVertexDescriptor* descriptor;
    unsigned control_slot{},patch_slot{},factor_slot{},info_slot{},vertex_id_slot{};
    unsigned domain_control_slot{30},domain_patch_slot{29};
    unsigned control_stride{},patch_stride{},factor_stride{},control_count{},input_count{},group_patches{};
    unsigned raw_factor_slot{UINT32_MAX},domain_raw_factor_slot{UINT32_MAX},raw_factor_stride{};
    std::array<unsigned,4> settings{};
    bool captured{};
    // direct：逐頂點輸入由 GPU 直接讀原始緩衝（索引走 stage-in 索引步進），不經 CPU 收集；uses_vertex_id：VS 讀 SV_VertexID，要由 CPU 準備編號。
    bool direct{},uses_vertex_id{true};unsigned index_slot{};
    // 現代路徑（SM5.1／DXIL，見 graphics_modern_tessellation）：VS 與 HS 各一個 compute kernel，DS 以 raw buffer 讀控制點、patch 常數與係數。
    bool modern{};id<MTLComputePipelineState> vertex_compute;
    // flat_instances：HS 與 DS 只以 gl_PrimitiveID 定址（係數、控制點、patch 常數），不讀 SV_PrimitiveID 的值；
    // 這時各實例的 patch 可攤平成連續的全域 patch，HS 一次派送、DS 一次 drawPatches，不必逐實例序列派送與繪製。
    bool flat_instances{};
    // GPU 驅動的間接細分：暫存容量（patch 數，依回饋倍增）與需求量回饋緩衝（共享記憶體，kernel 以原子最大值寫入）。
    unsigned indirect_capacity{16384};id<MTLBuffer> indirect_feedback;
    std::array<unsigned,7> vertex_slots{},hull_slots{};unsigned vertex_stride{},output_points{};
    std::vector<std::pair<unsigned,unsigned>> stage_in; // （輸入 layout 的頂點緩衝槽位，Metal buffer 索引）
    // 等值線：HS 之後以 compute 展開線段頂點（patch, u, v），DS 轉成一般頂點函式讀取，再以線段間接繪製。
    bool isoline{};id<MTLComputePipelineState> isoline_reset,isoline_expand,isoline_args;unsigned domain_isoline_slot{};
    std::map<std::string,std::array<unsigned,2>> control_fields,patch_fields;
};
struct MetalTessellationDraw {
    std::shared_ptr<MetalTessellationPipeline> pipeline;
    id<MTLBuffer> controls,patches,factors,raw_factors;
    unsigned count{};
    id<MTLBuffer> isoline_vertices,isoline_arguments; // 等值線：展開後的頂點與間接繪製參數。
    id<MTLBuffer> indirect_args; // GPU 驅動的間接細分：drawPatches 間接參數在位移 80。
    // 暫存緩衝的持有者：細分輸出要活到使用它的 render pass 所屬批次完成才能回到池裡。
    std::vector<std::shared_ptr<GraphicsObject>> holders;
};
struct MetalGeometryPipeline {
    std::shared_ptr<GraphicsShader> vertex,geometry;
    id<MTLRenderPipelineState> capture;
    id<MTLComputePipelineState> expand;
    id<MTLFunction> draw;
    unsigned capture_buffer{},capture_params{},input_buffer{},index_buffer{},output_buffer{},params_buffer{},counts_buffer{};
};
struct MetalGeometryDraw {
    id<MTLFunction> function;id<MTLBuffer> vertices;
    unsigned count{};MTLPrimitiveType primitive{};
    bool side{}; // 展開已編進側邊命令緩衝：主緩衝沒有為它結束 render encoder，展開結果的繪製可併入開啟中的 pass。
};
// GS 的 mesh 路徑（見 graphics_geometry_mesh）：每個 mesh 執行緒群組 per_mesh 個 GS 呼叫，每個 object 執行緒群組至多 1024 個 mesh 群組。
// limit：單次繪製可處理的 GS 呼叫上限（不低於 compute 展開路徑的暫存上限）。
struct MetalGeometryMesh {
    id<MTLFunction> object,mesh;unsigned per_mesh{},per_object{};std::uint32_t limit{};
    // vertex：VS 併入 mesh 函式；vertex_offsets：VS 的 buffer／texture／sampler 槽位在 mesh 綁定表中的位移。
    bool vertex{};std::array<unsigned,3> vertex_offsets{};
};
// state：D3D 取樣器描述（graphics_sampler 建立者才有，described 為真），供衍生帶資源最小 LOD 的取樣器。
struct MetalSampler final:GraphicsSampler {id<MTLSamplerState> sampler;std::uint32_t reduction_flags{};bool described{};std::array<std::uint8_t,52> state{};};
// 這個階段是否有離散取樣器帶 MIN／MAX 旗標，而著色器本體沒有模擬分支。
inline bool metal_needs_reduction(const GraphicsStage& stage){
    static const bool alternating=MetalAlternate::instance().active();
    const bool forced=alternating && MetalAlternate::instance().on("reduction",false);
    if(forced)metal_reduction_flag().store(true,std::memory_order_release);
    else if(!metal_reduction_flag().load(std::memory_order_acquire))return false;
    const auto* shader=metal_cast<const MetalShader>(stage.shader.get());if(!shader || !shader->reduction_by_sampler)return false;
    if(forced)return true;
    for(const auto& b:shader->bindings)if(b.type==2 && b.native_slot<16 && b.slot<stage.samplers.size())
        if(const auto* sampler=metal_cast<const MetalSampler>(stage.samplers[b.slot].get());sampler && sampler->reduction_flags)return true;
    return false;
}
MTLPrimitiveTopologyClass metal_primitive_class(std::uint32_t topology){
    switch(topology){case 1:return MTLPrimitiveTopologyClassPoint;case 2:case 3:case 10:case 11:return MTLPrimitiveTopologyClassLine;
    case 4:case 5:case 12:case 13:return MTLPrimitiveTopologyClassTriangle;default:throw std::invalid_argument("Metal topology 尚未映射");}
}
// 著色器轉譯後處理的屬性掃描：每個著色器都要跑，std::regex 在讀檔時段占主執行緒約 6%，改為直接掃描。
// 回傳 "[[" 之後略過空白、比對 word、再略過空白的位置；不符回傳 npos。
std::size_t metal_attribute_word(const std::string& text,std::size_t open,std::string_view word){
    auto at=open+2;while(at<text.size() && std::isspace(static_cast<unsigned char>(text[at])))++at;
    if(text.compare(at,word.size(),word)!=0)return std::string::npos;
    at+=word.size();while(at<text.size() && std::isspace(static_cast<unsigned char>(text[at])))++at;
    return at;
}
// 是否含 [[ depth( 形式的輸出屬性（[[\s*depth\s*\(）。
bool metal_writes_depth(const std::string& source){
    for(auto open=source.find("[[");open!=std::string::npos;open=source.find("[[",open+2)){
        const auto at=metal_attribute_word(source,open,"depth");if(at!=std::string::npos && at<source.size() && source[at]=='(')return true;
    }
    return false;
}
std::string metal_nonpoint_source(const std::string& source){
    // 線／三角形不使用點大小；保留欄位值供階段連接，移除 Metal 的點圖元限制（[[\s*point_size\s*]]）。
    std::string output;output.reserve(source.size()+64);std::size_t copied=0;
    for(auto open=source.find("[[");open!=std::string::npos;open=source.find("[[",open+2)){
        const auto at=metal_attribute_word(source,open,"point_size");
        if(at==std::string::npos || source.compare(at,2,"]]")!=0)continue;
        output.append(source,copied,open-copied);output+="[[user(x64arm_point_size)]]";copied=at+2;open=at;
    }
    if(!copied)return source;
    output.append(source,copied,std::string::npos);return output;
}
// 移除同一行內的所有 [[...]] 屬性（等同 ECMAScript 的 \[\[.*?\]\]，. 不跨行）。
std::string metal_strip_attributes(const std::string& source){
    std::string output;output.reserve(source.size());std::size_t at=0;
    while(at<source.size()){
        const auto open=source.find("[[",at);if(open==std::string::npos){output.append(source,at,std::string::npos);break;}
        const auto line_end=source.find('\n',open);const auto close=source.find("]]",open+2);
        if(close==std::string::npos || (line_end!=std::string::npos && close>line_end)){output.append(source,at,open+2-at);at=open+2;continue;}
        output.append(source,at,open-at);at=close+2;
    }
    return output;
}
// sampler 宣告與 binding（\bsampler\s+(識別字)\s*\[\[\s*sampler\s*\(\s*(\d+)\s*\)）。
std::map<std::string,std::uint32_t> metal_sampler_bindings(const std::string& source){
    std::map<std::string,std::uint32_t> result;
    const auto identifier=[](char c){return std::isalnum(static_cast<unsigned char>(c)) || c=='_';};
    for(auto at=source.find("sampler");at!=std::string::npos;at=source.find("sampler",at+7)){
        if(at && identifier(source[at-1]))continue;
        auto cursor=at+7;if(cursor>=source.size() || !std::isspace(static_cast<unsigned char>(source[cursor])))continue;
        while(cursor<source.size() && std::isspace(static_cast<unsigned char>(source[cursor])))++cursor;
        if(cursor>=source.size() || !(std::isalpha(static_cast<unsigned char>(source[cursor])) || source[cursor]=='_'))continue;
        const auto name_begin=cursor;while(cursor<source.size() && identifier(source[cursor]))++cursor;
        const auto name=source.substr(name_begin,cursor-name_begin);
        while(cursor<source.size() && std::isspace(static_cast<unsigned char>(source[cursor])))++cursor;
        if(source.compare(cursor,2,"[[")!=0)continue;
        auto inner=metal_attribute_word(source,cursor,"sampler");if(inner==std::string::npos || inner>=source.size() || source[inner]!='(')continue;
        ++inner;while(inner<source.size() && std::isspace(static_cast<unsigned char>(source[inner])))++inner;
        const auto digits=inner;while(inner<source.size() && std::isdigit(static_cast<unsigned char>(source[inner])))++inner;
        if(inner==digits)continue;const auto value=source.substr(digits,inner-digits);
        while(inner<source.size() && std::isspace(static_cast<unsigned char>(source[inner])))++inner;
        if(inner>=source.size() || source[inner]!=')')continue;
        result[name]=static_cast<std::uint32_t>(std::stoul(value));
    }
    return result;
}
MTLPixelFormat metal_format(std::uint32_t f){
    switch(f){
    case 1:case 2:return MTLPixelFormatRGBA32Float;case 3:return MTLPixelFormatRGBA32Uint;case 4:return MTLPixelFormatRGBA32Sint;
    case 5:case 6:return MTLPixelFormatRGBA32Float;case 7:return MTLPixelFormatRGBA32Uint;case 8:return MTLPixelFormatRGBA32Sint;
    case 9:case 10:return MTLPixelFormatRGBA16Float;case 11:return MTLPixelFormatRGBA16Unorm;case 12:return MTLPixelFormatRGBA16Uint;case 13:return MTLPixelFormatRGBA16Snorm;case 14:return MTLPixelFormatRGBA16Sint;
    case 15:case 16:return MTLPixelFormatRG32Float;case 17:return MTLPixelFormatRG32Uint;case 18:return MTLPixelFormatRG32Sint;
    case 19:case 20:case 21:return MTLPixelFormatDepth32Float_Stencil8;case 22:return MTLPixelFormatX32_Stencil8;
    case 23:case 24:return MTLPixelFormatRGB10A2Unorm;case 25:return MTLPixelFormatRGB10A2Uint;case 26:return MTLPixelFormatRG11B10Float;case 67:return MTLPixelFormatRGB9E5Float;
    case 27:case 28:return MTLPixelFormatRGBA8Unorm;case 29:return MTLPixelFormatRGBA8Unorm_sRGB;case 30:return MTLPixelFormatRGBA8Uint;case 31:return MTLPixelFormatRGBA8Snorm;case 32:return MTLPixelFormatRGBA8Sint;
    case 33:case 34:return MTLPixelFormatRG16Float;case 35:return MTLPixelFormatRG16Unorm;case 36:return MTLPixelFormatRG16Uint;case 37:return MTLPixelFormatRG16Snorm;case 38:return MTLPixelFormatRG16Sint;
    case 39:case 41:return MTLPixelFormatR32Float;case 40:return MTLPixelFormatDepth32Float;case 42:return MTLPixelFormatR32Uint;case 43:return MTLPixelFormatR32Sint;
    case 44:case 45:case 46:return MTLPixelFormatDepth32Float_Stencil8;case 47:return MTLPixelFormatX32_Stencil8;
    case 48:case 49:return MTLPixelFormatRG8Unorm;case 50:return MTLPixelFormatRG8Uint;case 51:return MTLPixelFormatRG8Snorm;case 52:return MTLPixelFormatRG8Sint;
    case 53:case 54:return MTLPixelFormatR16Float;case 55:return MTLPixelFormatDepth16Unorm;case 56:return MTLPixelFormatR16Unorm;case 57:return MTLPixelFormatR16Uint;case 58:return MTLPixelFormatR16Snorm;case 59:return MTLPixelFormatR16Sint;
    case 60:case 61:return MTLPixelFormatR8Unorm;case 65:return MTLPixelFormatA8Unorm;case 62:return MTLPixelFormatR8Uint;case 63:return MTLPixelFormatR8Snorm;case 64:return MTLPixelFormatR8Sint;
    case 70:case 71:return MTLPixelFormatBC1_RGBA;case 72:return MTLPixelFormatBC1_RGBA_sRGB;
    case 73:case 74:return MTLPixelFormatBC2_RGBA;case 75:return MTLPixelFormatBC2_RGBA_sRGB;
    case 76:case 77:return MTLPixelFormatBC3_RGBA;case 78:return MTLPixelFormatBC3_RGBA_sRGB;
    case 79:case 80:return MTLPixelFormatBC4_RUnorm;case 81:return MTLPixelFormatBC4_RSnorm;
    case 82:case 83:return MTLPixelFormatBC5_RGUnorm;case 84:return MTLPixelFormatBC5_RGSnorm;
    case 85:return MTLPixelFormatB5G6R5Unorm;case 86:return MTLPixelFormatBGR5A1Unorm;
    case 115:return MTLPixelFormatABGR4Unorm; // CPU 傳輸時調整 alpha nibble 的位置。
    case 94:case 95:return MTLPixelFormatBC6H_RGBUfloat;case 96:return MTLPixelFormatBC6H_RGBFloat;
    case 97:case 98:return MTLPixelFormatBC7_RGBAUnorm;case 99:return MTLPixelFormatBC7_RGBAUnorm_sRGB;
    case 87:case 88:case 90:case 92:return MTLPixelFormatBGRA8Unorm;case 91:case 93:return MTLPixelFormatBGRA8Unorm_sRGB;
    default:throw std::invalid_argument("Metal 尚未映射 DXGI 格式："+std::to_string(f));
    }
}
// 像素著色器的 UAV 是否全部只寫：掃描 DXBC（SHEX／SHDR）每條指令。STORE_UAV_TYPED／STORE_RAW／STORE_STRUCTURED 以外只要有 UAV 運算元就視為讀取
// （讀取、原子、計數器都在內）；帶 ROV 或 globally coherent 的宣告同樣回傳 false。立即值偶然長得像 UAV 運算元只會少合併，不影響正確性。無法解析時回傳 false。
bool metal_dxbc_uav_write_only(std::span<const std::uint8_t> bytes){
    const auto word=[&](std::size_t at){std::uint32_t value{};std::memcpy(&value,bytes.data()+at,4);return value;};
    if(bytes.size()<32 || std::memcmp(bytes.data(),"DXBC",4))return false;
    const auto chunks=word(28);if(chunks>64 || 32+std::uint64_t{chunks}*4>bytes.size())return false;
    for(std::uint32_t c=0;c<chunks;++c){
        const std::uint64_t chunk=word(32+c*4);if(chunk+8>bytes.size())return false;
        const auto kind=word(chunk);if(kind!=0x58454853U && kind!=0x52444853U)continue;
        const std::uint64_t size=word(chunk+4),data=chunk+8;if(data+size>bytes.size() || size<8)return false;
        const std::uint64_t count=std::min<std::uint64_t>(word(data+4),size/4);
        std::uint64_t at=2;
        for(;at<count;){
            const auto token=word(data+at*4);const unsigned opcode=token&0x7ffU;std::uint64_t length=(token>>24)&0x7fU;
            if(opcode==53){if(at+1>=count)return false;length=word(data+(at+1)*4);if(length<2)return false;at+=length;continue;} // CUSTOMDATA：長度在下一個 token。
            if(!length)return false;
            if(opcode>=156 && opcode<=158){if(token&0x30000U)return false;at+=length;continue;}
            if(opcode!=164 && opcode!=166 && opcode!=168)for(std::uint64_t n=1;n<length && at+n<count;++n)if(((word(data+(at+n)*4)>>12)&0xffU)==30U)return false;
            at+=length;
        }
        return at==count; // 走訪必須剛好停在結尾，否則視為無法解析。
    }
    return false;
}
// D3D 允許著色器輸入的型別與版面格式不同（位元照搬：UINT 格式讀進 int 是零延伸後的同一組位元，浮點格式讀進整數暫存器是浮點的位元）；
// Metal 在建 pipeline 時拒絕（"Vertex attribute … of type int4 cannot be read using MTLAttributeFormatUChar4"）。
// component：著色器輸入的型別（0 浮點、1 無號、2 有號）。32 位元整數換成同號性的格式即可（位元相同）；其餘回報 declared，
// 由著色器變體改用格式本身的類別宣告（1 無號、2 有號、3 浮點）後在著色器內轉型。回傳 0 表示不需變體。
MTLVertexFormat metal_vertex_format_for_component(MTLVertexFormat format,std::uint32_t component,unsigned& declared){
    declared=0;
    if(component>2)return format;
    unsigned kind=3,bits=0; // 格式的類別（同 declared）與整數寬度。
    switch(format){
    case MTLVertexFormatUInt:case MTLVertexFormatUInt2:case MTLVertexFormatUInt3:case MTLVertexFormatUInt4:kind=1;bits=32;break;
    case MTLVertexFormatInt:case MTLVertexFormatInt2:case MTLVertexFormatInt3:case MTLVertexFormatInt4:kind=2;bits=32;break;
    case MTLVertexFormatUChar:case MTLVertexFormatUChar2:case MTLVertexFormatUChar3:case MTLVertexFormatUChar4:
    case MTLVertexFormatUShort:case MTLVertexFormatUShort2:case MTLVertexFormatUShort3:case MTLVertexFormatUShort4:kind=1;bits=16;break;
    case MTLVertexFormatChar:case MTLVertexFormatChar2:case MTLVertexFormatChar3:case MTLVertexFormatChar4:
    case MTLVertexFormatShort:case MTLVertexFormatShort2:case MTLVertexFormatShort3:case MTLVertexFormatShort4:kind=2;bits=16;break;
    default:break;}
    const unsigned wanted=component==0?3U:component; // 著色器要的類別。
    if(kind==wanted)return format;
    if(bits==32 && wanted!=3){
        // 32 位元整數之間：換成另一號性的同寬格式。
        switch(format){
        case MTLVertexFormatUInt:return MTLVertexFormatInt;case MTLVertexFormatUInt2:return MTLVertexFormatInt2;case MTLVertexFormatUInt3:return MTLVertexFormatInt3;case MTLVertexFormatUInt4:return MTLVertexFormatInt4;
        case MTLVertexFormatInt:return MTLVertexFormatUInt;case MTLVertexFormatInt2:return MTLVertexFormatUInt2;case MTLVertexFormatInt3:return MTLVertexFormatUInt3;case MTLVertexFormatInt4:return MTLVertexFormatUInt4;
        default:break;}
    }
    declared=kind;return format;
}
// 把指定 attribute 的 stage_in 成員改用 declared 的類別宣告（成員改名），函式內對該成員的讀取包上轉回原型別的運算：
// 整數之間是數值轉型（零／符號延伸後的同一組位元），整數與浮點之間是 as_type 位元照搬。
// 只處理 HLSLcc 產生的固定形式（`int4 NAME [[ attribute(N) ]]`、`input.NAME`）；找不到就丟例外，不默默產生讀不到資料的管線。
// 著色器 MSL 中 stage_in 成員宣告的類別：不依賴轉譯器回報的輸入型別（D3D9 舊路徑沒有填），直接看實際宣告。
// 每支頂點著色器第一次使用時都要掃整份 MSL；不用 std::regex，它對大型原文太慢，會占住編碼執行緒。
// 規則：型別（可帶 2～4 分量）、空白、名稱、[[ attribute(N) ]]，各處允許空白。
std::array<std::uint8_t,32> metal_attribute_kinds(const std::string& source){
    const auto space=[](char c){return std::isspace(static_cast<unsigned char>(c))!=0;};
    const auto word=[](char c){return std::isalnum(static_cast<unsigned char>(c)) || c=='_';};
    std::array<std::uint8_t,32> kinds{};
    for(auto open=source.find("[[");open!=std::string::npos;open=source.find("[[",open+2)){
        auto at=metal_attribute_word(source,open,"attribute");
        if(at==std::string::npos || at>=source.size() || source[at]!='(')continue;
        ++at;while(at<source.size() && space(source[at]))++at;
        unsigned attribute=0;const auto digits=at;
        while(at<source.size() && source[at]>='0' && source[at]<='9'){attribute=std::min(attribute*10U+static_cast<unsigned>(source[at]-'0'),1000U);++at;}
        if(at==digits || attribute>=32)continue;
        while(at<source.size() && space(source[at]))++at;
        if(at>=source.size() || source[at]!=')')continue;
        ++at;while(at<source.size() && space(source[at]))++at;
        if(source.compare(at,2,"]]")!=0)continue;
        // 往回取名稱與型別。
        auto back=open;while(back && space(source[back-1]))--back;
        const auto name=back;while(back && word(source[back-1]))--back;if(back==name)continue;
        const auto gap=back;while(back && space(source[back-1]))--back;if(back==gap)continue;
        const auto end=back;while(back && word(source[back-1]))--back;
        auto type=std::string_view(source).substr(back,end-back);
        if(!type.empty() && type.back()>='2' && type.back()<='4')type.remove_suffix(1);
        if(type=="float" || type=="half")kinds[attribute]=3;
        else if(type=="uint" || type=="ushort" || type=="uchar")kinds[attribute]=1;
        else if(type=="int" || type=="short" || type=="char")kinds[attribute]=2;
    }
    return kinds;
}
// 雙來源混色：像素著色器的第二個輸出（[[color(1)]]，或重新映射的 [[color(xlt_remap_o[1])]]）改成 RT0 的第二來源。沒有該輸出時回傳空字串。
std::string metal_dual_source(const std::string& source){
    const auto skip=[&](std::size_t at){while(at<source.size() && std::isspace(static_cast<unsigned char>(source[at])))++at;return at;};
    const auto symbol=[&](std::size_t at,char c){return at<source.size() && source[at]==c?skip(at+1):std::string::npos;};
    std::string output;std::size_t copied=0;
    for(auto open=source.find("[[");open!=std::string::npos;open=source.find("[[",open+2)){
        auto at=metal_attribute_word(source,open,"color");if(at==std::string::npos || (at=symbol(at,'('))==std::string::npos)continue;
        if(source.compare(at,11,"xlt_remap_o")==0){
            if((at=symbol(skip(at+11),'['))==std::string::npos || (at=symbol(at,'1'))==std::string::npos || (at=symbol(at,']'))==std::string::npos)continue;
        }else if((at=symbol(at,'1'))==std::string::npos)continue;
        if((at=symbol(at,')'))==std::string::npos || source.compare(at,2,"]]")!=0)continue;
        output.append(source,copied,open-copied);output+="[[color(0), index(1)]]";copied=at+2;open=at;
    }
    if(copied)output.append(source,copied,std::string::npos);
    return output;
}
std::string metal_input_type_source(std::string source,const std::array<std::uint8_t,32>& declared){
    for(unsigned attribute=0;attribute<31;++attribute){
        if(!declared[attribute])continue;
        const std::regex declaration("\\b(uint|int|float)([234]?)\\s+(\\w+)\\s*\\[\\[\\s*attribute\\s*\\(\\s*"+std::to_string(attribute)+"\\s*\\)\\s*\\]\\]");
        std::smatch match;
        if(!std::regex_search(source,match,declaration))throw std::invalid_argument("Metal 頂點輸入型別變體找不到 attribute "+std::to_string(attribute)+" 的宣告");
        const std::string base=match[1].str(),dims=match[2].str(),name=match[3].str(),raw=name+"_x64arm_raw";
        const std::string original=base+dims,replacement_base=declared[attribute]==1?"uint":declared[attribute]==2?"int":"float";
        const bool bitcast=(replacement_base=="float")!=(base=="float");
        const auto replacement=replacement_base+dims+" "+raw+" [[ attribute("+std::to_string(attribute)+") ]]";
        source=match.prefix().str()+replacement+match.suffix().str();
        // stage_in 參數名稱：HLSLcc 是 input，其他產生器可能不同；從函式簽章取得。
        std::string param="input";
        if(std::smatch stage;std::regex_search(source,stage,std::regex(R"((\w+)\s*\[\[\s*stage_in\s*\]\])")))param=stage[1].str();
        source=std::regex_replace(source,std::regex("\\b"+param+"\\."+name+"\\b"),(bitcast?"as_type<"+original+">("+param+"."+raw+")":original+"("+param+"."+raw+")"));
    }
    return source;
}
MTLVertexFormat metal_vertex_format(std::uint32_t f){
    switch(f){case 2:return MTLVertexFormatFloat4;case 6:return MTLVertexFormatFloat3;case 16:return MTLVertexFormatFloat2;case 41:return MTLVertexFormatFloat;
    case 3:return MTLVertexFormatUInt4;case 7:return MTLVertexFormatUInt3;case 17:return MTLVertexFormatUInt2;case 42:return MTLVertexFormatUInt;
    case 4:return MTLVertexFormatInt4;case 8:return MTLVertexFormatInt3;case 18:return MTLVertexFormatInt2;case 43:return MTLVertexFormatInt;
    case 10:return MTLVertexFormatHalf4;case 34:return MTLVertexFormatHalf2;case 54:return MTLVertexFormatHalf;
    case 87:return MTLVertexFormatUChar4Normalized_BGRA;case 28:return MTLVertexFormatUChar4Normalized;case 30:return MTLVertexFormatUChar4;case 31:return MTLVertexFormatChar4Normalized;case 32:return MTLVertexFormatChar4;
    case 11:return MTLVertexFormatUShort4Normalized;case 12:return MTLVertexFormatUShort4;case 13:return MTLVertexFormatShort4Normalized;case 14:return MTLVertexFormatShort4;
    case 35:return MTLVertexFormatUShort2Normalized;case 36:return MTLVertexFormatUShort2;case 37:return MTLVertexFormatShort2Normalized;case 38:return MTLVertexFormatShort2;
    case 49:return MTLVertexFormatUChar2Normalized;case 50:return MTLVertexFormatUChar2;case 51:return MTLVertexFormatChar2Normalized;case 52:return MTLVertexFormatChar2;
    case 56:return MTLVertexFormatUShortNormalized;case 57:return MTLVertexFormatUShort;case 58:return MTLVertexFormatShortNormalized;case 59:return MTLVertexFormatShort;
    case 61:return MTLVertexFormatUCharNormalized;case 62:return MTLVertexFormatUChar;case 63:return MTLVertexFormatCharNormalized;case 64:return MTLVertexFormatChar;
    case 24:return MTLVertexFormatUInt1010102Normalized;
    case 26:if(@available(macOS 14.0,*))return MTLVertexFormatFloatRG11B10;break;
    default:break;}
    throw std::invalid_argument("Metal 頂點格式不支援：DXGI="+std::to_string(f));
}
std::uint32_t metal_word(std::span<const std::uint8_t> data,std::size_t offset){std::uint32_t v{};if(offset+4>data.size())throw std::invalid_argument("图形結構超出範圍");std::memcpy(&v,data.data()+offset,4);return v;}
bool metal_independent_shader(std::uint32_t stage,std::span<const std::uint8_t> bytes){
    return (stage<=5 || stage==7 || stage==8) && bytes.size()>=32 && metal_word(bytes,0)==0x43425844; // 7／8：mesh／amplification；6 是串流輸出簽章物件
}
bool metal_modern_translation(std::uint32_t stage,std::span<const std::uint8_t> bytes);
float metal_float(std::span<const std::uint8_t> data,std::size_t offset){return std::bit_cast<float>(metal_word(data,offset));}
MetalResource& metal_resource(const std::shared_ptr<GraphicsResource>& r){auto* p=metal_cast<MetalResource>(r.get());if(!p)throw std::invalid_argument("圖形資源不屬於 Metal 後端");return *p;}
// graphics_read_completed 的直接讀取資格：Shared 儲存的緩衝。命令執行緒代理也用此判斷決定可否不排空佇列，
// 只讀資源物件本身，不觸及 MetalGl 的批次狀態。
// DISCARD 整份寫入緩衝：呼叫端（客體 worker）直接把資料寫進新的 Shared MTLBuffer，命令執行緒只把它換成資源的 backing。
// 原本資料先複製到排入命令的 vector、命令執行緒再複製進新 backing，共兩次；Persona 5 Royal 遊戲內每幀約 128 次整份 DISCARD，
// 命令執行緒 66% 時間都在第二次複製，渲染執行緒在後面等它。64 KiB 以下維持原路徑（常數緩衝的相同內容略過在那裡判斷）。
// 不合資格回 nil。X64ARM_METAL_DISCARD_STAGE=0 關閉。
id<MTLBuffer> metal_discard_stage(NativeOpenGlContext& context,const GraphicsView& view,std::span<const std::uint8_t> data);
void metal_adopt_discard(NativeOpenGlContext& context,const GraphicsView& view,id<MTLBuffer> staged);
// DISCARD 免複製更名的資格（任何執行緒皆可呼叫，只讀不可變的描述）：整個一維緩衝、別名長度足夠、未啟用 backing 世代。
bool metal_alias_adoptable(const GraphicsView& view,const std::shared_ptr<GraphicsResource>& alias);
bool metal_depth_format(MTLPixelFormat format);
// 整數色彩格式不能混合：Metal 建立管線時對「開啟混合的整數 render target」直接斷言中止（Render Pipeline Descriptor Validation）。
// Direct3D 對整數格式的 render target 忽略 BlendEnable（混合只定義在 UNORM／SNORM／浮點格式），管線建立時照此關閉。
inline bool metal_integer_color_format(MTLPixelFormat format){
    switch(format){
    case MTLPixelFormatR8Uint:case MTLPixelFormatR8Sint:case MTLPixelFormatR16Uint:case MTLPixelFormatR16Sint:case MTLPixelFormatRG8Uint:case MTLPixelFormatRG8Sint:
    case MTLPixelFormatR32Uint:case MTLPixelFormatR32Sint:case MTLPixelFormatRG16Uint:case MTLPixelFormatRG16Sint:case MTLPixelFormatRGBA8Uint:case MTLPixelFormatRGBA8Sint:
    case MTLPixelFormatRGB10A2Uint:case MTLPixelFormatRG32Uint:case MTLPixelFormatRG32Sint:case MTLPixelFormatRGBA16Uint:case MTLPixelFormatRGBA16Sint:
    case MTLPixelFormatRGBA32Uint:case MTLPixelFormatRGBA32Sint:return true;
    default:return false;}
}
bool metal_completed_readable(const std::shared_ptr<GraphicsResource>& resource){
    const auto* r=dynamic_cast<const MetalResource*>(resource.get());
    if(!r)return false;
    // 常數緩衝的內容可能在共用區塊切片，由編碼執行緒讀取。
    if(r->buffer)return r->desc.bind!=4 && r->buffer.storageMode==MTLStorageModeShared;
    // CPU 可直接存取的單取樣彩色紋理（staging 讀回目標）：getBytes 不需要命令執行緒。X64ARM_METAL_COMPLETED_TEXTURE_READ=0 關閉。
    static const bool textures=[] {const auto* value=std::getenv("X64ARM_METAL_COMPLETED_TEXTURE_READ");return !value || std::string_view(value)!="0";}();
    return textures && r->texture && r->texture.storageMode!=MTLStorageModePrivate && r->desc.samples<=1 && !metal_depth_format(r->texture.pixelFormat);
}
id<MTLTexture> metal_texture(const GraphicsView& v){auto& r=metal_resource(v.resource);if(!r.texture)throw std::invalid_argument("此資源不是紋理");return r.texture;}
MTLBlendFactor metal_d3d_blend(std::uint32_t f){switch(f){case 1:return MTLBlendFactorZero;case 2:return MTLBlendFactorOne;case 3:return MTLBlendFactorSourceColor;case 4:return MTLBlendFactorOneMinusSourceColor;case 5:return MTLBlendFactorSourceAlpha;case 6:return MTLBlendFactorOneMinusSourceAlpha;case 7:return MTLBlendFactorDestinationAlpha;case 8:return MTLBlendFactorOneMinusDestinationAlpha;case 9:return MTLBlendFactorDestinationColor;case 10:return MTLBlendFactorOneMinusDestinationColor;case 11:return MTLBlendFactorSourceAlphaSaturated;case 14:return MTLBlendFactorBlendColor;case 15:return MTLBlendFactorOneMinusBlendColor;case 16:return MTLBlendFactorSource1Color;case 17:return MTLBlendFactorOneMinusSource1Color;case 18:return MTLBlendFactorSource1Alpha;case 19:return MTLBlendFactorOneMinusSource1Alpha;default:throw std::invalid_argument("混色因子不合法");}}
MTLSamplerAddressMode metal_address(std::uint32_t v){switch(v){case 1:return MTLSamplerAddressModeRepeat;case 2:return MTLSamplerAddressModeMirrorRepeat;case 3:return MTLSamplerAddressModeClampToEdge;case 4:return MTLSamplerAddressModeClampToBorderColor;case 5:return MTLSamplerAddressModeMirrorClampToEdge;default:throw std::invalid_argument("取樣器位址模式不合法");}}
