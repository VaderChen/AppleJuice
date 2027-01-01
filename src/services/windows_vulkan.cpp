#include "x64arm/windows_services.hpp"
#include "x64arm/native_vulkan.hpp"
#include "x64arm/shared_wake.hpp"
#include "vulkan_pipeline_retirement.hpp"
#include <algorithm>
#include <shared_mutex>
#include <set>
#include <mutex>
#include <deque>
#include <condition_variable>
#include <system_error>
#include <thread>
#include <atomic>
#include <array>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <exception>
#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <unordered_map>
#include <type_traits>
#include <vector>
#if defined(__APPLE__)
#include <dlfcn.h>
#include <execinfo.h>
#include <sys/qos.h>
#include <pthread.h>
#define VK_NO_PROTOTYPES
#include <vulkan/vulkan_core.h>
#include <vulkan/vulkan_metal.h>
#include "autorelease_scope.hpp"
#include "vulkan_compact_objects.hpp"
#include "vulkan_descriptor_ring.hpp"
#endif
namespace x64arm::detail {std::shared_ptr<void> host_anonymous_pages(std::size_t size);} // windows_mapping.cpp

namespace x64arm {
// 內建 vulkan-1.dll：客體呼叫轉給宿主 Vulkan loader（MoltenVK）。
// x64 共用宿主結構佈局，x86 依登錄檔產生 Win32 結構逐欄轉換，再共用指標修復流程；
// 結構中介資料與命令處理常式由 scripts/generate_vulkan_abi.py 自 vk.xml 產生（vulkan_generated.inc）。
// 對映記憶體以 map_shared 直接對映到客體位址，客體寫入即為裝置可見的 coherent 記憶體。
// 參考：https://registry.khronos.org/vulkan/specs/latest/html/vkspec.html
#if defined(__APPLE__)
namespace vulkan_detail {
enum VulkanMemberKind : std::uint8_t {K_INLINE=1,K_PNEXT,K_STRUCT,K_SCALARS,K_STRING,K_STRINGS,K_OPAQUE,K_UNSUPPORTED};
enum VulkanArrayKind : std::uint8_t {A_BYTES,A_SIZE,A_DISPATCH};
struct VulkanMember {std::size_t offset;std::uint8_t kind,writable;std::uint32_t element;std::int32_t target;std::size_t len_offset;std::uint8_t len_width,len_mode;std::uint32_t len_add,len_div;std::uint8_t scalar_kind{};};
struct VulkanStruct {const char* name;std::size_t size,size32;VkStructureType stype;std::uint32_t first,count;};
struct VulkanCommandName {std::string_view name;unsigned index;};
#define X64ARM_VULKAN_STRUCTS
#define X64ARM_VULKAN_DESCRIPTORS
#include "vulkan_generated.inc"
#undef X64ARM_VULKAN_STRUCTS
#undef X64ARM_VULKAN_DESCRIPTORS
struct VulkanFunctions {
#define X64ARM_VULKAN_FIELD(name) PFN_##name name{};
    X64ARM_VULKAN_FUNCTIONS(X64ARM_VULKAN_FIELD)
#undef X64ARM_VULKAN_FIELD
};
struct GuestVulkanAllocator;
}
struct VulkanState {
    // 延後建立的管線（見 invoke_vulkan）：vkCreate*Pipelines 立即回傳，實際建立（MoltenVK 轉 MSL＋Metal 編譯，單次數十到數百毫秒）
    // 交給宿主執行緒池並行。客體拿到的 VkPipeline 是 DeferredPipeline 指標；使用點（decode_handle<VkPipeline>）在尚未完成時就地建立或等待。
    struct DeferredPipeline {
        std::atomic<VkPipeline> real{VK_NULL_HANDLE};std::atomic<int> state{0}; // 0 排隊、1 建立中、2 完成（real 可能為空：失敗或已取消）
        std::mutex mutex;std::condition_variable ready;std::function<VkPipeline(vulkan_detail::PipelinePrivateCache*)> build;std::uint64_t sequence{};
        // 客體在建立完成前就銷毀（只為暖快取而建立後立即銷毀的程式）：不等待，完成時由背景銷毀實際物件。持 mutex 讀寫。
        bool discard{};std::function<void(VkPipeline)> destroy;
    };
    struct PipelinePool {
        // 後進先出：程式正要使用的新管線先建立，不排在大量只為暖快取的項目之後。
        std::mutex mutex;std::condition_variable work;std::deque<std::shared_ptr<DeferredPipeline>> queue;
        std::unordered_map<DeferredPipeline*,std::shared_ptr<DeferredPipeline>> live;
        std::set<std::uint64_t> pending;std::uint64_t next_sequence{1};unsigned threads{};
        // 管線建立引用的物件（著色器模組、版面、render pass…）在較早排入的管線全部完成後才真正銷毀。
        vulkan_detail::PipelineRetirement retirement;
        // 客體持有的著色器模組與管線快取（見 vulkan_compact_objects.hpp）；排隊中的管線另外持有自己用到的項目，客體可以先銷毀。
        std::unordered_map<vulkan_detail::CompactShaderModule*,std::shared_ptr<vulkan_detail::CompactShaderModule>> modules;
        std::unordered_map<vulkan_detail::CompactPipelineCache*,std::shared_ptr<vulkan_detail::CompactPipelineCache>> caches;
        std::vector<std::shared_ptr<vulkan_detail::PipelinePrivateCache>> private_caches; // 每條背景執行緒一份
        std::shared_ptr<vulkan_detail::CompactPipelineCache> find_cache(std::uint64_t handle){
            const std::lock_guard lock(mutex);const auto found=caches.find(reinterpret_cast<vulkan_detail::CompactPipelineCache*>(static_cast<std::uintptr_t>(handle)));
            return found==caches.end()?nullptr:found->second;
        }
        void finish(DeferredPipeline& item,VkPipeline value){
            item.real.store(value,std::memory_order_release);
            std::function<void(VkPipeline)> discard;
            {std::lock_guard lock(item.mutex);item.state.store(2,std::memory_order_release);if(item.discard)discard=std::move(item.destroy);}
            item.ready.notify_all();item.build=nullptr;
            std::unique_lock lock(mutex);
            // 已被客體銷毀者：排在目前所有建立之後才銷毀實際物件（可能是排隊中衍生管線的基底）。
            if(discard && value)retirement.enqueue(next_sequence,[discard=std::move(discard),value]{discard(value);});
            pending.erase(item.sequence);
            retirement.complete(lock,pending);
        }
        // 排隊中就由呼叫者就地建立，建立中則等待；回傳實際的宿主 handle。
        VkPipeline resolve(DeferredPipeline& item){
            if(item.state.load(std::memory_order_acquire)!=2){
                int expected=0;
                if(item.state.compare_exchange_strong(expected,1,std::memory_order_acq_rel)){const auto build=std::move(item.build);finish(item,build?build(nullptr):VK_NULL_HANDLE);}
                else{std::unique_lock lock(item.mutex);item.ready.wait(lock,[&]{return item.state.load(std::memory_order_acquire)==2;});}
            }
            return item.real.load(std::memory_order_acquire);
        }
        void drain(){std::unique_lock lock(mutex);retirement.drain(lock,pending);}
    };
    std::shared_ptr<PipelinePool> pipeline_pool=std::make_shared<PipelinePool>();
    using Allocator=std::shared_ptr<vulkan_detail::GuestVulkanAllocator>;
    void* library{};PFN_vkGetInstanceProcAddr loader{};bool attempted{},instance_loaded{};
    // 指標欄位位移表在建立狀態後第一次呼叫時一次算完（之後唯讀），worker 上的並行呼叫不會寫入。
    bool offsets_prepared{};
    vulkan_detail::VulkanFunctions fn;
    std::unordered_map<std::string_view,unsigned> commands;
    std::unordered_map<std::uint32_t,int> by_stype;
    std::unordered_map<std::string_view,int> by_name;
    std::vector<std::vector<std::size_t>> pointer_offsets;std::vector<bool> pointer_offsets_ready;
    struct Device {VkPhysicalDevice physical{};bool display_swapchain{};};
    std::unordered_map<std::uint64_t,Device> devices;
    std::vector<Allocator> allocators;
    struct Mapped {std::uint64_t device{},guest{};std::size_t size{};};
    std::unordered_map<std::uint64_t,Mapped> mapped;
    // worker 上的 vkMapMemory 查表用（記憶體 → 客體基底位址）：mapped 只在協調者讀寫，這份副本以讀寫鎖保護供並行查詢。
    std::shared_mutex mapped_lookup_mutex;std::unordered_map<std::uint64_t,std::uint64_t> mapped_lookup;
    std::unordered_map<std::uint64_t,VkDeviceSize> allocations;
    // vkCreateImage 記錄的格式（主機影像複製換算客體緩衝區大小）與更新範本的 pData 長度（windows_vulkan_14.inc）。
    struct ImageInfo {VkFormat format{};VkImageType type{};std::uint32_t layers{1};};
    std::unordered_map<std::uint64_t,ImageInfo> images;std::mutex images_mutex; // 建立／銷毀可在 worker 並行，三個存取點都持鎖
    std::unordered_map<std::uint64_t,std::size_t> templates;
    struct Dispatch {std::uintptr_t host{};std::uint32_t parent{};};
    std::unordered_map<std::uint32_t,Dispatch> dispatch32;
    std::unordered_map<std::uintptr_t,std::uint32_t> reverse32;
    std::uint32_t next_dispatch32{0x76000000};
    struct Instance {
        PFN_vkCreateMetalSurfaceEXT create_surface{};
        bool win32{},direct_display{};
        std::unordered_map<VkDisplayKHR,std::uint64_t> display_names;
        std::vector<Allocator> mode_allocators;
        std::shared_ptr<NativeVulkanSurface> probe_layer;
        VkSurfaceKHR probe{};
    };
    struct Surface {VkInstance instance{};std::uint64_t window{};void* view{};std::shared_ptr<NativeVulkanSurface> layer;Allocator allocator{};};
    struct Swapchain {VkDevice device{};VkSurfaceKHR surface{};Allocator allocator{};};
    std::unordered_map<VkInstance,Instance> instances;
    std::unordered_map<VkPhysicalDevice,VkInstance> physical_instances;
    std::unordered_map<VkSurfaceKHR,Surface> surfaces;
    std::unordered_map<VkSwapchainKHR,Swapchain> swapchains;
    // 描述元更新的客體錄製佇列；ring_sync 依命令索引標記執行前要先套用全部佇列者。
    vulkan_detail::DescriptorRings rings;std::vector<std::uint8_t> ring_sync;std::atomic<std::uint32_t> ring_misses{};
};
namespace vulkan_detail {
constexpr std::size_t host_page=16384,max_copy=std::size_t{256}<<20;
// 延後建立管線的總開關（X64ARM_VULKAN_ASYNC_PIPELINES=0 關閉）：開啟時客體持有的每個 VkPipeline 都是 DeferredPipeline 指標，
// 行程內不得中途切換。
inline bool deferred_pipelines_enabled() noexcept {
    static const bool enabled=[]{const char* value=std::getenv("X64ARM_VULKAN_ASYNC_PIPELINES");return !value || std::string_view(value)!="0";}();
    return enabled;
}
inline void pipeline_pool_run(std::shared_ptr<VulkanState::PipelinePool> pool){
    // 背景暖機讓路給程式本身：以 utility QoS 執行（Metal 編譯服務依請求端 QoS 排程），程式的 vCPU 與呈現執行緒優先。
    // 預設 QoS 時 10 條執行緒＋Metal 編譯程序把宿主核心吃滿，Detroit: Become Human 主選單由 27 FPS 掉到 6。
    (void)pthread_set_qos_class_self_np(QOS_CLASS_UTILITY,0);
    const auto cache=std::make_shared<PipelinePrivateCache>();
    {const std::lock_guard lock(pool->mutex);pool->private_caches.push_back(cache);}
    for(;;){
        std::shared_ptr<VulkanState::DeferredPipeline> item;
        {
            std::unique_lock lock(pool->mutex);
            if(pool->queue.empty()){
                lock.unlock();cache->trim(true);lock.lock();
                pool->work.wait(lock,[&]{return !pool->queue.empty();});
            }
            item=std::move(pool->queue.back());pool->queue.pop_back();
        }
        int expected=0;
        if(!item->state.compare_exchange_strong(expected,1,std::memory_order_acq_rel))continue;
        const auto build=std::move(item->build);const auto created=build?build(cache.get()):VkPipeline{VK_NULL_HANDLE};
        cache->trim(false);
        pool->finish(*item,created);
    }
}
class VulkanCall;
void vulkan_unpack32(VulkanCall&,int,const std::uint8_t*,std::uint8_t*);
void vulkan_pack32(VulkanCall&,int,const std::uint8_t*,std::uint8_t*);
// 一次服務呼叫的轉換：配置宿主暫存、深層複製輸入結構，呼叫後把輸出寫回客體（保留客體原本的指標欄位）。
class VulkanCall {
public:
    struct Host {
        std::function<std::uint64_t(std::string_view)> resolve;
        std::function<std::uint64_t(void*,std::size_t)> map;
        std::function<void(std::uint64_t,std::size_t)> unmap;
        std::function<VulkanWindow(std::uint64_t)> window;
        std::function<std::uint64_t(std::string_view)> copy_name;
        std::function<void(std::uint64_t)> free_name;
        std::function<std::uint64_t(std::uint64_t,std::vector<std::uint64_t>)> callback;
    };
    VulkanCall(GuestState& state,GuestMemory& memory,const WindowsCall& call,VulkanState& vulkan,Host host)
        :state_(state),memory_(memory),call_(call),vulkan_(vulkan),host_(std::move(host)),small_(memory.execution_mode()==ExecutionMode::X86) {
        if(!vulkan_.allocators.empty())enable_allocator_callbacks();
    }
    ~VulkanCall();
    VulkanState::Allocator allocation_callbacks(unsigned index);
    static VulkanCall* allocator_call() {return current_allocator_call_;}
    std::uint64_t allocator_callback(std::uint64_t target,std::initializer_list<std::uint64_t> args) noexcept {
        if(callback_error_)return 0;
        try{return host_.callback(target,std::vector<std::uint64_t>(args));}
        catch(...){callback_error_=std::current_exception();return 0;}
    }
    std::uint64_t arg(unsigned i) const {return call_(i);}
    std::uint32_t u32(unsigned i) const {return static_cast<std::uint32_t>(call_(i));}
    std::uint64_t u64(unsigned i) const {return call_(i);}
    float f32(unsigned i) const {
        // Win64：前四個參數的 float 在 XMM0–3，其餘在堆疊 slot 的低 32 位元。
        std::uint32_t raw=0;
        if(small_)raw=static_cast<std::uint32_t>(call_(i));
        else if(i<4)for(unsigned j=0;j<4;++j)raw|=std::uint32_t{state_.xmm[i][j]}<<(8*j);
        else raw=static_cast<std::uint32_t>(call_(i));
        float value;std::memcpy(&value,&raw,sizeof value);return value;
    }
    template<class T> T decode_handle(std::uint64_t value) const {
        if constexpr(std::is_same_v<T,VkPipeline>)if(value && deferred_pipelines_enabled())
            return vulkan_.pipeline_pool->resolve(*reinterpret_cast<VulkanState::DeferredPipeline*>(static_cast<std::uintptr_t>(value)));
        if constexpr(vulkan_dispatchable<T>)if(small_ && value){const auto p=vulkan_.dispatch32.find(static_cast<std::uint32_t>(value));value=p==vulkan_.dispatch32.end()?0:p->second.host;}
        return reinterpret_cast<T>(static_cast<std::uintptr_t>(value));
    }
    std::uint64_t encode_dispatch(std::uintptr_t value){
        if(!small_ || !value)return value;
        if(const auto p=vulkan_.reverse32.find(value);p!=vulkan_.reverse32.end())return p->second;
        if(!vulkan_.next_dispatch32)throw std::bad_alloc();const auto id=vulkan_.next_dispatch32++;
        const auto parent=static_cast<std::uint32_t>(arg(0));
        vulkan_.dispatch32.emplace(id,VulkanState::Dispatch{value,vulkan_.dispatch32.contains(parent)?parent:0});vulkan_.reverse32.emplace(value,id);return id;
    }
    template<class T> std::uint64_t encode_handle(T value){
        const auto raw=reinterpret_cast<std::uintptr_t>(value);if constexpr(vulkan_dispatchable<T>)return encode_dispatch(raw);else return raw;
    }
    template<class T> T handle(unsigned i) const {return decode_handle<T>(call_(i));}
    template<class T> void store_handle(std::uint64_t at,T value){if(at)memory_.store(GuestAddress{at},small_ && vulkan_dispatchable<T>?32:64,encode_handle(value));}
    void forget_dispatch(std::uint64_t guest){
        if(!small_)return;const auto id=static_cast<std::uint32_t>(guest);
        std::vector<std::uint32_t> children;for(const auto& [key,item]:vulkan_.dispatch32)if(item.parent==id)children.push_back(key);
        for(const auto child:children)forget_dispatch(child);
        if(const auto p=vulkan_.dispatch32.find(id);p!=vulkan_.dispatch32.end()){vulkan_.reverse32.erase(p->second.host);vulkan_.dispatch32.erase(p);}
    }
    VulkanFunctions& fn() {return vulkan_.fn;}
    VulkanState& vulkan() {return vulkan_;}
    GuestMemory& memory() {return memory_;}
    Host& host() {return host_;}
    std::uint64_t deref(unsigned i,unsigned width,unsigned kind=A_BYTES) const {const auto at=call_(i);return at?memory_.load(GuestAddress{at},static_cast<std::uint8_t>((small_ && kind!=A_BYTES?4:width)*8)):0;}
    std::uint64_t member(unsigned i,std::size_t offset,std::size_t offset32,unsigned width,unsigned kind=A_BYTES) const {const auto at=call_(i);return at?memory_.load(GuestAddress{at+(small_?offset32:offset)},static_cast<std::uint8_t>((small_ && kind!=A_BYTES?4:width)*8)):0;}
    void* in_bytes(unsigned i,std::size_t size) {return raw(call_(i),size,false);}
    void* out_bytes(unsigned i,std::size_t size) {return raw(call_(i),size,true);}
    void* inout_bytes(unsigned i,std::size_t size) {return raw(call_(i),size,true);}
    void* in_array(unsigned i,std::size_t count,unsigned width,unsigned kind){return array(call_(i),count,width,kind,false);}
    void* out_array(unsigned i,std::size_t count,unsigned width,unsigned kind){return array(call_(i),count,width,kind,true);}
    const char* in_string(unsigned i) {return string(call_(i));}
    void* in_struct(unsigned i,int id,std::uint64_t count) {return structure(call_(i),id,static_cast<std::size_t>(count),false);}
    void* out_struct(unsigned i,int id,std::uint64_t count) {return structure(call_(i),id,static_cast<std::size_t>(count),true);}
    // 轉換出的宿主副本（結構、陣列、字串）移交給背景工作持有；之後本物件不再寫回任何輸出。
    std::vector<std::unique_ptr<std::uint8_t[]>> take_blocks() {writebacks_.clear();return std::move(blocks_);}
    std::uint8_t* allocate(std::size_t size) {blocks_.push_back(std::make_unique<std::uint8_t[]>(std::max<std::size_t>(size,1)));return blocks_.back().get();}
    void store64(std::uint64_t at,std::uint64_t value) {if(at)memory_.store(GuestAddress{at},64,value);}
    void store32(std::uint64_t at,std::uint32_t value) {if(at)memory_.store(GuestAddress{at},32,value);}
    void store_pointer(std::uint64_t at,std::uint64_t value){if(at)memory_.store(GuestAddress{at},small_?32:64,value);}
    bool small()const{return small_;}
    void finish() {
        // 輸出結構整筆寫回，但指標欄位恢復為客體原值；被指向的輸出資料各自另有寫回項目。
        for(auto& item:writebacks_){
            if(small_ && item.id>=0){
                const auto& info=vulkan_structs[item.id];
                for(std::size_t k=0;k<item.count;++k)vulkan_pack32(*this,item.id,item.host+k*info.size,item.original.data()+k*info.size32);
                memory_.write(GuestAddress{item.guest},item.original);continue;
            }
            if(small_ && item.scalar_kind!=A_BYTES){
                for(std::size_t k=0;k<item.count;++k){std::uint64_t value{};std::memcpy(&value,item.host+k*8,8);
                    if(item.scalar_kind==A_DISPATCH)value=encode_dispatch(static_cast<std::uintptr_t>(value));
                    memory_.store(GuestAddress{item.guest+k*4},32,value);}
                continue;
            }
            if(item.id>=0){
                const auto& info=vulkan_structs[item.id];
                for(std::size_t k=0;k<item.count;++k)for(const auto offset:pointer_offsets(item.id))
                    std::memcpy(item.host+k*info.size+offset,item.original.data()+k*info.size+offset,8);
            }
            memory_.write(GuestAddress{item.guest},std::span<const std::uint8_t>(item.host,item.size));
        }
        writebacks_.clear();
    }
    std::optional<std::uint32_t> done(std::uint64_t value,bool wide=false) {
        if(callback_error_)std::rethrow_exception(callback_error_);
        result_=value;call_.return_to(state_,value,wide);return std::optional<std::uint32_t>{};
    }
    std::uint64_t result() const {return result_;}
    int struct_id(std::string_view name) const {const auto found=vulkan_.by_name.find(name);return found==vulkan_.by_name.end()?-1:found->second;}
    void prepare_pointer_offsets(){for(int i=0;i<static_cast<int>(std::size(vulkan_structs));++i)(void)pointer_offsets(i);vulkan_.offsets_prepared=true;}
private:
    struct Writeback {std::uint64_t guest;std::uint8_t* host;std::size_t size;int id;std::size_t count;std::vector<std::uint8_t> original;unsigned scalar_kind{};};
    bool read(std::uint64_t guest,std::uint8_t* host,std::size_t size) {
        // 規格允許部分被忽略的指標為任意值（例如 VkWriteDescriptorSet 依類型只用其中一組），讀不到時視為 NULL。
        // 先以不丟例外的查詢排除未映射位址：描述元更新等結構每筆都帶著沒用到的任意指標，逐筆丟例外再接住（每次都要走 unwinder 查映像）
        // 會把每幀上千次更新拖成數百毫秒（Detroit: Become Human 戶外場景 3 FPS）。
        if(size){
            if(guest>UINT64_MAX-(size-1))return false;
            for(std::uint64_t page=guest&~UINT64_C(0xfff),last=(guest+size-1)&~UINT64_C(0xfff);;page+=0x1000){if(!memory_.mapped(GuestAddress{page}))return false;if(page==last)break;}
        }
        try{memory_.read(GuestAddress{guest},std::span<std::uint8_t>(host,size));return true;}catch(const MemoryFault&){return false;}
    }
    void* raw(std::uint64_t guest,std::size_t size,bool output) {
        if(!guest || size>max_copy)return nullptr;
        auto* host=allocate(size);if(size && !read(guest,host,size))return nullptr;
        if(output && size)writebacks_.push_back({guest,host,size,-1,0,{}});
        return host;
    }
    void* array(std::uint64_t guest,std::size_t count,unsigned width,unsigned kind,bool output){
        if(!width || count>max_copy/width)return nullptr;
        if(!small_ || kind==A_BYTES)return raw(guest,count*width,output);
        if(!guest || width!=8)return nullptr;
        std::vector<std::uint8_t> original(count*4);if(!read(guest,original.data(),original.size()))return nullptr;
        auto* host=allocate(count*8);
        for(std::size_t i=0;i<count;++i){std::uint32_t value{};std::memcpy(&value,original.data()+i*4,4);std::uint64_t expanded=value;
            if(kind==A_DISPATCH){const auto p=vulkan_.dispatch32.find(value);expanded=p==vulkan_.dispatch32.end()?0:p->second.host;}
            std::memcpy(host+i*8,&expanded,8);}
        if(output && count)writebacks_.push_back({guest,host,count*8,-1,count,std::move(original),kind});return host;
    }
    const char* string(std::uint64_t guest) {
        if(!guest)return nullptr;std::string text;
        for(std::uint64_t at=guest;text.size()<65536;){
            std::span<const std::uint8_t> chunk;try{chunk=memory_.readable_prefix(GuestAddress{at},256);}catch(const MemoryFault&){return nullptr;}
            if(chunk.empty())return nullptr;
            const auto end=std::find(chunk.begin(),chunk.end(),std::uint8_t{0});
            text.append(chunk.begin(),end);if(end!=chunk.end())break;at+=chunk.size();
        }
        auto* host=allocate(text.size()+1);std::memcpy(host,text.data(),text.size());return reinterpret_cast<const char*>(host);
    }
    const std::vector<std::size_t>& pointer_offsets(int id) {
        auto& offsets=vulkan_.pointer_offsets[static_cast<std::size_t>(id)];
        if(vulkan_.pointer_offsets_ready[static_cast<std::size_t>(id)])return offsets;
        vulkan_.pointer_offsets_ready[static_cast<std::size_t>(id)]=true;
        const auto& info=vulkan_structs[id];
        for(std::uint32_t m=info.first;m<info.first+info.count;++m){
            const auto& member=vulkan_members[m];
            if(member.kind!=K_INLINE){offsets.push_back(member.offset);continue;}
            const auto nested=pointer_offsets(member.target);const auto size=vulkan_structs[member.target].size;
            auto& merged=vulkan_.pointer_offsets[static_cast<std::size_t>(id)];
            for(std::uint32_t k=0;k<member.element;++k)for(const auto offset:nested)merged.push_back(member.offset+k*size+offset);
        }
        return offsets;
    }
    std::size_t length(const std::uint8_t* host,const VulkanMember& member) const {
        if(member.len_mode==0)return 1;
        if(member.len_mode==3)return member.len_offset;
        if(member.len_mode!=1)return 0;
        std::uint64_t value=0;std::memcpy(&value,host+member.len_offset,std::min<std::size_t>(member.len_width,8));
        if(member.len_width<8)value&=(UINT64_C(1)<<(member.len_width*8))-1;
        return static_cast<std::size_t>((value+member.len_add)/member.len_div);
    }
    void* chain(std::uint64_t guest,bool output) {
        // 依 sType 找到已知結構；未知（平台專用）或需客體回呼的結構略過，接續其 pNext。
        for(unsigned depth=0;guest && depth<64;++depth){
            std::uint32_t stype=0;std::uint64_t next=0;
            if(!read(guest,reinterpret_cast<std::uint8_t*>(&stype),4) || !read(guest+(small_?4:8),reinterpret_cast<std::uint8_t*>(&next),small_?4:8))return nullptr;
            const bool blocked=stype==VK_STRUCTURE_TYPE_DEBUG_UTILS_MESSENGER_CREATE_INFO_EXT || stype==VK_STRUCTURE_TYPE_DEBUG_REPORT_CALLBACK_CREATE_INFO_EXT ||
                stype==VK_STRUCTURE_TYPE_IMPORT_MEMORY_HOST_POINTER_INFO_EXT || stype==VK_STRUCTURE_TYPE_LAYER_SETTINGS_CREATE_INFO_EXT;
            const auto found=vulkan_.by_stype.find(stype);
            if(!blocked && found!=vulkan_.by_stype.end())return structure(guest,found->second,1,output);
            guest=next;
        }
        return nullptr;
    }
    void* structure(std::uint64_t guest,int id,std::size_t count,bool output) {
        if(!guest || id<0)return nullptr;
        const auto& info=vulkan_structs[id];if(count && info.size>max_copy/count)return nullptr;
        const auto size=info.size*count;auto* host=allocate(size);
        std::vector<std::uint8_t> original;
        if(small_){
            original.resize(info.size32*count);if(!read(guest,original.data(),original.size()))return nullptr;
            for(std::size_t k=0;k<count;++k)vulkan_unpack32(*this,id,original.data()+k*info.size32,host+k*info.size);
        }else{if(size && !read(guest,host,size))return nullptr;if(output)original.assign(host,host+size);}
        if(output && size)writebacks_.push_back({guest,host,size,id,count,std::move(original)});
        for(std::size_t k=0;k<count;++k)fix(id,host+k*info.size,output);
        return host;
    }
    void fix(int id,std::uint8_t* host,bool output) {
        const auto& info=vulkan_structs[id];
        for(std::uint32_t m=info.first;m<info.first+info.count;++m){
            const auto& member=vulkan_members[m];auto* slot=host+member.offset;
            if(member.kind==K_INLINE){for(std::uint32_t k=0;k<member.element;++k)fix(member.target,slot+k*vulkan_structs[member.target].size,output);continue;}
            if(member.kind==K_OPAQUE)continue;
            std::uint64_t guest=0;std::memcpy(&guest,slot,8);void* pointer=nullptr;
            const bool writes=output && member.writable;
            if(guest)switch(member.kind){
            case K_PNEXT:pointer=chain(guest,writes);break;
            case K_STRUCT:pointer=structure(guest,member.target,length(host,member),writes);break;
            case K_SCALARS:pointer=array(guest,length(host,member),member.element,member.scalar_kind,writes);break;
            case K_STRING:pointer=const_cast<char*>(string(guest));break;
            case K_STRINGS:{
                const auto count=length(host,member);if(count>4096)break;
                auto* names=reinterpret_cast<const char**>(allocate(count*sizeof(char*)));
                for(std::size_t k=0;k<count;++k){std::uint64_t entry=0;if(read(guest+k*(small_?4:8),reinterpret_cast<std::uint8_t*>(&entry),small_?4:8))names[k]=string(entry);}
                pointer=names;break;
            }
            default:break;
            }
            std::memcpy(slot,&pointer,8);
        }
    }
    GuestState& state_;GuestMemory& memory_;const WindowsCall& call_;VulkanState& vulkan_;Host host_;bool small_{};std::uint64_t result_{};
    inline static thread_local VulkanCall* current_allocator_call_{};
    VulkanCall* previous_allocator_call_{};
    bool allocator_callbacks_{};
    std::exception_ptr callback_error_;
    void enable_allocator_callbacks(){
        if(!allocator_callbacks_){previous_allocator_call_=current_allocator_call_;current_allocator_call_=this;allocator_callbacks_=true;}
    }
    std::vector<std::unique_ptr<std::uint8_t[]>> blocks_;std::vector<Writeback> writebacks_;
};
#define X64ARM_VULKAN_CONVERSIONS32
#include "vulkan_generated.inc"
#undef X64ARM_VULKAN_CONVERSIONS32
#include "vulkan_guest_allocator.inc"
bool load(VulkanState& vulkan) {
    if(vulkan.attempted)return vulkan.loader!=nullptr;
    vulkan.attempted=true;
    std::vector<std::string> candidates;
    if(const char* configured=std::getenv("X64ARM_VULKAN_LIBRARY"))candidates.emplace_back(configured);
    // 先用隨 App 附上的 MoltenVK，版本固定且不需另外安裝；沒有隨附時才找系統的 loader 或 MoltenVK。
    for(const char* path:{"@executable_path/../Frameworks/libMoltenVK.dylib","libvulkan.1.dylib","/opt/homebrew/lib/libvulkan.1.dylib","/usr/local/lib/libvulkan.1.dylib","libMoltenVK.dylib","/opt/homebrew/lib/libMoltenVK.dylib","/usr/local/lib/libMoltenVK.dylib"})candidates.emplace_back(path);
    for(const auto& path:candidates){
        vulkan.library=dlopen(path.c_str(),RTLD_NOW|RTLD_LOCAL);if(!vulkan.library)continue;
        vulkan.loader=reinterpret_cast<PFN_vkGetInstanceProcAddr>(dlsym(vulkan.library,"vkGetInstanceProcAddr"));if(vulkan.loader)break;
        dlclose(vulkan.library);vulkan.library=nullptr;
    }
    if(!vulkan.loader)return false;
    install_native_vulkan_shader_helpers();
    vulkan.fn.vkGetInstanceProcAddr=vulkan.loader;
    vulkan.fn.vkCreateInstance=reinterpret_cast<PFN_vkCreateInstance>(vulkan.loader(nullptr,"vkCreateInstance"));
    vulkan.fn.vkEnumerateInstanceExtensionProperties=reinterpret_cast<PFN_vkEnumerateInstanceExtensionProperties>(vulkan.loader(nullptr,"vkEnumerateInstanceExtensionProperties"));
    vulkan.fn.vkEnumerateInstanceLayerProperties=reinterpret_cast<PFN_vkEnumerateInstanceLayerProperties>(vulkan.loader(nullptr,"vkEnumerateInstanceLayerProperties"));
    vulkan.fn.vkEnumerateInstanceVersion=reinterpret_cast<PFN_vkEnumerateInstanceVersion>(vulkan.loader(nullptr,"vkEnumerateInstanceVersion"));
    return vulkan.fn.vkCreateInstance!=nullptr;
}
// 影像綁定的記憶體先於影像釋放（規格允許，只要之後不再使用影像）：MoltenVK 解構影像時仍會碰已釋放記憶體物件的鎖而中止
//（Detroit: Become Human 進入主迴圈約 200 幀後在 vkDestroyImage 當機）。記錄影像→記憶體的綁定，記憶體還有存活的綁定影像時
// 把宿主端的 vkFreeMemory 延到最後一個影像銷毀之後；客體端的對映與帳目照常立即釋放。綁定函式以函式表上的包裝攔截，產生碼不必改。
namespace image_memory_guard {
struct Memory {std::uint32_t images{};bool pending{};VkDevice device{};};
std::mutex mutex;
std::unordered_map<VkImage,VkDeviceMemory> bound;
std::unordered_map<VkDeviceMemory,Memory> memories;
PFN_vkBindImageMemory real_bind{};PFN_vkBindImageMemory2 real_bind2{};
void note(VkImage image,VkDeviceMemory memory){
    if(!image || !memory)return;
    const std::lock_guard lock(mutex);
    if(bound.emplace(image,memory).second)++memories[memory].images;
}
VKAPI_ATTR VkResult VKAPI_CALL bind(VkDevice device,VkImage image,VkDeviceMemory memory,VkDeviceSize offset){
    const auto result=real_bind(device,image,memory,offset);if(result==VK_SUCCESS)note(image,memory);return result;
}
VKAPI_ATTR VkResult VKAPI_CALL bind2(VkDevice device,std::uint32_t count,const VkBindImageMemoryInfo* infos){
    const auto result=real_bind2(device,count,infos);
    if(result==VK_SUCCESS && infos)for(std::uint32_t n=0;n<count;++n)note(infos[n].image,infos[n].memory);
    return result;
}
void free_memory(VkDevice device,VkDeviceMemory memory,PFN_vkFreeMemory release){
    {
        const std::lock_guard lock(mutex);
        if(const auto found=memories.find(memory);found!=memories.end()){
            if(found->second.images){found->second.pending=true;found->second.device=device;return;}
            memories.erase(found);
        }
    }
    release(device,memory,nullptr);
}
void image_destroyed(VkImage image,PFN_vkFreeMemory release){
    VkDeviceMemory memory{};VkDevice device{};
    {
        const std::lock_guard lock(mutex);
        const auto found=bound.find(image);if(found==bound.end())return;
        const auto owner=memories.find(found->second);bound.erase(found);
        if(owner!=memories.end() && !--owner->second.images){
            if(owner->second.pending){memory=owner->first;device=owner->second.device;}
            memories.erase(owner);
        }
    }
    if(memory)release(device,memory,nullptr);
}
void install(VulkanFunctions& fn){
    if(fn.vkBindImageMemory && fn.vkBindImageMemory!=bind){real_bind=fn.vkBindImageMemory;fn.vkBindImageMemory=bind;}
    if(fn.vkBindImageMemory2 && fn.vkBindImageMemory2!=bind2){real_bind2=fn.vkBindImageMemory2;fn.vkBindImageMemory2=bind2;}
}
}
void load_instance(VulkanState& vulkan,VkInstance instance) {
    // 裝置層級函式也經 loader 取得 trampoline，依 handle 轉送；同一張表適用所有 instance／device。
#define X64ARM_VULKAN_LOAD(name) if(auto loaded=reinterpret_cast<PFN_##name>(vulkan.loader(instance,#name)))vulkan.fn.name=loaded;
    X64ARM_VULKAN_FUNCTIONS(X64ARM_VULKAN_LOAD)
    // 宿主驅動沒有提供核心名稱（例如 Vulkan 1.4 提升的命令）時，改以 KHR／EXT 別名取得同一個函式。
#define X64ARM_VULKAN_ALIAS(name,alias) if(!vulkan.fn.name)if(auto loaded=reinterpret_cast<PFN_##name>(vulkan.loader(instance,alias)))vulkan.fn.name=loaded;
    X64ARM_VULKAN_ALIASES(X64ARM_VULKAN_ALIAS)
#undef X64ARM_VULKAN_ALIAS
#undef X64ARM_VULKAN_LOAD
    image_memory_guard::install(vulkan.fn);
    vulkan.instance_loaded=true;
}
template<class Range> bool listed(const Range& range,std::string_view name) {return std::find(std::begin(range),std::end(range),name)!=std::end(range);}
std::vector<VkExtensionProperties> host_instance_extensions(VulkanState& vulkan) {
    std::vector<VkExtensionProperties> list;if(!vulkan.fn.vkEnumerateInstanceExtensionProperties)return list;
    std::uint32_t count=0;vulkan.fn.vkEnumerateInstanceExtensionProperties(nullptr,&count,nullptr);list.resize(count);
    vulkan.fn.vkEnumerateInstanceExtensionProperties(nullptr,&count,list.data());list.resize(count);return list;
}
std::vector<VkExtensionProperties> host_device_extensions(VulkanState& vulkan,VkPhysicalDevice physical) {
    std::vector<VkExtensionProperties> list;if(!vulkan.fn.vkEnumerateDeviceExtensionProperties)return list;
    std::uint32_t count=0;vulkan.fn.vkEnumerateDeviceExtensionProperties(physical,nullptr,&count,nullptr);list.resize(count);
    vulkan.fn.vkEnumerateDeviceExtensionProperties(physical,nullptr,&count,list.data());list.resize(count);return list;
}
bool has(const std::vector<VkExtensionProperties>& list,std::string_view name) {
    return std::any_of(list.begin(),list.end(),[&](const VkExtensionProperties& p){return name==p.extensionName;});
}
// 列舉語義：pProperties 為 NULL 時回報數量；不足時寫入可容納部分並回傳 VK_INCOMPLETE。
std::optional<std::uint32_t> enumerate(VulkanCall& c,std::uint64_t count_at,std::uint64_t items_at,const std::vector<VkExtensionProperties>& items) {
    if(!count_at)return c.done(static_cast<std::uint32_t>(VK_ERROR_INITIALIZATION_FAILED));
    if(!items_at){c.store32(count_at,static_cast<std::uint32_t>(items.size()));return c.done(VK_SUCCESS);}
    const auto capacity=static_cast<std::uint32_t>(c.memory().load(GuestAddress{count_at},32));
    const auto written=std::min<std::size_t>(capacity,items.size());
    if(written)c.memory().write(GuestAddress{items_at},std::span<const std::uint8_t>(reinterpret_cast<const std::uint8_t*>(items.data()),written*sizeof(VkExtensionProperties)));
    c.store32(count_at,static_cast<std::uint32_t>(written));
    return c.done(static_cast<std::uint32_t>(written<items.size()?VK_INCOMPLETE:VK_SUCCESS));
}
std::vector<VkExtensionProperties> guest_instance_extensions(VulkanState& vulkan) {
    std::vector<VkExtensionProperties> list;
    const auto host=host_instance_extensions(vulkan);
    for(const auto& item:host)if(listed(vulkan_instance_extensions,item.extensionName))list.push_back(item);
    if(has(host,"VK_KHR_surface") && has(host,"VK_EXT_metal_surface")){
        VkExtensionProperties item{};std::strcpy(item.extensionName,"VK_KHR_win32_surface");item.specVersion=6;list.push_back(item);
    }
    return list;
}
// X64ARM_VULKAN_COOPMAT_PROBE=1：宿主不支援 VK_KHR_cooperative_matrix 時仍向客體公告（Apple simdgroup 的 8×8 組合），
// 建立 device 時自宿主請求移除；只用來觀察客體會不會選用及其 SPIR-V，著色器本身仍需宿主支援才能建立管線。
bool cooperative_matrix_probe() {
    static const bool probe=[]{const char* value=std::getenv("X64ARM_VULKAN_COOPMAT_PROBE");return value && std::string_view(value)=="1";}();
    return probe;
}
std::vector<VkExtensionProperties> guest_device_extensions(VulkanState& vulkan,VkPhysicalDevice physical) {
    std::vector<VkExtensionProperties> list;const auto host=host_device_extensions(vulkan,physical);
    for(const auto& item:host)if(listed(vulkan_device_extensions,item.extensionName))list.push_back(item);
    if(cooperative_matrix_probe() && !has(host,"VK_KHR_cooperative_matrix")){VkExtensionProperties item{};std::strcpy(item.extensionName,"VK_KHR_cooperative_matrix");item.specVersion=2;list.push_back(item);}
    return list;
}
std::optional<std::uint32_t> failure(VulkanCall& c,VkResult result) {return c.done(static_cast<std::uint32_t>(result));}

std::optional<std::uint32_t> custom_vkEnumerateInstanceExtensionProperties(VulkanCall& c) {
    if(c.arg(0))return failure(c,VK_ERROR_LAYER_NOT_PRESENT);
    return enumerate(c,c.arg(1),c.arg(2),load(c.vulkan())?guest_instance_extensions(c.vulkan()):std::vector<VkExtensionProperties>{});
}
std::optional<std::uint32_t> custom_vkEnumerateDeviceExtensionProperties(VulkanCall& c) {
    if(c.arg(1))return failure(c,VK_ERROR_LAYER_NOT_PRESENT);
    return enumerate(c,c.arg(2),c.arg(3),guest_device_extensions(c.vulkan(),c.handle<VkPhysicalDevice>(0)));
}
std::optional<std::uint32_t> custom_vkEnumerateInstanceLayerProperties(VulkanCall& c) {c.store32(c.arg(0),0);return c.done(VK_SUCCESS);}
std::optional<std::uint32_t> custom_vkEnumerateDeviceLayerProperties(VulkanCall& c) {c.store32(c.arg(1),0);return c.done(VK_SUCCESS);}
PFN_vkVoidFunction display_function(VulkanCall& c,VkInstance instance,const char* name) {
    const auto it=c.vulkan().instances.find(instance);
    if(it==c.vulkan().instances.end() || !it->second.direct_display)return nullptr;
    return c.vulkan().loader(instance,name);
}
PFN_vkVoidFunction display_function(VulkanCall& c,VkPhysicalDevice physical,const char* name) {
    const auto it=c.vulkan().physical_instances.find(physical);
    return it==c.vulkan().physical_instances.end()?nullptr:display_function(c,it->second,name);
}
PFN_vkVoidFunction display_function(VulkanCall& c,VkDevice device,const char* name) {
    const auto it=c.vulkan().devices.find(reinterpret_cast<std::uintptr_t>(device));
    if(it==c.vulkan().devices.end() || !it->second.display_swapchain || !c.fn().vkGetDeviceProcAddr)return nullptr;
    return c.fn().vkGetDeviceProcAddr(device,name);
}
std::optional<std::uint32_t> proc_address(VulkanCall& c,unsigned name_index,bool device) {
    const char* name=c.in_string(name_index);if(!name)return c.done(0);
    if(!c.vulkan().commands.contains(name)){
        static const bool trace=std::getenv("X64ARM_TRACE_VULKAN")!=nullptr;
        if(trace)std::fprintf(stderr,"[vulkan] 未提供 %s\n",name);
        return c.done(0);
    }
    if(listed(vulkan_display_commands,name)){
        if(device || !display_function(c,c.handle<VkInstance>(0),name))return c.done(0);
    }else if(std::string_view(name)=="vkCreateSharedSwapchainsKHR"){
        if(device){
            if(!display_function(c,c.handle<VkDevice>(0),name))return c.done(0);
        }else{
            const auto instance=c.handle<VkInstance>(0);
            if(!c.vulkan().instances.contains(instance) || !c.vulkan().loader(instance,name))return c.done(0);
        }
    }
    return c.done(c.host().resolve(name));
}
std::optional<std::uint32_t> custom_vkGetInstanceProcAddr(VulkanCall& c) {return proc_address(c,1,false);}
std::optional<std::uint32_t> custom_vkGetDeviceProcAddr(VulkanCall& c) {return proc_address(c,1,true);}
std::optional<std::uint32_t> custom_vkCreateInstance(VulkanCall& c) {
    auto& vulkan=c.vulkan();
    if(!load(vulkan))return failure(c,VK_ERROR_INCOMPATIBLE_DRIVER);
    const auto* info=static_cast<const VkInstanceCreateInfo*>(c.in_struct(0,c.struct_id("VkInstanceCreateInfo"),1));
    if(!info || !c.arg(2))return failure(c,VK_ERROR_INITIALIZATION_FAILED);
    if(info->enabledLayerCount)return failure(c,VK_ERROR_LAYER_NOT_PRESENT);
    const auto host=host_instance_extensions(vulkan);
    const auto supported=guest_instance_extensions(vulkan);
    std::vector<const char*> names;
    bool win32=false;
    for(std::uint32_t i=0;i<info->enabledExtensionCount;++i){
        const char* name=info->ppEnabledExtensionNames?info->ppEnabledExtensionNames[i]:nullptr;
        if(!name || !has(supported,name))return failure(c,VK_ERROR_EXTENSION_NOT_PRESENT);
        if(std::string_view(name)=="VK_KHR_win32_surface"){names.push_back("VK_EXT_metal_surface");win32=true;}else names.push_back(name);
    }
    // MoltenVK 為 portability 實作：須啟用列舉擴充與旗標，loader 才會回報實體裝置。
    VkInstanceCreateInfo request=*info;
    if(has(host,"VK_KHR_portability_enumeration")){names.push_back("VK_KHR_portability_enumeration");request.flags|=VK_INSTANCE_CREATE_ENUMERATE_PORTABILITY_BIT_KHR;}
    // MoltenVK 預設以 Metal argument buffer 綁定 descriptor；頻繁更新 descriptor 的計算工作負載（例如類神經網路）
    // 每次 dispatch 都要逐一 useResource，GPU 計時明顯變長（Geekbench 305：0.196s → 0.109s）。以 layer setting 關閉，
    // 使用者另以 MVK_CONFIG_USE_METAL_ARGUMENT_BUFFERS 或 X64ARM_VULKAN_ARGUMENT_BUFFERS=1 指定時保留其選擇。
    const VkBool32 argument_buffers=VK_FALSE;
    // 診斷：X64ARM_TRACE_VULKAN 時把 MoltenVK 的記錄層級調到最詳細（著色器轉換與管線建立失敗的原因印到 stderr）。
    static const std::int32_t log_level=4;
    // Metal 預設一次只編譯一個著色器／管線；程式從多條執行緒建立管線時仍被序列化（Detroit: Become Human 首次啟動要建立數萬個管線，
    // 單一 MTLCompilerService 約 2.5 小時）。預設要求 MoltenVK 開啟 MTLDevice 的並行編譯；X64ARM_VULKAN_CONCURRENT_COMPILATION=0 關閉，
    // 使用者自行設定 MVK_CONFIG_SHOULD_MAXIMIZE_CONCURRENT_COMPILATION 時保留其選擇。
    static const VkBool32 concurrent_compilation=VK_TRUE;
    VkLayerSettingsCreateInfoEXT settings{VK_STRUCTURE_TYPE_LAYER_SETTINGS_CREATE_INFO_EXT,request.pNext,0,nullptr};
    // 2026-12-02 起預設沿用 MoltenVK 自己的設定（使用 argument buffer）：關閉時每個階段只有 31 個緩衝／128 個紋理槽，綁定較多的遊戲
    //（Detroit: Become Human）著色器無法編譯、管線建立失敗。X64ARM_VULKAN_ARGUMENT_BUFFERS=0 才關閉（計算工作負載的對照）。
    const char* keep=std::getenv("X64ARM_VULKAN_ARGUMENT_BUFFERS");
    const bool disable_argument_buffers=keep && std::string_view(keep)=="0" && !std::getenv("MVK_CONFIG_USE_METAL_ARGUMENT_BUFFERS");
    static const bool trace_settings=std::getenv("X64ARM_TRACE_VULKAN")!=nullptr;
    const char* concurrent=std::getenv("X64ARM_VULKAN_CONCURRENT_COMPILATION");
    const bool enable_concurrent=!(concurrent && std::string_view(concurrent)=="0") && !std::getenv("MVK_CONFIG_SHOULD_MAXIMIZE_CONCURRENT_COMPILATION");
    // 各項設定各自獨立：只在要求時才帶入對應項目。
    std::vector<VkLayerSettingEXT> setting_list;
    if(disable_argument_buffers)setting_list.push_back({"MoltenVK","MVK_CONFIG_USE_METAL_ARGUMENT_BUFFERS",VK_LAYER_SETTING_TYPE_BOOL32_EXT,1,&argument_buffers});
    if(trace_settings)setting_list.push_back({"MoltenVK","MVK_CONFIG_LOG_LEVEL",VK_LAYER_SETTING_TYPE_INT32_EXT,1,&log_level});
    // 管線快取內的著色器原始碼以 LZ4 壓縮：數萬個管線的快取未壓縮時近 900 MB，程式每次取出、存檔與下次載入都以秒計。
    // X64ARM_VULKAN_SHADER_COMPRESSION=0 關閉；使用者自行設定 MVK_CONFIG_SHADER_COMPRESSION_ALGORITHM 時保留其選擇。
    static const std::int32_t shader_compression=3;
    const char* compression=std::getenv("X64ARM_VULKAN_SHADER_COMPRESSION");
    if(!(compression && std::string_view(compression)=="0") && !std::getenv("MVK_CONFIG_SHADER_COMPRESSION_ALGORITHM"))
        setting_list.push_back({"MoltenVK","MVK_CONFIG_SHADER_COMPRESSION_ALGORITHM",VK_LAYER_SETTING_TYPE_INT32_EXT,1,&shader_compression});
    // vkQueueSubmit 改為非同步處理：MoltenVK 預設在呼叫的執行緒上把整批命令編成 Metal 命令（Detroit: Become Human 每次約 150 µs、
    // 每秒六百多次，占掉提交執行緒過半時間）；非同步時交給 MoltenVK 的佇列執行緒，客體 vCPU 立刻返回。
    // X64ARM_VULKAN_ASYNC_SUBMIT=0 關閉；使用者自行設定 MVK_CONFIG_SYNCHRONOUS_QUEUE_SUBMITS 時保留其選擇。
    static const VkBool32 synchronous_submits=VK_FALSE;
    const char* async_submit=std::getenv("X64ARM_VULKAN_ASYNC_SUBMIT");
    if(!(async_submit && std::string_view(async_submit)=="0") && !std::getenv("MVK_CONFIG_SYNCHRONOUS_QUEUE_SUBMITS"))
        setting_list.push_back({"MoltenVK","MVK_CONFIG_SYNCHRONOUS_QUEUE_SUBMITS",VK_LAYER_SETTING_TYPE_BOOL32_EXT,1,&synchronous_submits});
    // MoltenVK 預先編碼（X64ARM_VULKAN_PREFILL=0～3，未設時沿用 MoltenVK 預設 0）：在錄製命令的執行緒上就編成 Metal 命令，
    // 不全部集中到提交時的佇列執行緒（Detroit: Become Human 該執行緒 96% 忙碌）。1＝vkEndCommandBuffer 時編碼、2＝vkCmd* 當下編碼、
    // 3＝同 2 但不建 autorelease pool。限制：預先編碼的命令緩衝只能提交一次。使用者自設 MVK_CONFIG_PREFILL_METAL_COMMAND_BUFFERS 時保留其選擇。
    // 預設關閉（0）：2026-12-02 Detroit 交錯對照（關 34.0／27.0、開 32.0／28.0，幀率隨主機負載變動）看不出效益；模式 1 進章節後
    // 引擎當掉。MoltenVK 對可重複使用的命令緩衝只在第一次提交用預先編碼的結果、之後自動重新編碼，SIMULTANEOUS_USE 與次級命令緩衝
    // 不預先編碼。開啟時每個命令緩衝各占一個 Metal 命令緩衝，同時存在的上限由預設 64 提高到 256（使用者自設時保留）。
    static const std::int32_t prefill_style=[]{const char* value=std::getenv("X64ARM_VULKAN_PREFILL");return value && *value>='0' && *value<='3' && !value[1]?*value-'0':0;}();
    static const std::uint32_t max_active_command_buffers=256;
    if(prefill_style>0 && !std::getenv("MVK_CONFIG_PREFILL_METAL_COMMAND_BUFFERS")){
        setting_list.push_back({"MoltenVK","MVK_CONFIG_PREFILL_METAL_COMMAND_BUFFERS",VK_LAYER_SETTING_TYPE_INT32_EXT,1,&prefill_style});
        if(!std::getenv("MVK_CONFIG_MAX_ACTIVE_METAL_COMMAND_BUFFERS_PER_QUEUE"))
            setting_list.push_back({"MoltenVK","MVK_CONFIG_MAX_ACTIVE_METAL_COMMAND_BUFFERS_PER_QUEUE",VK_LAYER_SETTING_TYPE_UINT32_EXT,1,&max_active_command_buffers});
    }
    if(enable_concurrent)setting_list.push_back({"MoltenVK","MVK_CONFIG_SHOULD_MAXIMIZE_CONCURRENT_COMPILATION",VK_LAYER_SETTING_TYPE_BOOL32_EXT,1,&concurrent_compilation});
    if(has(host,"VK_EXT_layer_settings") && !setting_list.empty()){
        settings.pSettings=setting_list.data();settings.settingCount=static_cast<std::uint32_t>(setting_list.size());
        names.push_back("VK_EXT_layer_settings");request.pNext=&settings;
    }
    request.enabledLayerCount=0;request.ppEnabledLayerNames=nullptr;
    request.enabledExtensionCount=static_cast<std::uint32_t>(names.size());request.ppEnabledExtensionNames=names.data();
    VkInstance instance{};const auto result=vulkan.fn.vkCreateInstance(&request,nullptr,&instance);
    if(result==VK_SUCCESS){
        load_instance(vulkan,instance);c.store_handle(c.arg(2),instance);
        auto& entry=vulkan.instances[instance];entry.win32=win32;
        entry.direct_display=listed(names,std::string_view{VK_KHR_DISPLAY_EXTENSION_NAME});
        if(win32)entry.create_surface=reinterpret_cast<PFN_vkCreateMetalSurfaceEXT>(vulkan.loader(instance,"vkCreateMetalSurfaceEXT"));
        std::uint32_t count{};
        if(vulkan.fn.vkEnumeratePhysicalDevices(instance,&count,nullptr)==VK_SUCCESS){
            std::vector<VkPhysicalDevice> physical(count);
            if(vulkan.fn.vkEnumeratePhysicalDevices(instance,&count,physical.data())==VK_SUCCESS)
                for(std::uint32_t i=0;i<count;++i)vulkan.physical_instances[physical[i]]=instance;
        }
    }
    return failure(c,result);
}
std::optional<std::uint32_t> custom_vkDestroyInstance(VulkanCall& c) {
    const auto instance=c.handle<VkInstance>(0);auto& vulkan=c.vulkan();
    if(const auto found=vulkan.instances.find(instance);found!=vulkan.instances.end()){
        if(found->second.probe)c.fn().vkDestroySurfaceKHR(instance,found->second.probe,nullptr);
    }
    std::erase_if(vulkan.physical_instances,[&](const auto& item){return item.second==instance;});
    if(const auto destroy=c.fn().vkDestroyInstance;destroy && instance)destroy(instance,nullptr);
    if(const auto found=vulkan.instances.find(instance);found!=vulkan.instances.end()){
        for(const auto& item:found->second.display_names)c.host().free_name(item.second);
        vulkan.instances.erase(found);
    }
    std::erase_if(vulkan.surfaces,[&](const auto& item){return item.second.instance==instance;});
    c.forget_dispatch(c.arg(0));
    return c.done(0);
}
std::optional<std::uint32_t> custom_vkCreateDevice(VulkanCall& c) {
    auto& vulkan=c.vulkan();const auto physical=c.handle<VkPhysicalDevice>(0);
    const auto* info=static_cast<const VkDeviceCreateInfo*>(c.in_struct(1,c.struct_id("VkDeviceCreateInfo"),1));
    if(!info || !c.arg(3))return failure(c,VK_ERROR_INITIALIZATION_FAILED);
    const auto host=host_device_extensions(vulkan,physical);
    std::vector<const char*> names;
    for(std::uint32_t i=0;i<info->enabledExtensionCount;++i){
        const char* name=info->ppEnabledExtensionNames?info->ppEnabledExtensionNames[i]:nullptr;
        if(name && std::string_view(name)=="VK_KHR_cooperative_matrix" && cooperative_matrix_probe() && !has(host,name))continue;
        if(!name || !listed(vulkan_device_extensions,name) || !has(host,name))return failure(c,VK_ERROR_EXTENSION_NOT_PRESENT);
        names.push_back(name);
    }
    // 宿主公告 VK_KHR_portability_subset 時規格要求啟用；Windows 程式不認得此擴充，由橋接層補上。
    if(has(host,"VK_KHR_portability_subset"))names.push_back("VK_KHR_portability_subset");
    VkDeviceCreateInfo request=*info;request.enabledLayerCount=0;request.ppEnabledLayerNames=nullptr;
    request.enabledExtensionCount=static_cast<std::uint32_t>(names.size());request.ppEnabledExtensionNames=names.data();
    VkDevice device{};const auto result=vulkan.fn.vkCreateDevice(physical,&request,nullptr,&device);
    if(result==VK_SUCCESS){
        vulkan.devices[reinterpret_cast<std::uintptr_t>(device)]={physical,listed(names,std::string_view{VK_KHR_DISPLAY_SWAPCHAIN_EXTENSION_NAME})};
        c.store_handle(c.arg(3),device);
        // 分頁必須活得比客體映射久：驅動沒有這個命令時連映射都不建立。
        if(!c.small() && vulkan.fn.vkUpdateDescriptorSets && DescriptorRings::enabled() && !vulkan.rings.ready())if(const auto pages=detail::host_anonymous_pages(DescriptorRings::bytes))
            vulkan.rings.attach(pages,c.host().map(pages.get(),DescriptorRings::bytes),vulkan.fn.vkUpdateDescriptorSets);
    }
    return failure(c,result);
}
void release_mapping(VulkanCall& c,std::uint64_t memory) {
    auto& vulkan=c.vulkan();const auto found=vulkan.mapped.find(memory);if(found==vulkan.mapped.end())return;
    c.host().unmap(found->second.guest,found->second.size);
    {std::unique_lock lock(vulkan.mapped_lookup_mutex);vulkan.mapped_lookup.erase(memory);}
    vulkan.fn.vkUnmapMemory(reinterpret_cast<VkDevice>(static_cast<std::uintptr_t>(found->second.device)),reinterpret_cast<VkDeviceMemory>(static_cast<std::uintptr_t>(memory)));
    vulkan.mapped.erase(found);
}
std::optional<std::uint32_t> custom_vkDestroyDevice(VulkanCall& c) {
    auto& vulkan=c.vulkan();const auto device=reinterpret_cast<std::uintptr_t>(c.handle<VkDevice>(0));if(!device)return c.done(0);
    vulkan.rings.reset();
    std::vector<std::uint64_t> memories;for(const auto& [memory,entry]:vulkan.mapped)if(entry.device==device)memories.push_back(memory);
    for(const auto memory:memories){release_mapping(c,memory);vulkan.allocations.erase(memory);}
    vulkan.fn.vkDestroyDevice(c.handle<VkDevice>(0),nullptr);
    vulkan.devices.erase(device);
    std::erase_if(vulkan.swapchains,[&](const auto& item){return reinterpret_cast<std::uintptr_t>(item.second.device)==device;});
    c.forget_dispatch(c.arg(0));
    return c.done(0);
}
// Windows WSI 以真正的 CAMetalLayer surface 交給 MoltenVK；Vulkan 的非 dispatchable
// handle 在兩種客體架構都是 64 位元。客體 HWND 僅用於查詢自己的 NativeGui 視窗。
VkResult metal_surface(VulkanState::Instance& owner,const std::shared_ptr<NativeVulkanSurface>& layer,VkInstance instance,VkSurfaceKHR* surface){
    if(!owner.win32 || !owner.create_surface)return VK_ERROR_EXTENSION_NOT_PRESENT;
    VkMetalSurfaceCreateInfoEXT info{VK_STRUCTURE_TYPE_METAL_SURFACE_CREATE_INFO_EXT,nullptr,0,static_cast<const CAMetalLayer*>(layer->layer())};
    return owner.create_surface(instance,&info,nullptr,surface);
}
bool refresh_surface(VulkanCall& c,VkSurfaceKHR surface){
    const auto found=c.vulkan().surfaces.find(surface);if(found==c.vulkan().surfaces.end())return false;
    if(!found->second.layer)return true; // 直接顯示的表面由宿主驅動管理。
    const auto window=c.host().window(found->second.window);if(!window.view || window.view!=found->second.view)return false;
    found->second.layer->resize(window.width,window.height);return true;
}
bool refresh_swapchain(VulkanCall& c,VkSwapchainKHR swapchain){
    const auto found=c.vulkan().swapchains.find(swapchain);
    return found!=c.vulkan().swapchains.end() && refresh_surface(c,found->second.surface);
}
std::optional<std::uint32_t> custom_vkGetPhysicalDeviceDisplayPropertiesKHR(VulkanCall& c,PFN_vkGetPhysicalDeviceDisplayPropertiesKHR function){
    const auto physical=c.handle<VkPhysicalDevice>(0);
    const auto count_at=c.arg(1),items=c.arg(2);
    if(!count_at)return failure(c,VK_ERROR_INITIALIZATION_FAILED);
    c.memory().check(GuestAddress{count_at},4,Access::Write);
    std::uint32_t count{};
    if(!items){
        const auto rc=function(physical,&count,nullptr);
        if(rc==VK_SUCCESS)c.store32(count_at,count);
        return failure(c,rc);
    }
    const auto capacity=static_cast<std::uint32_t>(c.memory().load(GuestAddress{count_at},32));
    const auto stride=c.small()?sizeof(Vk32_VkDisplayPropertiesKHR):sizeof(VkDisplayPropertiesKHR);
    if(capacity>max_copy/sizeof(VkDisplayPropertiesKHR))return failure(c,VK_ERROR_OUT_OF_HOST_MEMORY);
    if(capacity)c.memory().check(GuestAddress{items},capacity*stride,Access::Write);
    std::vector<VkDisplayPropertiesKHR> props(std::max(1u,capacity));
    count=capacity;
    const auto rc=function(physical,&count,props.data());
    if(rc!=VK_SUCCESS && rc!=VK_INCOMPLETE)return failure(c,rc);
    if(count>capacity)return failure(c,VK_ERROR_INITIALIZATION_FAILED);
    auto& names=c.vulkan().instances.at(c.vulkan().physical_instances.at(physical)).display_names;
    for(std::uint32_t i=0;i<count;++i){
        auto& row=props[i];
        std::uint64_t guest_name{};
        if(row.displayName){
            auto [it,inserted]=names.try_emplace(row.display,0);
            if(inserted){
                it->second=c.host().copy_name(row.displayName);
                if(!it->second){names.erase(it);return failure(c,VK_ERROR_OUT_OF_HOST_MEMORY);}
            }
            guest_name=it->second;
        }
        const GuestAddress out{items+i*stride};
        if(c.small()){
            Vk32_VkDisplayPropertiesKHR packed{};
            vulkan_pack32(c,row,packed);
            packed.displayName=static_cast<std::uint32_t>(guest_name);
            c.memory().write(out,{reinterpret_cast<const std::uint8_t*>(&packed),sizeof packed});
        }else{
            row.displayName=reinterpret_cast<const char*>(static_cast<std::uintptr_t>(guest_name));
            c.memory().write(out,{reinterpret_cast<const std::uint8_t*>(&row),sizeof row});
        }
    }
    c.store32(count_at,count);
    return failure(c,rc);
}
std::optional<std::uint32_t> custom_vkCreateDisplayModeKHR(VulkanCall& c,PFN_vkCreateDisplayModeKHR function){
    const auto physical=c.handle<VkPhysicalDevice>(0);
    const auto* info=static_cast<const VkDisplayModeCreateInfoKHR*>(c.in_struct(2,c.struct_id("VkDisplayModeCreateInfoKHR"),1));
    if(!info || !c.arg(4))return failure(c,VK_ERROR_INITIALIZATION_FAILED);
    c.memory().check(GuestAddress{c.arg(4)},sizeof(VkDisplayModeKHR),Access::Write);
    auto allocator=c.allocation_callbacks(3);
    if(c.arg(3) && !allocator)return failure(c,VK_ERROR_INITIALIZATION_FAILED);
    auto& retained=c.vulkan().instances.at(c.vulkan().physical_instances.at(physical)).mode_allocators;
    if(allocator && std::find(retained.begin(),retained.end(),allocator)==retained.end())retained.reserve(retained.size()+1);
    VkDisplayModeKHR mode{};
    const auto rc=function(physical,c.handle<VkDisplayKHR>(1),info,native_allocator(allocator),&mode);
    if(rc==VK_SUCCESS){
        if(allocator && std::find(retained.begin(),retained.end(),allocator)==retained.end())retained.push_back(allocator);
        c.store_handle(c.arg(4),mode);
    }
    return failure(c,rc);
}
std::optional<std::uint32_t> custom_vkCreateDisplayPlaneSurfaceKHR(VulkanCall& c,PFN_vkCreateDisplayPlaneSurfaceKHR function){
    const auto instance=c.handle<VkInstance>(0);
    const auto* info=static_cast<const VkDisplaySurfaceCreateInfoKHR*>(c.in_struct(1,c.struct_id("VkDisplaySurfaceCreateInfoKHR"),1));
    if(!info || !c.arg(3))return failure(c,VK_ERROR_INITIALIZATION_FAILED);
    c.memory().check(GuestAddress{c.arg(3)},sizeof(VkSurfaceKHR),Access::Write);
    auto allocator=c.allocation_callbacks(2);
    if(c.arg(2) && !allocator)return failure(c,VK_ERROR_INITIALIZATION_FAILED);
    VkSurfaceKHR surface{};
    const auto rc=function(instance,info,native_allocator(allocator),&surface);
    if(rc==VK_SUCCESS){
        c.vulkan().surfaces.emplace(surface,VulkanState::Surface{instance,0,nullptr,{},std::move(allocator)});
        c.store_handle(c.arg(3),surface);
    }
    return failure(c,rc);
}
std::optional<std::uint32_t> custom_vkCreateWin32SurfaceKHR(VulkanCall& c){
    const auto instance=c.handle<VkInstance>(0);auto owner=c.vulkan().instances.find(instance);
    if(owner==c.vulkan().instances.end() || !owner->second.win32)return failure(c,VK_ERROR_EXTENSION_NOT_PRESENT);
    if(!c.arg(1) || !c.arg(3))return failure(c,VK_ERROR_INITIALIZATION_FAILED);
    const auto base=c.arg(1);const auto width=static_cast<std::uint8_t>(c.small()?32:64);
    if(c.memory().load(GuestAddress{base},32)!=VK_STRUCTURE_TYPE_WIN32_SURFACE_CREATE_INFO_KHR ||
       c.memory().load(GuestAddress{base+(c.small()?4:8)},width) ||
       c.memory().load(GuestAddress{base+(c.small()?8:16)},32))return failure(c,VK_ERROR_INITIALIZATION_FAILED);
    const auto hwnd=c.memory().load(GuestAddress{base+(c.small()?16:32)},width);
    const auto window=c.host().window(hwnd);if(!window.view)return failure(c,VK_ERROR_INITIALIZATION_FAILED);
    auto layer=make_native_vulkan_surface(window);VkSurfaceKHR surface{};
    const auto result=metal_surface(owner->second,layer,instance,&surface);
    if(result==VK_SUCCESS){c.vulkan().surfaces.emplace(surface,VulkanState::Surface{instance,hwnd,window.view,std::move(layer)});c.store_handle(c.arg(3),surface);}
    return failure(c,result);
}
std::optional<std::uint32_t> custom_vkGetPhysicalDeviceWin32PresentationSupportKHR(VulkanCall& c){
    const auto physical=c.handle<VkPhysicalDevice>(0);auto& vulkan=c.vulkan();
    const auto parent=vulkan.physical_instances.find(physical);if(parent==vulkan.physical_instances.end())return c.done(VK_FALSE);
    auto& owner=vulkan.instances.at(parent->second);if(!owner.win32)return c.done(VK_FALSE);
    if(!owner.probe){
        auto layer=make_native_vulkan_surface({nullptr,1,1});
        if(metal_surface(owner,layer,parent->second,&owner.probe)!=VK_SUCCESS)return c.done(VK_FALSE);
        owner.probe_layer=std::move(layer);
    }
    VkBool32 supported=VK_FALSE;
    if(c.fn().vkGetPhysicalDeviceSurfaceSupportKHR(physical,c.u32(1),owner.probe,&supported)!=VK_SUCCESS)supported=VK_FALSE;
    return c.done(supported);
}
std::optional<std::uint32_t> custom_vkDestroySurfaceKHR(VulkanCall& c){
    const auto surface=c.handle<VkSurfaceKHR>(1);
    const auto found=c.vulkan().surfaces.find(surface);
    auto allocator=found==c.vulkan().surfaces.end()?nullptr:native_allocator(found->second.allocator);
    if(surface)c.fn().vkDestroySurfaceKHR(c.handle<VkInstance>(0),surface,allocator);
    c.vulkan().surfaces.erase(surface);return c.done(0);
}
std::optional<std::uint32_t> custom_vkGetPhysicalDevicePresentRectanglesKHR(VulkanCall& c){
    const auto surface=c.handle<VkSurfaceKHR>(1);
    if(!c.arg(2) || !refresh_surface(c,surface))return failure(c,VK_ERROR_UNKNOWN);
    if(!c.vulkan().surfaces.at(surface).layer){
        if(!c.fn().vkGetPhysicalDevicePresentRectanglesKHR)return failure(c,VK_ERROR_EXTENSION_NOT_PRESENT);
        auto count=c.arg(3)?static_cast<std::uint32_t>(c.memory().load(GuestAddress{c.arg(2)},32)):0U;
        auto* rects=static_cast<VkRect2D*>(c.out_struct(3,c.struct_id("VkRect2D"),count));
        if(c.arg(3) && !rects)return failure(c,VK_ERROR_OUT_OF_HOST_MEMORY);
        const auto rc=c.fn().vkGetPhysicalDevicePresentRectanglesKHR(c.handle<VkPhysicalDevice>(0),surface,&count,rects);
        if(rc==VK_SUCCESS || rc==VK_INCOMPLETE){c.finish();c.store32(c.arg(2),count);}
        return failure(c,rc);
    }
    // loader 對未提供此查詢的 ICD 可能回傳成功／零矩形；Win32 轉接持有實際視窗，
    // 以同一個原生 surface 的目前尺寸提供完整呈現區域，不漏掉任何須繪製的像素。
    VkSurfaceCapabilitiesKHR caps{};
    const auto result=c.fn().vkGetPhysicalDeviceSurfaceCapabilitiesKHR(c.handle<VkPhysicalDevice>(0),surface,&caps);
    if(result!=VK_SUCCESS)return failure(c,result==VK_ERROR_SURFACE_LOST_KHR?VK_ERROR_UNKNOWN:result);
    auto extent=caps.currentExtent;
    if(extent.width==UINT32_MAX || extent.height==UINT32_MAX){const auto window=c.host().window(c.vulkan().surfaces.at(surface).window);extent={window.width,window.height};}
    if(!c.arg(3)){c.store32(c.arg(2),1);return failure(c,VK_SUCCESS);}
    const auto capacity=c.memory().load(GuestAddress{c.arg(2)},32);
    if(!capacity){c.store32(c.arg(2),0);return failure(c,VK_INCOMPLETE);}
    auto* rectangle=static_cast<VkRect2D*>(c.out_struct(3,c.struct_id("VkRect2D"),1));
    if(!rectangle)return failure(c,VK_ERROR_UNKNOWN);
    *rectangle={{0,0},extent};c.store32(c.arg(2),1);c.finish();return failure(c,VK_SUCCESS);
}
std::optional<std::uint32_t> custom_vkCreateSwapchainKHR(VulkanCall& c){
    const auto* info=static_cast<const VkSwapchainCreateInfoKHR*>(c.in_struct(1,c.struct_id("VkSwapchainCreateInfoKHR"),1));
    if(!info || !c.arg(3))return failure(c,VK_ERROR_INITIALIZATION_FAILED);
    if(!refresh_surface(c,info->surface))return failure(c,VK_ERROR_SURFACE_LOST_KHR);
    VkSwapchainKHR swapchain{};const auto device=c.handle<VkDevice>(0);
    const auto result=c.fn().vkCreateSwapchainKHR(device,info,nullptr,&swapchain);
    if(result==VK_SUCCESS){c.vulkan().swapchains.emplace(swapchain,VulkanState::Swapchain{device,info->surface});c.store_handle(c.arg(3),swapchain);}
    return failure(c,result);
}
std::optional<std::uint32_t> custom_vkDestroySwapchainKHR(VulkanCall& c){
    const auto swapchain=c.handle<VkSwapchainKHR>(1);
    const auto found=c.vulkan().swapchains.find(swapchain);
    auto allocator=found==c.vulkan().swapchains.end()?nullptr:native_allocator(found->second.allocator);
    if(swapchain)c.fn().vkDestroySwapchainKHR(c.handle<VkDevice>(0),swapchain,allocator);
    c.vulkan().swapchains.erase(swapchain);return c.done(0);
}
std::optional<std::uint32_t> custom_vkCreateSharedSwapchainsKHR(VulkanCall& c,PFN_vkCreateSharedSwapchainsKHR function){
    const auto device=c.handle<VkDevice>(0);
    const auto count=c.u32(1);
    if(!count || !c.arg(4))return failure(c,VK_ERROR_INITIALIZATION_FAILED);
    const auto* infos=static_cast<const VkSwapchainCreateInfoKHR*>(c.in_struct(2,c.struct_id("VkSwapchainCreateInfoKHR"),count));
    if(!infos)return failure(c,VK_ERROR_INITIALIZATION_FAILED);
    c.memory().check(GuestAddress{c.arg(4)},std::size_t(count)*sizeof(VkSwapchainKHR),Access::Write);
    for(std::uint32_t i=0;i<count;++i)if(!refresh_surface(c,infos[i].surface))return failure(c,VK_ERROR_SURFACE_LOST_KHR);
    auto allocator=c.allocation_callbacks(3);
    if(c.arg(3) && !allocator)return failure(c,VK_ERROR_INITIALIZATION_FAILED);
    std::vector<VkSwapchainKHR> chains(count);
    const auto rc=function(device,count,infos,native_allocator(allocator),chains.data());
    for(std::uint32_t i=0;i<count;++i){
        if(rc==VK_SUCCESS)c.vulkan().swapchains.emplace(chains[i],VulkanState::Swapchain{device,infos[i].surface,allocator});
        c.store_handle(c.arg(4)+i*sizeof(VkSwapchainKHR),rc==VK_SUCCESS?chains[i]:VK_NULL_HANDLE);
    }
    return failure(c,rc);
}
std::optional<std::uint32_t> custom_vkAcquireNextImageKHR(VulkanCall& c){
    if(!refresh_swapchain(c,c.handle<VkSwapchainKHR>(1)))return failure(c,VK_ERROR_SURFACE_LOST_KHR);
    std::uint32_t index{};
    const auto result=c.fn().vkAcquireNextImageKHR(c.handle<VkDevice>(0),c.handle<VkSwapchainKHR>(1),c.u64(2),c.handle<VkSemaphore>(3),c.handle<VkFence>(4),&index);
    if(result==VK_SUCCESS || result==VK_SUBOPTIMAL_KHR)c.store32(c.arg(5),index);
    return failure(c,result);
}
std::optional<std::uint32_t> custom_vkAcquireNextImage2KHR(VulkanCall& c){
    const auto* info=static_cast<const VkAcquireNextImageInfoKHR*>(c.in_struct(1,c.struct_id("VkAcquireNextImageInfoKHR"),1));
    if(!info)return failure(c,VK_ERROR_INITIALIZATION_FAILED);
    if(!refresh_swapchain(c,info->swapchain))return failure(c,VK_ERROR_SURFACE_LOST_KHR);
    std::uint32_t index{};const auto result=c.fn().vkAcquireNextImage2KHR(c.handle<VkDevice>(0),info,&index);
    if(result==VK_SUCCESS || result==VK_SUBOPTIMAL_KHR)c.store32(c.arg(2),index);
    return failure(c,result);
}
std::optional<std::uint32_t> custom_vkQueuePresentKHR(VulkanCall& c){
    // const 輸入根結構仍含可寫 pResults；讓共用轉接保留指標並回寫逐鏈結果。
    auto* info=static_cast<VkPresentInfoKHR*>(c.out_struct(1,c.struct_id("VkPresentInfoKHR"),1));
    if(!info)return failure(c,VK_ERROR_INITIALIZATION_FAILED);
    std::vector<std::uint32_t> valid;valid.reserve(info->swapchainCount);
    for(std::uint32_t i=0;i<info->swapchainCount;++i)if(refresh_swapchain(c,info->pSwapchains[i]))valid.push_back(i);
    const auto queue=c.handle<VkQueue>(0);
    if(valid.size()==info->swapchainCount){const auto result=c.fn().vkQueuePresentKHR(queue,info);c.finish();return failure(c,result);}
    // Surface lost 仍須消耗等待 semaphore；其他仍有效視窗各自呈現，不能一起略過。
    VkResult result=VK_SUCCESS;
    if(valid.empty()){
        std::vector<VkPipelineStageFlags> stages(info->waitSemaphoreCount,VK_PIPELINE_STAGE_ALL_COMMANDS_BIT);
        VkSubmitInfo submit{VK_STRUCTURE_TYPE_SUBMIT_INFO,nullptr,info->waitSemaphoreCount,info->pWaitSemaphores,stages.data(),0,nullptr,0,nullptr};
        result=c.fn().vkQueueSubmit(queue,1,&submit,VK_NULL_HANDLE);
        if(info->pResults)std::fill_n(info->pResults,info->swapchainCount,result==VK_SUCCESS?VK_ERROR_SURFACE_LOST_KHR:result);
    }else{
        std::vector<VkSwapchainKHR> chains;std::vector<std::uint32_t> indices,masks;std::vector<VkResult> results(valid.size(),VK_SUCCESS);
        for(const auto i:valid){chains.push_back(info->pSwapchains[i]);indices.push_back(info->pImageIndices[i]);}
        auto request=*info;request.swapchainCount=static_cast<std::uint32_t>(valid.size());request.pSwapchains=chains.data();request.pImageIndices=indices.data();request.pResults=results.data();
        // 已公告擴充中，只有 device-group 的呈現鏈另帶逐 swapchain 陣列。
        for(auto* next=const_cast<VkBaseInStructure*>(static_cast<const VkBaseInStructure*>(request.pNext));next;next=const_cast<VkBaseInStructure*>(next->pNext))
            if(next->sType==VK_STRUCTURE_TYPE_DEVICE_GROUP_PRESENT_INFO_KHR){auto* group=reinterpret_cast<VkDeviceGroupPresentInfoKHR*>(next);for(const auto i:valid)masks.push_back(group->pDeviceMasks[i]);group->swapchainCount=request.swapchainCount;group->pDeviceMasks=masks.data();}
        result=c.fn().vkQueuePresentKHR(queue,&request);
        if(info->pResults){std::fill_n(info->pResults,info->swapchainCount,VK_ERROR_SURFACE_LOST_KHR);for(std::size_t i=0;i<valid.size();++i)info->pResults[valid[i]]=results[i];}
    }
    c.finish();return failure(c,result==VK_SUCCESS || result==VK_SUBOPTIMAL_KHR || result==VK_ERROR_OUT_OF_DATE_KHR?VK_ERROR_SURFACE_LOST_KHR:result);
}
std::optional<std::uint32_t> custom_vkAllocateMemory(VulkanCall& c) {
    auto& vulkan=c.vulkan();
    const auto* info=static_cast<const VkMemoryAllocateInfo*>(c.in_struct(1,c.struct_id("VkMemoryAllocateInfo"),1));
    if(!info || !c.arg(3))return failure(c,VK_ERROR_INITIALIZATION_FAILED);
    VkDeviceMemory memory{};const auto result=vulkan.fn.vkAllocateMemory(c.handle<VkDevice>(0),info,nullptr,&memory);
    if(result==VK_SUCCESS){vulkan.allocations[reinterpret_cast<std::uintptr_t>(memory)]=info->allocationSize;c.store64(c.arg(3),reinterpret_cast<std::uintptr_t>(memory));}
    return failure(c,result);
}
std::optional<std::uint32_t> custom_vkFreeMemory(VulkanCall& c) {
    auto& vulkan=c.vulkan();const auto memory=c.arg(1);if(!memory)return c.done(0);
    release_mapping(c,memory);vulkan.allocations.erase(memory);
    image_memory_guard::free_memory(c.handle<VkDevice>(0),c.handle<VkDeviceMemory>(1),vulkan.fn.vkFreeMemory);
    return c.done(0);
}
#include "windows_vulkan_14.inc"
std::optional<std::uint32_t> custom_vkMapMemory(VulkanCall& c) {
    // 整個配置只對映一次並放到客體位址空間；同一記憶體再次 Map 沿用同一段客體位址（MoltenVK 的對映位址為 16 KiB 頁面對齊，未對齊時無法直接對映）。
    const auto offset=c.u64(2),out=c.arg(5);if(!out)return failure(c,VK_ERROR_MEMORY_MAP_FAILED);
    VkResult result{};const auto guest=vulkan_map_whole(c,c.handle<VkDevice>(0),c.arg(1),result);if(!guest)return failure(c,result);
    c.store_pointer(out,guest+offset);return c.done(VK_SUCCESS);
}
// 客體對映保留到 vkFreeMemory／vkDestroyDevice：規格禁止 Unmap 後存取該指標，MoltenVK 的對映位址固定；
// 每次 Map／Unmap 重建原生 MMU 別名的成本會落在工作負載的計時區段內（例如每次迭代反覆對映的程式）。
std::optional<std::uint32_t> custom_vkUnmapMemory(VulkanCall& c) {return c.done(0);}
std::optional<std::uint32_t> custom_vkGetPhysicalDeviceCooperativeMatrixPropertiesKHR(VulkanCall& c) {
    auto& vulkan=c.vulkan();const auto physical=c.handle<VkPhysicalDevice>(0);const auto count_at=c.arg(1),items_at=c.arg(2);
    if(!count_at)return failure(c,VK_ERROR_INITIALIZATION_FAILED);
    if(vulkan.fn.vkGetPhysicalDeviceCooperativeMatrixPropertiesKHR && has(host_device_extensions(vulkan,physical),"VK_KHR_cooperative_matrix")){
        auto* count=static_cast<std::uint32_t*>(c.inout_bytes(1,4));
        auto* items=static_cast<VkCooperativeMatrixPropertiesKHR*>(c.out_struct(2,c.struct_id("VkCooperativeMatrixPropertiesKHR"),c.deref(1,4)));
        const auto result=vulkan.fn.vkGetPhysicalDeviceCooperativeMatrixPropertiesKHR(physical,count,items);c.finish();return failure(c,result);
    }
    if(!cooperative_matrix_probe()){c.store32(count_at,0);return c.done(VK_SUCCESS);}
    // Apple simdgroup_matrix：8×8×8，half／float，subgroup 範圍。
    struct Combo {VkComponentTypeKHR a,b,c,result;};
    static constexpr Combo combos[]={{VK_COMPONENT_TYPE_FLOAT16_KHR,VK_COMPONENT_TYPE_FLOAT16_KHR,VK_COMPONENT_TYPE_FLOAT16_KHR,VK_COMPONENT_TYPE_FLOAT16_KHR},
        {VK_COMPONENT_TYPE_FLOAT16_KHR,VK_COMPONENT_TYPE_FLOAT16_KHR,VK_COMPONENT_TYPE_FLOAT32_KHR,VK_COMPONENT_TYPE_FLOAT32_KHR},
        {VK_COMPONENT_TYPE_FLOAT32_KHR,VK_COMPONENT_TYPE_FLOAT32_KHR,VK_COMPONENT_TYPE_FLOAT32_KHR,VK_COMPONENT_TYPE_FLOAT32_KHR}};
    constexpr auto total=static_cast<std::uint32_t>(std::size(combos));
    if(!items_at){c.store32(count_at,total);return c.done(VK_SUCCESS);}
    const auto capacity=static_cast<std::uint32_t>(c.memory().load(GuestAddress{count_at},32));const auto written=std::min(capacity,total);
    auto* items=static_cast<VkCooperativeMatrixPropertiesKHR*>(c.out_struct(2,c.struct_id("VkCooperativeMatrixPropertiesKHR"),written));
    if(written && !items)return failure(c,VK_ERROR_INITIALIZATION_FAILED);
    for(std::uint32_t i=0;i<written;++i){
        auto& item=items[i];item.MSize=8;item.NSize=8;item.KSize=8;item.AType=combos[i].a;item.BType=combos[i].b;item.CType=combos[i].c;
        item.ResultType=combos[i].result;item.saturatingAccumulation=VK_FALSE;item.scope=VK_SCOPE_SUBGROUP_KHR;
    }
    c.finish();
    c.store32(count_at,written);return c.done(static_cast<std::uint32_t>(written<total?VK_INCOMPLETE:VK_SUCCESS));
}
// 探測模式：宿主不認得的 cooperative matrix 功能／屬性結構，在客體輸出鏈中補上 Apple simdgroup 的能力。
void patch_cooperative_matrix_chain(GuestMemory& memory,std::uint64_t guest,bool small) {
    for(unsigned depth=0;guest && depth<64;++depth){
        const auto stype=static_cast<std::uint32_t>(memory.load(GuestAddress{guest},32));
        if(stype==VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_COOPERATIVE_MATRIX_FEATURES_KHR)memory.store(GuestAddress{guest+(small?offsetof(Vk32_VkPhysicalDeviceCooperativeMatrixFeaturesKHR,cooperativeMatrix):offsetof(VkPhysicalDeviceCooperativeMatrixFeaturesKHR,cooperativeMatrix))},32,VK_TRUE);
        if(stype==VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_COOPERATIVE_MATRIX_PROPERTIES_KHR)
            memory.store(GuestAddress{guest+(small?offsetof(Vk32_VkPhysicalDeviceCooperativeMatrixPropertiesKHR,cooperativeMatrixSupportedStages):offsetof(VkPhysicalDeviceCooperativeMatrixPropertiesKHR,cooperativeMatrixSupportedStages))},32,VK_SHADER_STAGE_COMPUTE_BIT);
        guest=memory.load(GuestAddress{guest+(small?4:8)},small?32:64);
    }
}
#define X64ARM_VULKAN_HANDLERS
#include "vulkan_generated.inc"
#undef X64ARM_VULKAN_HANDLERS
}
#endif

namespace detail {bool& vulkan_worker_call() noexcept {thread_local bool value=false;return value;}}
std::span<const WindowsServiceDescriptor> vulkan_service_descriptors() {
#if defined(__APPLE__)
    return vulkan_detail::vulkan_descriptors;
#else
    static constexpr WindowsServiceDescriptor table[]={{"vulkan-1.dll","vkCreateInstance",3},{"vulkan-1.dll","vkGetInstanceProcAddr",2},
        {"vulkan-1.dll","vkEnumerateInstanceExtensionProperties",3},{"vulkan-1.dll","vkEnumerateInstanceLayerProperties",2}};
    return table;
#endif
}

bool WindowsServices::vulkan_worker_ready() const noexcept {
#if defined(__APPLE__)
    // X64ARM_TRACE_VULKAN（逐筆或統計）使用未加鎖的全域表，追蹤時全部留在協調者。
    static const bool tracing=std::getenv("X64ARM_TRACE_VULKAN")!=nullptr;
    return !tracing && vulkan_ && vulkan_->instance_loaded && vulkan_->offsets_prepared && vulkan_->allocators.empty();
#else
    return false;
#endif
}
// vkUpdateDescriptorSets 的直通實作（x64，見 invoke_vulkan 與 worker 服務入口）：全部寫入都能借用受檢連續範圍時呼叫宿主並回 true。
bool WindowsServices::vulkan_fast_descriptor_update(GuestMemory& memory,std::uint64_t device,std::uint32_t count,std::uint64_t pointer_writes,std::uint64_t ring) {
#if !defined(__APPLE__)
    (void)memory;(void)device;(void)count;(void)pointer_writes;(void)ring;return false;
#else
    using namespace vulkan_detail;
    if(!vulkan_ || !vulkan_->instance_loaded || !pointer_writes || !count || count>8)return false;
    // 只在本次同步呼叫內借用。頁內一次核對整個陣列；跨頁才查權限完整的連續私人範圍。
    const auto read=[&](std::uint64_t address,std::size_t bytes)->const std::uint8_t* {
        const auto window=memory.native_window(GuestAddress{address},1);
        if(window.data && bytes<=window.after)return window.data;
        const auto span=memory.native_private_span(GuestAddress{address},bytes,1);
        return span.size()==bytes?span.data():nullptr;
    };
    const auto* source=read(pointer_writes,sizeof(VkWriteDescriptorSet)*count);
    if(!source)return false;
    std::array<VkWriteDescriptorSet,8> writes;
    for(std::uint32_t i=0;i<count;++i){
        auto& write=writes[i];
        std::memcpy(&write,source+i*sizeof write,sizeof write);
        if(write.sType!=VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET || write.pNext || !write.descriptorCount || write.descriptorCount>4096)return false;
        // 只解讀該型別使用的陣列，其餘欄位可以是無效客體位址。
        const auto translate=[&]<class T>(const T* pointer)->const T* {
            if(!pointer)return nullptr;
            return reinterpret_cast<const T*>(read(reinterpret_cast<std::uintptr_t>(pointer),sizeof(T)*write.descriptorCount));
        };
        switch(write.descriptorType){
            case VK_DESCRIPTOR_TYPE_SAMPLER:case VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER:case VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE:
            case VK_DESCRIPTOR_TYPE_STORAGE_IMAGE:case VK_DESCRIPTOR_TYPE_INPUT_ATTACHMENT:
                write.pImageInfo=translate(write.pImageInfo);
                if(!write.pImageInfo)return false;
                write.pBufferInfo=nullptr;write.pTexelBufferView=nullptr;break;
            case VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER:case VK_DESCRIPTOR_TYPE_STORAGE_BUFFER:
            case VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC:case VK_DESCRIPTOR_TYPE_STORAGE_BUFFER_DYNAMIC:
                write.pBufferInfo=translate(write.pBufferInfo);
                if(!write.pBufferInfo)return false;
                write.pImageInfo=nullptr;write.pTexelBufferView=nullptr;break;
            case VK_DESCRIPTOR_TYPE_UNIFORM_TEXEL_BUFFER:case VK_DESCRIPTOR_TYPE_STORAGE_TEXEL_BUFFER:
                write.pTexelBufferView=translate(write.pTexelBufferView);
                if(!write.pTexelBufferView)return false;
                write.pImageInfo=nullptr;write.pBufferInfo=nullptr;break;
            default:return false;
        }
    }
    const auto target=reinterpret_cast<VkDevice>(static_cast<std::uintptr_t>(device));
    if(auto& rings=vulkan_->rings;rings.active()){
        // 客體常式交回來的（換描述元集、佇列已滿）接著錄製；沒有佇列的執行緒直接更新，先套用這些描述元集較早的紀錄以維持次序。
        const auto index=rings.index(ring);
        if(index>=0 && !DescriptorRings::recording())rings.suspend(static_cast<unsigned>(index));
        else if(index>=0 && std::all_of(writes.begin(),writes.begin()+count,DescriptorRings::recordable)){
            rings.record(static_cast<unsigned>(index),target,std::span(writes).first(count));return true;
        }
        std::array<VkDescriptorSet,8> sets;for(std::uint32_t i=0;i<count;++i)sets[i]=writes[i].dstSet;
        rings.flush(std::span(sets).first(count));
    }
    vulkan_->fn.vkUpdateDescriptorSets(target,count,writes.data(),0,nullptr);
    return true;
#endif
}
// 目前執行緒的描述元錄製佇列：客體常式把位址放在 R10；第一次由這裡配置並寫進它的 TEB。沒有可用佇列時回 0。
std::uint64_t WindowsServices::vulkan_descriptor_ring(GuestState& state,GuestMemory& memory) {
#if !defined(__APPLE__)
    (void)state;(void)memory;return 0;
#else
    auto& rings=vulkan_->rings;
    if(!rings.ready() || !state.gs_base)return 0;
    if(rings.index(state.reg(Gpr::R10))>=0)return state.reg(Gpr::R10);
    const auto cell=[](std::uint64_t teb){return GuestAddress{teb+X64ARM_VULKAN_RING_X64_OFFSET};};
    if(const auto known=memory.load(cell(state.gs_base),64);rings.index(known)>=0)return known;
    const auto assigned=rings.assign(state.gs_base,[&](std::uint64_t teb,std::uint64_t address){
        return memory.mapped(cell(teb)) && memory.load(cell(teb),64)==address;});
    if(assigned<0)return 0;
    const auto address=rings.address(static_cast<unsigned>(assigned));
    memory.store(cell(state.gs_base),64,address);return address;
#endif
}
// 純量入口沒有完整客體狀態，不能配置佇列：還沒有佇列的執行緒每 64 次有一次改走一般入口取得；很少更新的執行緒不占用佇列。
bool WindowsServices::vulkan_ring_wanted(std::uint64_t ring) noexcept {
#if !defined(__APPLE__)
    (void)ring;return false;
#else
    return vulkan_->rings.ready() && vulkan_->rings.index(ring)<0 && (vulkan_->ring_misses.fetch_add(1,std::memory_order_relaxed)&63)==63;
#endif
}
// 繪製命令的直通實作（x64，由 worker 服務入口以 stub 位址辨識後呼叫）：綁定管線／頂點與索引緩衝／描述元集、Draw 一族與模板狀態
// 每幀各數千到上萬次（Detroit: Become Human 合計每秒約 30 萬次），參數只有 handle、純量與 handle／位移陣列，客體與宿主版面相同；
// 直接取暫存器與堆疊引數呼叫宿主，不建立轉換物件（通用路徑每次要組 std::function 與查命令表，約 160～490 ns）。
// kind 與 worker 入口的表一致；陣列跨頁、數量超出上限、管線尚未建立完成等情況回 false 交回通用路徑。
bool WindowsServices::vulkan_fast_command(GuestMemory& memory,std::uint64_t rcx,std::uint64_t rdx,std::uint64_t r8,std::uint64_t r9,unsigned kind,const std::uint8_t* stack,std::size_t stack_size,std::uint64_t ring) {
#if !defined(__APPLE__)
    (void)memory;(void)rcx;(void)rdx;(void)r8;(void)r9;(void)kind;(void)stack;(void)stack_size;(void)ring;return false;
#else
    using namespace vulkan_detail;
    if(!vulkan_ || !vulkan_->instance_loaded)return false;
    auto& fn=vulkan_->fn;
    // vkUpdateDescriptorSets（kind 11，第一個引數是裝置）：沿用直通實作與其資格。
    if(kind==11){
        const auto count=static_cast<std::uint32_t>(rdx);
        return count && count<=8 && !static_cast<std::uint32_t>(r9) && r8 && vulkan_fast_descriptor_update(memory,rcx,count,r8,ring);
    }
    const auto command=reinterpret_cast<VkCommandBuffer>(static_cast<std::uintptr_t>(rcx));
    if(!command)return false;
    // Win64：第五個引數起在 [rsp+0x28]（返回位址 8＋home 32）。
    bool stack_ok=true;
    const auto extra=[&](unsigned index){
        const std::size_t offset=8+std::size_t{index}*8;std::uint64_t value=0;
        if(offset+8>stack_size){stack_ok=false;return value;}
        std::memcpy(&value,stack+offset,8);return value;
    };
    const auto array=[&](std::uint64_t pointer,std::size_t bytes)->const void* {
        if(!pointer)return nullptr;
        const auto window=memory.native_window(GuestAddress{pointer},1);
        return window.data && window.after>=bytes?window.data:nullptr;
    };
    const auto handle=[]<class T>(std::uint64_t value){return reinterpret_cast<T>(static_cast<std::uintptr_t>(value));};
    switch(kind){
        case 1:{ // vkCmdBindPipeline
            if(!r8)return false;
            VkPipeline pipeline=handle.operator()<VkPipeline>(r8);
            if(deferred_pipelines_enabled()){
                // 尚未建立完成的管線交回通用路徑（就地建立或等待，可能數十毫秒）；建立失敗（real 為空）也由它略過並記錄。
                auto& item=*reinterpret_cast<VulkanState::DeferredPipeline*>(static_cast<std::uintptr_t>(r8));
                if(item.state.load(std::memory_order_acquire)!=2)return false;
                pipeline=item.real.load(std::memory_order_acquire);
                if(!pipeline)return false;
            }
            fn.vkCmdBindPipeline(command,static_cast<VkPipelineBindPoint>(static_cast<std::uint32_t>(rdx)),pipeline);return true;
        }
        case 2:{ // vkCmdBindVertexBuffers
            const auto count=static_cast<std::uint32_t>(r8);const auto offsets_at=extra(4);
            if(!stack_ok || !count || count>32)return false;
            const auto* buffers=static_cast<const VkBuffer*>(array(r9,std::size_t{count}*8));
            const auto* offsets=static_cast<const VkDeviceSize*>(array(offsets_at,std::size_t{count}*8));
            if(!buffers || !offsets)return false;
            fn.vkCmdBindVertexBuffers(command,static_cast<std::uint32_t>(rdx),count,buffers,offsets);return true;
        }
        case 3: // vkCmdBindIndexBuffer
            fn.vkCmdBindIndexBuffer(command,handle.operator()<VkBuffer>(rdx),r8,static_cast<VkIndexType>(static_cast<std::uint32_t>(r9)));return true;
        case 4:{ // vkCmdDrawIndexed
            const auto vertex_offset=extra(4),first_instance=extra(5);if(!stack_ok)return false;
            fn.vkCmdDrawIndexed(command,static_cast<std::uint32_t>(rdx),static_cast<std::uint32_t>(r8),static_cast<std::uint32_t>(r9),
                                static_cast<std::int32_t>(static_cast<std::uint32_t>(vertex_offset)),static_cast<std::uint32_t>(first_instance));return true;
        }
        case 5:{ // vkCmdDraw
            const auto first_instance=extra(4);if(!stack_ok)return false;
            fn.vkCmdDraw(command,static_cast<std::uint32_t>(rdx),static_cast<std::uint32_t>(r8),static_cast<std::uint32_t>(r9),static_cast<std::uint32_t>(first_instance));return true;
        }
        case 6:{ // vkCmdDrawIndexedIndirect
            const auto stride=extra(4);if(!stack_ok)return false;
            fn.vkCmdDrawIndexedIndirect(command,handle.operator()<VkBuffer>(rdx),r8,static_cast<std::uint32_t>(r9),static_cast<std::uint32_t>(stride));return true;
        }
        case 7:{ // vkCmdBindDescriptorSets
            const auto count=static_cast<std::uint32_t>(extra(4));const auto sets_at=extra(5);
            const auto dynamic_count=static_cast<std::uint32_t>(extra(6));const auto dynamic_at=extra(7);
            if(!stack_ok || !count || count>8 || dynamic_count>64)return false;
            const auto* sets=static_cast<const VkDescriptorSet*>(array(sets_at,std::size_t{count}*8));
            const auto* dynamic=dynamic_count?static_cast<const std::uint32_t*>(array(dynamic_at,std::size_t{dynamic_count}*4)):nullptr;
            if(!sets || (dynamic_count && !dynamic))return false;
            if(vulkan_->rings.active())vulkan_->rings.flush({sets,count});
            fn.vkCmdBindDescriptorSets(command,static_cast<VkPipelineBindPoint>(static_cast<std::uint32_t>(rdx)),handle.operator()<VkPipelineLayout>(r8),
                                       static_cast<std::uint32_t>(r9),count,sets,dynamic_count,dynamic);return true;
        }
        case 8:fn.vkCmdSetStencilCompareMask(command,static_cast<VkStencilFaceFlags>(static_cast<std::uint32_t>(rdx)),static_cast<std::uint32_t>(r8));return true;
        case 9:fn.vkCmdSetStencilWriteMask(command,static_cast<VkStencilFaceFlags>(static_cast<std::uint32_t>(rdx)),static_cast<std::uint32_t>(r8));return true;
        case 10:fn.vkCmdSetStencilReference(command,static_cast<VkStencilFaceFlags>(static_cast<std::uint32_t>(rdx)),static_cast<std::uint32_t>(r8));return true;
        default:return false;
    }
#endif
}
std::optional<std::uint32_t> WindowsServices::invoke_vulkan(GuestState& state,GuestMemory& memory,const WindowsServiceDescriptor& service){
    const WindowsCall arg(state,memory,service);
#if !defined(__APPLE__)
    (void)memory;arg.return_to(state,service.symbol=="vkGetInstanceProcAddr"?0U:static_cast<std::uint32_t>(-9)); // VK_ERROR_INCOMPATIBLE_DRIVER。
    return std::optional<std::uint32_t>{};
#else
    using namespace vulkan_detail;
    if(!vulkan_){
        vulkan_=std::make_shared<VulkanState>();
        for(const auto& entry:vulkan_command_names){
            vulkan_->commands.emplace(entry.name,entry.index);
            if(vulkan_->ring_sync.size()<=entry.index)vulkan_->ring_sync.resize(entry.index+1);
            if(!DescriptorRings::deferrable(entry.name))vulkan_->ring_sync[entry.index]=1; // 別名共用索引時取較嚴格者
        }
        for(int i=0;i<static_cast<int>(std::size(vulkan_structs));++i){
            vulkan_->by_name.emplace(vulkan_structs[i].name,i);
            if(vulkan_structs[i].stype!=VK_STRUCTURE_TYPE_MAX_ENUM)vulkan_->by_stype.emplace(static_cast<std::uint32_t>(vulkan_structs[i].stype),i);
        }
        vulkan_->pointer_offsets.resize(std::size(vulkan_structs));vulkan_->pointer_offsets_ready.resize(std::size(vulkan_structs));
    }
    auto& vulkan=*vulkan_;
    // vkUnmapMemory／已對映記憶體的 vkMapMemory（x64）：對映整塊保留到釋放為止（見 custom_vkMapMemory），Unmap 不做事、再次 Map 只是查表。
    // 每秒各數千次的程式（Detroit: Become Human 約 7000 次）原本每次都經協調者全停；改為 worker 上直接完成。第一次對映仍在協調者
    //（要改客體映射），worker 上查不到時交回。X64ARM_VULKAN_FAST_MAP=0 關閉。
    if(!x86_ && vulkan.instance_loaded && (service.symbol=="vkUnmapMemory" || service.symbol=="vkMapMemory")){
        static const bool fast=[]{const char* value=std::getenv("X64ARM_VULKAN_FAST_MAP");return (!value || std::string_view(value)!="0") && !std::getenv("X64ARM_TRACE_VULKAN");}();
        if(fast){
            if(service.symbol=="vkUnmapMemory"){arg.return_to(state,0);return std::optional<std::uint32_t>{};}
            std::uint64_t guest=0;
            {std::shared_lock lock(vulkan.mapped_lookup_mutex);const auto found=vulkan.mapped_lookup.find(arg(1));if(found!=vulkan.mapped_lookup.end())guest=found->second;}
            if(guest && arg(5) && !memory.is_copy_on_write(GuestAddress{arg(5)})){
                memory.store(GuestAddress{arg(5)},64,guest+arg(2));arg.return_to(state,static_cast<std::uint32_t>(VK_SUCCESS));return std::optional<std::uint32_t>{};
            }
        }
        if(detail::vulkan_worker_call())throw HostCallFault("vkMapMemory 需在協調者建立對映");
    }
    // vkUpdateDescriptorSets 直通路徑（x64）：VkWriteDescriptorSet 與其指向的 image／buffer／texel 陣列在客體與宿主版面相同，
    // 直接借用受檢宿主指標組出宿主結構呼叫，不建立轉換物件、不配置記憶體。每次只寫一兩個描述元、每幀呼叫十萬次的程式
    //（Detroit: Become Human 戶外場景每秒約 106 萬次）原本每次都走通用轉換（服務內約 365 ns）。帶 pNext、複製、非連續或其他
    // 描述元類型時沿用通用路徑。X64ARM_VULKAN_FAST_DESCRIPTOR_UPDATE=0 關閉。
    if(!x86_ && vulkan.instance_loaded && service.symbol=="vkUpdateDescriptorSets"){
        static const bool fast=[]{const char* value=std::getenv("X64ARM_VULKAN_FAST_DESCRIPTOR_UPDATE");return (!value || std::string_view(value)!="0") && !std::getenv("X64ARM_TRACE_VULKAN");}();
        const auto count=static_cast<std::uint32_t>(arg(1));
        const auto ring=vulkan_descriptor_ring(state,memory);
        if(fast && count && count<=8 && !static_cast<std::uint32_t>(arg(3)) && arg(2) &&
           vulkan_fast_descriptor_update(memory,arg(0),count,arg(2),ring)){arg.return_to(state,0);return std::optional<std::uint32_t>{};}
    }
    const auto command=vulkan.commands.find(service.symbol);
    if(command==vulkan.commands.end()){arg.return_to(state,static_cast<std::uint32_t>(VK_ERROR_FEATURE_NOT_PRESENT));return std::optional<std::uint32_t>{};}
    if(vulkan.rings.active() && vulkan.ring_sync[command->second])vulkan.rings.flush_all();
    VulkanCall::Host host;
    host.resolve=[this](std::string_view name){return resolve("vulkan-1.dll",name).value;};
    host.window=[this](std::uint64_t handle){
        VulkanWindow window;const auto found=gui_.windows.find(handle);
        if(found!=gui_.windows.end() && native_gui_){window.view=claim_graphics_view(handle);window.width=found->second.width;window.height=found->second.height;}
        return window;
    };
    host.map=[this,&memory](void* data,std::size_t size)->std::uint64_t{
        // 生命週期由橋接層持有（先撤除客體映射才 vkUnmapMemory／vkFreeMemory），長度固定：共用 map_host_memory 以
        // StableShared 讓原生 MMU 直接別名。X64ARM_VULKAN_CHECKED_MAPPING=1：診斷用，改回受檢外部 backing 以比較兩種映射。
        static const bool checked=[]{const char* value=std::getenv("X64ARM_VULKAN_CHECKED_MAPPING");return value && std::string_view(value)=="1";}();
        return map_host_memory(memory,std::shared_ptr<void>(data,[](void*){}),std::span<std::uint8_t>(static_cast<std::uint8_t*>(data),size),checked);
    };
    host.unmap=[&memory](std::uint64_t address,std::size_t size){try{memory.unmap(GuestAddress{address},size);}catch(const std::exception&){}};
    host.copy_name=[this,&memory](std::string_view name){
        const auto address=allocate_heap(memory,name.size()+1);
        if(address)memory.write(GuestAddress{address},{reinterpret_cast<const std::uint8_t*>(name.data()),name.size()+1});
        return address;
    };
    struct CallbackContext {WindowsServices& services;GuestState& state;GuestMemory& memory;};
    CallbackContext context{*this,state,memory};
    host.free_name=[&context](std::uint64_t address){(void)context.services.free_heap(context.memory,address,context.state);};
    host.callback=[&context](std::uint64_t target,std::vector<std::uint64_t> args){
        return context.services.call_guest_nested(context.state,context.memory,target,std::move(args));
    };
    VulkanCall call(state,memory,arg,vulkan,std::move(host));
    if(!vulkan.offsets_prepared)call.prepare_pointer_offsets();
    // 尚未載入宿主 loader 時只允許全域命令；其他命令不可能持有有效 handle。
    static constexpr std::string_view global[]={"vkCreateInstance","vkEnumerateInstanceExtensionProperties","vkEnumerateInstanceLayerProperties","vkGetInstanceProcAddr","vkEnumerateInstanceVersion"};
    if(!vulkan.instance_loaded && !listed(global,service.symbol))return call.done(static_cast<std::uint32_t>(VK_ERROR_INITIALIZATION_FAILED));
    if(service.symbol=="vkEnumerateInstanceVersion" && !load(vulkan))return call.done(static_cast<std::uint32_t>(VK_ERROR_INCOMPATIBLE_DRIVER));
    if(service.symbol=="vkGetPhysicalDeviceSurfaceSupportKHR" || service.symbol=="vkGetPhysicalDeviceSurfaceCapabilitiesKHR" ||
       service.symbol=="vkGetPhysicalDeviceSurfaceFormatsKHR" || service.symbol=="vkGetPhysicalDeviceSurfacePresentModesKHR" ||
       service.symbol=="vkGetDeviceGroupSurfacePresentModesKHR"){
        const auto index=service.symbol=="vkGetPhysicalDeviceSurfaceSupportKHR"?2U:1U;
        if(!refresh_surface(call,call.handle<VkSurfaceKHR>(index)))return failure(call,VK_ERROR_SURFACE_LOST_KHR);
    }else if(service.symbol=="vkGetPhysicalDeviceSurfaceCapabilities2KHR" || service.symbol=="vkGetPhysicalDeviceSurfaceFormats2KHR"){
        const auto* info=static_cast<const VkPhysicalDeviceSurfaceInfo2KHR*>(call.in_struct(1,call.struct_id("VkPhysicalDeviceSurfaceInfo2KHR"),1));
        if(!info || !refresh_surface(call,info->surface))return failure(call,VK_ERROR_SURFACE_LOST_KHR);
    }
    // X64ARM_VULKAN_DUMP_SPIRV=目錄：保存客體交給 vkCreateShaderModule 的 SPIR-V，供分析使用的指令與能力。
    if(service.symbol=="vkCreateShaderModule"){
        static const char* const dump=std::getenv("X64ARM_VULKAN_DUMP_SPIRV");static unsigned serial=0;
        if(dump && arg(1)){
            const auto* info=static_cast<const VkShaderModuleCreateInfo*>(call.in_struct(1,call.struct_id("VkShaderModuleCreateInfo"),1));
            if(info && info->pCode && info->codeSize && info->codeSize<(std::size_t{64}<<20)){
                const auto path=std::string(dump)+"/shader-"+std::to_string(serial++)+".spv";
                if(auto* file=std::fopen(path.c_str(),"wb")){std::fwrite(info->pCode,1,info->codeSize,file);std::fclose(file);}
            }
        }
    }
    // X64ARM_TRACE_VULKAN_SPECIALIZATION=1：記錄 compute pipeline 的 specialization 常數（工作群組大小等），用於分析 GPU 使用率。
    if(service.symbol=="vkCreateComputePipelines"){
        static const bool spec_trace=std::getenv("X64ARM_TRACE_VULKAN_SPECIALIZATION")!=nullptr;
        if(spec_trace && arg(3)){
            const auto* info=static_cast<const VkComputePipelineCreateInfo*>(call.in_struct(3,call.struct_id("VkComputePipelineCreateInfo"),1));
            const auto module=info?reinterpret_cast<std::uintptr_t>(info->stage.module):0;
            const auto* spec=info?info->stage.pSpecializationInfo:nullptr;
            std::string text="[vulkan] spec module="+std::to_string(module);
            if(spec){
                for(std::uint32_t i=0;spec->pMapEntries && spec->pData && i<spec->mapEntryCount && i<32;++i){
                    const auto& entry=spec->pMapEntries[i];std::uint32_t value{};
                    if(entry.offset>spec->dataSize || spec->dataSize-entry.offset<4)continue;
                    std::memcpy(&value,static_cast<const std::uint8_t*>(spec->pData)+entry.offset,4);
                    text+=" "+std::to_string(entry.constantID)+"="+std::to_string(value);
                }
            }
            std::fprintf(stderr,"%s\n",text.c_str());
        }
    }
    // X64ARM_TRACE_VULKAN：逐一記錄命令與回傳值（VkResult 以有號整數顯示）；=stats 時改為每 10 秒輸出各命令次數、
    // 服務內耗時（含轉換與宿主呼叫）以及兩次服務呼叫之間的客體時間，用來區分 MoltenVK／GPU 與客體 CPU 的占比。
    static const char* const trace_mode=std::getenv("X64ARM_TRACE_VULKAN");
    static const bool trace=trace_mode && std::string_view(trace_mode)!="stats",stats=trace_mode && std::string_view(trace_mode)=="stats";
    if(cooperative_matrix_probe() && (service.symbol=="vkGetPhysicalDeviceFeatures2" || service.symbol=="vkGetPhysicalDeviceFeatures2KHR" ||
        service.symbol=="vkGetPhysicalDeviceProperties2" || service.symbol=="vkGetPhysicalDeviceProperties2KHR")){
        auto result=vulkan_dispatch(call,command->second);
        if(arg(1))patch_cooperative_matrix_chain(memory,memory.load(GuestAddress{arg(1)+(x86_?4:8)},x86_?32:64),x86_);
        return result;
    }
    // 延後建立管線：vkCreateGraphicsPipelines／vkCreateComputePipelines 把參數轉成宿主副本後立即回傳，實際建立由宿主執行緒池並行
    //（執行緒數不受客體 CPU 數限制）；尚未完成的管線在第一次使用時就地建立或等待。首次啟動要預先建立數萬個管線的程式
    //（Detroit: Become Human）原本在協調者同步等 Metal 編譯器，畫面停住、全程約 2.5 小時。帶衍生／必須已編譯旗標的建立與使用
    // 配置回呼的裝置維持同步建立（仍包成同一種 handle）。引用物件的銷毀排在較早的管線完成之後。
    // 建立失敗的延後管線沒有實際物件：綁定時略過，不把空 handle 交給 MoltenVK（會在編碼時解參考空指標）。
    if(deferred_pipelines_enabled() && service.symbol=="vkCmdBindPipeline" && arg(2) &&
       !vulkan.pipeline_pool->resolve(*reinterpret_cast<VulkanState::DeferredPipeline*>(static_cast<std::uintptr_t>(arg(2))))){
        static std::atomic<unsigned> skipped{0};
        if(skipped.fetch_add(1,std::memory_order_relaxed)<4)std::fprintf(stderr,"[vulkan] 略過綁定建立失敗的管線\n");
        return call.done(0);
    }
    if(deferred_pipelines_enabled() && !service.symbol.starts_with("vkCmd")){
        const std::string_view symbol=service.symbol;auto& pool=*vulkan.pipeline_pool;
        if(symbol=="vkCreateGraphicsPipelines" || symbol=="vkCreateComputePipelines"){
            const bool graphics=symbol=="vkCreateGraphicsPipelines";
            const auto device=call.handle<VkDevice>(0);const auto cache=pool.find_cache(arg(1));const auto count=call.u32(2);const auto output=arg(5);
            void* const infos=call.in_struct(3,call.struct_id(graphics?"VkGraphicsPipelineCreateInfo":"VkComputePipelineCreateInfo"),count);
            if(!count || !infos || !output || count>65536)return call.done(static_cast<std::uint32_t>(VK_ERROR_INITIALIZATION_FAILED));
            memory.check(GuestAddress{output},std::size_t{count}*8,Access::Write);
            const auto flags_of=[&](std::uint32_t i){return graphics?static_cast<const VkGraphicsPipelineCreateInfo*>(infos)[i].flags:static_cast<const VkComputePipelineCreateInfo*>(infos)[i].flags;};
            bool immediate=!vulkan.allocators.empty();
            const auto base_of=[&](std::uint32_t i)->VkPipeline& {return graphics?static_cast<VkGraphicsPipelineCreateInfo*>(infos)[i].basePipelineHandle:static_cast<VkComputePipelineCreateInfo*>(infos)[i].basePipelineHandle;};
            // 衍生管線照樣延後：以客體 handle 指定基底者在背景工作建立前解析基底；沒有基底 handle（以同一呼叫內索引指定或未指定）時
            // 清掉衍生旗標——衍生只是給驅動的最佳化提示，建立結果相同。
            for(std::uint32_t i=0;i<count;++i){
                if(flags_of(i)&(VK_PIPELINE_CREATE_FAIL_ON_PIPELINE_COMPILE_REQUIRED_BIT|VK_PIPELINE_CREATE_EARLY_RETURN_ON_FAILURE_BIT))immediate=true;
            }
            if(immediate){static std::atomic<bool> noted{false};
                if(!noted.exchange(true))std::fprintf(stderr,"[vulkan] 管線同步建立 allocators=%zu flags=0x%x count=%u\n",vulkan.allocators.size(),static_cast<unsigned>(flags_of(0)),count);}
            const auto stages_of=[infos,graphics](std::uint32_t i)->std::span<VkPipelineShaderStageCreateInfo>{
                if(!graphics)return {&static_cast<VkComputePipelineCreateInfo*>(infos)[i].stage,1};
                auto& info=static_cast<VkGraphicsPipelineCreateInfo*>(infos)[i];
                return {const_cast<VkPipelineShaderStageCreateInfo*>(info.pStages),info.pStages?info.stageCount:0}; // 本次呼叫的宿主副本
            };
            // 每個管線各階段的模組；客體給了不存在的 handle 時視為參數錯誤。
            std::vector<std::vector<std::shared_ptr<CompactShaderModule>>> modules(count);
            {
                const std::lock_guard lock(pool.mutex);
                for(std::uint32_t i=0;i<count;++i)for(const auto& stage:stages_of(i)){
                    auto& module=modules[i].emplace_back();if(!stage.module)continue;
                    const auto found=pool.modules.find(reinterpret_cast<CompactShaderModule*>(stage.module));
                    if(found==pool.modules.end())return call.done(static_cast<std::uint32_t>(VK_ERROR_INITIALIZATION_FAILED));
                    module=found->second;
                }
            }
            std::vector<std::shared_ptr<VulkanState::DeferredPipeline>> items(count);
            for(auto& item:items)item=std::make_shared<VulkanState::DeferredPipeline>();
            VkResult result=VK_SUCCESS;
            if(immediate){
                // 衍生管線的基底是客體 handle，先換成宿主 handle。
                for(std::uint32_t i=0;i<count;++i){
                    auto& base=base_of(i);
                    if((flags_of(i)&VK_PIPELINE_CREATE_DERIVATIVE_BIT) && base)base=pool.resolve(*reinterpret_cast<VulkanState::DeferredPipeline*>(base));
                }
                std::vector<VkPipeline> created(count,VK_NULL_HANDLE);const auto host_cache=cache?cache->host(call.fn().vkCreatePipelineCache):VkPipelineCache{VK_NULL_HANDLE};
                CompactShaderModuleUse use;
                for(std::uint32_t i=0;i<count;++i)if(const auto bound=use.bind(stages_of(i),modules[i],!host_cache);bound!=VK_SUCCESS)return call.done(static_cast<std::uint32_t>(bound));
                result=graphics?call.fn().vkCreateGraphicsPipelines(device,host_cache,count,static_cast<const VkGraphicsPipelineCreateInfo*>(infos),nullptr,created.data())
                               :call.fn().vkCreateComputePipelines(device,host_cache,count,static_cast<const VkComputePipelineCreateInfo*>(infos),nullptr,created.data());
                if(cache)cache->pipelines.fetch_add(static_cast<std::uint64_t>(std::count_if(created.begin(),created.end(),[](auto item){return item!=VK_NULL_HANDLE;})),std::memory_order_relaxed);
                for(std::uint32_t i=0;i<count;++i){items[i]->real.store(created[i]);items[i]->state.store(2);}
                std::lock_guard lock(pool.mutex);
                for(std::uint32_t i=0;i<count;++i)if(created[i])pool.live.emplace(items[i].get(),items[i]);
                for(std::uint32_t i=0;i<count;++i)memory.store(GuestAddress{output+std::uint64_t{i}*8},64,created[i]?reinterpret_cast<std::uintptr_t>(items[i].get()):0);
                return call.done(static_cast<std::uint32_t>(result));
            }
            const auto blocks=std::make_shared<std::vector<std::unique_ptr<std::uint8_t[]>>>(call.take_blocks());
            {
                std::lock_guard lock(pool.mutex);
                for(std::uint32_t i=0;i<count;++i){
                    auto& item=*items[i];item.sequence=pool.next_sequence++;
                    // 衍生管線：持有基底的延後項目（客體可能在本工作執行前就銷毀基底 handle），建立前換成宿主 handle；基底不存在時當成非衍生。
                    std::shared_ptr<VulkanState::DeferredPipeline> base;
                    if(flags_of(i)&VK_PIPELINE_CREATE_DERIVATIVE_BIT){
                        const auto found=pool.live.find(reinterpret_cast<VulkanState::DeferredPipeline*>(base_of(i)));
                        if(found!=pool.live.end())base=found->second;
                    }
                    item.build=[blocks,owner=vulkan_,shared=vulkan.pipeline_pool,base,device,program_cache=cache,modules=std::move(modules[i]),stages=stages_of(i),infos,graphics,i](PipelinePrivateCache* caches){
                        const detail::AutoreleaseScope release_pool;
                        // 就地（非背景）建立用完即丟自己的快取。程式沒有指定快取時，轉換結果保留在宿主模組內供同一模組的其他管線使用。
                        PipelinePrivateCache local;
                        const auto cache=program_cache?(caches?*caches:local).use(owner->fn.vkCreatePipelineCache,owner->fn.vkDestroyPipelineCache,device):VkPipelineCache{VK_NULL_HANDLE};
                        CompactShaderModuleUse use;
                        if(use.bind(stages,modules,!program_cache)!=VK_SUCCESS){std::fprintf(stderr,"[vulkan] 著色器模組重建失敗\n");return VkPipeline{VK_NULL_HANDLE};}
                        auto& handle=graphics?static_cast<VkGraphicsPipelineCreateInfo*>(infos)[i].basePipelineHandle:static_cast<VkComputePipelineCreateInfo*>(infos)[i].basePipelineHandle;
                        auto& flags=graphics?static_cast<VkGraphicsPipelineCreateInfo*>(infos)[i].flags:static_cast<VkComputePipelineCreateInfo*>(infos)[i].flags;
                        auto& index=graphics?static_cast<VkGraphicsPipelineCreateInfo*>(infos)[i].basePipelineIndex:static_cast<VkComputePipelineCreateInfo*>(infos)[i].basePipelineIndex;
                        if(flags&VK_PIPELINE_CREATE_DERIVATIVE_BIT){
                            handle=base?shared->resolve(*base):VkPipeline{VK_NULL_HANDLE};index=-1;
                            if(!handle)flags&=~static_cast<VkPipelineCreateFlags>(VK_PIPELINE_CREATE_DERIVATIVE_BIT);
                        }else handle=VK_NULL_HANDLE;
                        VkPipeline created=VK_NULL_HANDLE;
                        const auto status=graphics?owner->fn.vkCreateGraphicsPipelines(device,cache,1,static_cast<const VkGraphicsPipelineCreateInfo*>(infos)+i,nullptr,&created)
                                                  :owner->fn.vkCreateComputePipelines(device,cache,1,static_cast<const VkComputePipelineCreateInfo*>(infos)+i,nullptr,&created);
                        // Metal 要求頂點函式的每個輸入都在頂點描述中；Vulkan 允許著色器讀取管線沒有提供的屬性（值未定義），MoltenVK 對這種管線
                        // 回 VK_ERROR_INITIALIZATION_FAILED。失敗時把沒有提供的 location（0–15）補成讀取第一個綁定開頭的屬性後重試一次。
                        if(status==VK_ERROR_INITIALIZATION_FAILED && graphics){
                            auto& info=static_cast<VkGraphicsPipelineCreateInfo*>(infos)[i];
                            if(const auto* input=info.pVertexInputState;input && input->vertexBindingDescriptionCount && input->pVertexBindingDescriptions){
                                std::vector<VkVertexInputAttributeDescription> attributes(input->pVertexAttributeDescriptions,input->pVertexAttributeDescriptions+input->vertexAttributeDescriptionCount);
                                std::uint32_t present=0;for(const auto& attribute:attributes)if(attribute.location<32)present|=UINT32_C(1)<<attribute.location;
                                for(std::uint32_t location=0;location<16;++location)if(!(present&(UINT32_C(1)<<location)))
                                    attributes.push_back({location,input->pVertexBindingDescriptions[0].binding,VK_FORMAT_R32G32B32A32_SFLOAT,0});
                                auto patched=*input;patched.vertexAttributeDescriptionCount=static_cast<std::uint32_t>(attributes.size());patched.pVertexAttributeDescriptions=attributes.data();
                                const auto* const original=info.pVertexInputState;info.pVertexInputState=&patched;created=VK_NULL_HANDLE;
                                const auto retried=owner->fn.vkCreateGraphicsPipelines(device,cache,1,&info,nullptr,&created);
                                info.pVertexInputState=original;
                                static std::atomic<unsigned> patched_count{0};
                                if(retried==VK_SUCCESS){if(program_cache)program_cache->pipelines.fetch_add(1,std::memory_order_relaxed);if(patched_count.fetch_add(1,std::memory_order_relaxed)<2)std::fprintf(stderr,"[vulkan] 補上缺少的頂點屬性後管線建立成功\n");return created;}
                            }
                        }
                        if(status!=VK_SUCCESS){static std::atomic<unsigned> noted{0};
                            if(noted.fetch_add(1,std::memory_order_relaxed)<8)std::fprintf(stderr,"[vulkan] 延後建立的管線失敗 result=%d\n",static_cast<int>(status));}
                        if(status==VK_SUCCESS && program_cache)program_cache->pipelines.fetch_add(1,std::memory_order_relaxed);
                        return status==VK_SUCCESS?created:VkPipeline{VK_NULL_HANDLE};
                    };
                    pool.pending.insert(item.sequence);pool.live.emplace(&item,items[i]);pool.queue.push_back(items[i]);
                }
                if(!pool.threads){
                    // 診斷：未捕捉例外造成的終止沒有當機報告時，至少把終止當下的堆疊印到 stderr（只安裝一次，之後轉交原處理器）。
                    static std::terminate_handler previous_terminate=nullptr;
                    static const bool installed=[]{previous_terminate=std::set_terminate([]{
                        void* frames[48];const int count=::backtrace(frames,48);
                        std::fputs("[vulkan] terminate 堆疊：\n",stderr);::backtrace_symbols_fd(frames,count,2);
                        if(previous_terminate)previous_terminate();std::abort();});return true;}();(void)installed;
                    static const unsigned wanted=[]{const char* value=std::getenv("X64ARM_VULKAN_PIPELINE_THREADS");const auto parsed=value?std::strtoul(value,nullptr,10):0UL;
                        const auto cores=std::max(2U,std::thread::hardware_concurrency());
                        return static_cast<unsigned>(parsed?std::min(parsed,64UL):std::clamp(cores/2U,2U,8U));}();
                    for(;pool.threads<wanted;++pool.threads){try{std::thread(pipeline_pool_run,vulkan.pipeline_pool).detach();}catch(const std::system_error&){break;}}
                }
            }
            pool.work.notify_all();
            for(std::uint32_t i=0;i<count;++i)memory.store(GuestAddress{output+std::uint64_t{i}*8},64,reinterpret_cast<std::uintptr_t>(items[i].get()));
            return call.done(static_cast<std::uint32_t>(VK_SUCCESS));
        }
        if(symbol=="vkCreateShaderModule"){
            const auto* info=static_cast<const VkShaderModuleCreateInfo*>(call.in_struct(1,call.struct_id("VkShaderModuleCreateInfo"),1));
            if(!info || !arg(3))return call.done(static_cast<std::uint32_t>(VK_ERROR_INITIALIZATION_FAILED));
            memory.check(GuestAddress{arg(3)},8,Access::Write);
            const auto module=std::make_shared<CompactShaderModule>();
            module->device=call.handle<VkDevice>(0);module->create=call.fn().vkCreateShaderModule;module->destroy=call.fn().vkDestroyShaderModule;
            if(CompactShaderModule::compactable(*info)){
                static const bool trace_modules=std::getenv("X64ARM_TRACE_VULKAN_MODULES")!=nullptr;
                const auto started=trace_modules?clock_gettime_nsec_np(CLOCK_UPTIME_RAW):0;
                module->store(*info,call.allocate(info->codeSize));
                if(trace_modules)trace_compact_module(module->code.size(),module->code.stored_size(),clock_gettime_nsec_np(CLOCK_UPTIME_RAW)-started);
            }else{
                module->resident=true;
                if(const auto result=call.fn().vkCreateShaderModule(module->device,info,nullptr,&module->real);result!=VK_SUCCESS){module->real=VK_NULL_HANDLE;return call.done(static_cast<std::uint32_t>(result));}
            }
            {const std::lock_guard lock(pool.mutex);pool.modules.emplace(module.get(),module);}
            call.store64(arg(3),reinterpret_cast<std::uintptr_t>(module.get()));
            return call.done(static_cast<std::uint32_t>(VK_SUCCESS));
        }
        if(symbol=="vkDestroyShaderModule"){
            decltype(pool.modules)::node_type removed; // 宿主物件在鎖外銷毀；排隊中的管線仍持有時由最後一個使用者銷毀
            {const std::lock_guard lock(pool.mutex);removed=pool.modules.extract(reinterpret_cast<CompactShaderModule*>(static_cast<std::uintptr_t>(arg(1))));}
            return call.done(0);
        }
        if(symbol=="vkCreatePipelineCache"){
            if(!arg(1) || !arg(3))return call.done(static_cast<std::uint32_t>(VK_ERROR_INITIALIZATION_FAILED));
            memory.check(GuestAddress{arg(3)},8,Access::Write);
            const auto cache=std::make_shared<CompactPipelineCache>();cache->device=call.handle<VkDevice>(0);cache->destroy=call.fn().vkDestroyPipelineCache;
            VkPhysicalDeviceProperties properties{};
            if(const auto found=vulkan.devices.find(reinterpret_cast<std::uintptr_t>(cache->device));found!=vulkan.devices.end())call.fn().vkGetPhysicalDeviceProperties(found->second.physical,&properties);
            cache->header={sizeof(VkPipelineCacheHeaderVersionOne),VK_PIPELINE_CACHE_HEADER_VERSION_ONE,properties.vendorID,properties.deviceID,{}};
            std::memcpy(cache->header.pipelineCacheUUID,properties.pipelineCacheUUID,VK_UUID_SIZE);
            {const std::lock_guard lock(pool.mutex);pool.caches.emplace(cache.get(),cache);}
            call.store64(arg(3),reinterpret_cast<std::uintptr_t>(cache.get()));
            return call.done(static_cast<std::uint32_t>(VK_SUCCESS));
        }
        if(symbol=="vkDestroyPipelineCache"){
            decltype(pool.caches)::node_type removed;
            {const std::lock_guard lock(pool.mutex);removed=pool.caches.extract(reinterpret_cast<CompactPipelineCache*>(static_cast<std::uintptr_t>(arg(1))));}
            return call.done(0);
        }
        if(symbol=="vkGetPipelineCacheData"){
            const auto cache=pool.find_cache(arg(1));const auto width=static_cast<std::uint8_t>(call.small()?32:64);
            if(!cache || !arg(2))return call.done(static_cast<std::uint32_t>(VK_ERROR_INITIALIZATION_FAILED));
            if(!arg(3)){memory.store(GuestAddress{arg(2)},width,cache->query());return call.done(static_cast<std::uint32_t>(VK_SUCCESS));}
            bool complete=false;const auto bytes=cache->data(static_cast<std::size_t>(memory.load(GuestAddress{arg(2)},width)),complete);
            if(!bytes.empty())memory.write(GuestAddress{arg(3)},bytes);
            memory.store(GuestAddress{arg(2)},width,bytes.size());
            return call.done(static_cast<std::uint32_t>(complete?VK_SUCCESS:VK_INCOMPLETE));
        }
        if(symbol=="vkMergePipelineCaches"){
            const auto target=pool.find_cache(arg(1));const auto count=call.u32(2);const auto* sources=static_cast<const std::uint64_t*>(call.in_array(3,count,8,A_BYTES));
            if(!target || (count && !sources))return call.done(static_cast<std::uint32_t>(VK_ERROR_INITIALIZATION_FAILED));
            for(std::uint32_t i=0;i<count;++i)if(const auto source=pool.find_cache(sources[i]))target->pipelines.fetch_add(source->pipelines.load(std::memory_order_relaxed),std::memory_order_relaxed);
            return call.done(static_cast<std::uint32_t>(VK_SUCCESS));
        }
        if(symbol=="vkDestroyPipeline"){
            const auto device=call.handle<VkDevice>(0);std::shared_ptr<VulkanState::DeferredPipeline> item;
            {std::lock_guard lock(pool.mutex);const auto found=pool.live.find(reinterpret_cast<VulkanState::DeferredPipeline*>(static_cast<std::uintptr_t>(arg(1))));
                if(found!=pool.live.end()){item=std::move(found->second);pool.live.erase(found);}}
            if(item){
                // 不等待：尚未完成的標記為「完成後銷毀」，背景照常建立（程式建立後立即銷毀是為了暖管線快取，取消就失去作用）。
                VkPipeline real=VK_NULL_HANDLE;bool done=false;
                {std::lock_guard lock(item->mutex);
                    if(item->state.load(std::memory_order_acquire)==2){done=true;real=item->real.load(std::memory_order_acquire);}
                    else{item->discard=true;item->destroy=[owner=vulkan_,device](VkPipeline value){owner->fn.vkDestroyPipeline(device,value,nullptr);};}}
                if(done && real){
                    // 可能是排隊中衍生管線的基底：有建立尚未完成時排到它們之後才銷毀。
                    std::unique_lock lock(pool.mutex);
                    if(!pool.pending.empty())pool.retirement.enqueue(pool.next_sequence,[owner=vulkan_,device,real]{owner->fn.vkDestroyPipeline(device,real,nullptr);});
                    else{lock.unlock();call.fn().vkDestroyPipeline(device,real,nullptr);}
                }
            }
            return call.done(0);
        }
        if(symbol=="vkDestroyPipelineLayout" || symbol=="vkDestroyRenderPass" || symbol=="vkDestroyDescriptorSetLayout"){
            std::unique_lock lock(pool.mutex);
            if(!pool.pending.empty() && vulkan.allocators.empty()){
                const auto device=call.handle<VkDevice>(0);const auto object=arg(1);const auto owner=vulkan_;
                std::function<void()> task;
                if(symbol=="vkDestroyPipelineLayout")task=[owner,device,object]{owner->fn.vkDestroyPipelineLayout(device,reinterpret_cast<VkPipelineLayout>(static_cast<std::uintptr_t>(object)),nullptr);};
                else if(symbol=="vkDestroyRenderPass")task=[owner,device,object]{owner->fn.vkDestroyRenderPass(device,reinterpret_cast<VkRenderPass>(static_cast<std::uintptr_t>(object)),nullptr);};
                else task=[owner,device,object]{owner->fn.vkDestroyDescriptorSetLayout(device,reinterpret_cast<VkDescriptorSetLayout>(static_cast<std::uintptr_t>(object)),nullptr);};
                pool.retirement.enqueue(pool.next_sequence,std::move(task));
                lock.unlock();return call.done(0);
            }
        }
        if(symbol=="vkDestroyDevice"){
            // 裝置銷毀前取消尚未開始的建立，建立中的等到完成。
            {
                std::vector<std::shared_ptr<VulkanState::DeferredPipeline>> queued;
                {std::lock_guard lock(pool.mutex);queued.assign(pool.queue.begin(),pool.queue.end());pool.queue.clear();}
                for(auto& item:queued){int expected=0;if(item->state.compare_exchange_strong(expected,1,std::memory_order_acq_rel))pool.finish(*item,VK_NULL_HANDLE);}
            }
            pool.drain();
            // 屬於本裝置的宿主快取，以及客體沒有銷毀的模組與快取，都在裝置之前銷毀。
            const auto device=call.handle<VkDevice>(0);
            std::vector<std::shared_ptr<PipelinePrivateCache>> private_caches;std::vector<std::shared_ptr<void>> removed;
            {
                const std::lock_guard lock(pool.mutex);private_caches=pool.private_caches;
                const auto collect=[&](auto& table){std::erase_if(table,[&](auto& item){if(item.second->device!=device)return false;removed.push_back(std::move(item.second));return true;});};
                collect(pool.modules);collect(pool.caches);
            }
            for(const auto& cache:private_caches)cache->forget(device);
        }
    }
    if(!stats){
        auto result=vulkan_dispatch(call,command->second);
        if(trace)std::fprintf(stderr,"[vulkan] %.*s -> %d (0x%llx)\n",static_cast<int>(service.symbol.size()),service.symbol.data(),static_cast<int>(static_cast<std::int32_t>(call.result())),static_cast<unsigned long long>(call.result()));
        return result;
    }
    struct Stat {std::uint64_t count{},nanoseconds{};};
    static std::unordered_map<std::string_view,Stat> table;static std::uint64_t guest_nanoseconds{};
    static auto reported=std::chrono::steady_clock::now(),last_exit=reported;
    const auto entered=std::chrono::steady_clock::now();
    guest_nanoseconds+=static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::nanoseconds>(entered-last_exit).count());
    auto result=vulkan_dispatch(call,command->second);
    last_exit=std::chrono::steady_clock::now();
    auto& item=table[service.symbol];++item.count;item.nanoseconds+=static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::nanoseconds>(last_exit-entered).count());
    // X64ARM_TRACE_VULKAN_STATS_MS：統計區間（毫秒），預設 10 秒；縮短可只看計時迭代所在的時段。
    static const auto window=std::chrono::milliseconds([]{const char* value=std::getenv("X64ARM_TRACE_VULKAN_STATS_MS");const long parsed=value?std::strtol(value,nullptr,10):0;return parsed>0?parsed:10000L;}());
    if(last_exit-reported>window){
        std::vector<std::pair<std::string_view,Stat>> rows(table.begin(),table.end());
        std::sort(rows.begin(),rows.end(),[](const auto& a,const auto& b){return a.second.nanoseconds>b.second.nanoseconds;});
        std::uint64_t service_total=0;for(const auto& row:rows)service_total+=row.second.nanoseconds;
        std::uint64_t calls=0;for(const auto& row:rows)calls+=row.second.count;
        std::fprintf(stderr,"[vulkan] stats calls=%llu service_ms=%.1f guest_between_ms=%.1f\n",static_cast<unsigned long long>(calls),static_cast<double>(service_total)/1e6,static_cast<double>(guest_nanoseconds)/1e6);
        for(std::size_t i=0;i<rows.size() && i<15;++i)std::fprintf(stderr,"[vulkan]   %.*s count=%llu ms=%.2f\n",static_cast<int>(rows[i].first.size()),rows[i].first.data(),
            static_cast<unsigned long long>(rows[i].second.count),static_cast<double>(rows[i].second.nanoseconds)/1e6);
        table.clear();guest_nanoseconds=0;reported=last_exit;
    }
    return result;
#endif
}
}
