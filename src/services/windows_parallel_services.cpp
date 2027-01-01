#include "file_read_prefetch.hpp"
#include "key_state.hpp"
#include "procedure_address_cache.hpp"
#include "crt_random.hpp"
#include "process_snapshot_page.hpp"
#include "visible_processors.hpp"
#include "msvcp_sync_objects.hpp"
#include "debug_semaphore.hpp"
#include "event_waiter_match.hpp"
#include "x64arm/shared_wake_deferral.hpp"
#include "windows_scalar_math.hpp"
#include "windows_callback_stack.hpp"
#include "vectored_fast_frame.hpp"
#include "seh_fast_frame.hpp"
#include "cng_hash_worker.hpp"
#include "callback_return_sites.hpp"
#include "x64arm/windows_unwind.hpp"
#include "x64arm/interpreter.hpp"
#include <string_view>
#include <string>
#include <cstdio>
#include <array>
#include <mutex>
#include <unordered_map>
#include <shared_mutex>
#include "x64arm/windows_services.hpp"
#include "native_segments.hpp"
#include "crt_string_copy.hpp"
#include "nls_conversion.hpp"
#include <chrono>
#include <cerrno>
#include <ctime>
#include "x64arm/startup_profile.hpp"
#include "x64arm/entry_runtime_profile.hpp"
#include "monotonic_clock.hpp"
#include "srw_trace.hpp"
#include "srw_word.hpp"
#include "srw_retry_mark.hpp"
#include "guest_heap_layout.hpp"
#include "guest_tls.hpp"
#include "crt_mbc_contract.h"
#include "guest_crt_state.h"
#include "windows_crt_character.hpp"
#include "windows_locale_data.hpp"
#include "crt_output_format_guest.hpp"
#include "parallel_mapping_lock.hpp"
#include "service_thread_counts.hpp"
#include "pipeline_shader_prepare.hpp"
#include "msvcp_stream_abi.hpp"
#include "x64arm/gpu_memory.hpp"
#include "windows_display_identity.hpp"
#include "windows_system_info_layout.hpp"
#include "filetime_calendar.hpp"
#include "crt_scan_worker.hpp"
#include "windows_processor_features.hpp"
#include "x64arm/processor_information.hpp"
#include <algorithm>
#include <atomic>
#include <bit>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <optional>
#include <thread>
#include <vector>

namespace x64arm {
// 定義於 windows_rtti.cpp：__RTDynamicCast 的純計算版，供 worker 路徑使用。
std::optional<std::uint64_t> rtti_dynamic_cast_x64(const GuestMemory& memory,std::uint64_t object,std::uint64_t vf_delta,std::uint64_t source_type,std::uint64_t target_type) noexcept;
std::optional<std::uint64_t> rtti_dynamic_cast_x86(const GuestMemory& memory,std::uint64_t object,std::uint64_t vf_delta,std::uint64_t source_type,std::uint64_t target_type) noexcept;
std::optional<std::uint64_t> rtti_cast_to_void(const GuestMemory& memory,std::uint64_t object,bool x86) noexcept;
bool d3d12_worker_residency_service(std::string_view symbol) noexcept;

#ifdef X64ARM_HOST_SERVICES_RESIDENT_HEAP
ResidentHeapOperation WindowsServices::resident_heap_recipe(GuestAddress address) const noexcept {
    if(!initialized_ || !x86_ || !runtime_.host_clock || !trace_services_.empty() ||
       startup_profile::enabled() || service_counts_enabled_)return ResidentHeapOperation::None;
    const auto symbol=name(address);
    if(symbol=="HeapAlloc")return ResidentHeapOperation::Allocate;
    if(symbol=="HeapFree")return ResidentHeapOperation::Free;
    if(symbol=="HeapSize")return ResidentHeapOperation::Size;
    return ResidentHeapOperation::None;
}
const ResidentHeap* WindowsServices::borrow_resident_heap(GuestMemory& memory) noexcept {
    using namespace detail::guest_heap_layout;
    auto& cache=resident_heap_cache_;
    static_assert(resident_heap_chunk_size==guest_heap_chunk && resident_heap_header_size==guest_heap_header &&
                  resident_heap_small_limit==guest_heap_small_limit && resident_heap_small_class_count==guest_heap_class(guest_heap_small_limit) &&
                  resident_heap_small_unit==guest_heap_class_size(1) &&
                  resident_heap_large_unit==guest_heap_class_size(257)-guest_heap_small_limit);
    constexpr auto max_class=static_cast<std::uint32_t>(guest_heap_class(guest_heap_limit+guest_heap_aligned_header));
    constexpr auto process_heads=max_class+1;
    static_assert(guest_heap_heads+process_heads*sizeof(std::uint64_t)<=GuestMemory::guest_page_size);
    // 只能在協調者已停止全部 worker 時呼叫；沒有正常熱碼時間／配額輪詢。
    if(!initialized_ || !x86_ || !guest_heap_chunked_ || !guest_heap_state_.value ||
       !runtime_.host_clock || !trace_services_.empty() || startup_profile::enabled() || service_counts_enabled_){
        cache.descriptor={};return nullptr;
    }
    const auto identity=memory.identity(),generation=memory.native_borrow_generation();
    const bool mapping_changed=identity!=cache.memory_identity || generation!=cache.memory_generation;
    const bool chunks_changed=mapping_changed || guest_heap_chunk_generation_!=cache.chunk_generation;
    const bool entries_changed=mapping_changed || guest_heap_topology_generation_!=cache.topology_generation;
    if(!chunks_changed && !entries_changed && cache.descriptor.guard)return &cache.descriptor;
    // 失敗不能把部分重建的表當成舊有效借用；固定 descriptor 地址供所有 DispatchIndex 共用。
    cache.descriptor={};
    const auto state=memory.native_private_span(guest_heap_state_,GuestMemory::guest_page_size,3);
    if(state.empty() || (reinterpret_cast<std::uintptr_t>(state.data())&7U))return nullptr;
    try{
        if(!cache.chunks)cache.chunks=std::make_unique<std::array<std::uint8_t*,resident_heap_chunk_count>>();
        if(chunks_changed){
            cache.chunks->fill(nullptr);
            for(std::size_t word=0;word<guest_heap_chunk_bits_.size();++word)
                for(auto bits=guest_heap_chunk_bits_[word];bits;bits&=bits-1U){
                    const auto bit=static_cast<unsigned>(std::countr_zero(bits));
                    const auto slot=word*64+bit;
                    const auto bytes=memory.native_private_span(GuestAddress{static_cast<std::uint64_t>(slot)<<resident_heap_chunk_bits},guest_heap_chunk,3);
                    if(!bytes.empty())(*cache.chunks)[slot]=bytes.data();
                }
        }
        if(entries_changed){
            cache.entries.clear();cache.entries.reserve(guest_private_heaps_.size()+1);
            const auto ready=[&](std::uint64_t heap){const auto lock=runtime_.heap_locks.find(heap);
                return lock==runtime_.heap_locks.end() || !lock->second.owner?resident_heap_entry_ready:0U;};
            cache.entries.push_back({process_heap,reinterpret_cast<std::uint64_t*>(state.data()+guest_heap_heads),process_heads,ready(process_heap)});
            for(auto& [heap,lists]:guest_private_heaps_){
                if(lists.heads.empty() || !runtime_.private_heaps.contains(heap))continue;
                if(lists.heads.size()>UINT32_MAX)return nullptr;
                cache.entries.push_back({heap,lists.heads.data(),static_cast<std::uint32_t>(lists.heads.size()),ready(heap)});
            }
        }
        if(cache.entries.empty() || cache.entries.size()>UINT32_MAX)return nullptr;
        cache.descriptor={reinterpret_cast<std::uint32_t*>(state.data()),&guest_heap_mutations_,cache.chunks->data(),
            cache.entries.data(),process_heap,guest_heap_magic,resident_heap_chunk_count,
            static_cast<std::uint32_t>(cache.entries.size()),
            static_cast<std::uint32_t>(guest_heap_small_limit+guest_heap_aligned_header),max_class,
            ++cache.borrow_generation,guest_heap_state_.value,guest_heap_state_.value+GuestMemory::guest_page_size};
        cache.memory_identity=identity;cache.memory_generation=generation;
        cache.chunk_generation=guest_heap_chunk_generation_;cache.topology_generation=guest_heap_topology_generation_;
        return &cache.descriptor;
    }catch(const std::bad_alloc&){
        // 只是可選原生借用的資源不足；原 provider 仍完整處理 API 的配置與錯誤。
        cache.descriptor={};return nullptr;
    }
}
#endif
#ifdef X64ARM_HOST_SERVICES_CLOCK_RECIPE
bool d3d11_stream_resident_scalar(std::size_t runtime_index) noexcept; // windows_d3d11.cpp
extern thread_local bool d3d11_resident_request_pending; // windows_d3d11.cpp（d3d11_command_stream.inc）
namespace detail {const WindowsServiceDescriptor* runtime_stub_descriptor(GuestAddress stub_base,GuestAddress address) noexcept;
bool stub_method_shadows_system_api(GuestAddress stub_base,GuestAddress address) noexcept;}
ResidentClockRecipe WindowsServices::resident_clock_recipe(GuestAddress address) const noexcept {
    if(!initialized_ || !runtime_.host_clock || !trace_services_.empty() || startup_profile::enabled())
        return ResidentClockRecipe::None;
    // D3D11 命令串流的純量方法：配方值 4 讓核心改用直接寫環的入口（resident_d3d11_arm64.inc），擁有者以外的呼叫在入口交回原服務。
    if(!x86_)if(const auto* descriptor=detail::runtime_stub_descriptor(stub_base_,address);
                descriptor && d3d11_stream_resident_scalar(static_cast<std::size_t>(descriptor-runtime_service_descriptors().data()))){
        return static_cast<ResidentClockRecipe>(4);
    }
    const auto symbol=name(address);
    if(symbol=="timeGetTime" || symbol=="GetTickCount")return ResidentClockRecipe::Milliseconds32;
    if(symbol=="GetTickCount64")return ResidentClockRecipe::Milliseconds64;
    // QueryPerformanceCounter（Win64）：與 worker 服務同一條 100 ns 硬體時間軸；X64ARM_AOT_QPC_LOWERING=0 保留原服務。
    static const bool qpc=[] {const auto* value=std::getenv("X64ARM_AOT_QPC_LOWERING");return !value || std::string_view(value)!="0";}();
    if(qpc && !x86_ && symbol=="QueryPerformanceCounter")return ResidentClockRecipe::PerformanceCounter;
    // 程序固定資訊（核心 resident_query_arm64.inc）：與 Windows 相同直接讀客體 TEB／PEB／共享資料頁，值與協調者及 worker 服務相同；
    // 非 NULL 模組名稱、頁面不合資格時在入口交回本服務。X64ARM_AOT_PROCESS_QUERY_LOWERING=0 保留原服務。
    static const bool query=[] {const auto* value=std::getenv("X64ARM_AOT_PROCESS_QUERY_LOWERING");return !value || std::string_view(value)!="0";}();
    if(query){
        if(symbol=="GetCurrentProcessId")return ResidentClockRecipe::ProcessId;
        if(symbol=="GetProcessHeap")return ResidentClockRecipe::ProcessHeap;
        if(symbol=="GetModuleHandleW" || symbol=="GetModuleHandleA")return ResidentClockRecipe::ModuleImage;
        if(symbol=="IsProcessorFeaturePresent")return ResidentClockRecipe::ProcessorFeature;
        if(symbol=="QueryPerformanceFrequency")return ResidentClockRecipe::PerformanceFrequency;
    }
    // CRT 唯讀型別查詢共用核心 ARM64 配方；資格不符仍回到完整的字串驗證與 C++ 例外語義。
    static const bool rtti=[] {const auto* value=std::getenv("X64ARM_AOT_RTTI_QUERY_LOWERING");return !value || std::string_view(value)!="0";}();
    if(rtti){
        if(symbol=="__std_type_info_compare")return ResidentClockRecipe::TypeInfoCompare;
        if(symbol=="__std_type_info_hash")return ResidentClockRecipe::TypeInfoHash;
        if(symbol=="__RTtypeid")return ResidentClockRecipe::RttiTypeId;
    }
    return ResidentClockRecipe::None;
}
#endif
namespace detail {std::atomic<std::uint64_t>& cursor_refresh_stamp() noexcept;std::uint64_t cursor_steady_ns() noexcept;}
namespace detail {ParallelMappingLock& parallel_mapping_mutex() noexcept;void fls_trace_record(std::uint64_t,std::size_t,std::uint64_t) noexcept;}
namespace detail {
// D3D11 串流入口的取樣計時（診斷）：每條執行緒以線性同餘數列抽 1/16，記錄牆鐘合計與四種結果的次數。
namespace {
struct StreamTiming {std::string name;std::uint64_t samples{},ns{},maximum{};std::array<std::uint64_t,4> steps{};};
std::mutex& stream_timing_mutex() noexcept {static std::mutex value;return value;}
std::unordered_map<std::uint64_t,StreamTiming>& stream_timings() noexcept {static std::unordered_map<std::uint64_t,StreamTiming> value;return value;}
}
// PeekMessage 空閒快取（x64）：worker 在共用映射鎖下確認「這條執行緒沒有任何待處理訊息」後，記下呼叫特徵與期限；期限內同一
// 呼叫（同 stub、TEB、暫存器引數、堆疊位置與旗標）直接回 FALSE，不取映射鎖、不走訪 GUI 佇列。協調者執行任何服務、抽取宿主
// 事件或入列訊息時作廢（peek_idle_invalidate），之後第一次呼叫回到持鎖路徑重新確認。期限沿用 gui_peek_idle_until_（約 1 ms），
// 訊息最晚的可見時間與原路徑相同。返回位址與旗標每次都從客體堆疊重讀（快取的宿主指標以 native_borrow_generation 核對）。
// 2026-11-11《電馭叛客》4 vCPU：主執行緒每秒約 2.06 萬次 PeekMessageW，等映射鎖 88 ms／秒（3 vCPU 12 ms）。
// X64ARM_PARALLEL_PEEK_LOCKFREE=0 關閉。
namespace {
struct PeekIdleCache {
    std::atomic<std::uint64_t> until{};std::atomic_flag busy{};
    // 記錄的呼叫點：其他服務先比對這個值就離開，不讀時鐘也不碰 busy（每條 worker 的每次服務都會經過，
    // 原本每次都讀時鐘並改寫共用的 busy，《電馭叛客》重場景每條 vCPU 約 2～3.6%）。
    std::atomic<std::uint64_t> rip_hint{};
    std::uint64_t rip{},gs{},rcx{},rdx{},r8{},r9{},sp{},generation{};const std::uint8_t* stack{};std::uint32_t flags{};
};
PeekIdleCache& peek_idle_cache() noexcept {static PeekIdleCache value;return value;}
bool peek_idle_enabled() noexcept {
    static const bool enabled=[] {const auto* value=std::getenv("X64ARM_PARALLEL_PEEK_LOCKFREE");return !value || std::string_view(value)!="0";}();
    return enabled;
}
}
std::atomic<std::uint64_t>& sync_wait_epoch() noexcept;
void peek_idle_invalidate() noexcept {peek_idle_cache().until.store(0,std::memory_order_release);}
// 診斷（X64ARM_TRACE_API_RING=1，預設關閉）：每條客體執行緒（以堆疊位址高位辨識）保留最近 24 次服務呼叫的進入點與前兩個引數，
// SIGUSR2 傾印時列出，用來看卡住前各執行緒最後做了什麼。設為 8～4096 的數字時改用該筆數；程序結束時另把全部執行緒
// （含已結束者）的紀錄依時間合併輸出（[api_ring_exit]），用來找出決定結束的執行緒與前因。
bool api_ring_enabled() noexcept {static const bool value=std::getenv("X64ARM_TRACE_API_RING")!=nullptr;return value;}
namespace {
std::size_t api_ring_capacity() noexcept {
    static const std::size_t value=[] {const auto* text=std::getenv("X64ARM_TRACE_API_RING");const auto parsed=text?std::strtoull(text,nullptr,10):0ULL;
        return parsed>=8 && parsed<=65536?static_cast<std::size_t>(parsed):std::size_t{24};}();
    return value;
}
struct ApiRing {std::vector<std::array<std::uint64_t,4>> items;std::uint32_t next{};};
std::mutex& api_ring_mutex(){static std::mutex value;return value;}
std::unordered_map<std::uint64_t,ApiRing>& api_rings(){static std::unordered_map<std::uint64_t,ApiRing> value;return value;}
}
void api_ring_record(std::uint64_t rsp,std::uint64_t rip,std::uint64_t first,std::uint64_t second) noexcept {
    try{const std::lock_guard lock(api_ring_mutex());auto& ring=api_rings()[rsp>>20];if(ring.items.empty())ring.items.resize(api_ring_capacity());
        ring.items[ring.next%ring.items.size()]={rip,first,second,static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count())};++ring.next;}catch(...){}
}
// 全部執行緒的紀錄：{堆疊鍵（rsp>>20）, {進入點, 引數 0, 引數 1, 毫秒}}，依時間排序。
std::vector<std::pair<std::uint64_t,std::array<std::uint64_t,4>>> api_ring_all(){
    std::vector<std::pair<std::uint64_t,std::array<std::uint64_t,4>>> result;const std::lock_guard lock(api_ring_mutex());
    for(const auto& [key,ring]:api_rings()){
        if(ring.items.empty())continue;const auto count=std::min<std::uint32_t>(ring.next,static_cast<std::uint32_t>(ring.items.size()));
        for(std::uint32_t i=0;i<count;++i)result.emplace_back(key,ring.items[(ring.next-count+i)%ring.items.size()]);
    }
    std::stable_sort(result.begin(),result.end(),[](const auto& a,const auto& b){return a.second[3]<b.second[3];});
    return result;
}
std::vector<std::array<std::uint64_t,4>> api_ring_snapshot(std::uint64_t rsp){
    std::vector<std::array<std::uint64_t,4>> result;const std::lock_guard lock(api_ring_mutex());const auto found=api_rings().find(rsp>>20);if(found==api_rings().end() || found->second.items.empty())return result;
    const auto& ring=found->second;const auto count=std::min<std::uint32_t>(ring.next,static_cast<std::uint32_t>(ring.items.size()));
    for(std::uint32_t i=0;i<count;++i)result.push_back(ring.items[(ring.next-count+i)%ring.items.size()]);
    return result;
}
void peek_idle_record(const GuestState& state,std::uint64_t generation,const std::uint8_t* stack,std::uint32_t flags,std::uint64_t until) noexcept {
    if(!peek_idle_enabled() || !stack || (state.reg(Gpr::Rsp)&0xfffU)+0x30U>0x1000U)return; // 返回位址與旗標要在同一客體頁
    auto& cache=peek_idle_cache();
    if(cache.busy.test_and_set(std::memory_order_acquire))return;
    cache.rip=state.rip.value;cache.gs=state.gs_base;cache.rcx=state.reg(Gpr::Rcx);cache.rdx=state.reg(Gpr::Rdx);cache.r8=state.reg(Gpr::R8);
    cache.r9=state.reg(Gpr::R9);cache.sp=state.reg(Gpr::Rsp);cache.generation=generation;cache.stack=stack;cache.flags=flags;
    cache.rip_hint.store(state.rip.value,std::memory_order_relaxed);
    cache.until.store(until,std::memory_order_release);
    cache.busy.clear(std::memory_order_release);
}
// 定義在 windows_xaudio.cpp：Render 回呼 stub 的判定與 worker 預先混音。
bool xaudio_worker_mix_stub(std::uint64_t rip) noexcept;
void xaudio_worker_mix(XAudioState* bridge,std::uint64_t pointer,std::uint32_t ticket) noexcept;
bool xaudio_parameters_stub_address(std::uint64_t rip) noexcept;
bool xaudio_set_parameters_stub_address(std::uint64_t rip) noexcept;
std::uint64_t xaudio_parameters_target(XAudioState* bridge,std::uint64_t voice,std::uint32_t index,std::uint64_t& object,bool set) noexcept;
bool peek_idle_fast(GuestState& state,std::uint64_t generation) noexcept {
    auto& cache=peek_idle_cache();
    if(cache.rip_hint.load(std::memory_order_relaxed)!=state.rip.value)return false;
    const auto until=cache.until.load(std::memory_order_acquire);
    if(!until || detail::monotonic_ticks()>=until || cache.busy.test_and_set(std::memory_order_acquire))return false;
    std::uint64_t target=0;bool hit=false;
    if(cache.rip==state.rip.value && cache.gs==state.gs_base && cache.rcx==state.reg(Gpr::Rcx) && cache.rdx==state.reg(Gpr::Rdx) &&
       cache.r8==state.reg(Gpr::R8) && cache.r9==state.reg(Gpr::R9) && cache.sp==state.reg(Gpr::Rsp) && cache.generation==generation){
        std::uint32_t flags=0;std::memcpy(&flags,cache.stack+0x28,sizeof flags);std::memcpy(&target,cache.stack,sizeof target);
        // 作廢與查核之間的競爭等同於這次呼叫發生在入列之前。
        hit=flags==cache.flags && cache.until.load(std::memory_order_acquire)==until;
    }
    cache.busy.clear(std::memory_order_release);
    if(!hit)return false;
    state.rip=GuestAddress{target};state.reg(Gpr::Rsp)=state.reg(Gpr::Rsp)+8;state.reg(Gpr::Rax)=0;
    return true;
}
bool stream_timing_sample() noexcept {
    static thread_local std::uint32_t state=0x9e3779b9U;
    state=state*1664525U+1013904223U;return (state>>28U)==0;
}
void stream_timing_record(std::uint64_t rip,std::string_view name,unsigned step,std::uint64_t ns) noexcept {
    try{
        const std::lock_guard lock(stream_timing_mutex());auto& entry=stream_timings()[rip];
        if(entry.name.empty())entry.name=name;
        ++entry.samples;entry.ns+=ns;entry.maximum=std::max(entry.maximum,ns);if(step<entry.steps.size())++entry.steps[step];
    }catch(...){}
}
void stream_timing_dump(std::FILE* out) noexcept {
    try{
        const std::lock_guard lock(stream_timing_mutex());
        for(const auto& [rip,entry]:stream_timings())
            std::fprintf(out,"[service_counts]   stream_sample rip=0x%llx samples=%llu ns=%llu max_ns=%llu continue=%llu done=%llu refuse=%llu coordinator=%llu name=%s\n",
                static_cast<unsigned long long>(rip),static_cast<unsigned long long>(entry.samples),static_cast<unsigned long long>(entry.ns),
                static_cast<unsigned long long>(entry.maximum),static_cast<unsigned long long>(entry.steps[0]),static_cast<unsigned long long>(entry.steps[1]),
                static_cast<unsigned long long>(entry.steps[2]),static_cast<unsigned long long>(entry.steps[3]),entry.name.c_str());
    }catch(...){}
}
}
namespace detail {
// 診斷（X64ARM_TRACE_RDTSC=1，預設關閉）：依指令位址累計 RDTSC 次數，每個位址第一次記錄前後指令位元組，
// 次數到 2 的冪次時再印一次；用來判斷客體是否以 RDTSC／CPUID 量測執行時間。只讀取，不改變結果。
void trace_timestamp_site(const GuestState& state,const GuestMemory& memory) noexcept {
    static const bool enabled=std::getenv("X64ARM_TRACE_RDTSC")!=nullptr;
    if(!enabled)return;
    static std::mutex lock;static std::unordered_map<std::uint64_t,std::uint64_t> counts;
    std::uint64_t count=0;
    {std::lock_guard guard(lock);count=++counts[state.rip.value];}
    if(count & (count-1))return;
    char bytes[3*48+1]{};std::size_t used=0;
    for(std::uint64_t n=0;n<48;++n){
        int value=-1;try{value=static_cast<int>(memory.load(GuestAddress{state.rip.value-24+n},8));}catch(...){}
        used+=static_cast<std::size_t>(std::snprintf(bytes+used,sizeof(bytes)-used,value<0?"?? ":"%02x ",value));
    }
    std::fprintf(stderr,"[rdtsc_site] rip=%#llx count=%llu bytes(-24..+24)=%s\n",static_cast<unsigned long long>(state.rip.value),static_cast<unsigned long long>(count),bytes);
}
}
// 核心在 worker 上查區域表（REP 批次、rdtsc 出口解碼、程式碼頁寫入與常駐浮點的就地直譯）時與 worker 服務共用同一把映射讀鎖。
// 這些路徑只讀寫客體記憶體與該 worker 自己的 GuestState（等同一般客體執行），不碰執行緒／等待／同步物件狀態；核心契約
// 也只要求排除插入／刪除區域的虛擬記憶體服務（完整寫者）。拆鎖開啟時（預設；X64ARM_PARALLEL_MAPPING_SPLIT=0 關閉）記為與狀態無關的
// 讀者（GraphicsScope 計數），協調者的狀態寫者（等待、事件、排程換手）不必等它們排空。
// Forza Horizon 6 載入時保護層反覆就地改寫程式碼頁，worker 有 20～37% 時間停在這把讀鎖等協調者的同步服務。
void WindowsServices::resident_mapping_read(bool acquire) const noexcept {
    auto& lock=detail::parallel_mapping_mutex();
    if(!acquire){lock.unlock_shared();return;}
    const detail::ParallelMappingLock::GraphicsScope scope(detail::ParallelMappingLock::split());
    // 統計時以呼叫點（核心函式的返回位址，最高位元為記號）分列，找出哪一種就地完成持鎖特別久。
    detail::ParallelMappingLock::note_reader(detail::ParallelMappingLock::timing()?
        reinterpret_cast<std::uintptr_t>(__builtin_return_address(0))|(UINT64_C(1)<<63):1);
    lock.lock_shared();
}
#ifdef X64ARM_HOST_SERVICES_RESIDENT_INPLACE
bool WindowsServices::resident_mapping_contended() const noexcept {
    const auto& lock=detail::parallel_mapping_mutex();
    return detail::ParallelMappingLock::split()?lock.full_writer_waiting():lock.writer_waiting();
}
#endif
#ifdef X64ARM_HOST_SERVICES_RESIDENT_TIMESTAMP
bool WindowsServices::resident_timestamp_counter(const GuestState& state,const GuestMemory& memory,std::uint64_t& result) const noexcept {
    if(!runtime_.host_clock)return false;
    detail::trace_timestamp_site(state,memory);
    // 與一般 timestamp_counter 相同的單調時間軸及 CPUID 標稱頻率；worker
    // 只讀硬體時間，不呼叫 retired，也不寫全體執行緒共用的 KUSER 時間頁。
    const auto ticks=detail::monotonic_ticks();
    const auto& identity=memory.processor_identity();
    const auto mhz=processor_timestamp_mhz(identity.base_mhz,identity.maximum_mhz);
    result=static_cast<std::uint64_t>(static_cast<unsigned __int128>(ticks)*mhz/10U);
    return true;
}
#endif
#ifdef X64ARM_HOST_SERVICES_PARALLEL_SERVICE
namespace {
template<typename Progress>
bool use_object_wait_for_worker_retry() noexcept {
    if constexpr(requires { Progress::CompletedWithoutSignal; }){
        static const bool enabled=[] {
            const auto* value=std::getenv("X64ARM_RESIDENT_PRECISE_SERVICE_PROGRESS");
            return value && std::string_view(value)=="1";
        }();
        return enabled;
    }
    return false;
}
template<typename Progress>
void complete_without_progress(Progress& progress) noexcept {
    if constexpr(requires { Progress::CompletedWithoutSignal; })progress=Progress::CompletedWithoutSignal;
}
// 釋放了有等待者的號誌：在 worker 完成並回報 CompletedResolve，核心 poke 協調者盡快解析等待（走逾時分支的等待解析與搶占），
// 釋放者不必往返協調者。號誌不保證 FIFO，計數只會被等待消耗，延後解析不會漏喚。核心不支援時回 false，沿用交回協調者。
// X64ARM_PARALLEL_ASYNC_WAKE=0 關閉。
template<typename Progress>
bool complete_with_resolve(Progress& progress) noexcept {
    if constexpr(requires { Progress::CompletedResolve; }){
        static const bool enabled=[] {const auto* value=std::getenv("X64ARM_PARALLEL_ASYNC_WAKE");return !value || std::string_view(value)!="0";}();
        if(enabled){progress=Progress::CompletedResolve;return true;}
    }
    return false;
}
template<typename Progress>
void complete_descriptor_transfer(Progress& progress) noexcept {
    // 公開 SDK 可獨立更新。舊版核心仍沿用 Completed 通知，避免落入未知結果的慢路徑。
    if constexpr(requires { Progress::CompletedWithoutSignal; }){
        static const bool independent=[] {
            const auto* value=std::getenv("X64ARM_D3D12_DESCRIPTOR_PROGRESS");
            return !value || std::string_view(value)!="0";
        }();
        if(independent)complete_without_progress(progress);
    }
}
// SRW 慢路徑（客體常式 CAS 失敗、或未安裝客體常式）在 worker 完成可判定的情況：取得、Try 失敗、
// 無等待者的釋放。有宿主等待者（bit1）的釋放、需要排隊的取得仍交協調者。X64ARM_PARALLEL_SRW=0 關閉（同成品對照）。
bool parallel_srw_enabled() noexcept {
    static const bool enabled=[] {const auto* setting=std::getenv("X64ARM_PARALLEL_SRW");return !setting || std::string_view(setting)!="0";}();
    return enabled;
}
// InitializeSRWLock／InitializeConditionVariable 在 worker 完成（與協調者本地完成同一開關 X64ARM_LOCAL_SYNC_INIT=0 關閉）。
bool parallel_sync_init_enabled() noexcept {
    static const bool enabled=[] {const auto* setting=std::getenv("X64ARM_LOCAL_SYNC_INIT");return !setting || std::string_view(setting)!="0";}();
    return enabled;
}
bool srw_service(std::string_view symbol) noexcept {
    return symbol=="AcquireSRWLockExclusive" || symbol=="AcquireSRWLockShared" ||
        symbol=="TryAcquireSRWLockExclusive" || symbol=="TryAcquireSRWLockShared" ||
        symbol=="ReleaseSRWLockExclusive" || symbol=="ReleaseSRWLockShared";
}
// MSVC std::mutex（msvcp140 的 _Mtx_lock／_Mtx_unlock／_Mtx_trylock）：內含同一編碼的 SRW 字組，未競爭的取得／釋放
// 與遞迴可在 worker 完成；原本每次都是協調者服務加上一次客體回呼（兩次全停）。與 SRW 同一開關。
// MSVCP 的 _Thrd_sleep／_Thrd_yield（x64）只把引數換成 kernel32 Sleep／SwitchToThread 的引數後尾跳（見 msvcp_sync_handlers），
// 真正的等待／讓出由尾跳目標的服務處理；原本這一步在協調者執行，平行模式每次多一次全停（電馭判客 Benchmark 後段約 11 萬次）。
// X64ARM_PARALLEL_THRD_TAIL=0 關閉。
bool thrd_tail_service(std::string_view symbol) noexcept {
    static const bool enabled=[] {const auto* setting=std::getenv("X64ARM_PARALLEL_THRD_TAIL");return !setting || std::string_view(setting)!="0";}();
    return enabled && (symbol=="_Thrd_sleep" || symbol=="_Thrd_yield");
}
// MSVC STL 的 std::call_once 每次呼叫都是「__ExceptionPtrCreate → _Execute_once → __ExceptionPtrDestroy」三個 msvcp140 入口：
// 空的 exception_ptr 只是把 16 位元組清零，_Execute_once（x64）只把第四引數設為 NULL 後尾跳 InitOnceExecuteOnce
//（見 msvcp_sync_handlers），_Thrd_id 只回目前執行緒編號。原本三者都交回協調者並被拒絕成全停
//（Control 遊玩中這三個入口占協調者拒絕的 71%，每秒上萬次全停）。持有控制區的 exception_ptr 解構（要釋放引用）、
// 輸出不可寫與 Win32 仍交回協調者。X64ARM_PARALLEL_MSVCP_ONCE=0 關閉。
bool msvcp_once_worker_enabled() noexcept {
    static const bool enabled=[] {const auto* value=std::getenv("X64ARM_PARALLEL_MSVCP_ONCE");return !value || std::string_view(value)!="0";}();
    return enabled;
}
bool msvcp_once_tail_service(std::string_view symbol) noexcept {
    static const bool tail=[] {const auto* value=std::getenv("X64ARM_AOT_MSVCP_ONCE_TAIL");return !value || std::string_view(value)!="0";}();
    return tail && msvcp_once_worker_enabled() && symbol.starts_with("?_Execute_once@std@@");
}
bool msvcp_exception_ptr_worker_service(std::string_view symbol) noexcept {
    return msvcp_once_worker_enabled() && (symbol=="?__ExceptionPtrCreate@@YAXPEAX@Z" || symbol=="?__ExceptionPtrDestroy@@YAXPEAX@Z");
}
bool msvcp_thread_id_worker_service(std::string_view symbol) noexcept {return msvcp_once_worker_enabled() && symbol=="_Thrd_id";}
// basic_streambuf::_Lock／_Unlock（x64）：VC12 以後的基底版本沒有鎖成員，直接返回；VC10／11 把 this+8 的臨界區段指標交給
// Enter／LeaveCriticalSection（與 provider 的回呼相同，改成尾跳）。Control 遊玩中兩者各約 3 萬次，原本每次交回協調者並全停。
// 與上列同一開關。
// std::_Lockit 建構／解構（x64）：種類 0（locale 鎖）依客體快速常式 _lock_locales／_unlock_locales 的同一協定直接操作狀態格
// （+0 擁有者＝TEB+0x48 的執行緒編號、+4 遞迴、+8 宿主等待者數）；其他執行緒持有、遞迴上限、有等待者的釋放、其他鎖種類交回協調者。
// ctype<char>::toupper／tolower 單字元見 msvcp_ctype_case_worker。緋夜傳奇逐字元 use_facet＋toupper，三者各約 83 萬次原本都回協調者。
bool msvcp_lockit_worker_service(std::string_view symbol) noexcept {
    return msvcp_once_worker_enabled() && (symbol=="??0_Lockit@std@@QEAA@H@Z" || symbol=="??1_Lockit@std@@QEAA@XZ");
}
bool msvcp_ctype_case_worker_service(std::string_view symbol) noexcept {
    return msvcp_once_worker_enabled() && (symbol=="?toupper@?$ctype@D@std@@QEBADD@Z" || symbol=="?tolower@?$ctype@D@std@@QEBADD@Z");
}
bool msvcp_streambuf_lock_service(std::string_view symbol) noexcept {
    return msvcp_once_worker_enabled() && (symbol.starts_with("?_Lock@?$basic_streambuf@") || symbol.starts_with("?_Unlock@?$basic_streambuf@")) && symbol.ends_with("@std@@UEAAXXZ");
}
// type_info::name()：第一次解修飾後名稱指標快取在 type_info 資料的第一個字組，之後每次只讀回該指標（與 provider 的快取分支相同）。
// 尚未快取（要配置並掛入串列）時交回協調者。Control 每秒數千次。與上列同一開關。
// type_info 名稱：__std_type_info_name 讀名稱格；VC12 以前的 name()／_name_internal_method 讀 this+8 的反修飾名稱快取。
// 快取尚空（第一次要反修飾並配置）時交回協調者。locale::id 的轉換運算子在 id 已配發時只讀回該值，未配發要取鎖遞增計數。
//《緋夜傳奇》序章每秒上千次 _name_internal_method、標題每幀大量 use_facet 的 locale::id 原本都經協調者往返。
static bool type_info_member_name(std::string_view symbol) noexcept {
    return symbol=="?_name_internal_method@type_info@@QEBAPEBDPEAU__type_info_node@@@Z" || symbol=="?name@type_info@@QEBAPEBDPEAU__type_info_node@@@Z" || symbol=="?name@type_info@@QEBAPEBDXZ";
}
static bool locale_id_service(std::string_view symbol) noexcept {return symbol=="??Bid@locale@std@@QEAA_KXZ";}
bool type_info_name_worker_service(std::string_view symbol) noexcept {
    return msvcp_once_worker_enabled() && (symbol=="__std_type_info_name" || type_info_member_name(symbol) || locale_id_service(symbol));
}
// __RTDynamicCast（Win64）：只讀物件的 RTTI 定位表與類別階層後回傳指標，原本每次交回協調者並全停（Control 遊玩中是
// 全停的最大宗，每秒數百次）。轉型成功、空物件與指標轉型失敗（回傳 NULL）在 worker 完成；參考轉型失敗（要拋 bad_cast）、
// 無效 RTTI 與記憶體故障交回完整路徑。GetKeyState 只讀鍵盤狀態表（協調者持獨占映射鎖時才更新）。X64ARM_PARALLEL_RTTI_CAST=0 關閉。
bool rtti_cast_worker_service(std::string_view symbol) noexcept {
    static const bool enabled=[] {const auto* value=std::getenv("X64ARM_PARALLEL_RTTI_CAST");return !value || std::string_view(value)!="0";}();
    return enabled && (symbol=="__RTDynamicCast" || symbol=="__RTCastToVoid");
}
// GetProcessMemoryInfo／K32GetProcessMemoryInfo（Win64、目前程序的虛擬 handle）：只讀核心的 commit 記帳（映射變動時才更新，
// worker 持共用映射鎖讀取）並寫回 PROCESS_MEMORY_COUNTERS(_EX)，與 provider 相同的欄位。Control 遊玩中每秒約兩千次，原本每次
// 由協調者持獨占映射鎖完成，期間其他 worker 的服務都在等鎖。真實 handle、緩衝區過小與輸出不可寫交回協調者。
// X64ARM_PARALLEL_PROCESS_MEMORY=0 關閉。
bool process_memory_worker_service(std::string_view symbol) noexcept {
    static const bool enabled=[] {const auto* value=std::getenv("X64ARM_PARALLEL_PROCESS_MEMORY");return !value || std::string_view(value)!="0";}();
    return enabled && (symbol=="K32GetProcessMemoryInfo" || symbol=="GetProcessMemoryInfo");
}
// GetCursorInfo：游標控制代碼、顯示計數與位置都是 GUI 狀態的讀取。協調者 8 ms 內（125 Hz 以上）已向原生介面更新過位置時，
// worker 直接讀同一份狀態寫回 CURSORINFO；過期、參數不合或輸出不可寫時交回協調者（順便更新位置）。仁王每秒約 350 次，
// 原本每次都經協調者並全停 120～220 µs。X64ARM_PARALLEL_CURSOR_INFO=0 關閉。
bool cursor_info_worker_service(std::string_view symbol) noexcept {
    static const bool enabled=[] {const auto* value=std::getenv("X64ARM_PARALLEL_CURSOR_INFO");return !value || std::string_view(value)!="0";}();
    return enabled && symbol=="GetCursorInfo";
}
bool key_state_worker_service(std::string_view symbol) noexcept {
    static const bool enabled=[] {const auto* value=std::getenv("X64ARM_PARALLEL_KEY_STATE");return !value || std::string_view(value)!="0";}();
    return enabled && symbol=="GetKeyState";
}
// GetProcAddress：先前解析成功過的（模組, 名稱或序號）直接查表（見 procedure_address_cache.hpp），沒查到時交回協調者解析並登記。
bool procedure_address_worker_service(std::string_view symbol) noexcept {
    return symbol=="GetProcAddress" && detail::ProcedureAddressCache::enabled();
}
bool msvcp_mutex_service(std::string_view symbol) noexcept {
    return symbol=="_Mtx_lock" || symbol=="_Mtx_unlock" || symbol=="_Mtx_trylock" || symbol=="_Mtx_timedlock";
}
bool tick_clock_service(std::string_view symbol) noexcept {
    return symbol=="timeGetTime" || symbol=="GetTickCount" || symbol=="GetTickCount64";
}
// CRT clock()：程序建立後經過的毫秒（主機時鐘下與 tick 時鐘同一單調時間軸），純讀取。原本交回協調者並觸發全停
//（《崛起》地熱谷 2 vCPU 每秒約 74 次、4 vCPU 約 92 次，每次全停所有 vCPU 約 85～115 µs）。非主機時鐘時客體時鐘由協調者推進，交回協調者。
// 與 tick 時鐘同一開關（X64ARM_PARALLEL_TICK_CLOCK=0 關閉）。
bool crt_clock_service(std::string_view symbol) noexcept {return symbol=="clock";}
// MSVCP 的 QPC 包裝（std::chrono::steady_clock）：與 worker 上的 QueryPerformanceCounter 同一單調時間軸與 10 MHz 頻率，
// 純讀取，原本每次往返協調者（電馭判客 Benchmark 計時執行緒每分鐘約 5.6 萬次，每次約 20 µs）。與 tick 時鐘同一開關。
bool msvcp_clock_service(std::string_view symbol) noexcept {
    static const bool enabled=[] {const auto* value=std::getenv("X64ARM_PARALLEL_MSVCP_CLOCK");return !value || std::string_view(value)!="0";}();
    return enabled && (symbol=="_Query_perf_counter" || symbol=="_Query_perf_frequency" || symbol=="_Xtime_get_ticks");
}
// 版本條件遮罩、命令列指標與執行緒錯誤模式（x64）：分別只由參數、初始化後不變的程序狀態與呼叫者自己的執行緒欄位決定，
// 與協調者 provider 同一結果。反覆檢查系統版本後載入選用模組的程式每秒各呼叫數百次，原本每次全停。
// 錯誤參數（要設 LastError）與不可寫的輸出交回協調者。X64ARM_PARALLEL_SMALL_STATE=0 關閉。
bool small_state_worker_service(std::string_view symbol) noexcept {
    static const bool enabled=[] {const auto* value=std::getenv("X64ARM_PARALLEL_SMALL_STATE");return !value || std::string_view(value)!="0";}();
    return enabled && (symbol=="VerSetConditionMask" || symbol=="GetCommandLineW" || symbol=="GetCommandLineA" ||
        symbol=="GetThreadErrorMode" || symbol=="SetThreadErrorMode" || symbol=="GetErrorMode");
}
// 本程序 event 的 SetEvent（沒有等待者）／ResetEvent：只改物件訊號狀態，在 worker 以原子寫入完成；有等待者、執行緒池已登錄
// 等待、跨程序物件或錯誤回報交回協調者（喚醒與錯誤碼由它處理）。執行緒的等待登記（resident_block_service 與等待服務）在
// 協調者持獨占映射鎖時於同一段內「核對未就緒→標成等待」，worker 持共用鎖讀取，不會漏掉喚醒。電馭判客 Benchmark 每條工作
// 執行緒每分鐘約 6 萬次 SetEvent、5 萬次 ResetEvent，排隊等協調者每次 60～110 µs。X64ARM_PARALLEL_EVENT=0 關閉。
// 與 windows_threads.cpp 的 critical_retry_waits 同一開關（預設開啟，X64ARM_CRITICAL_RETRY=0 關閉）。
bool critical_retry_waits_enabled() noexcept {
    static const bool enabled=[] {const auto* value=std::getenv("X64ARM_CRITICAL_RETRY");return !value || std::string_view(value)!="0";}();
    return enabled;
}
bool parallel_event_service(std::string_view symbol) noexcept {
    static const bool enabled=[] {const auto* value=std::getenv("X64ARM_PARALLEL_EVENT");return !value || std::string_view(value)!="0";}();
    return enabled && (symbol=="SetEvent" || symbol=="ResetEvent");
}
// NtSetEvent／NtResetEvent（x64 ntdll 入口，含經 worker 本地 syscall 框架轉入者）：與 SetEvent／ResetEvent 共用 worker 流程，只差回傳 NTSTATUS、
// 可選寫回先前狀態（第二參數）、只收事件物件（其他型別回 STATUS_OBJECT_TYPE_MISMATCH 由完整路徑回報）。FH6 保護層以直接 syscall
// 每 120 秒約 25 萬次，原本每次往返協調者約 26 µs。依附 X64ARM_PARALLEL_EVENT，X64ARM_PARALLEL_NT_EVENT=0 單獨關閉。
// 不列入 x86 的引數表（context_service_arguments），x86 一律交回協調者。
bool parallel_nt_event_service(std::string_view symbol) noexcept {
    static const bool enabled=[] {const auto* value=std::getenv("X64ARM_PARALLEL_NT_EVENT");return !value || std::string_view(value)!="0";}();
    return enabled && (symbol=="NtSetEvent" || symbol=="NtResetEvent") && parallel_event_service(symbol.substr(2));
}
// WaitForSingleObject(Ex) 的立即結果（X64ARM_PARALLEL_WAIT=0 關閉；2026-11-07《古墓奇兵：崛起》三場景都變快且 CPU 較低）：本程序 event／semaphore 已觸發就在 worker 取用（自動重設
// event 以比較交換清除、semaphore 計數減一），未觸發且逾時為 0 回傳 WAIT_TIMEOUT；要阻塞、可警示、跨程序、mutex 與其他物件交回
// 協調者。等待登記與協調者端的觸發都在獨占映射鎖下進行，worker 持共用鎖以原子操作取用，與本地 SetEvent 相同不會漏掉喚醒。
// 電馭判客工作執行緒每條每秒約 440 次，往返協調者每次 50～80 µs。
bool parallel_wait_service(std::string_view symbol) noexcept {
    static const bool enabled=[] {const auto* value=std::getenv("X64ARM_PARALLEL_WAIT");return !value || std::string_view(value)!="0";}();
    return enabled && (symbol=="WaitForSingleObject" || symbol=="WaitForSingleObjectEx");
}
// WaitForMultipleObjects(Ex) 的立即結果（x64；預設關閉，X64ARM_PARALLEL_WAIT_MULTIPLE=1 開啟）：與 WaitForSingleObject 立即結果同一套規則，只收本程序
// event／semaphore。WaitAny 依序取用第一個已觸發者（自動重設 event 以比較交換清除、semaphore 計數減一）；WaitAll 只收全部是手動重設 event
// 的組合（不消耗訊號，不必跨物件原子）。全未觸發且逾時為 0 回傳 WAIT_TIMEOUT；要阻塞、可警示、重複 handle、跨程序、mutex 與其他物件交回
// 協調者。等待登記與協調者端的觸發都在獨占映射鎖下進行，worker 持共用鎖以原子操作取用，不會漏掉喚醒。《古墓奇兵：暗影》Benchmark 每秒約
// 2,900 次，原本每次往返協調者。2026-11-08 開關對照（2 vCPU，與 SRW 兩項同開）平均 41.8 → 全關 44.1 FPS：原本的全停兼任排程點，
// 少了它被喚醒者要等時間片才上 vCPU（見 project-fullstop-dispatch-points），在有及時派送機制前預設關閉。
bool parallel_wait_multiple_service(std::string_view symbol) noexcept {
    static const bool enabled=[] {const auto* value=std::getenv("X64ARM_PARALLEL_WAIT_MULTIPLE");return value && std::string_view(value)=="1";}();
    return enabled && (symbol=="WaitForMultipleObjects" || symbol=="WaitForMultipleObjectsEx");
}
// 對 NULL handle 等待（x64）：Windows 立即回 WAIT_FAILED、LastError=ERROR_INVALID_HANDLE。有引擎把建立失敗的 semaphore 留成 NULL 後在工作佇列裡反覆等待，
// 《古墓奇兵：崛起》每幀數千次；沒有別的執行緒等 vCPU 時在 worker 完成，否則交回協調者讓出 vCPU（resident_block_service）。X64ARM_PARALLEL_NULL_WAIT=0 關閉。
// ReleaseSemaphore（x64）：本程序 semaphore 沒有等待者時在 worker 以原子加法完成，不必排給協調者、也不取獨占鎖；NULL handle 立即回失敗。
// 有等待者（要喚醒）、執行緒池已登錄等待、跨程序物件與其他錯誤交回協調者。等待登記在協調者持獨占鎖時「核對未就緒→標成等待」，這裡持共用鎖，
// 與本地 SetEvent 相同不會漏掉喚醒。X64ARM_PARALLEL_SEMAPHORE=0 關閉。
bool parallel_semaphore_service(std::string_view symbol) noexcept {
    static const bool enabled=[] {const auto* value=std::getenv("X64ARM_PARALLEL_SEMAPHORE");return !value || std::string_view(value)!="0";}();
    return enabled && symbol=="ReleaseSemaphore";
}
bool parallel_null_wait_service(std::string_view symbol) noexcept {
    static const bool enabled=[] {const auto* value=std::getenv("X64ARM_PARALLEL_NULL_WAIT");return !value || std::string_view(value)!="0";}();
    return enabled && symbol=="WaitForSingleObject";
}
// 只分類能走共用執行緒 ABI 的等待及通知入口。物件狀態與等待者一律在讀鎖內重查。
bool parallel_wait_or_signal_service(std::string_view symbol) noexcept {
    return parallel_wait_service(symbol) || parallel_null_wait_service(symbol) || parallel_semaphore_service(symbol) ||
           parallel_event_service(symbol) || parallel_nt_event_service(symbol) || parallel_wait_multiple_service(symbol) ||
           symbol=="ReleaseMutex";
}
// 訊息佇列空閒時的 PeekMessage（x64）：協調者上一次 PeekMessage 抽完宿主事件仍無訊息後約 1 ms 內，佇列、送出訊息、
// WinEvent、滑鼠命中測試、shell 通知與 hook 全空時在 worker 直接回 FALSE（不寫 MSG、不改 LastError）。期限過後交回協調者
// 抽宿主事件、產生計時器訊息並刷新期限，宿主輸入與 WM_TIMER 最多晚約 1 ms。所有入列（enqueue_gui_message）與送出都在
// 協調者持獨占映射鎖或全停時進行，worker 持共用鎖讀到的空佇列不會漏掉已完成的 PostMessage。電馭判客主執行緒每秒約
// 2.1 萬次，每次往返協調者約 5 µs（占該執行緒約 11%）。X64ARM_PARALLEL_PEEK=0 關閉。
bool parallel_peek_service(std::string_view symbol) noexcept {
    static const bool enabled=[] {const auto* value=std::getenv("X64ARM_PARALLEL_PEEK");return !value || std::string_view(value)!="0";}();
    return enabled && (symbol=="PeekMessageW" || symbol=="PeekMessageA");
}
// SetThreadPriority／GetThreadPriority（x64）：只讀寫目標 GuestThread::priority，與完整路徑的 provider 相同寫入後不排程。此欄位只在協調者選人
// （持獨占映射鎖或全停）與等待解析時讀取，新值與完整路徑一樣在下次選人生效；worker 持共用鎖以原子操作讀寫，同一目標可由多個 worker 同時設定。
// 目標正在其他 slot 執行也只改欄位，不影響該 slot。宿主 QoS（execution_policy）只看 MMCSS 與程序優先序類別，不受此欄位影響。
// 無效 handle、存取權與參數錯誤交回協調者回報 LastError（本地路徑見 plain_local_service）。33 號遠征隊 200 秒約 35.7 萬次，
// 工作執行緒多半設定自身。X64ARM_PARALLEL_THREAD_PRIORITY=0 關閉。
bool thread_priority_worker_service(std::string_view symbol) noexcept {
    static const bool enabled=[] {const auto* value=std::getenv("X64ARM_PARALLEL_THREAD_PRIORITY");return !value || std::string_view(value)!="0";}();
    return enabled && (symbol=="SetThreadPriority" || symbol=="GetThreadPriority");
}
// 程序固定資訊與系統時間的純讀取：GetCurrentProcessId、GetProcessHeap、GetModuleHandleA／W(NULL)、IsProcessorFeaturePresent、
// GetSystemInfo／GetNativeSystemInfo、GetSystemTimeAsFileTime（含 Precise）。只讀初始化後不變的程序狀態或主機時鐘，
// 原本每次往返協調者並全停其他 worker（2 vCPU 兩執行緒每次 1.2～3.5 µs）。非 NULL 模組名稱、沒有機器時鐘、
// 輸出不可寫或與返回槽重疊時交回協調者。X64ARM_PARALLEL_PROCESS_QUERIES=0 關閉。
// IsBad*Ptr 的範圍探測：只依區段權限判定（與 windows_memory.cpp 的協調者實作相同），不讀寫內容、不改 LastError，
// 共用映射鎖下映射不會變動，可在 worker 執行。三國志 XI（x86）每幀約 2,400 次，主執行緒落在 worker 時每次都要全停。
// X64ARM_PARALLEL_MEMORY_PROBE=0 交回協調者。
bool memory_probe_worker_service(std::string_view symbol) noexcept {
    static const bool enabled=[] {const auto* value=std::getenv("X64ARM_PARALLEL_MEMORY_PROBE");return !value || std::string_view(value)!="0";}();
    return enabled && (symbol=="IsBadReadPtr" || symbol=="IsBadWritePtr" || symbol=="IsBadHugeReadPtr" || symbol=="IsBadHugeWritePtr" ||
        symbol=="IsBadCodePtr");
}
// ETW 啟用查詢（EventEnabled／EventProviderEnabled）：provider 未註冊、classic 或沒有啟用中的 session 時回 FALSE，只讀
// provider 表與 session 彙總（協調者只在全停或獨占映射鎖下修改），worker 在共用映射鎖下即可完成；有啟用 session 時
// 交回協調者讀事件描述元並比對層級／關鍵字。FINAL FANTASY VII REBIRTH 場景每幀約 6 次，原本每次全停。
// X64ARM_PARALLEL_ETW_ENABLED=0 交回協調者（x64）。
bool etw_enabled_worker_service(std::string_view symbol) noexcept {
    static const bool enabled=[] {const auto* value=std::getenv("X64ARM_PARALLEL_ETW_ENABLED");return !value || std::string_view(value)!="0";}();
    return enabled && (symbol=="EventEnabled" || symbol=="EventProviderEnabled");
}
bool process_query_worker_service(std::string_view symbol) noexcept {
    static const bool enabled=[] {const auto* value=std::getenv("X64ARM_PARALLEL_PROCESS_QUERIES");return !value || std::string_view(value)!="0";}();
    return enabled && (symbol=="GetCurrentProcessId" || symbol=="GetProcessHeap" || symbol=="GetModuleHandleW" || symbol=="GetModuleHandleA" ||
        symbol=="IsProcessorFeaturePresent" || symbol=="GetSystemInfo" || symbol=="GetNativeSystemInfo" ||
        symbol=="GetSystemTimeAsFileTime" || symbol=="GetSystemTimePreciseAsFileTime");
}
bool parallel_tick_clock_enabled() noexcept {
    static const bool enabled=[] {const auto* value=std::getenv("X64ARM_PARALLEL_TICK_CLOCK");return !value || std::string_view(value)!="0";}();
    return enabled;
}
// 同一組執行緒內服務共用 Win32 stdcall 框架；配置擴充、回呼、等待與映射
// 仍交回協調者。Win64 沿用暫存器 ABI，不因擴充 Win32 改變原有資格。
static bool crt_memory_x86_worker_enabled() noexcept {
    static const bool enabled=[] {const auto* value=std::getenv("X64ARM_PARALLEL_CRT_MEMORY_X86");return !value || std::string_view(value)!="0";}();
    return enabled;
}
constexpr bool performance_clock_service(std::string_view symbol) noexcept {
    return symbol=="QueryPerformanceCounter" || symbol=="QueryPerformanceFrequency";
}
std::optional<unsigned> context_service_arguments(std::string_view symbol) noexcept {
    if(performance_clock_service(symbol))return 1;
    if(symbol=="HeapAlloc" || symbol=="HeapFree" || symbol=="HeapSize")return 3;
    // Win32 CRT 的 malloc／free（cdecl，一個引數）：與 HeapAlloc／HeapFree 共用 process heap 的級距串列，見 invoke_parallel_service_impl。
    if(symbol=="malloc" || symbol=="free")return 1;
    // Win32 CRT 的 realloc（cdecl，兩個引數：區塊、大小），見 invoke_parallel_service_impl 的級距串列路徑。
    if(symbol=="realloc")return 2;
    // CRT 的 memcpy／memmove／memset（cdecl：返回時不彈出引數，見 invoke_parallel_service_impl 的收尾）。
    if(symbol=="memcpy" || symbol=="memmove" || symbol=="memset")return 3;
    // __RTDynamicCast（cdecl，五個引數）：前三個走共用引數槽，目標型別與 isReference 由服務本身讀取。
    if(symbol=="__RTDynamicCast")return 3;
    // __RTCastToVoid（cdecl，一個引數：物件）。
    if(symbol=="__RTCastToVoid")return 1;
    // _setjmp3（cdecl、可變引數）：緩衝區與額外引數個數走共用引數槽，其餘由服務本身讀取。
    if(symbol=="_setjmp3")return 2;
    // std::locale::id::operator size_t（Win32 thiscall，this 在 ECX）：id 已指派時只讀回；尚未指派交回協調者加鎖指派。
    if(symbol=="??Bid@locale@std@@QAEIXZ")return 0;
    if(process_query_worker_service(symbol))return symbol=="GetCurrentProcessId" || symbol=="GetProcessHeap"?0U:1U;
    if(memory_probe_worker_service(symbol))return symbol=="IsBadCodePtr"?1U:2U;
    if(symbol=="GetLastError" || symbol=="GetCurrentThreadId" || symbol=="SwitchToThread" || tick_clock_service(symbol) || crt_clock_service(symbol) || msvcp_clock_service(symbol))return 0;
    if(symbol=="TlsSetValue" || symbol=="FlsSetValue" || symbol=="WaitForSingleObject" || procedure_address_worker_service(symbol))return 2;
    if(symbol=="WaitForSingleObjectEx")return 3;
    // Sleep 只在 worker 處理 0 毫秒（與 SwitchToThread 同一讓出判斷）；非零的計時睡眠交回協調者。
    if(symbol=="Sleep")return 1;
    if(symbol=="ReleaseMutex")return 1;
    if(symbol=="InitializeSRWLock" || symbol=="InitializeConditionVariable")return 1;
    if(symbol=="InitializeCriticalSection" || symbol=="DeleteCriticalSection")return 1;
    if(symbol=="InitializeCriticalSectionAndSpinCount" || symbol=="SetCriticalSectionSpinCount")return 2;
    if(symbol=="InitializeCriticalSectionEx")return 3;
    if(symbol=="SetLastError" || symbol=="TlsGetValue" || symbol=="TlsGetValue2" ||
       symbol=="FlsGetValue" || symbol=="FlsGetValue2" ||
       symbol=="EnterCriticalSection" || symbol=="TryEnterCriticalSection" || symbol=="LeaveCriticalSection" ||
       symbol=="WakeConditionVariable" || symbol=="WakeAllConditionVariable" ||
       symbol=="WakeByAddressSingle" || symbol=="WakeByAddressAll" || srw_service(symbol) || parallel_event_service(symbol))return 1;
    return std::nullopt;
}
// 持有者在其他 worker 上執行時，短暫等待通常比進協調者排隊便宜（Windows SRW 亦先自旋）；
// 自旋上限內仍未釋放就交回協調者，不讓等待者佔住 worker。
// 上限 8192 圈（約 20～30 µs）：兩條忙碌執行緒互搶同一把短持有的鎖時，排隊一次要兩趟協調者往返
//（取得排隊＋釋放喚醒），比多等幾微秒貴得多。X64ARM_PARALLEL_SRW_LONG_SPIN=0 回到 512 圈（約 1～2 µs）作對照。
inline unsigned srw_spin_rounds() noexcept {
    static const unsigned value=[] {const auto* setting=std::getenv("X64ARM_PARALLEL_SRW_LONG_SPIN");return setting && std::string_view(setting)=="0"?512U:8192U;}();
    return value;
}
// 自旋等 SRW 鎖時讓出映射讀鎖：持鎖者可能正等協調者完成服務（例如持鎖呼叫 Map），協調者要取寫鎖就得先等自旋者離開，
// 等鎖的人反而擋住持鎖的人。自旋滿這個圈數（每圈約 3 ns）後看到寫者在等，就放開讀鎖，寫者完成後重新核對指標再繼續；
// 太早讓出時，原本等幾微秒就到手的短持有鎖反而要等寫者做完。臨界區段與 _Mtx_lock 不讓出：協調者會趁機把等待者排進佇列，
// worker 之間的直接交接因此中斷，反而慢得多。X64ARM_PARALLEL_SPIN_YIELD_WRITER=0 關閉，其他數值指定圈數。
inline unsigned spin_yield_writer_after() noexcept {
    static const unsigned value=[]() -> unsigned {
        const auto* setting=std::getenv("X64ARM_PARALLEL_SPIN_YIELD_WRITER");
        if(!setting)return 512;
        const auto rounds=std::strtoul(setting,nullptr,10);
        return rounds?static_cast<unsigned>(std::min(rounds,1UL<<20)):std::numeric_limits<unsigned>::max();
    }();
    return value;
}
// worker 上本程序互斥鎖的無競爭取得／釋放（X64ARM_WORKER_LOCAL_MUTEX=0 關閉，回到每次交回協調者）。
inline bool worker_local_mutex_enabled() noexcept {
    static const bool enabled=[] {const auto* value=std::getenv("X64ARM_WORKER_LOCAL_MUTEX");return !value || std::string_view(value)!="0";}();
    return enabled;
}
inline void spin_pause() noexcept {
#if defined(__aarch64__)
    __builtin_arm_yield();
#endif
}
}
}
namespace x64arm::detail {
const WindowsServiceDescriptor* runtime_stub_descriptor(GuestAddress stub_base,GuestAddress address) noexcept;
bool x86_single_slot_switch() noexcept; // windows_threads.cpp：x86 阻塞時是否單槽換手
// windows_threads.cpp：vCPU 取樣器（X64ARM_TRACE_VCPU_SAMPLES）的登錄。
const char* vcpu_sample_path() noexcept;
void vcpu_sample_register(unsigned processor,int slot0) noexcept; void vcpu_sample_memory(const std::uintptr_t*) noexcept;
std::size_t stub_service_count() noexcept;
std::size_t stub_service_index(GuestAddress stub_base,GuestAddress address) noexcept;
std::string_view stub_service_symbol(GuestAddress stub_base,GuestAddress address) noexcept;
// 競爭的 EnterCriticalSection 一律登記排隊並讓出 vCPU，不再佔著 slot 原地等持有者的進度；持有者正在其他 vCPU 上執行時
// 只先自旋一小段（上限同 SRW）。被喚醒者輪到執行時鎖已是自己的（交接），不會空轉。X64ARM_WORKER_CRITICAL_QUEUE=0 恢復原地等待。
bool worker_critical_queue() noexcept {
    static const bool enabled=[] {const auto* value=std::getenv("X64ARM_WORKER_CRITICAL_QUEUE");return !value || std::string_view(value)!="0";}();
    return enabled;
}
bool worker_critical_object_waits() noexcept {
#ifdef X64ARM_HOST_SERVICES_PARALLEL_SERVICE
    return worker_critical_queue() || use_object_wait_for_worker_retry<ResidentServiceProgress>();
#else
    return false;
#endif
}
// GuestMemory 的區域表（std::vector）讀取不加鎖；協調者在其他 worker 繼續執行時本地完成虛擬記憶體服務會插入／刪除
// 區域，worker 上的服務（native_window、load／store）同時查表即可能讀到重新配置中的陣列，把客體資料寫到錯誤位置
// （DQ3 強制平行在 13～16 秒崩潰；停用本地映射服務即不再發生）。worker 服務持共享鎖，本地映射服務持獨占鎖。
ParallelMappingLock& parallel_mapping_mutex() noexcept {static ParallelMappingLock lock;return lock;}
std::shared_lock<ParallelMappingLock>*& d3d11_worker_mapping_guard() noexcept {thread_local std::shared_lock<ParallelMappingLock>* value{};return value;}
D3D9WorkerRelease& d3d9_worker_release() noexcept {thread_local D3D9WorkerRelease value{};return value;}
// worker 分派已對這次 D3D9 呼叫做過 d3d9_redundant_state：invoke_d3d9 開頭不重做（讀取後清除）。
bool& d3d9_front_checked() noexcept {thread_local bool value{};return value;}
}
namespace x64arm {
// CRT memcpy／memmove／memset 只讀寫呼叫者傳入的客體範圍：較長的複製在單核時於常駐框架內執行，平行時若交回協調者，
// 每次都要停住全體 worker（DQ3 強制平行 60 秒內 193 萬次 memcpy 全停，遊戲停在第 1 幀）。worker 上以原生視窗
// 驗證整段範圍後直接處理；跨映射、COW、可執行頁或覆蓋返回槽時交回協調者。X64ARM_PARALLEL_CRT_MEMORY=0 關閉（x64）。
bool crt_memory_worker_service(std::string_view symbol) noexcept {
    static const bool enabled=[] {const auto* value=std::getenv("X64ARM_PARALLEL_CRT_MEMORY");return !value || std::string_view(value)!="0";}();
    return enabled && (symbol=="memcpy" || symbol=="memmove" || symbol=="memset" ||
                       symbol=="memcpy_s" || symbol=="memmove_s" || symbol=="wmemcpy_s" || symbol=="wmemmove_s");
}
// 窄字串和寬字串共用來源掃描、完整目的檢查與補零。未能借用時保留窄字串既有的分段複製，
// 其餘在寫入前交回協調者，沿用完整服務的故障、寫入時複製及可執行頁處理。
// X64ARM_PARALLEL_CRT_STRING_COPY=0 關閉（x64）。
bool crt_string_copy_worker_service(std::string_view symbol) noexcept {
    static const bool enabled=[] {const auto* value=std::getenv("X64ARM_PARALLEL_CRT_STRING_COPY");return !value || std::string_view(value)!="0";}();
    return enabled && (symbol=="strcpy" || symbol=="strncpy" ||
        ((symbol=="wcscpy" || symbol=="wcsncpy") && detail::native_crt_string_copy_enabled()));
}
// CRT 唯讀的寬字串搜尋／比較、記憶體比較與浮點分類：只讀參數與客體記憶體，不寫 errno、LastError 或其他程序狀態，也不配置。
// worker 上直接呼叫同一 provider（invoke_runtime）；無效指標或字串超過上限等故障一律交回協調者完整重做，
// 返回前沒有任何副作用，可安全重放。DQ3 強制平行每秒數千次，原本每次都讓全體 worker 靜止。
// X64ARM_PARALLEL_CRT_PURE=0 關閉。
// user32 的 RECT 運算（SetRect、CopyRect、IntersectRect 等）：只讀寫參數指向的四個 LONG，不碰視窗或 GUI 狀態。原本交回協調者，
// x86 下還要全停：FINAL FANTASY XIII 主執行緒每幀約 9 次 SetRect，每次全停約 0.7 ms（2 vCPU 時等另一個 worker 到可停點）。
// 空指標（要設 LastError）、寫入時複製頁與故障一律交回協調者，worker 上沒有副作用前不寫入。X64ARM_PARALLEL_USER32_RECT=0 關閉。
// CNG 雜湊家族（bcrypt.dll 的 GetProperty／CreateHash／DuplicateHash／HashData／FinishHash／DestroyHash／Hash／CloseAlgorithmProvider）：
// 純宿主運算加上 handle 表，worker 上直接完成（cng_hash_worker_call，與協調者共用狀態與語義）。Forza Horizon 6 的保護層每秒
// 數千次 Open→GetProperty→CreateHash→HashData→FinishHash→DestroyHash→Close，原本每次都全停（約 34 萬次、45 秒）。
// X64ARM_PARALLEL_CNG_HASH=0 關閉（x64）。
bool cng_hash_worker_enabled() noexcept {
    static const bool enabled=[] {const auto* value=std::getenv("X64ARM_PARALLEL_CNG_HASH");return !value || std::string_view(value)!="0";}();
    return enabled;
}
bool user32_rect_worker_service(const WindowsServiceDescriptor& descriptor) noexcept {
    static const bool enabled=[] {const auto* value=std::getenv("X64ARM_PARALLEL_USER32_RECT");return !value || std::string_view(value)!="0";}();
    static constexpr std::string_view names[]{"SetRect","SetRectEmpty","CopyRect","EqualRect","IsRectEmpty","IntersectRect","UnionRect","InflateRect","OffsetRect"};
    return enabled && descriptor.family=="user32.dll" && std::find(std::begin(names),std::end(names),descriptor.symbol)!=std::end(names);
}
// kernel32 的檔案時間換算：純計算，換算與協調者共用 filetime_calendar.hpp。worker 只處理成功的情況；無效日期（要設 LastError 87）、
// 記憶體故障或寫入時複製頁交回協調者。FH6 按 Continue 後的停幀段，關鍵執行緒每秒約 2500 次 SystemTimeToFileTime、800 次
// FileTimeToSystemTime，原本每次往返協調者約 6～9 µs。X64ARM_PARALLEL_FILETIME=0 關閉。
bool kernel32_filetime_worker_service(const WindowsServiceDescriptor& descriptor) noexcept {
    static const bool enabled=[] {const auto* value=std::getenv("X64ARM_PARALLEL_FILETIME");return !value || std::string_view(value)!="0";}();
    static constexpr std::string_view names[]{"SystemTimeToFileTime","FileTimeToSystemTime","CompareFileTime","FileTimeToDosDateTime","DosDateTimeToFileTime"};
    return enabled && descriptor.family=="kernel32.dll" && std::find(std::begin(names),std::end(names),descriptor.symbol)!=std::end(names);
}
// kernel32 的 WideCharToMultiByte／MultiByteToWideChar（x64）：換算與協調者共用 convert_nls_string（nls_conversion.hpp），只讀來源字串與
// 行程碼頁；worker 只處理成功且緩衝足夠的情況，錯誤（要設 LastError）、緩衝不足、記憶體故障與不可直接寫入的輸出（寫入時複製、
// 可執行頁等）在寫入前交回協調者重做。《Forza Horizon 6》公路串流時主執行緒在長幀內每幀約 30～66 次，原本每次往返協調者約 52 µs
// 並失去 vCPU 重新排隊。X64ARM_PARALLEL_NLS_CONVERSION=0 關閉。
bool kernel32_nls_worker_service(const WindowsServiceDescriptor& descriptor) noexcept {
    static const bool enabled=[] {const auto* value=std::getenv("X64ARM_PARALLEL_NLS_CONVERSION");return (!value || std::string_view(value)!="0") && !std::getenv("X64ARM_TRACE_MBTOWC");}();
    return enabled && descriptor.family=="kernel32.dll" && (descriptor.symbol=="WideCharToMultiByte" || descriptor.symbol=="MultiByteToWideChar");
}
// CRT 浮點狀態查詢／清除（x64）：只讀寫呼叫者 MXCSR 的例外旗標，沒有 errno 或輸出指標；與 _controlfp 的 worker 路徑相同交給原數學 provider。
// FH6 載入段每秒約 430 次 _clearfp，原本每次全停（約 70 µs，其他 slot 每秒損失約 50 ms）。_statusfp2 有輸出指標，留在協調者。
// X64ARM_PARALLEL_FP_STATUS=0 關閉。
bool crt_fp_status_worker_service(const WindowsServiceDescriptor& descriptor) noexcept {
    static const bool enabled=[] {const auto* value=std::getenv("X64ARM_PARALLEL_FP_STATUS");return !value || std::string_view(value)!="0";}();
    static constexpr std::string_view names[]{"_clear87","_clearfp","_status87","_statusfp","fetestexcept","feclearexcept"};
    return enabled && descriptor.family=="crt" && std::find(std::begin(names),std::end(names),descriptor.symbol)!=std::end(names);
}
// CRT 的字串掃描（sscanf／swscanf 與 __stdio_common_vsscanf 家族，x64）：沿用協調者的掃描流程，以 crt_scan_worker::Context
// 改用呼叫執行緒的 errno 格位與已選定的 locale；無效參數、寫入時複製頁與沒有 errno 格位時交回協調者重做。FH6 載入段每秒約
// 2800 次 __stdio_common_vsscanf，原本每次往返協調者約 8 µs。X64ARM_PARALLEL_CRT_SCAN=0 關閉。
bool crt_scan_worker_service(const WindowsServiceDescriptor& descriptor) noexcept {
    static const bool enabled=[] {const auto* value=std::getenv("X64ARM_PARALLEL_CRT_SCAN");return !value || std::string_view(value)!="0";}();
    return enabled && descriptor.family=="crt" && crt_scan_worker::string_symbol(descriptor.symbol);
}
// 呼叫端持有映射讀鎖。先證明終止字元和全部寫入都在單頁視窗內，失敗一律在改寫前交回。
template<class Unit>
bool map_crt_case_window(GuestMemory& memory,std::uint64_t buffer,std::uint64_t capacity,
                         std::uint64_t sp,unsigned slot,bool upper,const std::array<std::uint8_t,256>* mapping) noexcept {
    const auto input=memory.native_window(GuestAddress{buffer},1);
    if(!input.data)return false;
    constexpr auto width=sizeof(Unit);
    const auto limit=std::min<std::uint64_t>(capacity,input.after/width);
    const auto read=[&](std::size_t i){Unit c;std::memcpy(&c,input.data+i*width,width);return c;};
    const auto first=static_cast<unsigned>(upper?'a':'A');
    const auto convert=[&](Unit c){return static_cast<Unit>(static_cast<unsigned>(c)-first<26U?c^32U:c);};
    std::size_t count=0;
    std::size_t first_change=limit;
    for(;count<limit;++count){
        const auto c=read(count);
        if(!c)break;
        const auto out=convert(c);
        if(mapping && (c>=0x80 || (*mapping)[c]!=out))return false;
        if(out!=c && first_change==limit)first_change=count;
    }
    if(count==limit)return false;
    if(first_change==limit && !mapping)return true;
    // C locale 只寫有改動的字元。具名 locale 依完整路徑連同結尾 NUL 寫回。
    const auto bytes=(count+(mapping?1U:0U))*width;
    if(buffer>UINT64_MAX-bytes || sp>UINT64_MAX-slot || (buffer<sp+slot && buffer+bytes>sp))return false;
    const auto output=memory.native_window(GuestAddress{buffer},2);
    if(!output.data || output.after<bytes)return false;
    for(std::size_t i=mapping?0:first_change;i<count;++i){
        const auto c=read(i),out=convert(c);
        if(mapping || out!=c)std::memcpy(output.data+i*width,&out,width);
    }
    if(mapping)std::memset(output.data+count*width,0,width);
    return true;
}

// 字元及窄／寬字串家族只讀取既有 locale。協調者在獨占映射或全停時建立或替換物件。
// X64ARM_PARALLEL_CRT_CHARACTER=0 關閉。
bool crt_case_string_symbol(std::string_view symbol) noexcept {
    if(symbol.ends_with("_l"))symbol.remove_suffix(2);
    if(symbol.ends_with("_s"))symbol.remove_suffix(2);
    return symbol=="_strlwr" || symbol=="_strupr" || symbol=="_wcslwr" || symbol=="_wcsupr";
}
bool crt_character_worker_service(const WindowsServiceDescriptor& descriptor) noexcept {
    static const bool enabled=[] {const auto* value=std::getenv("X64ARM_PARALLEL_CRT_CHARACTER");return !value || std::string_view(value)!="0";}();
    if(!enabled || descriptor.family!="crt")return false;
    return (crt_character_requested() && crt_character_operation(descriptor)) || crt_case_string_symbol(descriptor.symbol);
}
bool crt_pure_worker_service(const WindowsServiceDescriptor& descriptor) noexcept {
    static const bool enabled=[] {const auto* value=std::getenv("X64ARM_PARALLEL_CRT_PURE");return !value || std::string_view(value)!="0";}();
    static constexpr std::string_view names[]{"wcsstr","wcschr","wcsrchr","wcscmp","wcsncmp","_finite","_isnan","memcmp",
        // 窄字串同一性質（33 號遠征隊 strstr 200 秒約 3 千次）；超過上限與無效指標同樣交回協調者回報。
        "strstr","strchr","strrchr","strlen","strcmp","strncmp","strnlen","wcslen","wcsnlen","memchr",
        // 不分大小寫比較（C locale）：同樣只讀；空指標要寫 errno 並可能呼叫無效參數處理常式，worker 入口先核對、有空指標就交回協調者。
        //《古墓奇兵：暗影》Benchmark 每秒約 40 次 _wcsnicmp 原本每次全停。
        "_strnicmp","_stricmp","_strcmpi","_wcsicmp","_wcsnicmp"};
    return enabled && descriptor.family=="crt" && std::find(std::begin(names),std::end(names),descriptor.symbol)!=std::end(names);
}
// CRT rand／srand 與帶輸出指標的 modf 家族：不寫 errno、LastError，也不配置，原本每次都要交回協調者取獨占鎖（33 號遠征隊每幀 rand 約 180 次、
// modff 約 9 次，取鎖時所有 worker 服務都要等）。亂數使用本執行緒的 TEB 格位；寫入時複製頁由協調者處理。
// X64ARM_PARALLEL_CRT_COMPUTE=0 關閉；亂數診斷開啟時留在原路徑才記得到。
bool crt_random_worker_service(const WindowsServiceDescriptor& descriptor) noexcept {
    static const bool enabled=[] {const auto* value=std::getenv("X64ARM_PARALLEL_CRT_COMPUTE");return (!value || std::string_view(value)!="0") && !std::getenv("X64ARM_CRT_RANDOM_DIAGNOSTIC");}();
    return enabled && (descriptor.symbol=="rand" || descriptor.symbol=="srand") &&
        (descriptor.family=="crt" || crt_token::provider(descriptor.family));
}
// Win32 CRT x87 暫存器 ABI：floor／ceil（堆疊參數、ST0 回傳）、_CI*（ST0／ST1 進、ST0 出）與 _ftol*（ST0 進、EAX／EDX 出）。
// x87 狀態在 worker 的 GuestState；errno 寫入呼叫執行緒自己的格位，與協調者共用同一數學實作。Win64 已由核心純量入口處理。
//《Tomb Raider》2013 每秒約 4 萬次 floor、1.8 萬次 _CIatan2，原本每次都經協調者往返。X64ARM_PARALLEL_CRT_X87=0 關閉。
bool crt_x87_worker_service(const WindowsServiceDescriptor& descriptor) noexcept {
    static const bool enabled=[] {const auto* value=std::getenv("X64ARM_PARALLEL_CRT_X87");return !value || std::string_view(value)!="0";}();
    if(!enabled || descriptor.family!="crt")return false;
    const auto symbol=descriptor.symbol;
    if(symbol.starts_with("_CI") || symbol=="_ftol" || symbol=="_ftol2" || symbol=="_ftol2_sse")return true;
    return scalar_math_requested() && (symbol=="floor" || symbol=="ceil" || symbol=="floorf" || symbol=="ceilf");
}
bool parallel_sleep_zero_enabled() noexcept {
    static const bool enabled=[] {const auto* value=std::getenv("X64ARM_PARALLEL_SLEEP_ZERO");return !value || std::string_view(value)!="0";}();
    return enabled;
}
bool crt_split_worker_service(const WindowsServiceDescriptor& descriptor) noexcept {
    static const bool enabled=[] {const auto* value=std::getenv("X64ARM_PARALLEL_CRT_COMPUTE");return !value || std::string_view(value)!="0";}();
    return enabled && descriptor.family=="crt" && (descriptor.symbol=="modff" || descriptor.symbol=="modf");
}
bool crt_file_worker_service(const WindowsServiceDescriptor& descriptor) noexcept {
    static const bool enabled=[] {
        const auto* value=std::getenv("X64ARM_PARALLEL_CRT_FILE_READ");
        return !value || std::string_view(value)!="0";
    }();
    return enabled && descriptor.family=="crt" &&
           (descriptor.symbol=="fread" || descriptor.symbol=="fseek" || descriptor.symbol=="_fseeki64");
}
// 共用映射鎖下不得私有化頁面。已知輸出位置的查詢只檢查實際輸出，其餘方法保留逐參數
// 核對 4 KiB 首尾頁的保守路徑。讀參數故障或遇到寫入時複製頁時交回協調者。
bool graphics_worker_outputs_private(const GuestState& state,GuestMemory& memory,const WindowsServiceDescriptor& descriptor) noexcept {
    const auto symbol=descriptor.symbol;
    if(symbol.find("Get")==std::string_view::npos && !symbol.starts_with("Check") && !symbol.starts_with("Create") && symbol!="Map" && symbol!="FinishCommandList" && symbol!="SwapDeviceContextState")return true;
    try{
        // COM 的 this 亦由 WindowsCall 依 Win32 stdcall／Win64 暫存器與堆疊 ABI 取得。
        const WindowsCall arg(state,memory,descriptor);
        const auto address_mask=memory.execution_mode()==ExecutionMode::X86?UINT64_C(0xffffffff):UINT64_MAX;
        if(descriptor.family=="internal-d3d11"){
            // GetDataSize 與 GetEvictionPriority 直接從回傳暫存器傳值。
            if(symbol=="GetDataSize" || symbol=="GetEvictionPriority")return true;
            constexpr auto page=GuestMemory::guest_page_size;
            const auto output=[&](std::uint64_t address,std::uint32_t bytes){
                if(!address)return true;
                if(!bytes || bytes>page || address>address_mask-(bytes-1))return false;
                const auto last=address+(bytes-1);
                return !memory.is_copy_on_write(GuestAddress{address}) &&
                    (address/page==last/page || !memory.is_copy_on_write(GuestAddress{last}));
            };
            if(symbol=="GetData"){
                // this 和查詢物件只供查找。僅結果就緒且大小相符才寫入 pData，
                // 輪詢可傳空指標。保留 dwFlags 的堆疊讀取故障檢查。
                (void)arg(4);
                return output(arg(2),static_cast<std::uint32_t>(arg(3)));
            }
            if(symbol=="ResourceGetType")return output(arg(1),4);
            if(symbol=="GraphicsGetDesc" || symbol=="BufferGetDesc" || symbol=="TextureGetDesc" ||
               symbol=="Texture1DGetDesc" || symbol=="Texture3DGetDesc" || symbol=="Texture2DGetDesc1")
                return output(arg(1),page);
        }
        for(unsigned i=0;i<descriptor.arguments;++i){
            const auto value=arg(i);
            if(value<0x10000)continue;
            if(value>address_mask-4095)return false;
            if(memory.is_copy_on_write(GuestAddress{value}) || memory.is_copy_on_write(GuestAddress{value+4095}))return false;
        }
    }catch(...){return false;}
    return true;
}
// Vulkan 熱點呼叫（命令錄製、描述元集更新、命令緩衝開始／結束／重設、提交、fence／event 狀態）：只經轉換層讀客體參數、
// 呼叫宿主 MoltenVK，不寫客體記憶體、不改橋接層表格（裝置、記憶體映射、surface 等都在協調者建立）、不阻塞、不啟動回呼；
// Vulkan 規範要求應用程式自行同步同一物件，MoltenVK 依此可並行。原本每次都經協調者全停（Steel Nomad 每秒約 12 萬次，
// 2 vCPU 時兩顆都滿、4 vCPU 反而更慢）。x86 的可分派 handle 要查改表格，留在協調者。X64ARM_WORKER_VULKAN=0 關閉。
namespace detail {
bool worker_cfg_enabled() noexcept {static const bool value=[] {const auto* setting=std::getenv("X64ARM_WORKER_CFG_DISPATCH");return !setting || std::string_view(setting)!="0";}();return value;}
// worker 本地的 #UD／VEH 派送、其返回入口與 NtContinue（vectored_fast_frame.hpp）。原本每次例外要在協調者獨占映射鎖下往返約 3 次，
// 全程序例外吞吐量固定在每秒 6～9 萬次、不隨執行緒數增加（Forza Horizon 6 保護層以 #UD＋VEH＋直接 syscall NtContinue 驅動控制流程，
// 因此慢到觸發自身的時序檢查，其他執行緒也一直等這把鎖）。X64ARM_WORKER_VECTORED_EXCEPTIONS=0 關閉；例外診斷開啟時一律走原路徑。
bool worker_vectored_enabled() noexcept {
    static const bool value=[] {
        const auto* setting=std::getenv("X64ARM_WORKER_VECTORED_EXCEPTIONS");if(setting && std::string_view(setting)=="0")return false;
        for(const char* name:{"X64ARM_TRACE_FAULTS","X64ARM_TRACE_CPU_FAULTS","X64ARM_TRACE_EXCEPTION_STACK","X64ARM_TRACE_FAULT_MEMORY","X64ARM_TRACE_HANDLER_RESUME"})
            if(std::getenv(name))return false;
        return true;
    }();
    return value;
}
// worker 本地的 SEH 派送（seh_fast_frame.hpp）：沒有向量處理常式的 #UD 由 worker 沿 .pdata 找第一個語言處理常式並直接呼叫。
// Forza Horizon 6 保護層以 #UD＋SEH 處理常式＋直接 syscall NtContinue 驅動控制流程（每次例外原本經協調者完整派送約 3 次往返）。
// 依附 worker_vectored_enabled 的總開關，X64ARM_WORKER_SEH_EXCEPTIONS=0 單獨關閉。
bool worker_seh_enabled() noexcept {
    static const bool value=[] {const auto* setting=std::getenv("X64ARM_WORKER_SEH_EXCEPTIONS");return worker_vectored_enabled() && (!setting || std::string_view(setting)!="0");}();
    return value;
}
// 派送器被客體攔截時由 worker 建立例外框架並轉入匯出樁（vectored_fast::enter_dispatcher）。依附總開關，
// X64ARM_WORKER_DISPATCHER_ENTRY=0 單獨關閉（改回協調者 begin_exception＋enter_user_exception）。
bool worker_dispatcher_entry_enabled() noexcept {
    static const bool value=[] {const auto* setting=std::getenv("X64ARM_WORKER_DISPATCHER_ENTRY");return worker_vectored_enabled() && (!setting || std::string_view(setting)!="0");}();
    return value;
}
// worker 本地的直接 syscall 框架（進入與返回）：版面與 dispatch_system_call／finish_system_call 的 x64 路徑相同（使用者堆疊的返回位址格
// 暫放 callbacks+0xe0、框架記在該執行緒的 system_calls），中間的 NT 服務照一般服務規則在 worker 或協調者完成。原本每次直接 syscall
// 的進入與返回各要在協調者獨占映射鎖下往返一次（Forza Horizon 6 Continue 後每 120 秒約 156 萬次）。偵錯器、instrumentation callback、
// syscall 追蹤與巢狀框架交回協調者。依附 worker_vectored_enabled 的總開關，X64ARM_WORKER_SYSCALL_FRAME=0 單獨關閉。
bool worker_syscall_frame_enabled() noexcept {
    static const bool value=[] {
        const auto* setting=std::getenv("X64ARM_WORKER_SYSCALL_FRAME");if(setting && std::string_view(setting)=="0")return false;
        const auto* trace=std::getenv("X64ARM_TRACE_SYSCALL");if(trace && *trace && std::string_view(trace)!="0")return false;
        return worker_vectored_enabled() && !std::getenv("X64ARM_TRACE_SYSCALL_COUNTS");
    }();
    return value;
}
// ntdll NtContinue 匯出樁的位址：parallel_service_static 第一次判定該樁時記下（之後 worker 服務以位址比對，不必每次查描述元）。
std::atomic<std::uint64_t>& worker_continue_stub() noexcept {static std::atomic<std::uint64_t> value{0};return value;}
// CloseHandle 在 ntdll!NtClose 被改寫（保護層掛勾）時只是尾跳到掛勾（tail_call_native_bool）：只改這條執行緒的返回位址格與系統呼叫框架，
// 可在 worker 完成；真正的關閉由掛勾內的 NtClose 依自己的資格決定。協調者第一次看到掛勾才記下 CloseHandle 的入口，
// 未掛勾的程式不會走到這條路徑。Forza Horizon 6 行駛中每秒約 490 次，原本每次占協調者狀態鎖約 44 µs。X64ARM_WORKER_CLOSE_TAIL=0 關閉。
std::atomic<std::uint64_t>& worker_close_stub() noexcept {static std::atomic<std::uint64_t> value{0};return value;}
bool worker_close_tail_enabled() noexcept {
    static const bool value=[] {
        for(const auto* name:{"X64ARM_WORKER_CLOSE_TAIL","X64ARM_TAIL_CALL_HOOKED_NATIVE"})
            if(const auto* setting=std::getenv(name);setting && std::string_view(setting)=="0")return false;
        return worker_syscall_frame_enabled();
    }();
    return value;
}
// 診斷：worker 本地例外路徑的結果（本地完成或交回協調者的原因）與進入的陷阱代碼，隨 X64ARM_SERVICE_COUNTS 輸出。
// 只做 relaxed 遞增，不影響語義。
namespace worker_exception_stats {
constexpr const char* outcomes[]={"local_trap","local_return_next","local_return_continue","local_continue","disabled","identity","frames",
    "syscall_table","syscall_other","trap_code","vectors_empty","stack","dispatcher","dispatcher_patched","unwritable","return_inspect",
    "return_frames","return_continue_refused","return_search","return_slot","continue_args","resume_crossing","resume_trace_flags","fault","no_match",
    "vectors_many","continue_handlers_present","local_seh","seh_return_continue","seh_disabled","seh_host_entry","seh_dynamic_table",
    "seh_stack_bounds","seh_unwind","seh_no_handler","seh_host_handler","seh_unwritable","seh_return_inspect","seh_return_frames",
    "seh_return_refused","seh_nested_walk","local_dispatcher_entry","seh_dispatcher_frame","local_syscall_enter","local_syscall_return",
    "syscall_return_refused","local_close_tail","close_not_hooked"};
constexpr std::size_t outcome_count=sizeof(outcomes)/sizeof(outcomes[0]);
std::array<std::atomic<std::uint64_t>,outcome_count>& counts() noexcept {static std::array<std::atomic<std::uint64_t>,outcome_count> value{};return value;}
struct CodeSlot {std::atomic<std::uint64_t> key{0};std::atomic<std::uint64_t> count{0};};
std::array<CodeSlot,16>& codes() noexcept {static std::array<CodeSlot,16> value{};return value;}
}
void worker_exception_outcome(std::size_t outcome) noexcept {
    if(outcome<worker_exception_stats::outcome_count)worker_exception_stats::counts()[outcome].fetch_add(1,std::memory_order_relaxed);
}
void worker_exception_trap(std::uint64_t trap) noexcept {
    const auto key=trap|(UINT64_C(1)<<63); // 0 代表空槽
    for(auto& slot:worker_exception_stats::codes()){
        auto current=slot.key.load(std::memory_order_relaxed);
        if(!current && slot.key.compare_exchange_strong(current,key,std::memory_order_relaxed))current=key;
        if(current==key){slot.count.fetch_add(1,std::memory_order_relaxed);return;}
    }
}
void worker_exception_dump(std::FILE* out) noexcept {
    for(std::size_t n=0;n<worker_exception_stats::outcome_count;++n)
        if(const auto value=worker_exception_stats::counts()[n].load(std::memory_order_relaxed))
            std::fprintf(out,"[service_counts] worker_exception outcome=%s count=%llu\n",worker_exception_stats::outcomes[n],static_cast<unsigned long long>(value));
    for(const auto& slot:worker_exception_stats::codes())
        if(const auto key=slot.key.load(std::memory_order_relaxed))
            std::fprintf(out,"[service_counts] worker_exception trap=%#llx count=%llu\n",static_cast<unsigned long long>(key&~(UINT64_C(1)<<63)),
                static_cast<unsigned long long>(slot.count.load(std::memory_order_relaxed)));
}
}
namespace detail {bool& vulkan_worker_call() noexcept;}
// 物件生命週期呼叫（render pass、framebuffer、image view、buffer、sampler、描述元集配置等）：只讀客體參數、呼叫宿主並把 handle 寫回
// 輸出指標，不動橋接表格與客體映射（x64 的 handle 直接沿用宿主值）。每幀重建 render pass／framebuffer 的程式（Detroit: Become Human
// 提交執行緒每幀約 15 組）原本每次都經協調者往返。輸出指標所在頁須為私有頁（呼叫前核對）。X64ARM_WORKER_VULKAN_LIFECYCLE=0 關閉。
static bool vulkan_worker_lifecycle_symbol(std::string_view symbol) noexcept {
    static const bool enabled=[] {const auto* value=std::getenv("X64ARM_WORKER_VULKAN_LIFECYCLE");return !value || std::string_view(value)!="0";}();
    if(!enabled)return false;
    constexpr std::string_view names[]{"vkCreateRenderPass","vkCreateRenderPass2","vkCreateRenderPass2KHR","vkDestroyRenderPass",
        "vkCreateFramebuffer","vkDestroyFramebuffer","vkAllocateDescriptorSets","vkFreeDescriptorSets","vkGetImageSubresourceLayout",
        "vkCreateImageView","vkDestroyImageView","vkCreateBuffer","vkDestroyBuffer","vkBindBufferMemory","vkGetBufferMemoryRequirements",
        "vkCreateBufferView","vkDestroyBufferView","vkCreateSampler","vkDestroySampler",
        // 影像與查詢：同樣只讀參數、呼叫宿主、把結果寫回輸出指標。Detroit 提交執行緒每幀各約 2 次 CreateImage／DestroyImage／
        // BindImageMemory／GetImageMemoryRequirements／GetQueryPoolResults／GetPhysicalDeviceFormatProperties（合計每秒約 450 次往返）。
        "vkCreateImage","vkDestroyImage","vkBindImageMemory","vkGetImageMemoryRequirements","vkGetQueryPoolResults",
        "vkGetPhysicalDeviceFormatProperties","vkGetPhysicalDeviceMemoryProperties"};
    return std::find(std::begin(names),std::end(names),symbol)!=std::end(names);
}
static bool vulkan_worker_symbol(std::string_view symbol) noexcept {
    static const bool enabled=[] {const auto* value=std::getenv("X64ARM_WORKER_VULKAN");return !value || std::string_view(value)!="0";}();
    if(!enabled || !symbol.starts_with("vk"))return false;
    if(symbol.starts_with("vkCmd"))return true;
    if(vulkan_worker_lifecycle_symbol(symbol))return true;
    // 管線快取的大小查詢只讀一個計數；有輸出緩衝區的取回由 worker 入口交回協調者（可能寫入多頁）。
    if(symbol=="vkGetPipelineCacheData")return vulkan_worker_lifecycle_symbol("vkCreateSampler");
    constexpr std::string_view names[]{"vkUpdateDescriptorSets","vkUpdateDescriptorSetWithTemplate","vkUpdateDescriptorSetWithTemplateKHR",
        "vkBeginCommandBuffer","vkEndCommandBuffer","vkResetCommandBuffer","vkResetCommandPool","vkTrimCommandPool","vkTrimCommandPoolKHR",
        "vkQueueSubmit","vkQueueSubmit2","vkQueueSubmit2KHR","vkGetFenceStatus","vkResetFences","vkGetEventStatus","vkSetEvent","vkResetEvent",
        "vkResetDescriptorPool","vkResetQueryPool","vkResetQueryPoolEXT","vkFlushMappedMemoryRanges","vkInvalidateMappedMemoryRanges",
        // 對映整塊保留：Unmap 不做事、已對映的 Map 只查表（未對映時由 invoke_vulkan 交回協調者）。
        "vkMapMemory","vkUnmapMemory"};
    return std::find(std::begin(names),std::end(names),symbol)!=std::end(names);
}
// D3DX 的向量、矩陣、四元數、平面與色彩運算：只讀輸入、寫入參數指向的固定大小輸出，不寫 errno 也不配置。
// 陣列版本的輸出可跨越多頁，留在協調者；矩陣堆疊是物件。指標參數頁都不得是寫入時複製頁（執行前核對）。
//《緋夜傳奇》標題場景每秒數萬次 D3DXVec3／Vec4Transform 原本每次都經協調者往返。X64ARM_WORKER_D3DX_MATH=0 關閉。
// x86（2026-11-30 起）同樣走 worker：回傳值是指標或無回傳者與 x64 共用同一實作；回傳 FLOAT 的函式在 x86 以 x87 ST(0) 回傳，
// 仍留在協調者（Determinant、Dot、Length、CCW、Fresnel）。Tales of Zestiria 過場每秒約 12 萬次 D3DXVec3／Vec4Transform 等
// 原本每次都經協調者往返，worker 大半時間在等回覆。X64ARM_WORKER_D3DX_MATH_X86=0 只關閉 x86。
static bool d3dx_math_worker_service(const WindowsServiceDescriptor& descriptor,bool x86=false) noexcept {
    static const bool enabled=[] {const auto* value=std::getenv("X64ARM_WORKER_D3DX_MATH");return !value || std::string_view(value)!="0";}();
    static const bool enabled_x86=[] {const auto* value=std::getenv("X64ARM_WORKER_D3DX_MATH_X86");return !value || std::string_view(value)!="0";}();
    if(!enabled || !descriptor.family.starts_with("d3dx9_"))return false;
    const auto symbol=descriptor.symbol;
    if(x86 && (!enabled_x86 || symbol.find("Determinant")!=std::string_view::npos || symbol.find("Dot")!=std::string_view::npos ||
               symbol.find("Length")!=std::string_view::npos || symbol.find("CCW")!=std::string_view::npos || symbol.find("Fresnel")!=std::string_view::npos))return false;
    if(symbol.find("Array")!=std::string_view::npos || symbol.starts_with("D3DXMatrixStack"))return false;
    return symbol.starts_with("D3DXVec") || symbol.starts_with("D3DXMatrix") || symbol.starts_with("D3DXQuaternion") ||
           symbol.starts_with("D3DXPlane") || symbol.starts_with("D3DXColor");
}
// 參數中所有像指標的值（含堆疊參數）起算 4 KiB 的首尾頁都不是寫入時複製頁；讀取參數故障時視為不通過。
static bool worker_pointer_arguments_private(const GuestState& state,GuestMemory& memory,const WindowsServiceDescriptor& descriptor) noexcept {
    try{
        const WindowsCall arg(state,memory,descriptor);
        const auto address_mask=memory.execution_mode()==ExecutionMode::X86?UINT64_C(0xffffffff):UINT64_MAX;
        for(unsigned i=0;i<descriptor.arguments;++i){
            const auto value=arg(i);
            if(value<0x10000)continue;
            if(value>address_mask-4095)return false;
            if(memory.is_copy_on_write(GuestAddress{value}) || memory.is_copy_on_write(GuestAddress{value+4095}))return false;
        }
    }catch(...){return false;}
    return true;
}
// D3D9：協調者本地資格的方法（d3d9_local_eligible：純狀態、綁定、Draw、Begin／EndScene／Clear、換目標、取子表面、
// 表面參考計數與常駐映射緩衝的 Lock／Unlock）改在呼叫執行緒的 worker 上執行，不再排隊等協調者單執行緒。
// 鎖序與 D3D11 worker 相同（映射共用 → 圖形），與協調者的本地／完整路徑（映射獨占）互斥。X64ARM_WORKER_D3D9=0 關閉。
static bool d3d9_worker_enabled() noexcept {
    static const bool enabled=[] {const auto* value=std::getenv("X64ARM_WORKER_D3D9");return !value || std::string_view(value)!="0";}();
    return enabled;
}
// 一般檔案的同步 ReadFile 在 worker 執行（見 file_read_worker），預設開啟：FH6 Continue 後的載入每秒約 2.4 萬次同步 ReadFile
// 原本都經協調者（每次約 21 µs、讀檔執行緒約一半時間在等），改走 worker 後協調式 ReadFile 降到每秒約 30 次，Continue 到
// Campaign 兩輪 165／195 秒（關閉時 7 輪 200～235 秒）。X64ARM_WORKER_READFILE=0 關閉（對照、診斷）。
static bool file_read_worker_enabled() noexcept {
    static const bool enabled=[] {const auto* value=std::getenv("X64ARM_WORKER_READFILE");return !value || std::string_view(value)!="0";}();
    return enabled;
}
// Win32 CRT 的 malloc／free 在 worker 以 process heap 的級距串列完成（X64ARM_X86_CRT_HEAP_WORKER=0 關閉）。
static bool x86_crt_heap_worker_enabled() noexcept {
    static const bool enabled=[] {const auto* value=std::getenv("X64ARM_X86_CRT_HEAP_WORKER");return !value || std::string_view(value)!="0";}();
    return enabled;
}
// Win32 的同步 ReadFile 同樣走 file_read_worker（X64ARM_X86_FILE_READ_WORKER=0 關閉；與上面 x64 的待驗證開關分開）。
static bool x86_file_read_worker_enabled() noexcept {
    static const bool enabled=[] {const auto* value=std::getenv("X64ARM_X86_FILE_READ_WORKER");return !value || std::string_view(value)!="0";}();
    return enabled;
}
// PeekNamedPipe 在 worker 執行（見 pipe_peek_worker）。X64ARM_WORKER_PIPE_PEEK=0 關閉。
// 管線的同步 ReadFile／WriteFile 在 worker 執行（見 pipe_io_worker）。X64ARM_WORKER_PIPE_IO=0 關閉。
static bool pipe_io_worker_enabled() noexcept {
    static const bool enabled=[] {const auto* value=std::getenv("X64ARM_WORKER_PIPE_IO");return !value || std::string_view(value)!="0";}();
    return enabled;
}
// x64 私有 heap 級距配置的 worker 路徑（見 parallel_service_static）。X64ARM_PARALLEL_PRIVATE_HEAP=0 關閉，私有 heap 仍用級距
// 配置但一律經協調者；X64ARM_GUEST_HEAP_PRIVATE=0 連級距配置一起停用。
// 未登錄臨界區段的初始化、自旋次數交換與刪除在 worker 完成（只寫客體欄位、不改登錄表；登錄延到第一次需要宿主介入時，見 windows_threads.cpp
// 的 adopt_critical）。Forza Horizon 6 載入期間每秒約 2900 次 InitializeCriticalSectionEx 與 2000 次 DeleteCriticalSection，
// 原本是協調服務的前兩名。X64ARM_PARALLEL_CS_INIT=0 關閉。
static bool parallel_cs_lifecycle_enabled() noexcept {
    static const bool enabled=[] {const auto* value=std::getenv("X64ARM_PARALLEL_CS_INIT");return !value || std::string_view(value)!="0";}();
    return enabled;
}
static bool cs_lifecycle_service(std::string_view symbol) noexcept {
    return symbol=="InitializeCriticalSection" || symbol=="InitializeCriticalSectionAndSpinCount" ||
           symbol=="InitializeCriticalSectionEx" || symbol=="SetCriticalSectionSpinCount" ||
           symbol=="DeleteCriticalSection";
}
static bool parallel_private_heap_enabled() noexcept {
    static const bool enabled=[] {const auto* value=std::getenv("X64ARM_PARALLEL_PRIVATE_HEAP");return !value || std::string_view(value)!="0";}();
    return enabled;
}
// 診斷（與 X64ARM_TRACE_HEAP_PATHS 同一開關）：worker 上 HeapAlloc／HeapFree／HeapSize 的完成數與各交回原因，每秒輸出一次 heap_worker 行。
// 0 完成、1 設定／旗標／大小、2 x64 程序堆積、3 HeapLock、4 未登錄或未啟用級距、5 狀態頁、6 x64 鎖自旋失敗、7 x86 鎖競爭、
// 8 級距超出串列、9 串列空或不在配置區、10 chunk 標頭、11 區塊／擁有者／級距不符、12 區塊視窗、13 與堆疊重疊、14 串列下一個無效。
struct WorkerHeapTrace {
    bool enabled=std::getenv("X64ARM_TRACE_HEAP_PATHS")!=nullptr;
    std::array<std::atomic<std::uint64_t>,15> reasons{};
    std::atomic<std::int64_t> next{0};
};
static WorkerHeapTrace& worker_heap_trace() noexcept {static WorkerHeapTrace trace;return trace;}
static void note_worker_heap(unsigned reason) noexcept {
    auto& trace=worker_heap_trace();if(!trace.enabled)return;
    trace.reasons[reason].fetch_add(1,std::memory_order_relaxed);
    const auto now=std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
    auto due=trace.next.load(std::memory_order_relaxed);
    if(now<due || !trace.next.compare_exchange_strong(due,now+1000,std::memory_order_relaxed))return;
    if(!due)return;
    std::array<std::uint64_t,15> counts{};
    for(std::size_t n=0;n<counts.size();++n)counts[n]=trace.reasons[n].exchange(0,std::memory_order_relaxed);
    std::fprintf(stderr,"heap_worker done=%llu setup=%llu process=%llu locked=%llu cold=%llu state=%llu spin=%llu contention=%llu class=%llu empty=%llu "
        "header=%llu block=%llu window=%llu stack=%llu next=%llu\n",
        static_cast<unsigned long long>(counts[0]),static_cast<unsigned long long>(counts[1]),static_cast<unsigned long long>(counts[2]),
        static_cast<unsigned long long>(counts[3]),static_cast<unsigned long long>(counts[4]),static_cast<unsigned long long>(counts[5]),
        static_cast<unsigned long long>(counts[6]),static_cast<unsigned long long>(counts[7]),static_cast<unsigned long long>(counts[8]),
        static_cast<unsigned long long>(counts[9]),static_cast<unsigned long long>(counts[10]),static_cast<unsigned long long>(counts[11]),
        static_cast<unsigned long long>(counts[12]),static_cast<unsigned long long>(counts[13]),static_cast<unsigned long long>(counts[14]));
}
static bool pipe_peek_worker_enabled() noexcept {
    static const bool enabled=[] {const auto* value=std::getenv("X64ARM_WORKER_PIPE_PEEK");return !value || std::string_view(value)!="0";}();
    return enabled;
}
// DirectSound 緩衝的音量、聲像、頻率與位置／狀態查詢：實際資格（非主緩衝等）在 worker 執行時核對，不符交回協調者。
// X64ARM_WORKER_DSOUND=0 關閉。
bool xaudio_worker_symbol(const WindowsServiceDescriptor& descriptor) noexcept; // windows_xaudio.cpp
static bool dsound_worker_symbol(const WindowsServiceDescriptor& descriptor) noexcept {
    static const bool enabled=[] {const auto* value=std::getenv("X64ARM_WORKER_DSOUND");return !value || std::string_view(value)!="0";}();
    if(!enabled || descriptor.family!="internal-dsound")return false;
    constexpr std::string_view names[]{"GetCurrentPosition","GetVolume","GetPan","GetFrequency","GetStatus","SetVolume","SetPan","SetFrequency"};
    return std::find(std::begin(names),std::end(names),descriptor.symbol)!=std::end(names);
}
// Vulkan 直通命令的 stub 分類（x64）：0 不是，1～10 見 vulkan_fast_command，11 是 vkUpdateDescriptorSets。stub 位址由固定的服務表決定，
// 第一次查詢時解析一次；之後落在表的位址範圍外只多兩次比較。X64ARM_VULKAN_FAST_COMMANDS=0／X64ARM_VULKAN_FAST_DESCRIPTOR_UPDATE=0 或
// X64ARM_TRACE_VULKAN 時個別停用。
unsigned WindowsServices::vulkan_fast_stub_kind(std::uint64_t rip) const noexcept {
    if(x86_)return 0;
    struct Entry {std::uint64_t address;unsigned kind;};
    static constexpr std::pair<std::string_view,unsigned> names[]={{"vkCmdBindPipeline",1},{"vkCmdBindVertexBuffers",2},{"vkCmdBindIndexBuffer",3},
        {"vkCmdDrawIndexed",4},{"vkCmdDraw",5},{"vkCmdDrawIndexedIndirect",6},{"vkCmdBindDescriptorSets",7},
        {"vkCmdSetStencilCompareMask",8},{"vkCmdSetStencilWriteMask",9},{"vkCmdSetStencilReference",10},{"vkUpdateDescriptorSets",11}};
    static std::array<Entry,std::size(names)> table{};static std::uint64_t lowest=UINT64_MAX,highest=0;
    // 服務入口間距為 16 位元組。只索引已解析的精確位址；若版面不規則就沿用完整表比對。
    static std::array<std::uint8_t,512> kinds{};
    static std::atomic<int> ready{0};static std::mutex table_mutex;
    auto mode=ready.load(std::memory_order_acquire);
    if(!mode){
        const std::lock_guard lock(table_mutex);
        if(ready.load(std::memory_order_relaxed)==0){
            const auto on=[](const char* name){const char* value=std::getenv(name);return !value || std::string_view(value)!="0";};
            const bool tracing=std::getenv("X64ARM_TRACE_VULKAN")!=nullptr;
            const bool commands=!tracing && on("X64ARM_VULKAN_FAST_COMMANDS"),descriptors=!tracing && on("X64ARM_VULKAN_FAST_DESCRIPTOR_UPDATE");
            std::size_t n=0;
            try{
                for(const auto& [name,kind]:names){
                    if(!(kind==11?descriptors:commands))continue;
                    const auto address=resolve_service("vulkan-1.dll",name,false,false).value; // 服務入口，不是客體常式的位址
                    if(!address)continue;
                    table[n++]={address,kind};lowest=std::min(lowest,address);highest=std::max(highest,address);
                }
            }catch(...){n=0;}
            bool dense=n && (highest-lowest)/16<kinds.size();
            for(std::size_t i=0;i<n && dense;++i){
                const auto offset=table[i].address-lowest;
                if(offset%16 || kinds[offset/16])dense=false;
                else kinds[offset/16]=static_cast<std::uint8_t>(table[i].kind);
            }
            ready.store(dense?1:n?2:3,std::memory_order_release);
        }
        mode=ready.load(std::memory_order_acquire);
    }
    if(rip<lowest || rip>highest)return 0;
    if(mode==1){
        const auto offset=rip-lowest;
        return offset%16?0:kinds[offset/16];
    }
    if(mode==2)for(const auto& entry:table)if(entry.address==rip)return entry.kind;
    return 0;
}
bool WindowsServices::parallel_service(GuestAddress address) const noexcept {
    static const bool enabled=[] {const auto* setting=std::getenv("X64ARM_PARALLEL_SERVICES");return !setting || std::string_view(setting)!="0";}();
    if(!enabled || !runtime_.host_clock || !trace_services_.empty() || startup_profile::enabled() || runtime_.forced_exit_code())return false;
    // CFG 檢查／分派的快速表未命中（callbacks+0x60／+0x70）：worker 本地驗證並填表，見 invoke_parallel_service_impl。
    if(!x86_ && detail::worker_cfg_enabled() && (address.value==callback_return_.value+0x60 || address.value==callback_return_.value+0x70))return true;
    if(!x86_ && detail::worker_vectored_enabled() && address.value==callback_return_.value+detail::vectored_fast::return_offset)return true;
    if(!x86_ && detail::worker_seh_enabled() && address.value==callback_return_.value+detail::seh_fast::return_offset)return true;
    if(!x86_ && address.value && address.value==detail::worker_close_stub().load(std::memory_order_relaxed))return true; // NtClose 已掛勾：本地尾跳。
    if(graphics_worker_service(address) || d3d12_worker_service(address))return true; // 指標非空即可在 worker 執行。
    if(d3d11_stream_ && d3d11_stream_worker_stub(address))return true; // Present 排入命令串流，或先等佇列清空再交回協調者。
    if(!x86_ && detail::xaudio_worker_mix_stub(address.value))return true; // XAudio Render：worker 先混音再交回協調者。
    if(!x86_ && detail::xaudio_parameters_stub_address(address.value))return true; // GetEffectParameters：客體 XAPO 由 worker 轉給客體常式。
    if(!x86_ && detail::xaudio_set_parameters_stub_address(address.value))return true; // SetEffectParameters：同上。
    // x64 其餘資格只由 stub 的描述表與固定的環境開關決定：每個 stub 第一次判定後快取，之後只查表
    // （worker 服務每次呼叫入口與核心出口各查一次，原本每次經 name() 與十多次字串比對）。圖形與 D3D12 依裝置狀態，不快取。
    static const std::unique_ptr<std::atomic<std::uint8_t>[]> cache=[] {
        return std::unique_ptr<std::atomic<std::uint8_t>[]>(new std::atomic<std::uint8_t>[detail::stub_service_count()]());
    }();
    const auto index=x86_?SIZE_MAX:detail::stub_service_index(stub_base_,address);
    if(!x86_){
        if(index==SIZE_MAX)return false;
        if(const auto known=cache[index].load(std::memory_order_relaxed))return known==2;
    }
    const auto eligible=parallel_service_static(address);
    if(!x86_)cache[index].store(eligible?2:1,std::memory_order_relaxed);
    return eligible;
}
bool WindowsServices::parallel_service_static(GuestAddress address) const noexcept {
    if(parallel_crt_format_service(address))return true;
    // x86 D3D9 也走 worker（FF XIII 每秒約 18 萬次 Set*／Draw 原本都要往返協調者）；資格與返回彈出量與 x64 共用。
    if(x86_ && d3d9_worker_enabled())if(const auto* runtime=detail::runtime_stub_descriptor(stub_base_,address);runtime && runtime->family=="internal-d3d9")return true;
    if(x86_)if(const auto* runtime=detail::runtime_stub_descriptor(stub_base_,address);runtime && d3dx_math_worker_service(*runtime,true))return true;
    if(!x86_)if(const auto* runtime=detail::runtime_stub_descriptor(stub_base_,address);runtime &&
       (dsound_worker_symbol(*runtime) || xaudio_worker_symbol(*runtime) || d3dx_math_worker_service(*runtime) || (d3d9_worker_enabled() && runtime->family=="internal-d3d9") ||
        (pipe_peek_worker_enabled() && runtime->family=="kernel32.dll" && runtime->symbol=="PeekNamedPipe") ||
        (file_read_prefetch::ring_enabled() && runtime->family=="kernel32.dll" && runtime->symbol=="SubmitIoRing")))return true;
    if(!x86_ && cng_hash_worker_enabled())if(const auto* runtime=detail::runtime_stub_descriptor(stub_base_,address);runtime &&
       runtime->family=="bcrypt.dll" && detail::cng_hash_worker_symbol(runtime->symbol))return true;
    if(!x86_ && detail::worker_vectored_enabled())if(const auto* runtime=detail::runtime_stub_descriptor(stub_base_,address);runtime &&
       runtime->family=="ntdll.dll" && runtime->symbol=="NtContinue"){
        detail::worker_continue_stub().store(address.value,std::memory_order_relaxed);return true;
    }
    if(const auto* runtime=detail::runtime_stub_descriptor(stub_base_,address);runtime &&
       (crt_pure_worker_service(*runtime) || crt_character_worker_service(*runtime) || user32_rect_worker_service(*runtime) || kernel32_filetime_worker_service(*runtime) ||
        (!x86_ && (crt_fp_status_worker_service(*runtime) || crt_scan_worker_service(*runtime))) || (x86_ && crt_x87_worker_service(*runtime)) ||
        (!x86_ && (crt_random_worker_service(*runtime) || crt_split_worker_service(*runtime) || kernel32_nls_worker_service(*runtime) ||
                                                       crt_file_worker_service(*runtime)))))return true;
    // 以下只以名稱判斷：與系統 API 同名的介面方法交回自己的 provider。
    if(detail::stub_method_shadows_system_api(stub_base_,address))return false;
    const auto symbol=name(address);
    if(x86_){
        static const bool win32=[] {const auto* value=std::getenv("X64ARM_X86_PARALLEL_SERVICES");return !value || std::string_view(value)!="0";}();
        if(cs_lifecycle_service(symbol))return win32 && parallel_cs_lifecycle_enabled() && guest_critical_enabled();
        static const bool heap=[] {const auto* value=std::getenv("X64ARM_X86_PARALLEL_HEAP");return !value || std::string_view(value)!="0";}();
        if(symbol=="HeapAlloc" || symbol=="HeapFree" || symbol=="HeapSize")return win32 && heap && guest_heap_chunked_;
        if(symbol=="malloc" || symbol=="free" || symbol=="realloc"){
            const auto* runtime=detail::runtime_stub_descriptor(stub_base_,address);
            // 各版 CRT（msvcr100.dll 等）的 malloc 是同一配置的副本，只有失敗後的 new handler／new mode 各自獨立（交回協調者處理）；
            // 除錯 CRT 的配置名稱另有對應，不在此路徑。
            return win32 && heap && guest_heap_chunked_ && x86_crt_heap_worker_enabled() && runtime &&
                (runtime->family=="crt" || (runtime->family!="msvcrtd.dll" && crt_output_format::allocation_provider(runtime->family)));
        }
        if(tick_clock_service(symbol) || crt_clock_service(symbol))return win32 && parallel_tick_clock_enabled();
        if(msvcp_clock_service(symbol))return false; // Win32 以 EDX:EAX 返回 64 位元值，留在協調者。
        if(symbol=="WaitForSingleObject" || symbol=="WaitForSingleObjectEx")return win32 && parallel_wait_service(symbol);
        if(symbol=="memcpy" || symbol=="memmove" || symbol=="memset")return win32 && crt_memory_x86_worker_enabled() && crt_memory_worker_service(symbol);
        if(symbol=="__RTDynamicCast" || symbol=="__RTCastToVoid")return win32 && rtti_cast_worker_service(symbol);
        // 同步 ReadFile（一般磁碟檔）：與 x64 共用 file_read_worker。素材串流在協調者上每次讀檔數毫秒到數十毫秒，期間全部 worker 停住
        //（Tales of Zestiria 第一次轉動視角時平均 12.8 ms／次，畫面掉到 15 FPS）。X64ARM_X86_FILE_READ_WORKER=0 關閉。
        if(symbol=="ReadFile")return win32 && x86_file_read_worker_enabled();
        return win32 && context_service_arguments(symbol).has_value() && (!srw_service(symbol) || parallel_srw_enabled());
    }
    if(tick_clock_service(symbol) || crt_clock_service(symbol) || msvcp_clock_service(symbol))return parallel_tick_clock_enabled();
    // x64 私有 heap 的級距配置（與 process heap 的 HeapSize）在 worker 以狀態頁鎖完成；process heap 的配置／釋放由客體常式處理，
    // 常式交回的情形（鎖定、大型、串列空）以及尚未啟用級距的 heap 一律交回協調者。資格依符號快取，不可依賴執行期狀態。
    //《Forza Horizon 6》載入期間私有 heap 每秒約 2600 次 HeapAlloc／HeapFree 原本都要往返協調者並取獨占映射鎖。
    // X64ARM_PARALLEL_PRIVATE_HEAP=0 關閉。
    if(symbol=="HeapAlloc" || symbol=="HeapFree" || symbol=="HeapSize")return parallel_private_heap_enabled();
    if(cs_lifecycle_service(symbol))return parallel_cs_lifecycle_enabled() && guest_critical_enabled();
    if(vulkan_worker_symbol(symbol))return true; // 橋接未就緒時 worker 分支交回協調者。
    if(parallel_peek_service(symbol))return true;
    if(parallel_srw_enabled() && (srw_service(symbol) || msvcp_mutex_service(symbol)))return true;
    if(msvcp_streambuf_lock_service(symbol) || msvcp_lockit_worker_service(symbol) || msvcp_ctype_case_worker_service(symbol))return true;
    if(msvcp_once_tail_service(symbol) || msvcp_exception_ptr_worker_service(symbol) || msvcp_thread_id_worker_service(symbol) || type_info_name_worker_service(symbol))return true;
    if(rtti_cast_worker_service(symbol) || key_state_worker_service(symbol) || cursor_info_worker_service(symbol) || process_memory_worker_service(symbol) ||
       procedure_address_worker_service(symbol))return true;
    if(thrd_tail_service(symbol) || parallel_wait_or_signal_service(symbol))return true;
    if(thread_priority_worker_service(symbol) || crt_string_copy_worker_service(symbol) || process_query_worker_service(symbol) ||
       memory_probe_worker_service(symbol) || etw_enabled_worker_service(symbol) || small_state_worker_service(symbol))return true;
    return symbol=="TlsGetValue" || symbol=="TlsGetValue2" || symbol=="TlsSetValue" ||
        symbol=="FlsGetValue" || symbol=="FlsGetValue2" || symbol=="FlsSetValue" ||
        symbol=="InitOnceBeginInitialize" || symbol=="InitOnceExecuteOnce" ||
        symbol=="WakeConditionVariable" || symbol=="WakeAllConditionVariable" || symbol=="SwitchToThread" ||
        ((symbol=="InitializeSRWLock" || symbol=="InitializeConditionVariable") && parallel_sync_init_enabled()) ||
        // Sleep：worker 只處理 0 毫秒（與 SwitchToThread 同一讓出判斷），非零的計時睡眠交回協調者。
        //《緋夜傳奇》主執行緒以 Sleep(0) 輪詢，標題場景每秒數萬次原本都經協調者往返。
        (symbol=="Sleep" && parallel_sleep_zero_enabled()) ||
        (symbol=="ReadFile" && (file_read_worker_enabled() || pipe_io_worker_enabled())) || (symbol=="WriteFile" && pipe_io_worker_enabled()) ||
        symbol=="WakeByAddressSingle" || symbol=="WakeByAddressAll" ||
        symbol=="_control87" || symbol=="_controlfp" ||
        symbol=="GetLastError" || symbol=="SetLastError" || symbol=="GetCurrentThreadId" ||
        performance_clock_service(symbol) ||
        symbol=="EnterCriticalSection" || symbol=="TryEnterCriticalSection" || symbol=="LeaveCriticalSection" ||
        crt_memory_worker_service(symbol);
}

bool WindowsServices::invoke_parallel_service(GuestState& state,GuestMemory& memory) {
    auto progress=ResidentServiceProgress::Completed;
    return invoke_parallel_service_impl(state,memory,progress);
}
#ifdef X64ARM_HOST_SERVICES_RESIDENT_PARALLEL
ResidentServiceProgress WindowsServices::resident_parallel_service(GuestState& state,GuestMemory& memory) {
    return resident_parallel_service(state,memory,{});
}
#ifdef X64ARM_HOST_SERVICES_RESIDENT_ACTIVE_CONTEXTS
ResidentServiceProgress WindowsServices::resident_parallel_service(GuestState& state,GuestMemory& memory,
                                                                   std::span<GuestState* const> active) {
    auto progress=ResidentServiceProgress::Completed;
    if(detail::vcpu_sample_path()){detail::vcpu_sample_register(state.processor_id,-1);detail::vcpu_sample_memory(memory.native_mmu_base_address());}
    // Win64 的 Retry 只用於臨界區段。競爭改登記成真正的物件等待後，其他 API 完成不再推進重試序號。
    if(!x86_ && use_object_wait_for_worker_retry<ResidentServiceProgress>())complete_without_progress(progress);
    if(invoke_parallel_service_impl(state,memory,progress,active) || progress==ResidentServiceProgress::Retry)return progress;
    // 診斷：worker 拒絕（rip 不變）依服務累計，找出每次都要往返協調者的服務與比例。
    if(service_counts_enabled_ && parallel_service(state.rip)){
        std::lock_guard lock(*worker_service_counts_mutex_);++worker_service_counts_[state.rip.value].refused;
    }
    return ResidentServiceProgress::Coordinator;
}
#endif
#endif
bool WindowsServices::invoke_parallel_service_impl(GuestState& state,GuestMemory& memory,ResidentServiceProgress& progress,
                                                  std::span<GuestState* const> active) {
    // worker 身分查找（一般 worker 服務與 worker 本地例外派送共用）；對不到或 TEB 不符時回傳 end()。
    const auto resolve_identity=[&]{
        // worker 身分由交給引擎的 context 決定；客體更動 GS 不得冒用另一執行緒。
        // 在映射讀鎖內沿用 std::map 的穩定位址，避免命中後仍依編號走訪樹。只有插入不會使既有節點失效。
        // 建立失敗回滾、換表或新服務物件都會更換全程序唯一的身分世代，必須先核對才可解參考。
        // 客體執行緒多於 vCPU 時，同一條 worker 輪流執行多個客體執行緒：單一格快取每次換人都要取全域索引鎖
        // （《電馭叛客》重場景每條 vCPU 約 3% 耗在這把鎖的喚醒）。改為依 context 位址直接對映的 16 格。
        // 《緋夜傳奇》約 40 條客體執行緒輪流使用 2 顆 vCPU，16 格直接對映常互相擠掉而反覆取鎖（vCPU 約 8% 等這把鎖）；
        // 改 64 格並混入頁內與頁號位元（GuestState 遠大於快取線，只取低位元時多數 context 落在少數格）。
        struct IdentityCache {
            std::uint64_t epoch{};
            const GuestState* state{};
            decltype(threads_.items)::iterator node{};
        };
        struct WorkerIdentities {
            std::array<IdentityCache,64> slots{};
            IdentityCache external{};
            std::size_t size{};
        };
        static thread_local WorkerIdentities cache;
        const auto identity_address=reinterpret_cast<std::uintptr_t>(&state);
        auto& identity=cache.slots[((identity_address>>6U)^(identity_address>>12U)^(identity_address>>18U))&63U];
        const auto teb=x86_?state.fs_base:state.gs_base;
        const auto epoch=resident_threads_.identity_epoch.load(std::memory_order_acquire);
        const bool cached=identity.epoch==epoch && identity.state==&state;
        if(cached && identity.node->second.teb==teb)return identity.node;
        // 協調者的活體狀態位於表外，換人時位址可能不變。新增節點後也要重新確認它仍在表外。
        auto& external=cache.external;
        if(external.epoch==epoch && external.state==&state && cache.size==threads_.items.size() &&
           external.node->first==threads_.current && external.node->second.teb==teb)return external.node;
        auto key=threads_.current;
        bool indexed=false;
        {
            std::unique_lock<std::mutex> lock;const auto& index=resident_thread_index(lock);
            if(const auto context=index.contexts.find(&state);context!=index.contexts.end()){
                key=context->second;indexed=true;
            }
        }
        const auto found=threads_.items.find(key);
        if(found==threads_.items.end() || found->second.teb!=teb){
            // 診斷：X64ARM_TRACE_PARALLEL_IDENTITY=1 列出前 40 次「context 對不到執行緒」的拒絕（服務名稱、查到的執行緒與 TEB）。
            if(static const bool trace_identity=std::getenv("X64ARM_TRACE_PARALLEL_IDENTITY")!=nullptr;trace_identity){
                static std::atomic<unsigned> shown{};
                if(shown.fetch_add(1,std::memory_order_relaxed)<40){
                    const auto symbol_name=name(state.rip);
                    std::fprintf(stderr,"[parallel-identity] 服務=%.*s key=%llu current=%llu cached=%d 找到=%d teb=%llx 表內teb=%llx\n",static_cast<int>(symbol_name.size()),symbol_name.data(),
                        static_cast<unsigned long long>(key),static_cast<unsigned long long>(threads_.current),cached?1:0,found!=threads_.items.end()?1:0,
                        static_cast<unsigned long long>(teb),static_cast<unsigned long long>(found!=threads_.items.end()?found->second.teb:0));
                }
            }
            return threads_.items.end();
        }
        if(indexed)identity={epoch,&state,found};
        else {external={epoch,&state,found};cache.size=threads_.items.size();}
        return found;
    };
    // worker 本地的 #UD／VEH 派送、返回入口與 NtContinue（版面與語義見 vectored_fast_frame.hpp）：只讀宿主狀態、只寫這條執行緒自己的堆疊，
    // 不建立宿主框架（例外堆疊、回呼框架、系統呼叫框架），所以不需要協調者的獨占映射鎖或借用執行緒身分。任何條件不符都回 false：
    // 陷阱由核心還原 GuestState 照舊交回協調者；返回入口與 NtContinue 在提交前沒有寫入 GuestState，由協調者照原路徑重做。
    const auto worker_exception=[&]()->bool{
        const auto refuse=[](std::size_t outcome){detail::worker_exception_outcome(outcome);return false;};
        const auto accept=[](std::size_t outcome){detail::worker_exception_outcome(outcome);return true;};
        if(!detail::worker_vectored_enabled() || debugger_attached() || runtime_.instrumentation_callback)return refuse(4);
        const std::shared_lock exception_mapping_guard(detail::parallel_mapping_mutex());
        const auto found=resolve_identity();if(found==threads_.items.end())return refuse(5);
        const auto& thread=found->second;const bool current=found->first==threads_.current;
        const auto& frames=current?runtime_.callbacks:thread.callbacks;
        // 進行中的完整派送或系統呼叫框架要由完整路徑結束（restore_user_context），一律交回。
        if(!(current?exceptions_.stack:thread.exceptions).empty() || !thread.system_calls.empty())return refuse(6);
        // 例外起點或續行點在最內層回呼框架之上＝跨過它（完整路徑要結束那些回呼）；以下只收不跨越者。
        const auto inside=[&](std::uint64_t rsp){return frames.empty() || rsp<=callback_stack::entry(frames.back(),false);};
        const std::uint64_t return_stub=callback_return_.value+detail::vectored_fast::return_offset,key=callback_return_.value;
        const std::uint64_t seh_stub=callback_return_.value+detail::seh_fast::return_offset;
        const auto writable=[&](std::uint64_t begin,std::uint64_t end){
            // 原生視窗排除可執行頁、寫入時複製頁與宿主更新頁：worker 只寫一般資料頁，不碰程式碼來源與共享映射。
            for(auto at=begin;at<end;){const auto window=memory.native_window(GuestAddress{at},3);if(!window.data || !window.after)return false;at+=window.after;}
            return true;
        };
        const auto resume=[&](std::uint64_t context,const GuestState& previous){
            memory.check(GuestAddress{context},1232,Access::Read);
            auto restored=read_context(memory,context,previous);
            // TF（單步）與 RF（偵錯續行）要由協調者在續行點處理；worker 直接續行會以原生碼跑過去。
            if(!inside(restored.reg(Gpr::Rsp)))return refuse(21);
            if(restored.rflags&UINT64_C(0x10100))return refuse(22);
            restored.pending_cpu_trap=0;restored.rep_compare={};state=restored;return true;
        };
        // NtContinue(CONTEXT, TestAlert)：與 invoke_nt_continuation 相同，以指定 CONTEXT 續行；要求遞送 APC 時交回完整路徑。
        const auto nt_continue=[&](std::uint64_t context,std::uint64_t alert){if(!context || (alert&0xffU))return refuse(20);return resume(context,state) && accept(3);};
        // SEH 搜尋階段（與 append_exception_frame＋advance_exception 相同的規則）：從例外點沿函式表逐框架虛擬展開，第一個帶
        // UNW_FLAG_EHANDLER 的框架即呼叫其語言處理常式。宿主入口（API gateway、回呼、系統呼叫框架）、動態函式表（展開要重新整理
        // 宿主表格或呼叫客體回呼）、宿主實作的處理常式、超出 TEB 堆疊範圍或跨過回呼框架者都交回完整派送。
        const auto seh_enter=[&](std::uint32_t code,std::uint64_t dispatcher_entry)->bool{
            static const RuntimeImage leaf_image;
            const auto stack_limit=memory.load(GuestAddress{state.gs_base+16},64),stack_base=memory.load(GuestAddress{state.gs_base+8},64);
            auto walk=state;walk.pending_cpu_trap=0;bool unwound=false;
            for(std::uint32_t index=0;index<detail::seh_fast::max_frames;++index){
                for(unsigned hops=0;;++hops){
                    walk.rip=GuestAddress{callback_return_sites::internal(false,walk.rip.value)};
                    // 從派送器樁內返回的位置（攔截程式經準備回呼被呼叫）：與 Windows 依 KiUserExceptionDispatcher 的 MACHINE_FRAME 展開相同，
                    // 從框架上的 CONTEXT 繼續。與 append_exception_frame 的相同規則一樣不算一格框架（協調者重建依框架序號對齊）。
                    if(hops<4 && walk.rip.value-dispatcher_entry<32 && detail::vectored_fast::user_frame_at(memory,walk.reg(Gpr::Rsp))){
                        detail::worker_exception_outcome(42);walk=read_context(memory,walk.reg(Gpr::Rsp),walk);unwound=false;continue;
                    }
                    if(!handles(walk.rip))break;
                    // 巢狀例外經過本地派送框架（處理常式內再發生例外）：與 Windows 經過 KiUserExceptionDispatcher 框架相同，
                    // 從外層例外的原 CONTEXT 繼續搜尋。
                    std::optional<std::uint64_t> origin;
                    if(hops<4 && walk.rip.value==return_stub){if(const auto info=detail::vectored_fast::inspect(memory,walk,key))origin=info->stack;}
                    else if(hops<4 && walk.rip.value==seh_stub){if(const auto info=detail::seh_fast::inspect(memory,walk,key))origin=info->stack;}
                    if(!origin)return refuse(30);
                    detail::worker_exception_outcome(40);walk=read_context(memory,*origin,walk);unwound=false;
                }
                if(!walk.rip.value || walk.rip==return_sentinel)return refuse(34);
                const auto rsp=walk.reg(Gpr::Rsp);
                if(rsp<stack_limit || rsp>=stack_base || !inside(rsp))return refuse(32);
                const auto pc=walk.rip.value-(unwound?1U:0U);
                const auto* module=module_image(pc,true);
                if(!module || !lookup_function(*module,pc))
                    for(const auto& table:runtime_.dynamic_function_tables)if(pc>=table.image.base && pc<table.range_end)return refuse(31);
                const auto unwind=virtual_unwind(memory,module?*module:leaf_image,pc,walk,3);
                if(unwind.caller.reg(Gpr::Rsp)<=rsp)return refuse(33);
                if(unwind.handler && (unwind.handler_flags&1U)){
                    if(!module)return refuse(31);
                    if(handles(GuestAddress{unwind.handler}))return refuse(35);
                    const auto origin_rsp=state.reg(Gpr::Rsp);const auto stack=detail::seh_fast::stack_of(origin_rsp);
                    if(!writable(detail::seh_fast::lowest(origin_rsp),stack+detail::seh_fast::frame_size))return refuse(36);
                    const detail::seh_fast::Handler found{pc,module->base,unwind.function_entry,unwind.establisher,unwind.handler,unwind.handler_data,unwind.caller,index};
                    auto entered=state;entered.pending_cpu_trap=0;
                    detail::seh_fast::enter(entered,memory,code,found,seh_stub,key);
                    entered.rep_compare={};state=entered;return accept(27);
                }
                walk=unwind.caller;unwound=true;
            }
            return refuse(34);
        };
        try{
            if(const auto trap=state.pending_cpu_trap){
                detail::worker_exception_trap(trap);
                const auto code=static_cast<std::uint32_t>(trap);
                if(code==cpu_system_call_trap){
                    // 直接 syscall（核心已套用 RIP 前進與 RCX／R11）；系統呼叫表尚未建立時交回協調者。
                    const auto* table=system_call_cache_.table.load(std::memory_order_acquire);if(!table)return refuse(7);
                    const auto id=static_cast<std::uint32_t>(state.reg(Gpr::Rax));
                    if(id>=table->descriptors.size() || !table->descriptors[id])return refuse(8);
                    if(table->descriptors[id]->symbol=="NtContinue")return nt_continue(state.reg(Gpr::R10),state.reg(Gpr::Rdx));
                    // 其他 NT 服務：建立與 dispatch_system_call 相同的 x64 框架後轉入 ntdll 入口，服務本身另依一般規則在 worker 或協調者完成，
                    // 返回入口（callbacks+0xe0）由 worker 服務收尾的摺疊或協調者的 finish_system_call 結束。
                    const auto target=id<table->targets.size()?table->targets[id]:0;
                    if(!detail::worker_syscall_frame_enabled() || !target)return refuse(8);
                    const auto stack=state.reg(Gpr::Rsp);
                    if(!inside(stack) || !writable(stack,stack+8))return refuse(14);
                    GuestThread::SystemCallFrame frame;frame.resume=state.rip.value;frame.flags=state.rflags;
                    frame.resume_stack=stack;frame.resume_rcx=state.reg(Gpr::Rcx);frame.resume_rdx=state.reg(Gpr::Rdx);frame.resume_r11=state.reg(Gpr::R11);
                    frame.call_id=id;frame.stack=stack;frame.expected_stack=stack+8;frame.caller=memory.load(GuestAddress{stack},64);
                    auto& calls=found->second.system_calls;calls.push_back(frame);
                    try{memory.store(GuestAddress{stack},64,callback_return_.value+0xe0);}catch(...){calls.pop_back();throw;}
                    auto entered=state;entered.pending_cpu_trap=0;entered.reg(Gpr::Rcx)=entered.reg(Gpr::R10);entered.rip=GuestAddress{target};
                    entered.rep_compare={};state=entered;return accept(43);
                }
                if(code!=0xc000001dU || (trap>>32))return refuse(9);
                const auto rsp=state.reg(Gpr::Rsp);
                if(rsp<0x10000 || !inside(rsp))return refuse(11);
                static std::atomic<std::uint64_t> dispatcher{0},dispatcher_service{0};
                auto entry=dispatcher.load(std::memory_order_relaxed);
                if(!entry){
                    const auto module=runtime_.modules.find("ntdll.dll");if(module==runtime_.modules.end())return refuse(12);
                    const auto* image=module_image(module->second);if(!image)return refuse(12);
                    const auto name_entry=image->export_names.find("KiUserExceptionDispatcher");if(name_entry==image->export_names.end())return refuse(12);
                    entry=image->base+image->export_ordinals.at(name_entry->second);dispatcher.store(entry,std::memory_order_relaxed);
                }
                auto service=dispatcher_service.load(std::memory_order_relaxed);
                if(!service){
                    const auto target=detail::vectored_fast::dispatcher_jump_target(memory,entry);
                    if(!target || !handles(GuestAddress{target}) || !name(GuestAddress{target}).ends_with("KiUserExceptionDispatcher"))return refuse(12);
                    service=target;dispatcher_service.store(service,std::memory_order_relaxed);
                }
                if(!detail::vectored_fast::dispatcher_pristine(memory,entry,service)){
                    // KiUserExceptionDispatcher 被客體攔截（樁被改寫或設定了準備回呼）：必須照常執行它。與 Windows 核心相同在客體堆疊
                    // 建立例外框架後轉入匯出樁，不建立宿主派送狀態（原本每次在協調者 begin_exception＋enter_user_exception，攔截程式
                    // 隨後的 NtContinue 與其內的巢狀陷阱也都因派送進行中而交回協調者；Forza Horizon 6 保護層每次 #UD 往返 2～3 趟）。
                    if(!detail::worker_dispatcher_entry_enabled())return refuse(13);
                    const auto stack=detail::vectored_fast::stack_of(rsp);
                    if(!writable(stack,stack+detail::vectored_fast::frame_size))return refuse(14);
                    auto entered=state;entered.pending_cpu_trap=0;
                    detail::vectored_fast::enter_dispatcher(entered,memory,code,entry);
                    entered.rep_compare={};state=entered;return accept(41);
                }
                const auto& vectors=exceptions_.vectors;
                // 沒有向量處理常式時直接進入 SEH 搜尋（seh_enter）；超過框架容量時走完整派送。continue handler 只在處理常式回傳
                // CONTINUE_EXECUTION 之後呼叫：返回入口遇到這種情形會交回協調者轉成完整派送（invoke_service 的 +0xc0／+0xd0 分支），
                // 處理常式自行以 NtContinue 續行時與 Windows 相同不呼叫，所以登錄了 continue handler 也能在本地進入。
                const bool seh=vectors.empty();
                if(seh && !detail::worker_seh_enabled())return refuse(29);
                if(vectors.size()>detail::vectored_fast::max_handlers)return refuse(25);
                if(!exceptions_.continue_vectors.empty())detail::worker_exception_outcome(26);
                if(seh)return seh_enter(code,entry);
                const auto stack=detail::vectored_fast::stack_of(rsp);
                if(!writable(detail::vectored_fast::lowest(rsp),stack+detail::vectored_fast::frame_size))return refuse(14);
                std::array<std::uint64_t,detail::vectored_fast::max_handlers> handlers{};std::size_t count=0;
                for(const auto& item:vectors)handlers[count++]=item.second;
                auto entered=state;entered.pending_cpu_trap=0;
                detail::vectored_fast::enter(entered,memory,code,std::span<const std::uint64_t>(handlers.data(),count),return_stub,key);
                entered.rep_compare={};state=entered;return accept(0);
            }
            if(state.rip.value==return_stub){
                const auto info=detail::vectored_fast::inspect(memory,state,key);if(!info)return refuse(15);
                // 處理常式期間建立、仍未結束的回呼框架（位於派送框架之下）表示客體以非常規方式回到這裡，交回完整路徑。
                if(!frames.empty() && callback_stack::entry(frames.back(),false)<info->stack+detail::vectored_fast::frame_size)return refuse(16);
                if(info->result==UINT32_MAX){
                    // EXCEPTION_CONTINUE_EXECUTION：以（可能已被處理常式修改的）CONTEXT 續行。不可繼續的例外、continue handler、
                    // 處理常式改了 ContextFlags（只讀部分欄位時其他欄位要取自原狀態）都交回完整路徑。
                    if((info->flags&1U) || !exceptions_.continue_vectors.empty() || info->context_flags!=info->created_flags)return refuse(17);
                    return resume(info->stack,state) && accept(2);
                }
                if(info->result!=0 || info->called>=info->count)return refuse(18); // 全部繼續搜尋（SEH）或回傳值不合法：完整路徑。
                const auto slot=detail::vectored_fast::call_stack(info->params);
                if(!writable(slot,slot+8) || !writable(info->params+0x18,info->params+0x20))return refuse(19);
                auto next=state;detail::vectored_fast::call_next(next,memory,*info,return_stub);
                next.rep_compare={};state=next;return accept(1);
            }
            if(state.rip.value==seh_stub){
                const auto info=detail::seh_fast::inspect(memory,state,key);if(!info)return refuse(37);
                if(!frames.empty() && callback_stack::entry(frames.back(),false)<info->stack+detail::seh_fast::frame_size)return refuse(38);
                // ExceptionContinueExecution（0）：以（可能已被處理常式修改的）CONTEXT 續行。繼續搜尋、碰撞展開、不可繼續的例外、
                // continue handler 與改了 ContextFlags 者由協調者重建成完整派送接續。
                if(info->result!=0 || (info->flags&1U) || !exceptions_.continue_vectors.empty() || info->context_flags!=info->created_flags)return refuse(39);
                return resume(info->stack,state) && accept(28);
            }
            if(state.rip.value==detail::worker_continue_stub().load(std::memory_order_relaxed))return nt_continue(state.reg(Gpr::Rcx),state.reg(Gpr::Rdx));
            if(state.rip.value==detail::worker_close_stub().load(std::memory_order_relaxed)){
                // 主控台畫面緩衝區由宿主直接關閉；掛勾已還原時照原路徑。
                if(console_screen_count_)return refuse(47);
                const auto [target,changed]=native_file_entry(memory,"NtClose");if(!changed)return refuse(47);
                const auto stack=state.reg(Gpr::Rsp);if(!inside(stack) || !writable(stack,stack+8))return refuse(14);
                GuestThread::SystemCallFrame frame;frame.caller=memory.load(GuestAddress{stack},64);
                frame.stack=stack;frame.resume=frame.caller;frame.resume_stack=frame.expected_stack=stack+8;frame.flags=state.rflags;
                frame.resume_rcx=state.reg(Gpr::Rcx);frame.resume_rdx=state.reg(Gpr::Rdx);frame.resume_r11=state.reg(Gpr::R11);
                frame.win32_bool=true;frame.win32_error=static_cast<std::uint32_t>(memory.load(GuestAddress{state.gs_base+X64ARM_TLS_X64_ERROR_OFFSET},32));
                auto& calls=found->second.system_calls;calls.push_back(frame);
                try{memory.store(GuestAddress{stack},64,callback_return_.value+0xe0);}catch(...){calls.pop_back();throw;}
                state.rip=GuestAddress{target};state.rep_compare={};return accept(46);
            }
        }catch(...){return refuse(23);}
        return refuse(24);
    };
    if(state.pending_cpu_trap){
        if(x86_)return false;
        // 陷阱紀錄：syscall 記 RCX（返回位址）／RDX；其他陷阱的第二欄改記陷阱值（低 32 位元＝例外代碼）。
        if(detail::api_ring_enabled())detail::api_ring_record(state.reg(Gpr::Rsp),state.rip.value|(1ULL<<63),state.reg(Gpr::Rcx),
            static_cast<std::uint32_t>(state.pending_cpu_trap)==cpu_system_call_trap?state.reg(Gpr::Rdx):state.pending_cpu_trap);
        return worker_exception();
    }
    if(!parallel_service(state.rip))return false;
    if(detail::api_ring_enabled())detail::api_ring_record(state.reg(Gpr::Rsp),state.rip.value|(1ULL<<63),state.reg(Gpr::Rcx),state.reg(Gpr::Rdx));
    if(!x86_ && (state.rip.value==callback_return_.value+detail::vectored_fast::return_offset ||
                 state.rip.value==callback_return_.value+detail::seh_fast::return_offset ||
                 state.rip.value==detail::worker_continue_stub().load(std::memory_order_relaxed) ||
                 state.rip.value==detail::worker_close_stub().load(std::memory_order_relaxed)))return worker_exception();
    // PeekMessage 空閒快取：命中時不取映射鎖（見 peek_idle_fast）。
    if(!x86_ && detail::peek_idle_fast(state,memory.native_borrow_generation())){state.rep_compare={};return true;}
    // XAudio Render 回呼：混音不碰客體記憶體，在取映射鎖之前於本地完成，其餘（事件、回呼）仍由協調者處理。
    // x86 參數在堆疊；FF XIII 實測擴到 x86 無增益（42.6 對 42.5），維持 x64 限定。
    if(!x86_ && detail::xaudio_worker_mix_stub(state.rip.value)){
        detail::xaudio_worker_mix(xaudio_.get(),state.reg(Gpr::Rcx),static_cast<std::uint32_t>(state.reg(Gpr::Rdx)));return false;
    }
    // GetEffectParameters（客體 XAPO）：引數改成 CallParameters(參數介面, 緩衝區, 大小) 並跳到該客體常式，返回位址留在堆疊上。
    if(!x86_ && detail::xaudio_parameters_stub_address(state.rip.value)){
        std::uint64_t object=0;const auto data=state.reg(Gpr::R8);const auto size=static_cast<std::uint32_t>(state.reg(Gpr::R9));
        const auto routine=data && size?detail::xaudio_parameters_target(xaudio_.get(),state.reg(Gpr::Rcx),static_cast<std::uint32_t>(state.reg(Gpr::Rdx)),object,false):0;
        if(!routine)return false;
        state.reg(Gpr::Rcx)=object;state.reg(Gpr::Rdx)=data;state.reg(Gpr::R8)=size;state.rip=GuestAddress{routine};state.rep_compare={};
        return true;
    }
    // SetEffectParameters（客體 XAPO）：第 5 個引數 OperationSet 在 [rsp+0x28]；無效值或讀不到時交回協調者（照舊回錯誤）。
    // 引數改成 CallSetParameters(參數介面, 緩衝區, 大小)，返回位址留在堆疊上。
    if(!x86_ && detail::xaudio_set_parameters_stub_address(state.rip.value)){
        const auto data=state.reg(Gpr::R8);const auto size=static_cast<std::uint32_t>(state.reg(Gpr::R9));
        if(!data || !size)return false;
        std::uint32_t operation_set=UINT32_MAX;
        {
            const std::shared_lock mapping_guard(detail::parallel_mapping_mutex());
            const auto stack=memory.native_window(GuestAddress{state.reg(Gpr::Rsp)+0x28},1);
            if(!stack.data || stack.after<4)return false;
            std::memcpy(&operation_set,stack.data,4);
        }
        std::uint64_t object=0;
        const auto routine=operation_set!=UINT32_MAX?detail::xaudio_parameters_target(xaudio_.get(),state.reg(Gpr::Rcx),static_cast<std::uint32_t>(state.reg(Gpr::Rdx)),object,true):0;
        if(!routine)return false;
        state.reg(Gpr::Rcx)=object;state.reg(Gpr::Rdx)=data;state.reg(Gpr::R8)=size;state.rip=GuestAddress{routine};state.rep_compare={};
        return true;
    }
    // 與常駐純量入口共用分類及參數檢查。類別 11 走描述元更新，不重複解析入口。
    if(!x86_ && vulkan_ && !service_counts_enabled_){
        if(const auto kind=vulkan_fast_stub_kind(state.rip.value)){
            const detail::ParallelMappingLock::GraphicsScope scope(detail::ParallelMappingLock::split() && detail::vulkan_graphics_scope_enabled());
            const std::shared_lock fast_mapping_guard(detail::parallel_mapping_mutex());
            const auto stack=memory.native_window(GuestAddress{state.reg(Gpr::Rsp)},1);
            if(stack.data && stack.after>=8 && vulkan_worker_ready() &&
               vulkan_fast_command(memory,state.reg(Gpr::Rcx),state.reg(Gpr::Rdx),state.reg(Gpr::R8),state.reg(Gpr::R9),kind,
                                   static_cast<const std::uint8_t*>(stack.data),stack.after,kind==11?vulkan_descriptor_ring(state,memory):0)){
                std::uint64_t return_address=0;std::memcpy(&return_address,stack.data,8);
                state.rip=GuestAddress{return_address};state.reg(Gpr::Rsp)+=8;state.rep_compare={};return true;
            }
        }
    }
    // CFG 快速表未命中：已驗證目標表只有 4096 格，間接呼叫目標多的程式（Detroit: Become Human 三條主線各每秒 8 千～1.4 萬次）
    // 原本每次未命中都往返協調者，協調者端還要取獨占映射鎖、擋住所有 worker 服務。驗證只讀映像的 guard 表與映射權限
    //（模組表與映射的變更都在獨占鎖或全停下進行），在共用鎖下即可完成；填表以互斥鎖串行。表的世代不符（需整表清空）、
    // 驗證不過（要回報 fast-fail）時交回協調者。X64ARM_WORKER_CFG_DISPATCH=0 關閉。
    if(!x86_ && detail::worker_cfg_enabled() && (state.rip.value==callback_return_.value+0x60 || state.rip.value==callback_return_.value+0x70)){
        const std::shared_lock cfg_mapping_guard(detail::parallel_mapping_mutex());
        if(!guard_fast_table_.value || guard_table_generation_!=guard_table_generation_key(memory))return false;
        const bool dispatch=state.rip.value==callback_return_.value+0x70;
        const auto target=state.reg(dispatch?Gpr::Rax:Gpr::Rcx);
        if(!guard_target(memory,target))return false;
        std::uint64_t return_address=0;
        if(!dispatch){
            const auto stack=memory.native_window(GuestAddress{state.reg(Gpr::Rsp)},1);
            if(!stack.data || stack.after<8)return false;
            std::memcpy(&return_address,stack.data,8);
        }
        {static std::mutex table_mutex;const std::lock_guard table_lock(table_mutex);remember_guard_target(memory,target);}
        if(dispatch)state.rip=GuestAddress{target};
        else{state.rip=GuestAddress{return_address};state.reg(Gpr::Rsp)+=8;}
        state.rep_compare={};return true;
    }
    // D3D11 命令串流：分類與 drain 都在取映射鎖之前，見 d3d11_command_stream.inc。
    if(d3d11_stream_){
        // 統計模式（X64ARM_SERVICE_COUNTS）下以 1/16 取樣量測串流入口整段牆鐘，依方法與結果分列；一般執行不計時。
        const bool timed=service_counts_enabled_ && detail::stream_timing_sample();
        const auto stream_rip=state.rip;
        const auto stream_begin=timed?std::chrono::steady_clock::now():std::chrono::steady_clock::time_point{};
        const auto step=d3d11_stream_entry(state,memory);
        if(timed){
            const auto* const descriptor=detail::runtime_stub_descriptor(stub_base_,stream_rip);
            detail::stream_timing_record(stream_rip.value,descriptor?descriptor->symbol:std::string_view{},static_cast<unsigned>(step),
                static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now()-stream_begin).count()));
        }
        if(step==D3D11StreamStep::Done){
            // 這次排入請求核心登錄常駐入口：回報 CompletedResolve 讓核心 poke 協調者立刻處理（見 d3d11_stream_resident_request）。
            if(std::exchange(d3d11_resident_request_pending,false))progress=ResidentServiceProgress::CompletedResolve;
            return true;
        }
        if(step==D3D11StreamStep::Refuse || step==D3D11StreamStep::Coordinator)return false;
    }
    using Clock=std::chrono::steady_clock;
    const auto cpu_time=[]() noexcept -> std::uint64_t {
        timespec stamp{};const auto saved=errno;
        const bool valid=clock_gettime(CLOCK_THREAD_CPUTIME_ID,&stamp)==0;
        errno=saved;
        return valid?static_cast<std::uint64_t>(stamp.tv_sec)*1000000000U+static_cast<std::uint64_t>(stamp.tv_nsec):0;
    };
    bool measure=service_counts_enabled_;
    // 診斷（X64ARM_SERVICE_COUNTS_THREADS=1，另需 X64ARM_SERVICE_COUNTS）：worker 服務再依客體執行緒編號（TEB ClientId）分開累計，
    // 用來排出關鍵路徑（例如送出繪圖命令的執行緒）上各服務的成本。
    std::uint32_t count_thread=0;
    if(measure && !x86_ && detail::service_counts_by_thread())
        try{count_thread=static_cast<std::uint32_t>(memory.load(GuestAddress{state.gs_base+0x48},32));}catch(const std::exception&){}
    const auto sample_bits=measure?worker_service_sample_bits_:0U;
    if(measure && sample_bits){
        // 取高位避免固定每 N 次抽樣與客體重複的 API 順序產生同相位。
        static thread_local std::uint32_t sample=1;
        sample=sample*1664525U+1013904223U;
        measure=(sample>>(32U-sample_bits))==0;
    }
    const auto before_mapping=measure && sample_bits?Clock::now():Clock::time_point{};
    // 拆鎖（預設開啟，X64ARM_PARALLEL_MAPPING_SPLIT=0 關閉）：D3D11 內容的錄製方法記為圖形範圍讀者，協調者的狀態寫者不必等它們排空。
    // D3D12 的錄製、描述元寫入、AddRef、Map／Unmap 與只讀查詢同樣記為圖形範圍：它們只讀寫橋接層表格與參數指向的客體記憶體，
    // 表格的結構變動都在完整寫者（獨占映射鎖）或全停下進行，不碰狀態寫者改動的執行緒／等待／同步物件狀態。
    // fence、提交、常駐與 Release（可能歸零釋放）不列入。X64ARM_D3D12_GRAPHICS_SCOPE=0 關閉（對照）。
    static const bool d3d12_scope=[] {const auto* value=std::getenv("X64ARM_D3D12_GRAPHICS_SCOPE");return !value || std::string_view(value)!="0";}();
    const auto d3d12_scope_symbol=[](std::string_view symbol) noexcept {
        if(symbol.starts_with("List.") || symbol.ends_with(".AddRef") || symbol=="Resource.Map" || symbol=="Resource.Unmap")return true;
        for(const std::string_view name:{"Device.CopyDescriptors","Device.CopyDescriptorsSimple","Device.CreateConstantBufferView",
                "Device.CreateShaderResourceView","Device.CreateUnorderedAccessView","Device.CreateRenderTargetView","Device.CreateDepthStencilView","Device.CreateSampler",
                "Resource.GetDesc","DescriptorHeap.GetDesc","DescriptorHeap.GetCPUDescriptorHandleForHeapStart","DescriptorHeap.GetGPUDescriptorHandleForHeapStart",
                "Device.GetResourceAllocationInfo","Resource.GetGPUVirtualAddress","Device.GetDescriptorHandleIncrementSize",
                "Resource.GetHeapProperties","Heap.GetDesc","Queue.GetDesc"})
            if(symbol==name)return true;
        return false;
    };
    // 只讀寫參數指向的客體記憶體（等同客體自己執行的迴圈）。SRW 與條件變數的初始化
    // 會檢查等待清單，必須與 StateWriter 互斥，即使最後只把客體字組清零也不能列入。
    // X64ARM_MEMORY_SERVICE_SCOPE=0 關閉（對照）。
    static const bool memory_scope=[] {const auto* value=std::getenv("X64ARM_MEMORY_SERVICE_SCOPE");return !value || std::string_view(value)!="0";}();
    const auto memory_scope_symbol=[](std::string_view symbol) noexcept {
        for(const std::string_view name:{"memcpy","memmove","memset","memcmp","memchr","memcpy_s","memmove_s","strlen","wcslen","strcmp","strncmp","wcscmp","wcsncmp",
                "RtlMoveMemory","RtlCopyMemory","RtlFillMemory","RtlZeroMemory","RtlCompareMemory","__RTDynamicCast"})
            if(symbol==name)return true;
        return false;
    };
    // Vulkan 的錄製命令與描述元更新：只讀客體參數、呼叫宿主，不碰執行緒與等待狀態。提交、fence 查詢、物件建立與銷毀不列入。
    const auto vulkan_scope_symbol=[](std::string_view symbol) noexcept {
        return symbol.starts_with("vkCmd") || symbol.starts_with("vkUpdateDescriptorSet") || symbol=="vkBeginCommandBuffer" || symbol=="vkEndCommandBuffer";
    };
    const auto graphics_scope_service=[&]() noexcept {
        if(!x86_ && detail::vulkan_graphics_scope_enabled())if(const auto* runtime=detail::runtime_stub_descriptor(stub_base_,state.rip);runtime && runtime->family=="vulkan-1.dll")
            return vulkan_scope_symbol(runtime->symbol);
        if(memory_scope && !x86_)if(const auto* runtime=detail::runtime_stub_descriptor(stub_base_,state.rip);runtime && memory_scope_symbol(runtime->symbol))return true;
        if(d3d12_scope)if(const auto* d3d12=d3d12_worker_service(state.rip))return d3d12_scope_symbol(d3d12->symbol);
        const auto* graphics=graphics_worker_service(state.rip);
        if(!graphics || graphics->family!="internal-d3d11")return false;
        const auto name=graphics->symbol;
        for(const std::string_view prefix:{"Draw","Dispatch","Map","Unmap","IASet","VSSet","PSSet","GSSet","HSSet","DSSet","CSSet","OMSet","RSSet","GetResource"})
            if(name.starts_with(prefix))return true;
        return false;
    };
    // 分類只由進入點決定（stub 配置後不再變動），依進入點快取，省去每次 worker 服務的符號比對。
    struct ScopeClass {const void* owner;std::uint64_t rip;bool scoped,local_yield,wait_or_signal,performance_clock;};
    static thread_local std::array<ScopeClass,512> scope_classes{};
    auto& scope_class=scope_classes[(state.rip.value>>4)&511U];
    if(scope_class.owner!=this || scope_class.rip!=state.rip.value){
        const auto service=detail::stub_service_symbol(stub_base_,state.rip);
        scope_class={this,state.rip.value,graphics_scope_service(),service=="SwitchToThread" || service=="Sleep",
                     parallel_wait_or_signal_service(service),performance_clock_service(service)};
    }
    const bool local_yield=scope_class.local_yield;
    const bool performance_clock=scope_class.performance_clock;
    const bool direct_thread=local_yield || scope_class.wait_or_signal || performance_clock;
    const detail::ParallelMappingLock::GraphicsScope graphics_scope(detail::ParallelMappingLock::split() && scope_class.scoped);
    // 宣告在讀鎖之前（解構在讀鎖放開之後）：跨程序事件／號誌的喚醒系統呼叫延到讀鎖外送出（見 shared_wake_deferral.hpp）。
    // FH6 保護層經 worker 設定 Steam IPC 共用事件每秒約 3000 次，每次約 24 µs，其中喚醒占大半，原本都在讀鎖內拉長協調者的排空。
    const SharedWakeDeferral wake_deferral;
    struct CountScope {
        WindowsServices& self;std::uint64_t rip;Clock::time_point start,before_mapping;
        std::uint64_t cpu_start;decltype(cpu_time)& cpu_time_now;
        std::uint32_t thread;
        bool accepted{true};
        ~CountScope(){if(!accepted || start==Clock::time_point{})return;
            const auto ns=static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now()-start).count());
            const auto cpu_end=cpu_start?cpu_time_now():0;
            const auto lock_ns=before_mapping==Clock::time_point{}?0U:static_cast<std::uint64_t>(
                std::chrono::duration_cast<std::chrono::nanoseconds>(start-before_mapping).count());
            std::lock_guard lock(*self.worker_service_counts_mutex_);auto& c=self.worker_service_counts_[rip];
            ++c.calls;c.ns+=ns;c.mapping_wait_ns+=lock_ns;
            if(cpu_end>=cpu_start)c.cpu_ns+=cpu_end-cpu_start;
            if(thread){auto& item=detail::worker_thread_service_counts()[{thread,rip}];++item[0];item[1]+=ns;}
        }
    } count_scope{*this,state.rip.value,{},before_mapping,0,cpu_time,count_thread};
    detail::ParallelMappingLock::note_reader(state.rip.value);
    // 診斷統計使用自己的互斥鎖，等統計時不佔用映射讀鎖。
    std::shared_lock mapping_guard(detail::parallel_mapping_mutex());
    if(measure){count_scope.start=Clock::now();if(sample_bits)count_scope.cpu_start=cpu_time();}
    // 讓出、等待、通知與高精度計時直接進入共用的執行緒與 ABI 檢查。讀鎖、時間取樣及完成路徑仍與其他服務相同。
    if(direct_thread)goto thread_service;
    if(!x86_)if(const auto* runtime=detail::runtime_stub_descriptor(stub_base_,state.rip);runtime && runtime->family=="vulkan-1.dll" && vulkan_worker_symbol(runtime->symbol)){
        // 共用映射鎖下讀客體參數（轉換層的唯讀表格在協調者建立後不再變動）。讀取失敗在呼叫宿主前丟出，交回協調者重做。
        if(!vulkan_worker_ready()){count_scope.accepted=false;return false;}
        const bool cache_query=runtime->symbol=="vkGetPipelineCacheData";
        if(cache_query && state.reg(Gpr::R9)){count_scope.accepted=false;return false;}
        if((cache_query || vulkan_worker_lifecycle_symbol(runtime->symbol)) && !worker_pointer_arguments_private(state,memory,*runtime)){count_scope.accepted=false;return false;}
        struct WorkerCall {WorkerCall(){detail::vulkan_worker_call()=true;}~WorkerCall(){detail::vulkan_worker_call()=false;}} worker_call;
        try{
            if(invoke_vulkan(state,memory,*runtime))throw std::logic_error("worker 上的 Vulkan 服務意外終止客體");
        }catch(const MemoryFault&){count_scope.accepted=false;return false;}catch(const HostCallFault&){count_scope.accepted=false;return false;}
        state.rep_compare={};return true;
    }
    if(d3d9_worker_enabled())if(const auto* runtime=detail::runtime_stub_descriptor(stub_base_,state.rip);runtime && runtime->family=="internal-d3d9"){
        std::unique_lock<GraphicsMutex> graphics_lock(graphics_mutex(),std::defer_lock);lock_graphics(graphics_lock);
        if(trace_services_.empty() && d3d9_redundant_state(state,memory,*runtime)){state.rep_compare={};return true;}
        // 資格不符或輸出頁是寫入時複製頁時交回協調者（本地或完整路徑），尚未改任何狀態。
        if(!d3d9_local_eligible(state,memory,*runtime) || !worker_pointer_arguments_private(state,memory,*runtime)){count_scope.accepted=false;return false;}
        // 失去最後引用／綁定的物件延到下一次完整呼叫銷毀（同協調者本地路徑）；旗標只在持圖形鎖的執行者間傳遞。
        struct LocalCall {WindowsServices& self;~LocalCall(){self.d3d9_local_call_=false;detail::d3d9_worker_release()={};detail::d3d9_front_checked()=false;}} local_call{*this};d3d9_local_call_=true;
        detail::d3d9_front_checked()=trace_services_.empty();
        // 繪製前放開映射共用鎖時，返回位址與堆疊彈出量先在持鎖時讀好（[rsp]；x86 stdcall 另含參數槽，與 return_to 相同）。
        detail::d3d9_worker_release()={&mapping_guard,memory.load(GuestAddress{state.reg(Gpr::Rsp)},x86_?32:64),false,WindowsCall(state,memory,*runtime).return_pop()};
        try{
            if(invoke_runtime(state,memory,*runtime))throw std::logic_error("worker 上的 D3D9 服務意外終止客體");
        }catch(const MemoryFault&){if(detail::d3d9_worker_release().released)throw;count_scope.accepted=false;return false;}
        catch(const HostCallFault&){if(detail::d3d9_worker_release().released)throw;count_scope.accepted=false;return false;}
        state.rep_compare={};return true;
    }
    if(!x86_ && pipe_peek_worker_enabled())if(const auto* runtime=detail::runtime_stub_descriptor(stub_base_,state.rip);runtime && runtime->family=="kernel32.dll" && runtime->symbol=="PeekNamedPipe"){
        // 輸出頁核對與管線錯誤（要設 LastError）都交回協調者；偷看沒有副作用，可重做。等管線 session 鎖期間放開映射讀鎖（見 pipe_peek_worker）。
        struct GuardScope {~GuardScope(){detail::worker_mapping_guard()=nullptr;}} guard_scope;detail::worker_mapping_guard()=&mapping_guard;
        try{
            if(!worker_pointer_arguments_private(state,memory,*runtime) || !pipe_peek_worker(state,memory,*runtime)){count_scope.accepted=false;return false;}
        }catch(const MemoryFault&){count_scope.accepted=false;return false;}catch(const HostCallFault&){count_scope.accepted=false;return false;}
        catch(const std::runtime_error&){count_scope.accepted=false;return false;}
        state.rep_compare={};return true;
    }
    if(!x86_ && file_read_prefetch::ring_enabled())if(const auto* runtime=detail::runtime_stub_descriptor(stub_base_,state.rip);runtime && runtime->family=="kernel32.dll" && runtime->symbol=="SubmitIoRing"){
        // 只在映射鎖外完成讀取作業的宿主讀取，完成項目、事件與返回值一律由協調者處理（見 ioring_submit_prefetch）。
        try{ioring_submit_prefetch(state,memory,mapping_guard);}
        catch(const MemoryFault&){}catch(const HostCallFault&){}catch(const std::bad_alloc&){}
        count_scope.accepted=false;return false;
    }
    if(!x86_)if(const auto* runtime=detail::runtime_stub_descriptor(stub_base_,state.rip);runtime && xaudio_worker_symbol(*runtime)){
        // 語音參數設定與 CommitChanges（見 invoke_xaudio_worker）；資格不符或記憶體錯誤交回協調者重做。
        try{if(!invoke_xaudio_worker(state,memory,*runtime)){count_scope.accepted=false;return false;}}
        catch(const MemoryFault&){count_scope.accepted=false;return false;}catch(const HostCallFault&){count_scope.accepted=false;return false;}
        state.rep_compare={};return true;
    }
    if(!x86_)if(const auto* runtime=detail::runtime_stub_descriptor(stub_base_,state.rip);runtime && dsound_worker_symbol(*runtime)){
        // 輸出參數頁不得是寫入時複製頁（共用映射鎖下不可私有化）；物件資格或參數不符時交回協調者重做。
        try{
            if(!graphics_worker_outputs_private(state,memory,*runtime) || !invoke_dsound_worker(state,memory,*runtime)){count_scope.accepted=false;return false;}
        }catch(const MemoryFault&){count_scope.accepted=false;return false;}catch(const HostCallFault&){count_scope.accepted=false;return false;}
        catch(const std::invalid_argument&){count_scope.accepted=false;return false;}
        state.rep_compare={};return true;
    }
    if(const auto* graphics=graphics_worker_service(state.rip)){
        if(graphics->symbol.starts_with("AdapterGetDesc") && display_identity::parallel_graphics_descriptions()){
            count_scope.accepted=false;
            try{
                const WindowsCall arg(state,memory,*graphics);
                const auto size=display_identity::adapter_description_size(graphics->symbol,x86_);
                const auto address=arg(1);
                if(!size || !address || !d3d11_adapter(arg(0)))return false;
                auto output=memory.native_private_span(GuestAddress{address},size,2);
                if(output.empty())return false;
                // 配接器身分與 GPU 配額沿用完整服務。物件表的建立／銷毀受映射鎖保護，
                // 與 QueryVideoMemoryInfo 同樣不必等候 Metal 重播持有的圖形鎖。
                auto desc=display_identity::adapter_description(x86_,gpu_memory_stats().limit);
                display_identity::apply_dedicated_video_memory(desc,x86_,gpu_memory_stats().limit);
                std::memcpy(output.data(),desc.data(),size);
                arg.return_to(state,0);
                count_scope.accepted=true;state.rep_compare={};return true;
            }catch(const MemoryFault&){return false;}catch(const HostCallFault&){return false;}
        }
        // DXGI 顯示記憶體預算查詢（IDXGIAdapter3::QueryVideoMemoryInfo）：只讀自帶鎖的 GPU 額度池並寫入參數指向的 32 位元組，
        // 不碰圖形物件狀態，不取圖形鎖——否則排在持鎖重播的 D3D12 提交執行緒之後（電馭判客 Benchmark 每秒約 670 次、
        // 每次約 0.58 ms，worker 合計占四成服務時間）。介面卡物件只在協調者建立。參數不符或輸出頁為 COW 時交回原路徑。
        if(graphics->symbol=="QueryVideoMemoryInfo"){
            const WindowsCall arg(state,memory,*graphics);const auto out=arg(3);
            if(d3d11_adapter(arg(0)) && !static_cast<std::uint32_t>(arg(1)) &&
               static_cast<std::uint32_t>(arg(2))<=1 && out && !memory.is_copy_on_write(GuestAddress{out}) && !memory.is_copy_on_write(GuestAddress{out+31})){
                const auto budget=gpu_memory_budget(static_cast<std::uint32_t>(arg(2))==0);
                const std::array<std::uint64_t,4> values{budget.budget,budget.usage,budget.available,budget.reservation};
                memory.check(GuestAddress{out},32,Access::Write);
                for(unsigned i=0;i<4;++i)memory.store(GuestAddress{out+8*i},64,values[i]);
                arg.return_to(state,0);state.rep_compare={};return true;
            }
        }
        count_scope.accepted=false;
        // 鎖順序：映射（共用）→ D3D11。資格不符（裝置鎖、延後銷毀清單過長）時交回協調者，未改任何狀態。
        std::unique_lock<GraphicsMutex> graphics_lock(graphics_mutex(),std::defer_lock);lock_graphics(graphics_lock);
        const auto& descriptor=*graphics;
        if(!d3d11_local_eligible(state,memory,descriptor) || !graphics_worker_outputs_private(state,memory,descriptor))return false;
        count_scope.accepted=true;
        struct Local {~Local(){graphics_local()=false;}} local;graphics_local()=true;
        // 串流擁有者：x64 的 this 在 RCX、執行緒以 GS（64 位元 TEB）辨識；PE32 的 this 在 [esp+4]、執行緒以 FS（32 位元 TEB）辨識。
        const auto stream_context=!d3d11_stream_?0:x86_?WindowsCall(state,memory,descriptor)(0):state.reg(Gpr::Rcx);
        const auto stream_teb=x86_?state.fs_base:state.gs_base;
        // Draw*／Dispatch* 的前置路徑可提早放開映射鎖；其他方法不必多寫一次執行緒區域變數。
        const bool may_release_mapping=descriptor.symbol.front()=='D';
        struct MappingGuardScope {bool set;~MappingGuardScope(){if(set)detail::d3d11_worker_mapping_guard()=nullptr;}} mapping_guard_scope{may_release_mapping};
        if(may_release_mapping)detail::d3d11_worker_mapping_guard()=&mapping_guard;
        try{
            if(invoke_d3d11(state,memory,descriptor))throw std::logic_error("worker 上的 D3D11 服務意外終止客體");
        }catch(const detail::D3D11RelockMapping&){
            // 鎖序是映射 → 圖形：先放開圖形鎖才能等映射鎖。這次呼叫不再提早放開，由完整路徑重新拋出前置路徑的例外。
            detail::d3d11_worker_mapping_guard()=nullptr;
            graphics_lock.unlock();mapping_guard.lock();lock_graphics(graphics_lock);
            if(invoke_d3d11(state,memory,descriptor))throw std::logic_error("worker 上的 D3D11 服務意外終止客體");
        }
        if(d3d11_stream_ && stream_context && mapping_guard.owns_lock())d3d11_stream_claim(memory,stream_context,stream_teb);
        state.rep_compare={};
        return true;
    }
    if(const auto* d3d12=d3d12_worker_service(state.rip)){
        // 鎖順序與 D3D11 worker 相同：映射（共用）→ 圖形。讀取客體參數失敗等例外在改動前交回協調者重做（錄製與描述元複製可重做）。
        // 命令清單錄製（一條清單同時只由一個執行緒錄製）與只讀方法不取圖形鎖：它們只讀橋接層表格、只寫自己的清單；
        // 表格的結構變動（建立／釋放物件、索引增刪）都在全停或持獨占映射鎖的協調者本地路徑，與此處的共用映射鎖互斥。
        // 4 個 worker 同時錄製時圖形鎖競爭讓每次呼叫約 3～6 µs。X64ARM_D3D12_RECORD_UNLOCKED=0 恢復全部取鎖。
        static const bool record_unlocked=[] {const auto* value=std::getenv("X64ARM_D3D12_RECORD_UNLOCKED");return !value || std::string_view(value)!="0";}();
        const auto symbol=d3d12->symbol;
        if(pipeline_shader_prepare::service(symbol)){
            bool done=false;
            try{done=d3d12_worker_pipeline(state,memory,*d3d12,mapping_guard);}catch(...){}
            count_scope.accepted=done;
            if(done)state.rep_compare={};
            return done;
        }
        // 描述元建立／複製同樣免圖形鎖（取樣器只查自帶鎖的快取或呼叫執行緒安全的 newSamplerState，不碰編碼狀態；
        // 取鎖時要等提交執行緒整段重播）：D3D12 規定為 free-threaded、應用程式不並行寫同一描述元，
        // 共用的鏡像待更新標記以無鎖點陣設定（電馭判客 Benchmark 每秒約 8 萬次 CopyDescriptors，取全域圖形鎖時每次約 2.8 µs）。
        const bool descriptor_transfer=symbol=="Device.CopyDescriptors" || symbol=="Device.CopyDescriptorsSimple" || symbol=="Device.CreateConstantBufferView";
        if(descriptor_transfer && record_unlocked){
            static const bool direct=[] {
                const auto* value=std::getenv("X64ARM_D3D12_DESCRIPTOR_WORKER_DIRECT");
                return value && std::string_view(value)=="1";
            }();
            if(direct){
                try{
                    if(d3d12_worker_descriptor_transfer(state,memory,*d3d12)){
                        complete_descriptor_transfer(progress);
                        state.rep_compare={};
                        return true;
                    }
                }catch(...){return false;}
            }
        }
        const bool descriptor_write=descriptor_transfer ||
            symbol=="Device.CreateShaderResourceView" || symbol=="Device.CreateUnorderedAccessView" || symbol=="Device.CreateRenderTargetView" || symbol=="Device.CreateDepthStencilView" ||
            symbol=="Device.CreateSampler";
        // Allocator.Reset 不改動共享狀態，同樣免鎖：
        // 取鎖時每次平均 38 µs（等其他持鎖服務）。
        // AddRef／不歸零的 Release 以原子操作改計數，同樣免鎖。
        const bool reference=symbol.ends_with(".AddRef") || symbol.ends_with(".Release");
        // ExecuteCommandLists 只取命令清單快照排入提交執行緒（見 D3D12Submitter），同樣免鎖；沒有提交執行緒時交回協調者。
        // Map／Unmap 快速路徑只查資源表，gpu／gpu_writes 在資源分段鎖內讀寫，也不必排在提交執行緒的重播之後。
        const bool submit=symbol=="Queue.ExecuteCommandLists";
        const bool map=symbol=="Resource.Map" || symbol=="Resource.Unmap";
        // GetDevice：只讀物件表並以原子操作對所屬裝置加計數（見 d3d12_worker_get_device），與參照計數同一類免鎖。
        const bool get_device=symbol.ends_with(".GetDevice");
        // 描述元堆積起點：只讀堆積表，經隱藏回傳指標寫 8 位元組；輸出頁為 COW 時交回協調者（worker 不改映射）。
        // GetResourceAllocationInfo 只依描述計算大小與對齊（不碰後端），同樣經隱藏回傳指標寫 16 位元組。
        const bool heap_start=symbol=="DescriptorHeap.GetCPUDescriptorHandleForHeapStart" || symbol=="DescriptorHeap.GetGPUDescriptorHandleForHeapStart";
        const bool allocation_info=symbol=="Device.GetResourceAllocationInfo";
        const bool fence_value=symbol=="Fence.GetCompletedValue"; // 只讀 fence 值（見 invoke_d3d12 的 Fence 分支）。
        const bool description=symbol=="DescriptorHeap.GetDesc" || symbol=="Resource.GetDesc";
        // 堆積屬性（20 位元組與可省略的旗標）與堆積、佇列描述：只讀物件表，輸出可為 NULL。
        const bool heap_query=symbol=="Resource.GetHeapProperties" || symbol=="Heap.GetDesc" || symbol=="Queue.GetDesc";
        if(heap_query){
            const auto writable=[&](Gpr reg,std::size_t size){const auto out=state.reg(reg);return !out || !memory.native_private_span(GuestAddress{out},size,2).empty();};
            if(symbol=="Resource.GetHeapProperties"?!writable(Gpr::Rdx,20) || !writable(Gpr::R8,4):!writable(Gpr::Rdx,symbol=="Heap.GetDesc"?48U:16U))return false;
        }
        // 現有 UMA 路徑只讀取物件陣列及橋接層物件表。具有 fence 副作用的 EnqueueMakeResident 維持協調者路徑。
        const bool residency=d3d12_worker_residency_service(symbol);
        if(description){
            const auto out=state.reg(Gpr::Rdx);
            const auto size=symbol=="Resource.GetDesc"?56U:16U;
            if(!out || memory.native_private_span(GuestAddress{out},size,2).empty())return false;
        }
        // 複製佈局與分塊資訊：輸出是呼叫端給的數個陣列，任一範圍不是單一私有可寫頁段（例如寫入時複製頁）就交回協調者。
        const bool footprints=symbol=="Device.GetCopyableFootprints" || symbol=="Device.GetCopyableFootprints1",tiling=symbol=="Device.GetResourceTiling";
        if(footprints || tiling){
            const auto writable=[&](std::uint64_t address,std::uint64_t size){
                return !address || !size || (size<=0x10000 && !memory.native_private_span(GuestAddress{address},static_cast<std::size_t>(size),2).empty());};
            try{
                const auto stacked=[&](unsigned n){return memory.load(GuestAddress{state.reg(Gpr::Rsp)+0x28+(n-4)*8ULL},64);};
                if(footprints){
                    const auto count=state.reg(Gpr::R9)&UINT64_C(0xffffffff);
                    if(count>1024 || !writable(stacked(5),count*32) || !writable(stacked(6),count*4) || !writable(stacked(7),count*8) || !writable(stacked(8),8))return false;
                }else{
                    const auto amount=stacked(5);const auto requested=amount?memory.load(GuestAddress{amount},32):0;
                    if(requested>4096 || !writable(state.reg(Gpr::R8),4) || !writable(state.reg(Gpr::R9),12) || !writable(stacked(4),12) ||
                       !writable(amount,4) || !writable(stacked(7),requested*12))return false;
                }
            }catch(...){return false;}
        }
        if(heap_start || allocation_info){
            const auto out=state.reg(Gpr::Rdx);const auto last=out+(allocation_info?15U:7U);
            if(!out || memory.is_copy_on_write(GuestAddress{out}) || memory.is_copy_on_write(GuestAddress{last}))return false;
        }
        if(submit && !d3d12_submitter_)return false;
        // 診斷（X64ARM_TRACE_D3D12_UNLOCKED_MASK=<位元>，預設全開）：逐類關閉免鎖，用來二分與提交執行緒重播的競爭。
        // 1 命令清單錄製、2 描述元寫入、4 參照計數、8 ExecuteCommandLists、16 Map／Unmap、32 其他只讀方法。
        static const unsigned unlocked_mask=[] {const auto* value=std::getenv("X64ARM_TRACE_D3D12_UNLOCKED_MASK");return value?static_cast<unsigned>(std::strtoul(value,nullptr,0)):63U;}();
        const bool unlocked=record_unlocked && (((unlocked_mask&1U) && symbol.starts_with("List.")) || ((unlocked_mask&2U) && descriptor_write) || ((unlocked_mask&4U) && (reference || get_device)) ||
            ((unlocked_mask&8U) && submit) || ((unlocked_mask&16U) && map) ||
            ((unlocked_mask&32U) && (symbol=="Resource.GetGPUVirtualAddress" || symbol=="Device.GetDescriptorHandleIncrementSize" ||
            symbol=="Allocator.Reset" || heap_start || allocation_info || fence_value || description || heap_query || residency || footprints || tiling)));
        std::unique_lock<GraphicsMutex> graphics_lock(graphics_mutex(),std::defer_lock);if(!unlocked)lock_graphics(graphics_lock);
        if(symbol.ends_with(".AddRef") || symbol.ends_with(".Release") || symbol=="Resource.Map" || symbol=="Resource.Unmap"){
            bool done=false;
            try{done=symbol.starts_with("Resource.Map") || symbol=="Resource.Unmap"?d3d12_worker_map(state,memory,*d3d12):d3d12_worker_reference(state,memory,*d3d12);}catch(...){return false;}
            if(!done)return false;
            state.rep_compare={};return true;
        }
        if(get_device){
            bool done=false;
            try{done=d3d12_worker_get_device(state,memory,*d3d12);}catch(...){return false;}
            if(!done)return false;
            state.rep_compare={};return true;
        }
        struct Context {bool previous;~Context(){d3d12_worker_context()=false;d3d12_unlocked_call()=previous;}} context{std::exchange(d3d12_unlocked_call(),unlocked)};
        d3d12_worker_context()=true;
        std::optional<std::uint32_t> result;
        try{result=invoke_d3d12(state,memory,*d3d12);}catch(...){return false;}
        if(result)throw std::logic_error("worker 上的 D3D12 服務意外終止客體");
        // 這三個方法只更新描述元，沒有釋放 Win32 heap 或臨界區段。Retry 的等待者由實際釋放者通知。
        if(descriptor_transfer && unlocked)complete_descriptor_transfer(progress);
        state.rep_compare={};
        return true;
    }
    if(const auto* runtime=detail::runtime_stub_descriptor(stub_base_,state.rip);runtime && crt_character_worker_service(*runtime)){
        try{
            const auto who=resolve_identity();if(who==threads_.items.end())return false;
            if(!crt_case_string_symbol(runtime->symbol)){
                if(invoke_crt_character(state,memory,*runtime,nullptr,who->first))throw std::logic_error("worker 上的 CRT 字元服務意外終止客體");
                state.rep_compare={};
                return true;
            }
            // C locale 的單頁窄／寬字串共用轉換。具名 locale 的寬字串及需要多位元組
            // 轉換的資料沿用完整的 ICU 與碼頁路徑，錯誤參數和例外也由協調者依 ABI 處理。
            const WindowsCall arg(state,memory,*runtime);
            auto symbol=runtime->symbol;
            const bool explicit_locale=symbol.ends_with("_l");
            if(explicit_locale)symbol.remove_suffix(2);
            const bool secure=symbol.ends_with("_s"),upper=symbol.find("upr")!=symbol.npos,wide=symbol.starts_with("_wcs");
            const auto buffer=arg(0),capacity=secure?arg(1):UINT64_MAX;
            if(!buffer || !capacity)return false;
            const std::array<std::uint8_t,256>* mapping=nullptr;
            const auto requested=explicit_locale?arg(secure?2:1):0;
            if(const auto selected=requested?requested:selected_crt_locale(who->first).address){
                const auto locale=runtime_.crt_locales.find(selected);if(locale==runtime_.crt_locales.end())return false;
                if(const auto& ctype=locale->second.categories[2];ctype.codepage){
                    // UTF-7 等有狀態編碼即便輸入全為 ASCII，仍可能需要整串解碼。
                    if(wide || !(ctype.codepage==65001 || (ctype.codepage>=1250 && ctype.codepage<=1258) ||
                                 ctype.codepage==932 || ctype.codepage==936 || ctype.codepage==949 || ctype.codepage==950))return false;
                    const auto& table=windows_crt_character_table(ctype);mapping=upper?&table.upper:&table.lower;
                }
            }
            const auto sp=state.reg(Gpr::Rsp);
            const auto slot=x86_?4U:8U;
            if(!(wide?map_crt_case_window<std::uint16_t>(memory,buffer,capacity,sp,slot,upper,nullptr):
                      map_crt_case_window<std::uint8_t>(memory,buffer,capacity,sp,slot,upper,mapping)))return false;

            arg.return_to(state,secure?0:buffer);
            state.rep_compare={};
            return true;
        }catch(const std::logic_error&){throw;}catch(...){return false;}
    }
    if(const auto* runtime=detail::runtime_stub_descriptor(stub_base_,state.rip);runtime && crt_pure_worker_service(*runtime)){
        std::optional<std::uint32_t> result;
        const auto symbol=runtime->symbol;
        if(symbol=="_strnicmp" || symbol=="_stricmp" || symbol=="_strcmpi" || symbol=="_wcsicmp" || symbol=="_wcsnicmp"){
            // 與協調者相同依呼叫執行緒選定的 CRT locale 摺疊大小寫（selected_crt_locale 與 current_crt_locale 選同一情境）；尚未建立
            // locale 物件就是初始 C locale。locale 物件只在協調者獨占映射鎖或全停時建立／替換，worker 服務持共用鎖期間只讀。
            // 窄字串用 locale 的 256 格小寫表（與協調者共用 windows_crt_character_table）；寬字串在具名 locale 要經 ICU 對應，
            // 交回協調者。錯誤回呼由協調者處理。《Call of Juarez: Gunslinger》以系統 locale 執行，每秒約 1.3 萬次 _stricmp
            // 原本因 TEB 的 ctype 檢視不是 C locale 而全部交回協調者。
            try{
                const WindowsCall arg(state,memory,*runtime);
                const bool wide=symbol.starts_with("_wcs"),bounded=symbol.find("nicmp")!=symbol.npos;
                const auto count=bounded?arg(2):UINT64_MAX;
                if(!arg(0) || !arg(1) || (!wide && bounded && count>INT32_MAX))return false;
                const auto who=resolve_identity();if(who==threads_.items.end())return false;
                const CrtLocaleCategory* ctype=nullptr;
                if(const auto selected=selected_crt_locale(who->first).address){
                    const auto locale=runtime_.crt_locales.find(selected);if(locale==runtime_.crt_locales.end())return false;
                    if(locale->second.categories[2].codepage)ctype=&locale->second.categories[2];
                }
                if(ctype && wide)return false;
                const int order=crt_compare_folded(memory,arg(0),arg(1),count,wide,true,ctype);
                arg.return_to(state,static_cast<std::uint32_t>(order));
                state.rep_compare={};
                return true;
            }catch(...){return false;}
        }
        try{result=invoke_runtime(state,memory,*runtime);}catch(...){return false;}
        if(result)throw std::logic_error("worker 上的 CRT 唯讀服務意外終止客體");
        state.rep_compare={};
        return true;
    }
    if(const auto* runtime=x86_?nullptr:detail::runtime_stub_descriptor(stub_base_,state.rip);runtime && crt_random_worker_service(*runtime)){
        try{
            const WindowsCall arg(state,memory,*runtime);
            const GuestAddress cell{state.gs_base+crt_random_offset(8,crt_random::slot(runtime->family))};
            if(!state.gs_base || memory.is_copy_on_write(cell))return false;
            const bool reseed=runtime->symbol=="srand";
            const auto seed=crt_random::update(memory,cell,reseed,reseed?static_cast<unsigned>(arg(0)):0);
            arg.return_to(state,reseed?0:crt_random_value(seed));
        }catch(...){return false;}
        state.rep_compare={};
        return true;
    }
    if(const auto* runtime=detail::runtime_stub_descriptor(stub_base_,state.rip);runtime && d3dx_math_worker_service(*runtime,x86_)){
        std::optional<std::uint32_t> result;
        try{
            if(!worker_pointer_arguments_private(state,memory,*runtime))return false;
            result=invoke_runtime(state,memory,*runtime);
        }catch(...){return false;}
        if(result)throw std::logic_error("worker 上的 D3DX 數學服務意外終止客體");
        state.rep_compare={};
        return true;
    }
    if(const auto* runtime=detail::runtime_stub_descriptor(stub_base_,state.rip);runtime && user32_rect_worker_service(*runtime)){
        using Rect=std::array<std::int32_t,4>;
        try{
            const WindowsCall arg(state,memory,*runtime);const auto symbol=runtime->symbol;
            const auto read=[&](std::uint64_t p){Rect r{};for(unsigned i=0;i<4;++i)r[i]=static_cast<std::int32_t>(memory.load(GuestAddress{p+i*4},32));return r;};
            const auto writable=[&](std::uint64_t p){memory.check(GuestAddress{p},16,Access::Write);return !memory.is_copy_on_write(GuestAddress{p}) && !memory.is_copy_on_write(GuestAddress{p+15});};
            const auto write=[&](std::uint64_t p,const Rect& r){for(unsigned i=0;i<4;++i)memory.store(GuestAddress{p+i*4},32,static_cast<std::uint32_t>(r[i]));};
            const auto empty=[](const Rect& r){return r[0]>=r[2] || r[1]>=r[3];};
            std::uint64_t result=0;
            const bool reads_two=symbol=="IntersectRect" || symbol=="UnionRect";
            if(!arg(0) || ((symbol=="CopyRect" || symbol=="EqualRect") && !arg(1)) || (reads_two && (!arg(1) || !arg(2))))return false;
            if(symbol=="EqualRect")result=read(arg(0))==read(arg(1));
            else if(symbol=="IsRectEmpty")result=empty(read(arg(0)));
            else{
                Rect out{};
                if(symbol=="SetRect")out={static_cast<std::int32_t>(arg(1)),static_cast<std::int32_t>(arg(2)),static_cast<std::int32_t>(arg(3)),static_cast<std::int32_t>(arg(4))};
                else if(symbol=="SetRectEmpty")out={};
                else if(symbol=="CopyRect")out=read(arg(1));
                else if(symbol=="InflateRect" || symbol=="OffsetRect"){
                    out=read(arg(0));const auto dx=static_cast<std::uint32_t>(arg(1)),dy=static_cast<std::uint32_t>(arg(2));
                    const bool inflate=symbol=="InflateRect";
                    out[0]=static_cast<std::int32_t>(static_cast<std::uint32_t>(out[0])+(inflate?0U-dx:dx));out[1]=static_cast<std::int32_t>(static_cast<std::uint32_t>(out[1])+(inflate?0U-dy:dy));
                    out[2]=static_cast<std::int32_t>(static_cast<std::uint32_t>(out[2])+dx);out[3]=static_cast<std::int32_t>(static_cast<std::uint32_t>(out[3])+dy);
                }else{
                    const auto a=read(arg(1)),b=read(arg(2));
                    if(symbol=="IntersectRect"){const Rect i{std::max(a[0],b[0]),std::max(a[1],b[1]),std::min(a[2],b[2]),std::min(a[3],b[3])};if(!empty(i))out=i;}
                    else if(empty(a))out=empty(b)?Rect{}:b;
                    else if(empty(b))out=a;
                    else out={std::min(a[0],b[0]),std::min(a[1],b[1]),std::max(a[2],b[2]),std::max(a[3],b[3])};
                }
                if(!writable(arg(0)))return false;
                write(arg(0),out);
                result=(symbol=="IntersectRect" || symbol=="UnionRect")?(empty(out)?0U:1U):1U;
            }
            arg.return_to(state,result);
        }catch(const MemoryFault&){return false;}catch(const HostCallFault&){return false;}
        state.rep_compare={};
        return true;
    }
    if(const auto* runtime=detail::runtime_stub_descriptor(stub_base_,state.rip);runtime && kernel32_filetime_worker_service(*runtime)){
        try{
            const WindowsCall arg(state,memory,*runtime);const auto symbol=runtime->symbol;
            // 輸出整段可寫且不在寫入時複製頁（私有化頁面需要獨占映射鎖）才在 worker 寫入；核對都在寫入之前，失敗沒有副作用。
            const auto writable=[&](std::uint64_t p,unsigned size){
                memory.check(GuestAddress{p},size,Access::Write);return !memory.is_copy_on_write(GuestAddress{p}) && !memory.is_copy_on_write(GuestAddress{p+size-1});};
            std::uint64_t result=1;
            if(symbol=="CompareFileTime"){
                const auto left=memory.load(GuestAddress{arg(0)},64),right=memory.load(GuestAddress{arg(1)},64);
                result=left==right?0:left<right?UINT32_MAX:1;
            }else if(symbol=="SystemTimeToFileTime" || symbol=="DosDateTimeToFileTime"){
                filetime_calendar::SystemTimeFields fields{};const bool system=symbol=="SystemTimeToFileTime";
                if(system)for(unsigned i=0;i<8;++i)fields[i]=static_cast<unsigned>(memory.load(GuestAddress{arg(0)+i*2},16));
                else {const auto date=static_cast<std::uint16_t>(arg(0)),time=static_cast<std::uint16_t>(arg(1));
                    fields={1980U+(date>>9),static_cast<unsigned>((date>>5)&15),0,static_cast<unsigned>(date&31),static_cast<unsigned>(time>>11),
                        static_cast<unsigned>((time>>5)&63),static_cast<unsigned>((time&31)*2),0};}
                const auto ticks=filetime_calendar::to_filetime(fields);const auto output=arg(system?1:2);
                if(!ticks || !writable(output,8)){count_scope.accepted=false;return false;}
                memory.store(GuestAddress{output},64,*ticks);
            }else{
                const auto ticks=memory.load(GuestAddress{arg(0)},64);const auto calendar=filetime_calendar::to_calendar(ticks);
                if(!calendar){count_scope.accepted=false;return false;}
                if(symbol=="FileTimeToSystemTime"){
                    if(!writable(arg(1),16)){count_scope.accepted=false;return false;}
                    const auto fields=filetime_calendar::system_time_fields(*calendar,filetime_calendar::filetime_milliseconds(ticks));
                    for(unsigned i=0;i<8;++i)memory.store(GuestAddress{arg(1)+i*2},16,fields[i]);
                }else{
                    const auto& value=*calendar;
                    if(value.tm_year<80 || value.tm_year>207 || !writable(arg(1),2) || !writable(arg(2),2)){count_scope.accepted=false;return false;}
                    const auto date=(static_cast<unsigned>(value.tm_year-80)<<9)|(static_cast<unsigned>(value.tm_mon+1)<<5)|static_cast<unsigned>(value.tm_mday);
                    const auto time=(static_cast<unsigned>(value.tm_hour)<<11)|(static_cast<unsigned>(value.tm_min)<<5)|static_cast<unsigned>(value.tm_sec/2);
                    memory.store(GuestAddress{arg(1)},16,date);memory.store(GuestAddress{arg(2)},16,time);
                }
            }
            arg.return_to(state,result);
        }catch(const MemoryFault&){count_scope.accepted=false;return false;}catch(const HostCallFault&){count_scope.accepted=false;return false;}
        state.rep_compare={};
        return true;
    }
    if(const auto* runtime=x86_?nullptr:detail::runtime_stub_descriptor(stub_base_,state.rip);runtime && kernel32_nls_worker_service(*runtime)){
        try{
            const WindowsCall arg(state,memory,*runtime);const bool wide=runtime->symbol=="WideCharToMultiByte";
            const auto count=std::bit_cast<std::int32_t>(static_cast<std::uint32_t>(arg(3))),capacity=std::bit_cast<std::int32_t>(static_cast<std::uint32_t>(arg(5)));
            const auto used_default=wide?arg(7):0;
            const auto converted=detail::convert_nls_string(memory,wide,static_cast<std::uint32_t>(arg(0)),static_cast<std::uint32_t>(arg(1)),arg(2),count,arg(4),
                                                            capacity,wide?arg(6):0,used_default);
            if(converted.error || (capacity && static_cast<std::size_t>(capacity)<converted.required)){count_scope.accepted=false;return false;}
            // 輸出與 lpUsedDefaultChar 都要能取得原生視窗（排除寫入時複製、可執行頁等）；核對都在寫入之前，失敗沒有副作用。
            thread_local NativeSegments output_segments,flag_segments;
            const bool writes=capacity && !converted.output.empty();
            if((writes && !collect_native_segments(memory,arg(4),converted.output.size(),2,output_segments)) ||
               (used_default && !collect_native_segments(memory,used_default,4,2,flag_segments))){count_scope.accepted=false;return false;}
            if(used_default){
                const std::uint32_t flag=converted.used_default?1U:0U;std::size_t done=0;
                for(const auto& [data,part]:flag_segments){std::memcpy(data,reinterpret_cast<const std::uint8_t*>(&flag)+done,part);done+=part;}
            }
            if(writes){
                std::size_t done=0;
                for(const auto& [data,part]:output_segments){std::memcpy(data,converted.output.data()+done,part);done+=part;}
            }
            arg.return_to(state,converted.required);
        }catch(const MemoryFault&){count_scope.accepted=false;return false;}catch(const HostCallFault&){count_scope.accepted=false;return false;}
        catch(const std::bad_alloc&){count_scope.accepted=false;return false;}
        state.rep_compare={};
        return true;
    }
    if(const auto* runtime=x86_?nullptr:detail::runtime_stub_descriptor(stub_base_,state.rip);runtime && crt_fp_status_worker_service(*runtime)){
        // 與 _controlfp 的 worker 路徑相同的框架核對：入口 ABI 對齊、返回位址與 home 區可讀。
        const auto frame=state.reg(Gpr::Rsp);
        if(frame%16!=8 || frame>UINT64_MAX-40){count_scope.accepted=false;return false;}
        const auto home=memory.native_window(GuestAddress{frame},1);
        if(!home.data || home.after<40){count_scope.accepted=false;return false;}
        std::optional<std::uint32_t> result;
        try{result=invoke_math(state,memory,*runtime);}catch(...){count_scope.accepted=false;return false;}
        if(result)throw std::logic_error("worker 上的浮點狀態服務意外終止客體");
        std::atomic_thread_fence(std::memory_order_seq_cst);state.rep_compare={};
        return true;
    }
    if(const auto* runtime=x86_?nullptr:detail::runtime_stub_descriptor(stub_base_,state.rip);runtime && crt_split_worker_service(*runtime)){
        std::optional<std::uint32_t> result;
        try{
            const WindowsCall arg(state,memory,*runtime);const auto output=arg(1);
            // 共用映射鎖下不得私有化頁面；跨頁的輸出兩頁都要核對。
            if(memory.is_copy_on_write(GuestAddress{output}) || memory.is_copy_on_write(GuestAddress{output+7}))return false;
            result=invoke_runtime(state,memory,*runtime);
        }catch(...){return false;}
        if(result)throw std::logic_error("worker 上的 CRT 分解服務意外終止客體");
        state.rep_compare={};
        return true;
    }
thread_service:
    const auto symbol=detail::stub_service_symbol(stub_base_,state.rip);
    // 已分類的執行緒與計時入口不需再辨識 C++ 尾呼叫及 CRT 服務。
    if(direct_thread)goto thread_identity;
    if(!x86_ && thrd_tail_service(symbol)){
        std::uint32_t argument=0;
        if(symbol=="_Thrd_sleep"){try{argument=msvcp_wait_milliseconds(memory,state.reg(Gpr::Rcx));}catch(...){return false;}}
        const auto target=resolve_service("kernel32.dll",symbol=="_Thrd_sleep"?"Sleep":"SwitchToThread",false);if(!target.value)return false;
        state.reg(Gpr::Rcx)=argument;state.rip=target;state.rep_compare={};return true;
    }
    if(!x86_ && msvcp_ctype_case_worker_service(symbol)){
        const auto* descriptor=detail::runtime_stub_descriptor(stub_base_,state.rip);if(!descriptor)return false;
        try{if(!msvcp_ctype_case_worker(state,memory,*descriptor))return false;}catch(...){return false;}
        state.rep_compare={};return true;
    }
    if(!x86_ && msvcp_lockit_worker_service(symbol)){
        if(!guest_locale_lock_state_.value)return false;
        try{
            const bool constructor=symbol.starts_with("??0");const auto object=state.reg(Gpr::Rcx);
            const GuestAddress owner_cell=guest_locale_lock_state_,recursion_cell{owner_cell.value+4},waiter_cell{owner_cell.value+8};
            const auto self=static_cast<std::uint32_t>(memory.load(GuestAddress{state.gs_base+0x48},32));if(!self)return false;
            const auto target=memory.load(GuestAddress{state.reg(Gpr::Rsp)},64);
            if(constructor){
                if(static_cast<std::uint32_t>(state.reg(Gpr::Rdx)))return false; // 只處理 locale 鎖。
                memory.check(GuestAddress{object},4,Access::Write);
                const auto owner=static_cast<std::uint32_t>(memory.load(owner_cell,32));
                if(owner==self){
                    const auto recursion=static_cast<std::uint32_t>(memory.load(recursion_cell,32));if(recursion==UINT32_MAX)return false;
                    memory.store(recursion_cell,32,recursion+1);
                }else{
                    if(owner || memory.atomic_rmw(owner_cell,32,GuestMemory::AtomicRmw::CompareExchange,self,0)!=0)return false;
                    memory.store(recursion_cell,32,1);
                }
                memory.store(GuestAddress{object},32,0);state.reg(Gpr::Rax)=object;
            }else{
                if(static_cast<std::uint32_t>(memory.load(GuestAddress{object},32)))return false;
                if(static_cast<std::uint32_t>(memory.load(owner_cell,32))!=self || memory.load(waiter_cell,32))return false;
                const auto recursion=static_cast<std::uint32_t>(memory.load(recursion_cell,32));if(!recursion)return false;
                memory.store(recursion_cell,32,recursion-1);if(recursion==1)memory.store(owner_cell,32,0);
                state.reg(Gpr::Rax)=0;
            }
            state.reg(Gpr::Rsp)+=8;state.rip=GuestAddress{target};
        }catch(...){return false;}
        state.rep_compare={};return true;
    }
    if(!x86_ && msvcp_streambuf_lock_service(symbol)){
        const auto* descriptor=detail::runtime_stub_descriptor(stub_base_,state.rip);if(!descriptor)return false;
        if(msvcp_detail::stream_version(descriptor->family)>=110){
            // 無鎖成員：等同 provider 的 done(0)。返回位址在共用映射鎖下讀取。
            std::uint64_t target=0;try{target=memory.load(GuestAddress{state.reg(Gpr::Rsp)},64);}catch(...){return false;}
            state.reg(Gpr::Rax)=0;state.reg(Gpr::Rsp)+=8;state.rip=GuestAddress{target};state.rep_compare={};return true;
        }
        const auto target=resolve_service("kernel32.dll",symbol.starts_with("?_Lock@")?"EnterCriticalSection":"LeaveCriticalSection",false);if(!target.value)return false;
        std::uint64_t lock=0;try{lock=memory.load(GuestAddress{state.reg(Gpr::Rcx)+8},64);}catch(...){return false;}
        if(!lock)return false;
        state.reg(Gpr::Rcx)=lock;state.rip=target;state.rep_compare={};return true;
    }
    if(!x86_ && msvcp_once_tail_service(symbol)){
        // 與協調者的尾跳相同：Context（第四引數）為 NULL，返回位址與影子空間沿用呼叫端，由 InitOnceExecuteOnce 自行返回。
        const auto target=resolve_service("kernel32.dll","InitOnceExecuteOnce",false);if(!target.value)return false;
        state.reg(Gpr::R9)=0;state.rip=target;state.rep_compare={};return true;
    }
thread_identity:
    const auto found=resolve_identity();if(found==threads_.items.end())return false;
    auto& thread=found->second;const auto tid=found->first;const bool current=tid==threads_.current;
    // active 長度只在全停時改變。元素由 resident_commit_slot 發布，只有實際比對它們的服務才參與派送同步。
    detail::ParallelMappingLock::DispatchRead dispatch{detail::parallel_mapping_mutex()};
    const auto on_slot=[&](const GuestThread& candidate){
        dispatch.acquire();
        return std::find(active.begin(),active.end(),&candidate.context)!=active.end();
    };
    // 自旋等鎖期間每圈呼叫，滿設定圈數後每 16 圈核對一次。回傳 true 表示曾放開映射讀鎖：先前取得的客體指標與程序內表格的節點都要
    // 重新核對；本執行緒仍在這個 slot 上執行，自己的節點與暫存器不變。
    const auto let_writer_in=[&](unsigned round){
        if((round&15U) || round<spin_yield_writer_after() || !detail::parallel_mapping_mutex().writer_waiting())return false;
        dispatch.release();mapping_guard.unlock();mapping_guard.lock();
        return true;
    };
    // 映射讀鎖內，客體執行緒表的節點不會增刪。只快取身分和節點位置，不快取可執行狀態、
    // 親和性、加權或派送結果。每個 worker 依共用索引的順序走訪，免在每次讓出或通知時追蹤樹節點。
    // 結束後仍保留的節點會被即時狀態排除，新增、建立失敗回滾或換表後先重取整份索引。
    const auto indexed_threads=[&]() -> std::span<const std::pair<std::uint64_t,const GuestThread*>> {
        struct Snapshot {
            std::uint64_t epoch{};
            std::size_t count{};
            std::vector<std::pair<std::uint64_t,const GuestThread*>> live;
        };
        static thread_local Snapshot snapshot;
        const auto epoch=resident_threads_.identity_epoch.load(std::memory_order_acquire);
        const auto count=threads_.items.size();
        if(snapshot.epoch!=epoch || snapshot.count!=count){
            std::unique_lock<std::mutex> lock;
            const auto& index=resident_thread_index(lock);
            snapshot.live=index.live;
            snapshot.epoch=epoch;
            snapshot.count=count;
        }
        return snapshot.live;
    };
    // 和等待登記共用狀態鎖。每個 worker 只記錄可能有等待者的位址桶，不保存執行緒指標。
    // 同址重用、雜湊碰撞或等待者已離開時，仍以即時等待狀態為準。初始化也要看已通知但尚未取回鎖者。
    const auto has_sync_waiter=[&](ThreadWaitKind kind,std::uint64_t target,bool waking){
        constexpr std::uint8_t slim=1,condition=2,address=4;
        const auto bit=kind==ThreadWaitKind::Slim?slim:kind==ThreadWaitKind::Condition?condition:address;
        const auto bucket=[](std::uint64_t value){return ((value>>2)^(value>>9)^(value>>16))&127U;};
        struct Targets {
            std::uint64_t identity{},epoch{};
            std::array<std::uint8_t,128> possible{};
        };
        static thread_local Targets targets;
        const auto identity=resident_threads_.identity_epoch.load(std::memory_order_acquire);
        const auto epoch=detail::sync_wait_epoch().load(std::memory_order_acquire);
        const bool rebuild=targets.identity!=identity || targets.epoch!=epoch;
        if(rebuild)targets.possible.fill(0);
        else if(!(targets.possible[bucket(target)]&bit))return false;

        bool found=false;
        for(const auto& [id,other]:live_items()){
            (void)id;
            if(other.status!=ThreadStatus::Waiting)continue;
            const auto& wait=other.wait;
            if(wait.handles.empty())continue;
            const auto at=wait.handles[0];
            const bool condition_srw=wait.kind==ThreadWaitKind::Condition && !wait.critical && wait.handles.size()>1;
            if(rebuild){
                if(wait.kind==ThreadWaitKind::Condition){
                    targets.possible[bucket(at)]|=condition;
                    if(condition_srw)targets.possible[bucket(wait.handles[1])]|=slim;
                }else if(wait.kind==ThreadWaitKind::Slim)targets.possible[bucket(at)]|=slim;
                else if(wait.kind==ThreadWaitKind::Address)targets.possible[bucket(at)]|=address;
            }
            if((wait.kind==kind && at==target && (!waking || !wait.signaled)) ||
               (kind==ThreadWaitKind::Slim && condition_srw && wait.handles[1]==target)){
                if(!rebuild)return true;
                found=true;
            }
        }
        if(rebuild){targets.identity=identity;targets.epoch=epoch;}
        return found;
    };
    const auto any_yield_peer=[&](auto&& match){
        static const bool indexed=[]{
            const auto* value=std::getenv("X64ARM_PARALLEL_YIELD_INDEX");
            return !value || std::string_view(value)!="0";
        }();
        const auto mask=UINT64_C(1)<<state.processor_id;
        const auto ready=[&](std::uint64_t id,const GuestThread& candidate){
            return id!=tid && candidate.status==ThreadStatus::Runnable && !candidate.suspended &&
                   (candidate.affinity&mask) && match(id,candidate);
        };
        if(indexed && threads_.items.size()>=8){
            // 重複讓出時略過仍在等待的節點。保留所有當時可執行者，連同自己、已上槽、
            // 暫停或親和性不符者，讓下一個呼叫依當下狀態及原順序重查，不快取讓出結果。
            static const bool narrow=[]{
                const auto* value=std::getenv("X64ARM_PARALLEL_YIELD_RUNNABLE");
                return !value || std::string_view(value)!="0";
            }();
            if(narrow){
                struct Candidates {
                    std::uint64_t identity{},wake{};
                    std::size_t size{},count{};
                    std::array<std::pair<std::uint64_t,const GuestThread*>,16> nodes{};
                };
                static thread_local Candidates candidates;
                const auto identity=resident_threads_.identity_epoch.load(std::memory_order_acquire);
                const auto wake=GuestThreadStatus::wake_epoch();
                if(candidates.identity==identity && candidates.size==threads_.items.size() &&
                   candidates.wake==wake){
                    for(std::size_t i=0;i<candidates.count;++i){
                        const auto& [id,candidate]=candidates.nodes[i];
                        if(ready(id,*candidate))return true;
                    }
                    return false;
                }
                // 只有完整走訪且全部放得下時才發布，提前找到接手者不留下不完整的集合。
                candidates.identity=0;
                std::size_t count=0;
                for(const auto& item:indexed_threads()){
                    if(item.second->status!=ThreadStatus::Runnable)continue;
                    if(ready(item.first,*item.second))return true;
                    if(count<candidates.nodes.size())candidates.nodes[count]=item;
                    ++count;
                }
                if(count<=candidates.nodes.size()){
                    candidates.count=count;candidates.size=threads_.items.size();
                    candidates.wake=wake;candidates.identity=identity;
                }
                return false;
            }
            for(const auto& [id,candidate]:indexed_threads())if(ready(id,*candidate))return true;
        }else{
            for(const auto& [id,candidate]:threads_.items)if(ready(id,candidate))return true;
        }
        return false;
    };
    // 通知與讓出共用同一份節點索引。等待中的 handle 和派送位置隨時可改變，每次都在原有鎖內重查。
    const auto indexed_signals=[]{
        static const bool enabled=[]{
            const auto* value=std::getenv("X64ARM_PARALLEL_SIGNAL_INDEX");
            return !value || std::string_view(value)!="0";
        }();
        return enabled;
    };
    const auto object_waited=[&](const auto& same_object,bool* off_slot=nullptr){
        bool waiting=false;
        const auto visit=[&](std::uint64_t id,const GuestThread& other){
            if(other.status!=ThreadStatus::Waiting ||
               !std::any_of(other.wait.handles.begin(),other.wait.handles.end(),same_object))return false;
            waiting=true;
            if(!off_slot)return true;
            if(id==threads_.current || on_slot(other))return false;
            *off_slot=true;
            return true;
        };
        if(threads_.items.size()>=8 && indexed_signals()){
            for(const auto& [id,other]:indexed_threads())if(visit(id,*other))break;
        }else{
            for(const auto& [id,other]:threads_.items)if(visit(id,other))break;
        }
        return waiting;
    };
    // 本程序互斥鎖是否有人在等：執行緒等待、執行緒池已登錄等待與已武裝的等待封包都算。worker 的本地取得／釋放遇到就交回協調者，
    // 由協調者的 hand_off_released_mutex／resolve_thread_waits 依原本順序交接。
    const auto local_mutex_waited=[&](std::uint64_t target_handle,std::uint64_t mutex_id){
        // 取得與釋放都已核對 target_handle 對應的本程序互斥鎖。映射讀鎖內
        // 控制代碼表不變，只有一個參照時不必為每個等待中的代碼再查一次表。
        static const bool exact=[]{
            const auto* value=std::getenv("X64ARM_PARALLEL_MUTEX_EXACT");
            return !value || std::string_view(value)!="0";
        }();
        const bool unique=exact && runtime_.wait_objects.mutex_references(mutex_id)==1;
        const auto same_mutex=[&](std::uint64_t handle){
            if(unique)return handle==target_handle;
            const auto other=runtime_.wait_objects.find(handle);
            return other!=runtime_.wait_objects.end() && other->second.kind==WaitObject::Kind::Mutex && other->second.mutex==mutex_id;
        };
        for(const auto& [id,wait]:registered_waits_){(void)id;if(same_mutex(wait.target))return true;}
        for(const auto& [id,wait]:wait_completion_packets_){(void)id;if(wait.phase==WaitCompletionPacketState::Phase::Armed && same_mutex(wait.target))return true;}
        return object_waited(same_mutex);
    };
    if(direct_thread)goto thread_arguments;
    if(const auto* runtime=x86_?detail::runtime_stub_descriptor(stub_base_,state.rip):nullptr;runtime && crt_x87_worker_service(*runtime)){
        // 全部 x87 例外已遮罩且沒有待處理例外時計算中不會拋出；先核對返回位址、堆疊參數與 errno 格位，
        // 之後的狀態提交不會再故障，不留下半套 x87 狀態給協調者重做。
        const auto errno_cell=thread.errno_cell?thread.errno_cell:current?runtime_.errno_cell:0;
        if(!errno_cell || (state.x87_control&0x3fU)!=0x3fU || (state.x87_status&0x80U))return false;
        const bool x87_register=runtime->symbol.starts_with("_CI") || runtime->symbol.starts_with("_ftol");
        const auto* operation=x87_register?nullptr:scalar_math_operation(*runtime);
        if(!x87_register && !operation)return false;
        std::optional<std::uint32_t> result;
        try{
            const auto stack_bytes=x87_register?4U:runtime->symbol.ends_with('f')?8U:12U;
            memory.check(GuestAddress{state.reg(Gpr::Rsp)},stack_bytes,Access::Read);
            memory.check(GuestAddress{errno_cell},4,Access::Write);
            if(x87_register)result=invoke_x87_crt_math(state,memory,*runtime,errno_cell);
            else invoke_scalar_math(state,memory,*runtime,*operation,errno_cell,true);
        }catch(...){return false;}
        if(result)throw std::logic_error("worker 上的 CRT x87 數學服務意外終止客體");
        count_scope.accepted=true;state.rep_compare={};
        return true;
    }
    if((!x86_ && (symbol=="ReadFile" || symbol=="WriteFile")) || (x86_ && symbol=="ReadFile")){
        bool completed=false;
        struct GuardScope {~GuardScope(){detail::worker_mapping_guard()=nullptr;}} guard_scope;detail::worker_mapping_guard()=&mapping_guard;
        try{
            if(!x86_ && pipe_io_worker_enabled() && thread.wait.kind!=ThreadWaitKind::FileIo)completed=pipe_io_worker(state,memory,symbol=="WriteFile");
            if(!completed && symbol=="ReadFile" && (x86_?x86_file_read_worker_enabled():file_read_worker_enabled()))completed=file_read_worker(state,memory);
        }catch(const MemoryFault&){completed=false;}catch(const HostCallFault&){completed=false;}
        catch(const std::runtime_error&){completed=false;}
        count_scope.accepted=completed;
        if(completed)state.rep_compare={};
        return completed;
    }
    if(!x86_ && (symbol=="fread" || symbol=="fseek" || symbol=="_fseeki64")){
        const auto* descriptor=detail::runtime_stub_descriptor(stub_base_,state.rip);
        const auto errno_cell=thread.errno_cell?thread.errno_cell:current?runtime_.errno_cell:0;
        const bool completed=descriptor && crt_file_worker_service(*descriptor) && invoke_parallel_crt_file(state,memory,*descriptor,tid,errno_cell);
        count_scope.accepted=completed;
        if(completed)state.rep_compare={};
        return completed;
    }
    if(const auto* runtime=x86_?nullptr:detail::runtime_stub_descriptor(stub_base_,state.rip);runtime && crt_scan_worker_service(*runtime)){
        // locale 與 printf 的 worker 路徑相同：沒有指定時取本執行緒選定的 CRT locale，尚未建立則用初始 locale（與協調者建立的預設內容相同）。
        const auto locale_handle=selected_crt_locale(tid).address;
        static const CrtLocaleObject initial_locale{};const CrtLocaleObject* scan_locale=&initial_locale;
        if(locale_handle){const auto entry=runtime_.crt_locales.find(locale_handle);if(entry==runtime_.crt_locales.end()){count_scope.accepted=false;return false;}scan_locale=&entry->second;}
        const crt_scan_worker::Context context{thread.errno_cell?thread.errno_cell:current?runtime_.errno_cell:0,scan_locale};
        struct ScanActive {~ScanActive(){crt_scan_worker::active=nullptr;}} scan_active;crt_scan_worker::active=&context;
        const auto saved=state;
        std::optional<std::uint32_t> result;
        try{result=invoke_crt_scan(state,memory,*runtime);}
        catch(...){state=saved;count_scope.accepted=false;return false;}
        if(result)throw std::logic_error("worker 上的 CRT 字串掃描意外終止客體");
        state.rep_compare={};
        return true;
    }
    if(parallel_crt_format_service(state.rip)){
        const auto completed=invoke_parallel_crt_format(state,memory,tid);
        count_scope.accepted=completed;
        if(completed)state.rep_compare={};
        return completed;
    }
thread_arguments:
    const unsigned unit=x86_?4U:8U;
    const auto error_offset=static_cast<unsigned>(x86_?X64ARM_TLS_X86_ERROR_OFFSET:X64ARM_TLS_X64_ERROR_OFFSET);
    // 所有存取先驗證。native_window 排除 COW、可執行寫入、外部 backing 及跨映射；
    // 失敗留給協調者處理，不在 worker 內改變映射或吞掉客體例外。
    const auto pointer=[&](std::uint64_t address,unsigned size,unsigned access,bool across_pages=false)->void* {
        if((address&(std::min(size,unit)-1U)) || address>UINT64_MAX-size ||
           (x86_ && (address>UINT32_MAX || size>UINT64_C(0x100000000)-address)))return nullptr;
        // 一般 WindowsCall 在寫入後讀取返回位址；輸出若與返回槽重疊，交回完整路徑。
        const auto sp=state.reg(Gpr::Rsp);
        if((access&2U) && (sp>UINT64_MAX-unit || (address<sp+unit && address+size>sp)))return nullptr;
        // 對齊的 4／8 byte 存取不跨客體頁；沿用相同原生權限，避免每次 API
        // 都經 native_pointer 重寫全體 worker 共用的 JIT 頁面快取與 ready 旗標。
        const auto window=memory.native_window(GuestAddress{address},access);
        if(window.data && window.after>=size)return window.data;
        if(!across_pages || !window.data)return nullptr;
        // 連續陣列中的結構可能橫跨兩頁。只接受整段都符合權限、共用同一份私有配置的範圍。
        const auto bytes=memory.native_private_span(GuestAddress{address},size,access);
        return bytes.empty()?nullptr:bytes.data();
    };
    // 客體欄位可能同時被其他 worker 或協調者讀寫（臨界區段擁有者與遞迴次數、SRW 字組、TEB 錯誤碼等）：依長度以單一
    // 自然寬度存取（對齊時為單次原子讀寫），不呼叫執行期長度的 memcpy。libc 對小長度可能分段複製而撕裂：x86 臨界區段
    // 擁有者 0x80000001 釋放中被另一 worker 讀成 0x80000000，該執行緒誤判自己持有而遞迴取得，之後 Leave 中止
    //（x86 兩執行緒競爭同一臨界區段，2 vCPU 必現；x64 擁有者為 8 位元組，未出現）。
    const auto load=[](const void* source,unsigned size)->std::uint64_t {
        const bool aligned=!(reinterpret_cast<std::uintptr_t>(source)&(size-1U));
        switch(size){
        case 1:return __atomic_load_n(static_cast<const std::uint8_t*>(source),__ATOMIC_RELAXED);
        case 2:{if(aligned)return __atomic_load_n(static_cast<const std::uint16_t*>(source),__ATOMIC_RELAXED);std::uint16_t v;std::memcpy(&v,source,2);return v;}
        case 4:{if(aligned)return __atomic_load_n(static_cast<const std::uint32_t*>(source),__ATOMIC_RELAXED);std::uint32_t v;std::memcpy(&v,source,4);return v;}
        case 8:{if(aligned)return __atomic_load_n(static_cast<const std::uint64_t*>(source),__ATOMIC_RELAXED);std::uint64_t v;std::memcpy(&v,source,8);return v;}
        default:{std::uint64_t value=0;std::memcpy(&value,source,std::min(size,8U));return value;}
        }
    };
    const auto put=[](void* destination,std::uint64_t value,unsigned size){
        const bool aligned=!(reinterpret_cast<std::uintptr_t>(destination)&(size-1U));
        switch(size){
        case 1:__atomic_store_n(static_cast<std::uint8_t*>(destination),static_cast<std::uint8_t>(value),__ATOMIC_RELAXED);return;
        case 2:{const auto v=static_cast<std::uint16_t>(value);if(aligned)__atomic_store_n(static_cast<std::uint16_t*>(destination),v,__ATOMIC_RELAXED);else std::memcpy(destination,&v,2);return;}
        case 4:{const auto v=static_cast<std::uint32_t>(value);if(aligned)__atomic_store_n(static_cast<std::uint32_t*>(destination),v,__ATOMIC_RELAXED);else std::memcpy(destination,&v,4);return;}
        case 8:{if(aligned)__atomic_store_n(static_cast<std::uint64_t*>(destination),value,__ATOMIC_RELAXED);else std::memcpy(destination,&value,8);return;}
        default:std::memcpy(destination,&value,std::min(size,8U));return;
        }
    };
    const auto sp=state.reg(Gpr::Rsp);
    auto* stack=pointer(sp,unit,1);if(!stack || sp>UINT64_MAX-unit)return false;
    const auto target=load(stack,unit);
    std::array<std::uint64_t,3> arguments{state.reg(Gpr::Rcx),state.reg(Gpr::Rdx),state.reg(Gpr::R8)};
    auto& first=arguments[0];auto& second=arguments[1];
    unsigned argument_count=0;
    if(x86_){
        const auto count=context_service_arguments(symbol);if(!count)return false;
        argument_count=*count;
        const auto extent=std::uint64_t{argument_count+1}*unit;
        if(extent>UINT64_C(0x100000000)-sp)return false;
        // 在任何客體副作用前核對全部引數；逐槽讀取容許合法框架跨頁。
        for(unsigned n=0;n<argument_count;++n){
            auto* slot=pointer(sp+(n+1)*unit,unit,1);if(!slot)return false;
            arguments[n]=load(slot,unit);
        }
    }
    std::uint64_t result=0;
    // 與一般服務一樣，服務邊界保持客體可見的記憶體順序；不依賴宿主是否已授權 TSO。
    std::atomic_thread_fence(std::memory_order_seq_cst);
    // Win32 CRT 的 malloc／free 與協調者相同配置在 process heap（guest_heap_allocate 的預設 heap），區塊格式與 HeapAlloc 相同：
    // 映射成 HeapAlloc(process heap, 0, size)／HeapFree(process heap, 0, block)，共用同一段串列與鎖。free(NULL) 直接返回；
    // 串列空、大型區塊、非本 heap 的區塊與損毀標頭交回協調者（errno、new handler 與大型區塊都在那裡處理）。
    //《Call of Juarez: Gunslinger》遊玩中每秒約 1.7 萬次 free、7 千次 malloc 原本每次往返協調者。X64ARM_X86_CRT_HEAP_WORKER=0 關閉。
    // realloc 依引數分成四種：NULL 區塊等同 malloc(大小)、大小 0 等同 free(區塊) 並返回 NULL（都併入下方的級距串列路徑）；
    // 配置區內的區塊在同級距內原地保留，放大時取新區塊、複製、把舊區塊推回串列（見下方 crt_regrow）；一般 heap 的區塊交回協調者。
    // 遊戲引擎的動態陣列與字串常以 realloc(NULL, n) 起頭、逐步放大，原本每次都往返協調者。X64ARM_X86_CRT_HEAP_WORKER=0 關閉。
    const bool crt_realloc=x86_ && symbol=="realloc";
    const bool realloc_new=crt_realloc && !first,realloc_release=crt_realloc && first && !second;
    const bool crt_regrow=crt_realloc && first && second;
    const bool crt_heap=x86_ && (symbol=="malloc" || symbol=="free" || realloc_new || realloc_release);
    if(performance_clock){
        auto* output=pointer(first,8,2);if(!output)return false;
        // 只快取入口分類。主機時鐘每次都讀取同一單調時間軸，不更新共享時間頁。
        const auto value=symbol=="QueryPerformanceFrequency"?UINT64_C(10000000):detail::monotonic_ticks();
        put(output,value,8);result=1;
    }else if(local_yield){
        // Sleep(0)：有同處理器可接手的就緒執行緒才讓出，否則立即返回，與 SwitchToThread 同一判斷（Sleep 無回傳值）。
        //《Tomb Raider》2013 工作執行緒每秒約 4 萬次 Sleep(0)，原本每次都經協調者往返。
        if(symbol=="Sleep" && (first || !parallel_sleep_zero_enabled()))return false;
        if(active.empty() || state.processor_id>=64)return false;
        // Sleep(0) 讓出後呼叫者仍就緒：排程器依優先序選人，就緒者優先序都低於呼叫者時會立即選回呼叫者，等同直接返回，
        // 不必為此交回協調者全停。SwitchToThread 可讓給同處理器任何就緒者（含較低優先序），維持原判斷。
        //《Tomb Raider》2013 1080p 重場景約 17% 的 Sleep(0) 拒絕屬此類。X64ARM_PARALLEL_SLEEP_ZERO_PRIORITY=0 恢復不分優先序。
        static const bool by_priority=[] {const auto* value=std::getenv("X64ARM_PARALLEL_SLEEP_ZERO_PRIORITY");return !value || std::string_view(value)!="0";}();
        const int caller_priority=symbol=="Sleep" && by_priority?thread.effective_priority(runtime_.process_priority_class,runtime_.process_background):INT32_MIN;
        std::uint64_t now=0;
        bool throttled=false;
        const bool peer=any_yield_peer([&](std::uint64_t id,const GuestThread& other){
            // 主 context 位於呼叫端，其餘位於執行緒表。已取得別的 worker 者是
            // running，不能當成目前處理器尚可接手的 ready 執行緒。
            const bool running=id==threads_.current || on_slot(other);
            if(!running){
                const int priority=other.effective_priority(runtime_.process_priority_class,runtime_.process_background);
                if(priority<caller_priority)return false;
                // 只合併兩條低優先序背景執行緒間的重複互讓。一般工作執行緒可能正等佇列更新，
                // 即使剛讓出也應立即接手。不可延後有期限、MMCSS 或剛獲得喚醒加權的工作。
                // 只在派送讀鎖內讀取已離槽者的讓出紀錄。時間從實際讓出起算，略過不延長期限，
                // 協調者仍可隨時選它接手阻塞的槽。SwitchToThread 與較高優先序的候選不受影響。
                static const bool recent_yield=[] {
                    const auto* park=std::getenv("X64ARM_PARALLEL_SLEEP0_PARK");
                    const auto* value=std::getenv("X64ARM_RECENT_SLEEP0");
                    return (!park || *park!='1') && (!value || *value!='0');
                }();
                if(recent_yield && priority==caller_priority && thread.priority<0 && other.priority<0 &&
                   !thread.multimedia.handle && !other.multimedia.handle &&
                   !thread.work_deadline_boost && !other.work_deadline_boost &&
                   !thread.dynamic_priority_boost && !other.dynamic_priority_boost &&
                   thread.sleep_zero_ticks && other.sleep_zero_ticks){
                    if(!now)now=detail::monotonic_ticks();
                    if(now-std::min(thread.sleep_zero_ticks,other.sleep_zero_ticks)<UINT64_C(300))return false;
                }
                // 診斷：X64ARM_TRACE_SLEEP0=1 依擋住讓出的就緒候選狀態分類（停在服務入口、有待處理請求、CPU trap、
                // 優先序低於呼叫者、其他），每 2^14 次輸出，用來判斷全停後是否真的換得到 vCPU。
                static const bool trace=std::getenv("X64ARM_TRACE_SLEEP0")!=nullptr;
                if(trace){
                    static std::atomic<std::uint64_t> counts[6]{};
                    const auto pending=resident_service_requests_.find(id);
                    const unsigned kind=handles(other.context.rip)?0U:(pending!=resident_service_requests_.end() && pending->second==other.context.rip)?1U:
                        other.context.pending_cpu_trap?2U:other.effective_priority(runtime_.process_priority_class,runtime_.process_background)<
                        thread.effective_priority(runtime_.process_priority_class,runtime_.process_background)?3U:4U;
                    counts[kind].fetch_add(1,std::memory_order_relaxed);
                    if(!(counts[5].fetch_add(1,std::memory_order_relaxed)+1 & 0x3fffU))
                        std::fprintf(stderr,"[sleep0] stub=%llu pending=%llu trap=%llu lower=%llu other=%llu\n",
                            static_cast<unsigned long long>(counts[0].load()),static_cast<unsigned long long>(counts[1].load()),static_cast<unsigned long long>(counts[2].load()),
                            static_cast<unsigned long long>(counts[3].load()),static_cast<unsigned long long>(counts[4].load()));
                }
                // 讓出節流（X64ARM_PARALLEL_SLEEP_ZERO_YIELD_US=<微秒>，預設 0＝不節流）：同一客體執行緒在這段時間內已經由協調者讓出過，
                // 這次就當成沒有切換直接返回。核心數充足的真機上 Sleep(0)／SwitchToThread 幾乎都立即返回；vCPU 少於想跑的執行緒時
                // 每次讓出都要協調者換手，空轉等待的工作執行緒每秒上萬次，協調者成為全體的瓶頸（Detroit: Become Human、仁王）。
                // 等待中的就緒執行緒仍由下一次讓出、時間片輪替與搶占計畫取得 vCPU。
                static const std::uint64_t yield_throttle=[] {const auto* value=std::getenv("X64ARM_PARALLEL_SLEEP_ZERO_YIELD_US");
                    return (value && *value?std::strtoull(value,nullptr,10):UINT64_C(0))*10U;}();
                if(yield_throttle){
                    thread_local std::array<std::pair<std::uint64_t,std::uint64_t>,64> recent{};
                    auto& slot=recent[tid&63U];
                    if(!now)now=detail::monotonic_ticks();
                    if(slot.first==tid && now-slot.second<yield_throttle){throttled=true;return true;}
                    slot={tid,now};
                }
                return true;
            }
            return false;
        });
        if(peer && !throttled)return false;
        result=0; // 沒有可接手者；依 Windows 契約不做排程切換。
    }else if(symbol.size()>=std::string_view("DeleteCriticalSection").size() && cs_lifecycle_service(symbol)){
        // 與協調者路徑（windows_threads.cpp）相同的客體欄位：DebugInfo（指標寬）、LockCount、RecursionCount、OwningThread、
        // LockSemaphore、SpinCount。只處理客體字組協定下「未登錄」的物件：已登錄者（曾競爭、條件變數、刪除時仍有等待者）
        // 要重設或移除宿主紀錄，loader lock 與要配置 DebugInfo 的旗標、保留旗標錯誤也一律交回協調者。
        // 這裡只讀登錄表（修改只在協調者的獨占映射鎖下），不配置記憶體。
        const auto bytes=x86_?24U:40U;
        if(!guest_critical_enabled() || first==peb_base_.value+0x800 || runtime_.critical_sections.contains(first))return false;
        auto* base=static_cast<std::uint8_t*>(pointer(first,bytes,2,true));if(!base)return false;
        auto* lock=base+unit;auto* recursion=base+unit+4;auto* owner=base+unit+8;auto* semaphore=base+2*unit+8;auto* spin=base+3*unit+8;
        const std::uint64_t no_debug=x86_?UINT32_MAX:UINT64_MAX;
        if(symbol=="SetCriticalSectionSpinCount"){
            // 未登錄時只有客體欄位保存次數。與 adopt_critical 相同，只取指標寬欄位的低 32 位。
            // 對同一物件同時設定也要各自取得前值，不能拆成獨立的讀取和寫入。
            if(load(base,unit)!=no_debug || reinterpret_cast<std::uintptr_t>(spin)%unit)return false;
            const auto count=static_cast<std::uint32_t>(second);
            result=x86_?__atomic_exchange_n(reinterpret_cast<std::uint32_t*>(spin),count,__ATOMIC_SEQ_CST)
                       :static_cast<std::uint32_t>(__atomic_exchange_n(reinterpret_cast<std::uint64_t*>(spin),count,__ATOMIC_SEQ_CST));
        }else if(symbol=="DeleteCriticalSection"){
            const auto debug=load(base,unit);
            if(debug==no_debug){
                // 已初始化、沒有 DebugInfo（協調者會直接接手後刪除）。由其他執行緒持有時協調者另有診斷與嚴格模式：交回。
                const auto word=static_cast<std::uint32_t>(load(lock,4));
                if(word!=UINT32_MAX && word!=0x7fffffffU && load(owner,unit)!=thread_identifier(tid))return false;
                // 同完整服務，重設擁有權與鎖字，原有 SpinCount 留到下一次初始化。
                put(semaphore,0,unit);put(owner,0,unit);put(recursion,0,4);put(lock,UINT32_MAX,4);put(base,0,unit);
            }else if(!debug && !load(semaphore,unit)){
                // 全零（未初始化或已刪除）：與 RtlDeleteCriticalSection 相同只把結構清零。
                put(spin,0,unit);put(owner,0,unit);put(recursion,0,4);put(lock,0,4);
            }else return false;
            result=0;
        }else{
            const auto flags=symbol=="InitializeCriticalSectionEx"?static_cast<std::uint32_t>(arguments[2]):0U;
            if(flags&0xf0000000U)return false; // 保留位元（ERROR_INVALID_PARAMETER）與 FORCE_DEBUG_INFO（配置 DebugInfo）
            const auto spin_count=symbol=="InitializeCriticalSection"?0U:static_cast<std::uint32_t>(second);
            // 新配置的記憶體可能殘留任意值：先清其他欄位，最後寫 DebugInfo（未登錄物件以它判斷已初始化）。
            put(semaphore,0,unit);put(owner,0,unit);put(recursion,0,4);put(spin,spin_count,unit);put(lock,UINT32_MAX,4);put(base,no_debug,unit);
            result=1;
        }
    }else if(crt_heap && symbol=="free" && !first)result=0;
    else if(crt_regrow){
        using namespace detail::guest_heap_layout;
        if(!guest_heap_chunked_ || !guest_heap_state_.value || !guest_heap_contains(first)){note_worker_heap(9);return false;}
        // chunk 標頭在發布後不變：級距、區塊大小與擁有者不必持鎖讀取。私有 heap 的區塊（擁有者非零）交回協調者。
        const auto chunk=first&~(guest_heap_chunk-1);
        const auto header=memory.native_window(GuestAddress{chunk},1);
        if(!header.data || header.after<32 || load(header.data,8)!=guest_heap_magic){note_worker_heap(10);return false;}
        const auto* bytes=static_cast<const std::uint8_t*>(header.data);
        const auto old_class=load(bytes+8,8),old_block=load(bytes+16,8),owner=load(bytes+24,8);
        if(!valid_block(first,old_class,old_block) || owner){note_worker_heap(11);return false;}
        if(second<=old_block)result=first; // 與協調者相同：不超過級距大小就原地保留。
        else{
            if(second>guest_heap_small_limit+guest_heap_aligned_header){note_worker_heap(1);return false;}
            const auto heap_lock=runtime_.heap_locks.find(process_heap);
            if(heap_lock!=runtime_.heap_locks.end() && heap_lock->second.owner){note_worker_heap(3);return false;}
            const auto new_class=guest_heap_class(second);
            auto* guard=pointer(guest_heap_state_.value,4,3);if(!guard){note_worker_heap(5);return false;}
            std::atomic_ref lock(*static_cast<std::uint32_t*>(guard));std::uint32_t expected=0;
            if(!lock.compare_exchange_strong(expected,1,std::memory_order_acquire)){
                // 與 malloc／free 相同：鎖由同批 worker 短暫持有，交由既有的重試流程。
                static const bool enabled=[] {const auto* setting=std::getenv("X64ARM_X86_HEAP_RETRY");
                    return !setting || std::string_view(setting)!="0";}();
                if(enabled)progress=ResidentServiceProgress::Retry;
                note_worker_heap(7);return false;
            }
            struct Unlock {std::atomic_ref<std::uint32_t> lock;~Unlock(){lock.store(0,std::memory_order_release);}} unlock{lock};
            auto* new_head=pointer(guest_heap_state_.value+guest_heap_heads+new_class*8,8,3);
            auto* old_head=pointer(guest_heap_state_.value+guest_heap_heads+old_class*8,8,3);
            if(!new_head || !old_head){note_worker_heap(8);return false;}
            // 以下全部核對完才動手：新區塊（串列頭）的 chunk 標頭、串列下一個、兩個區塊的逐頁視窗與返回位址格。
            const auto fresh=load(new_head,8);
            if(!fresh || !guest_heap_contains(fresh) || fresh==first){note_worker_heap(9);return false;}
            const auto fresh_header=memory.native_window(GuestAddress{fresh&~(guest_heap_chunk-1)},1);
            if(!fresh_header.data || fresh_header.after<32 || load(fresh_header.data,8)!=guest_heap_magic){note_worker_heap(10);return false;}
            const auto* fresh_bytes=static_cast<const std::uint8_t*>(fresh_header.data);
            if(load(fresh_bytes+8,8)!=new_class || !valid_block(fresh,new_class,load(fresh_bytes+16,8)) || load(fresh_bytes+24,8)){note_worker_heap(11);return false;}
            if((fresh<sp+unit && fresh+old_block>sp) || (first<sp+unit && first+8>sp)){note_worker_heap(13);return false;}
            struct Span {const void* source;void* destination;std::size_t size;};
            std::array<Span,8> spans{};std::size_t span_count=0;
            for(std::uint64_t at=0;at<old_block;){
                const auto source=memory.native_window(GuestAddress{first+at},at?1U:3U),destination=memory.native_window(GuestAddress{fresh+at},3U);
                if(!source.data || !source.after || !destination.data || !destination.after || span_count==spans.size()){note_worker_heap(12);return false;}
                const auto size=std::min<std::uint64_t>({source.after,destination.after,old_block-at});
                spans[span_count++]={source.data,destination.data,static_cast<std::size_t>(size)};at+=size;
            }
            if(spans[0].size<8){note_worker_heap(12);return false;} // 串列指標在區塊前 8 bytes（16 對齊，不跨頁）。
            const auto next=load(spans[0].destination,8);
            if(next && (!guest_heap_contains(next) || next==fresh)){note_worker_heap(14);return false;}
            put(new_head,next,8);
            // 新區塊的串列指標由舊內容覆蓋；舊區塊複製完才接回原級距串列。
            for(std::size_t n=0;n<span_count;++n)std::memcpy(spans[n].destination,spans[n].source,spans[n].size);
            put(const_cast<void*>(spans[0].source),load(old_head,8),8);put(old_head,first,8);
            guest_heap_mutations_+=2;result=fresh;
        }
        note_worker_heap(0);
    }else if((x86_ || parallel_private_heap_enabled()) && (symbol=="HeapAlloc" || symbol=="HeapFree" || symbol=="HeapSize" || crt_heap)){
        using namespace detail::guest_heap_layout;
        const bool allocating=symbol=="HeapAlloc" || symbol=="malloc" || realloc_new,freeing=symbol=="HeapFree" || symbol=="free" || realloc_release;
        const auto heap=crt_heap?process_heap:first,value=crt_heap?(realloc_new?second:first):arguments[2];const auto flags=crt_heap?0U:static_cast<std::uint32_t>(second);
        if((x86_?!guest_heap_chunked_:!guest_heap_base_) || !guest_heap_state_.value || (flags&~(allocating?9U:1U)) ||
           (allocating && value>guest_heap_small_limit+guest_heap_aligned_header)){note_worker_heap(1);return false;}
        // x64 的 process heap 串列另有每執行緒快取，配置由客體常式與協調者處理（交到這裡的是串列空、大型或鎖定，worker 也無法完成）。
        // 釋放 chunk 區塊則與私有 heap 相同：持狀態頁鎖推回全域串列（客體常式取同一把鎖；協調者的延後串列在它下次持鎖時發布）。
        //《Forza Horizon 6》開機到標題約 2.3 萬次經服務的 process heap 小區塊釋放原本都交回協調者全停。
        if(!x86_ && heap==process_heap && allocating){note_worker_heap(2);return false;}
        const auto heap_lock=runtime_.heap_locks.find(heap);
        if(heap_lock!=runtime_.heap_locks.end() && heap_lock->second.owner){note_worker_heap(3);return false;}
        auto private_heap=guest_private_heaps_.end();
        if(heap!=process_heap){
            if(!runtime_.private_heaps.contains(heap)){note_worker_heap(4);return false;}
            private_heap=guest_private_heaps_.find(heap);
            if(private_heap==guest_private_heaps_.end() || private_heap->second.heads.empty()){note_worker_heap(4);return false;}
        }
        // Win32 沒有直接改串列的客體常式。所有 worker 共用狀態頁的鎖，
        // 連同私有 heap 串列頭與 HeapWalk 變動世代一起發布；協調者只在全體停妥後操作。
        auto* guard=pointer(guest_heap_state_.value,4,3);if(!guard){note_worker_heap(5);return false;}
        std::atomic_ref lock(*static_cast<std::uint32_t*>(guard));std::uint32_t expected=0;
        // x64 的鎖也由客體常式在 worker 上短暫持有（數個指令）；Win64 的 Retry 只用於臨界區段，短暫自旋後交回協調者。
        if(!x86_){
            bool acquired=false;
            for(unsigned spin=0;spin<64 && !acquired;++spin){
                std::uint32_t idle=0;acquired=lock.compare_exchange_weak(idle,1,std::memory_order_acquire);
#if defined(__aarch64__)
                if(!acquired)__asm__ __volatile__("yield");
#endif
            }
            if(!acquired){note_worker_heap(6);return false;}
        }else if(!lock.compare_exchange_strong(expected,1,std::memory_order_acquire)){
            // 鎖由同批 worker 持有；其完成服務或協調者要求一致邊界時，既有信箱會喚醒重試者。
            // 只在競爭時讀取一次 A/B 設定；此診斷區段只計碰撞，不代表完整 API 或等待成本。
            std::optional<entry_runtime_profile::Scope> contention;
            if(entry_runtime_profile::enabled())contention.emplace(entry_runtime_profile::Kind::Bridge,state.rip.value,"resident heap contention");
            static const bool enabled=[] {const auto* setting=std::getenv("X64ARM_X86_HEAP_RETRY");
                return !setting || std::string_view(setting)!="0";}();
            if(enabled)progress=ResidentServiceProgress::Retry;
            note_worker_heap(7);return false;
        }
        struct Unlock {std::atomic_ref<std::uint32_t> lock;~Unlock(){lock.store(0,std::memory_order_release);}} unlock{lock};
        std::uint64_t address=value,cls=allocating?guest_heap_class(std::max(UINT64_C(1),value)):0;
        void* guest_head=nullptr;std::uint64_t* private_head=nullptr;
        const auto head_for=[&](std::uint64_t index){
            if(private_heap!=guest_private_heaps_.end()){
                if(index>=private_heap->second.heads.size())return false;
                private_head=&private_heap->second.heads[static_cast<std::size_t>(index)];
            }else guest_head=pointer(guest_heap_state_.value+guest_heap_heads+index*8,8,3);
            return private_head || guest_head;
        };
        const auto read_head=[&]{return private_head?*private_head:load(guest_head,8);};
        const auto write_head=[&](std::uint64_t next){if(private_head)*private_head=next;else put(guest_head,next,8);};
        if(allocating){if(!head_for(cls)){note_worker_heap(8);return false;}address=read_head();}
        // 空串列、非配置區、損毀標頭、COW／權限變更均無副作用地交回原 provider。
        if(!address || !guest_heap_contains(address)){note_worker_heap(9);return false;}
        const auto chunk=address&~(guest_heap_chunk-1);
        const auto header=memory.native_window(GuestAddress{chunk},1);
        if(!header.data || header.after<32 || load(header.data,8)!=guest_heap_magic){note_worker_heap(10);return false;}
        const auto* bytes=static_cast<const std::uint8_t*>(header.data);
        const auto stored_class=load(bytes+8,8),block=load(bytes+16,8),owner=load(bytes+24,8);
        if(!valid_block(address,stored_class,block) || (owner?owner:process_heap)!=heap ||
           (allocating && stored_class!=cls)){note_worker_heap(11);return false;}
        cls=stored_class;
        if(!allocating && !head_for(cls)){note_worker_heap(8);return false;}
        // 只核對實際讀寫的位元組：串列指標是區塊前 8 bytes（16 對齊，不跨頁）；HEAP_ZERO_MEMORY 的清除範圍逐頁取視窗，
        // 全部可寫才動手。native_window 只回到所在客體頁的結尾，原本要求整個區塊在同一頁，跨頁區塊（≤1 KiB 約 2%）每次交回協調者。
        const auto payload=memory.native_window(GuestAddress{address},allocating || freeing?3U:1U);
        if(!payload.data || payload.after<8){note_worker_heap(12);return false;}
        const auto written=freeing?UINT64_C(8):allocating && (flags&8U)?std::max(UINT64_C(8),value):allocating?UINT64_C(8):0;
        if(written && address<sp+unit && address+written>sp){note_worker_heap(13);return false;}
        std::array<std::pair<void*,std::size_t>,4> zero_spans{};std::size_t zero_count=0;
        if(allocating && (flags&8U)){
            for(std::uint64_t zero_at=address,zero_end=address+std::max(UINT64_C(1),value);zero_at<zero_end;){
                const auto zero_window=zero_at==address?payload:memory.native_window(GuestAddress{zero_at},3U);
                if(!zero_window.data || !zero_window.after || zero_count==zero_spans.size()){note_worker_heap(12);return false;}
                const auto zero_bytes=std::min<std::uint64_t>(zero_window.after,zero_end-zero_at);
                zero_spans[zero_count++]={zero_window.data,static_cast<std::size_t>(zero_bytes)};zero_at+=zero_bytes;
            }
        }
        if(allocating){
            const auto next=load(payload.data,8);
            if(next && (!guest_heap_contains(next) || next==address)){note_worker_heap(14);return false;}
            write_head(next);put(payload.data,0,8); // 串列指標清零，未用過的區塊全為零。
            for(std::size_t n=0;n<zero_count;++n)std::memset(zero_spans[n].first,0,zero_spans[n].second);
            result=address;++guest_heap_mutations_;
        }else if(freeing){put(payload.data,read_head(),8);write_head(address);++guest_heap_mutations_;result=realloc_release?0:1;}
        else result=block;
        note_worker_heap(0);
    }else if(tick_clock_service(symbol)){
        // 與 host-clock provider 共用開機單調時間軸；純讀取不推進共享時鐘、排程或 KUSER 頁。
        // timeGetTime／GetTickCount 保留 DWORD 回繞，GetTickCount64 在 Win32 以 EDX:EAX 返回。
        const auto milliseconds=detail::monotonic_ticks()/10000;
        result=symbol=="GetTickCount64"?milliseconds:static_cast<std::uint32_t>(milliseconds);
    }else if(symbol=="_Xtime_get_ticks" && msvcp_clock_service(symbol)){
        // std::chrono::system_clock：與 worker 上的 GetSystemTimeAsFileTime 同一份機器時鐘，原點換成 1970 年。
        if(!runtime_.machine_clock || !runtime_.host_clock)return false;
        result=runtime_.machine_clock->snapshot_at(detail::monotonic_ticks()).filetime-UINT64_C(116444736000000000);
    }else if(msvcp_clock_service(symbol)){
        result=symbol=="_Query_perf_frequency"?UINT64_C(10000000):detail::monotonic_ticks();
    }else if(crt_clock_service(symbol)){
        if(!runtime_.host_clock)return false;
        const auto origin=runtime_.process_creation_clock_ticks,now=detail::monotonic_ticks();
        const auto elapsed=now>=origin?(now-origin)/10000:0;
        result=elapsed>INT32_MAX?UINT32_MAX:elapsed;
    }else if(symbol=="ReleaseMutex"){
        // 共用（具名、跨程序）互斥鎖的無競爭釋放（X64ARM_WORKER_SHARED_MUTEX=0 關閉）：與協調者本地路徑相同的條件——最近 20 ms 內沒有人
        // 探查而拿不到（SharedMutex::wanted_recently，本程序與其他程序的等待者都會更新），且沒有已登錄等待或等待封包以它為對象。
        // 釋放會推進 session 共用喚醒，逾期未探查的等待者由各自的協調者重新評估。
        // FINAL FANTASY XIII 戰鬥每幀約 850 組具名互斥鎖取得／釋放，原本每次往返協調者。
        static const bool shared_mutex=[] {const auto* value=std::getenv("X64ARM_WORKER_SHARED_MUTEX");return !value || std::string_view(value)!="0";}();
        const auto object=runtime_.wait_objects.find(first);
        if(object==runtime_.wait_objects.end() || object->second.kind!=WaitObject::Kind::Mutex)return false;
        const auto owned=runtime_.mutex_objects.find(object->second.mutex);
        if(owned==runtime_.mutex_objects.end())return false;
        if(!owned->second.shared){
            // 本程序互斥鎖的釋放（X64ARM_WORKER_LOCAL_MUTEX=0 關閉）：遞迴持有只減次數；最後一次釋放時沒有任何等待者
            // （執行緒、已登錄等待、等待封包）才在 worker 清除擁有者，有等待者交回協調者由 hand_off_released_mutex 直接交接。
            // 未持有（ERROR_NOT_OWNER）由協調者回報。協調者只在獨占映射鎖或全停下改互斥鎖狀態，worker 之間以擁有者的原子操作同步。
            if(!worker_local_mutex_enabled())return false;
            auto& mutex=owned->second;std::atomic_ref owner(mutex.owner);
            if(owner.load(std::memory_order_acquire)!=tid || !mutex.recursion)return false;
            if(mutex.recursion>1){--mutex.recursion;result=1;}
            else{
                if(local_mutex_waited(object->first,object->second.mutex))return false;
                mutex.recursion=0;owner.store(0,std::memory_order_release);result=1;
            }
        }else{
        if(!shared_mutex || owned->second.shared->wanted_recently(UINT64_C(20'000'000)))return false;
        if(!wait_completion_packets_.empty())return false;
        for(const auto& [id,wait]:registered_waits_){
            (void)id;const auto other=runtime_.wait_objects.find(wait.target);
            if(other!=runtime_.wait_objects.end() && other->second.kind==WaitObject::Kind::Mutex && other->second.mutex==object->second.mutex)return false;
        }
        {
            SharedEventLock lock(owned->second.shared->lock_descriptor());
            if(owned->second.shared->release_locked(tid))return false; // 未持有等錯誤由協調者回報。
        }
        result=1;
        }
    }else if(parallel_semaphore_service(symbol)){
        if(!first){
            auto* error=pointer(thread.teb+error_offset,4,2);if(!error)return false;
            // 有對 NULL 自旋而停駐的執行緒（見 resident_block_service 的 null_park）：仍回失敗，但累積釋放數的喚醒額度（不超過停駐數），
            // 由協調者盡快解析，等同那個 semaphore 本來的喚醒作用。
            if(const auto parked=null_park_.parked.load(std::memory_order_acquire)){
                const auto add=std::max<std::uint32_t>(1,static_cast<std::uint32_t>(std::max<std::int32_t>(1,std::bit_cast<std::int32_t>(static_cast<std::uint32_t>(second)))));
                auto tokens=null_park_.tokens.load(std::memory_order_acquire);std::uint32_t next=0;
                do{next=static_cast<std::uint32_t>(std::min<std::uint64_t>(std::uint64_t{tokens}+add,parked));}
                while(next!=tokens && !null_park_.tokens.compare_exchange_weak(tokens,next,std::memory_order_acq_rel));
                if(next!=tokens || tokens)if(!complete_with_resolve(progress))return false;
            }
            put(error,6,4);if(current)last_error_=6;
            result=0;
        }else{
            const auto object=runtime_.wait_objects.find(first);
            if(object==runtime_.wait_objects.end() || object->second.kind!=WaitObject::Kind::Semaphore || !(object->second.access&2U))return false;
            // 具名（跨程序共用）號誌（X64ARM_WORKER_SHARED_SEMAPHORE=0 關閉）：SharedEvent::release 自己在命名空間鎖下加計數並喚醒
            // 其他程序，與完整路徑相同；本程序的等待者照本地號誌交給協調者稍後解析。超過上限等錯誤在改狀態前交回協調者回報。
            // P4G 等移植作品把主機核心的具名號誌包成 CreateSemaphoreA（具名），每次釋放原本都要全停。
            static const bool shared_semaphore=[] {const auto* value=std::getenv("X64ARM_WORKER_SHARED_SEMAPHORE");return !value || std::string_view(value)!="0";}();
            // 已確認為號誌，只有共用狀態才有命名空間鎖。於同一讀鎖內沿用此狀態。
            auto& state_object=runtime_.wait_state(object->second);
            const auto& shared=state_object.shared_event;
            if(shared && !shared_semaphore)return false;
            const auto increment=static_cast<std::uint32_t>(second);
            if(std::bit_cast<std::int32_t>(increment)<=0)return false;
            const auto same_object=detail::semaphore_waiter_matcher(runtime_.wait_objects,object->second,first);
            // 執行緒池登記的等待與等待完成封包只在完整排程輪詢，交回協調者；一般執行緒等待改由協調者稍後解析（complete_with_resolve）。
            for(const auto& [id,wait]:registered_waits_){(void)id;if(same_object(wait.target))return false;}
            if(threadpool_wait_targets(same_object))return false;
            for(const auto& [id,wait]:wait_completion_packets_){(void)id;if(wait.phase==WaitCompletionPacketState::Phase::Armed && same_object(wait.target))return false;}
            // 等待者分兩種：停駐在自己 slot 上的（slot 原地等，解析後立即繼續）與已離開 slot 的（解析後還要等重新分派 slot）。
            bool off_slot=false;
            const bool waiters=object_waited(same_object,&off_slot);
            if(waiters){
                // 非同步喚醒（CompletedResolve）只適合停駐在 slot 上的等待者：協調者被 poke 後解析，該 slot 原地接手。等待者已離開 slot 時，
                // 解析成可執行後仍要等時間片輪替才分到 vCPU：NieR:Automata 標題 2／4 vCPU 約 22 FPS（主執行緒停駐在號誌上），同步釋放 60。
                // 這時改交回協調者，釋放本身成為排程點，比照 Windows 喚醒加權讓被喚醒者及時接手。X64ARM_PARALLEL_ASYNC_WAKE_SLOTTED=0 一律非同步。
                static const bool slotted_only=[] {const auto* value=std::getenv("X64ARM_PARALLEL_ASYNC_WAKE_SLOTTED");return !value || std::string_view(value)!="0";}();
                // 有完全空著的 slot（沒有指派執行緒）時，離開 slot 的等待者解析後可以直接上去，仍可非同步。
                // 代價：等待者常離開 slot 且 slot 全滿的程式改走同步後少了非同步的好處（仁王 4 vCPU 約 -5%）；
                // 依優先序判斷（只在會搶占時同步）無法改善 NieR（25.7／37.8），所以不採用。
                const bool empty_slot=active.size()<runtime_.processor_count;
                if((slotted_only && off_slot && !empty_slot) || !complete_with_resolve(progress))return false;
            }
            void* previous_count=nullptr;
            if(arguments[2] && !(previous_count=pointer(arguments[2],4,2)))return false;
            if(shared){
                if(increment>shared->maximum()-shared->count())return false; // 預檢上限（鎖內會再核對），ERROR_TOO_MANY_POSTS 由協調者回報。
                std::uint32_t previous{};
                if(shared->release(increment,&previous))return false;
                detail::debug_semaphore(waiters?"w-shared-release-resolve":"w-shared-release",first,previous,previous+increment,tid);
                trace_event_operation('l',first,tid,increment);
                if(previous_count)put(previous_count,previous,4);
                result=1;
            }else{
            std::atomic_ref signal(state_object.count);auto count=signal.load(std::memory_order_acquire);
            do{if(increment>state_object.maximum-count)return false;}while(!signal.compare_exchange_weak(count,count+increment,std::memory_order_acq_rel));
            detail::debug_semaphore(waiters?"w-release-resolve":"w-release",first,count,count+increment,tid);
            trace_event_operation('l',first,tid,increment);
            if(previous_count)put(previous_count,count,4);
            result=1;
            }
        }
    }else if(parallel_null_wait_service(symbol) && !first){
        if(active.empty() || state.processor_id>=64)return false;
        if(any_yield_peer([&](std::uint64_t id,const GuestThread& other){
            return id!=threads_.current && !on_slot(other);
        }))return false; // 有可接手者：交回協調者讓出這個 vCPU。
        auto* error=pointer(thread.teb+error_offset,4,2);if(!error)return false;
        put(error,6,4);if(current)last_error_=6;
        result=0xffffffffU;
    }else if(parallel_null_wait_service(symbol) && !parallel_wait_service(symbol)){
        return false; // 有效 handle 的等待交回協調者（鏈尾的預設分支是臨界區段，不能掉進去）。
    }else if(parallel_wait_service(symbol)){
        if(symbol=="WaitForSingleObjectEx" && static_cast<std::uint32_t>(arguments[2]))return false; // 可警示：APC 由協調者投遞。
        const auto object=runtime_.wait_objects.find(first);
        static const bool readonly_wait=[] {
            const auto* value=std::getenv("X64ARM_PARALLEL_READONLY_WAIT");
            return !value || std::string_view(value)!="0";
        }();
        const bool poll=!static_cast<std::uint32_t>(second);
        if(object==runtime_.wait_objects.end()){
            if(!readonly_wait)return false;
            // 檔案完成狀態由協調者發布，worker 在共用映射鎖內只讀取已完成結果。
            // 尚未完成要沿用 I/O 輪詢與逾時流程，即使呼叫端傳入零逾時。
            const auto file=files_.find(first);
            if(file!=files_.end()){
                if(!file->second.io_signaled)return false;
                result=0;
            }else if(const auto target_thread=first==(x86_?UINT32_MAX-1:UINT64_MAX-1)?0:thread_id(first)){
                // 客體執行緒退出由協調者發布，等待只讀狀態，不消耗訊號。
                // 目前執行緒的 pseudo handle、遠端執行緒和真阻塞沿用完整流程。
                if(!(thread_access(first)&0x100000U))return false;
                if(threads_.items.at(target_thread).status==ThreadStatus::Exited)result=0;
                else if(poll)result=0x102;
                else return false;
            }else return false;
        }else{
            if(!(object->second.access&0x100000U))return false;
            if(object->second.kind==WaitObject::Kind::Mutex){
                // 共用互斥鎖：可取得（未被持有、本執行緒遞迴、或擁有者程序已結束）就在命名空間鎖下取得；被別人持有時零逾時回 WAIT_TIMEOUT，
                // 要阻塞的交回協調者登記等待（探查失敗已更新「有人要」時戳，擁有者下次釋放會走完整路徑）。見 ReleaseMutex 分支。
                static const bool shared_mutex=[] {const auto* value=std::getenv("X64ARM_WORKER_SHARED_MUTEX");return !value || std::string_view(value)!="0";}();
                const auto owned=runtime_.mutex_objects.find(object->second.mutex);
                if(owned==runtime_.mutex_objects.end())return false;
                if(!owned->second.shared){
                    // 本程序互斥鎖（X64ARM_WORKER_LOCAL_MUTEX=0 關閉）：與 acquire_wait_object 相同語義——本執行緒遞迴持有直接加一；
                    // 無人持有、未被遺棄且沒有等待者時以擁有者 CAS 取得。被別人持有時零逾時回 WAIT_TIMEOUT，要阻塞、
                    // 被遺棄（WAIT_ABANDONED）或已有等待者（釋放時由協調者交接）一律交回協調者。
                    if(!worker_local_mutex_enabled())return false;
                    auto& mutex=owned->second;std::atomic_ref owner(mutex.owner);
                    const auto holder=owner.load(std::memory_order_acquire);
                    if(holder==tid){if(mutex.recursion==UINT32_MAX)return false;++mutex.recursion;result=0;}
                    else if(!holder){
                        if(mutex.abandoned || local_mutex_waited(object->first,object->second.mutex))return false;
                        std::uint64_t expected=0;
                        if(owner.compare_exchange_strong(expected,tid,std::memory_order_acq_rel)){mutex.recursion=1;mutex.reused=mutex.reused || mutex.acquired;mutex.acquired=true;result=0;}
                        else if(poll)result=0x102;
                        else return false;
                    }else if(poll)result=0x102;
                    else return false;
                }else{
                if(!shared_mutex)return false;
                SharedEventLock lock(owned->second.shared->lock_descriptor());
                if(owned->second.shared->available_locked(tid))result=owned->second.shared->acquire_locked(tid)?0x80U:0U;
                else if(poll)result=0x102;
                else return false;
                }
            }else{
            auto& waited=runtime_.wait_state(object->second);
            if(waited.shared_event && waited.kind==WaitObject::Kind::Semaphore){
                // 具名號誌：有計數就以原子操作取一（與協調者 acquire_wait_objects 相同；不持命名空間鎖時見 lock_free_wait_object），
                // 沒有時零逾時回 WAIT_TIMEOUT，要阻塞交回協調者登記等待。X64ARM_WORKER_SHARED_SEMAPHORE=0 關閉。
                static const bool shared_semaphore=[] {const auto* value=std::getenv("X64ARM_WORKER_SHARED_SEMAPHORE");return !value || std::string_view(value)!="0";}();
                if(!shared_semaphore)return false;
                SharedEventLock lock(runtime_.lock_free_wait_object(object->second)?-1:waited.shared_event->lock_descriptor());
                if(waited.shared_event->try_consume())result=0;
                else if(poll)result=0x102;
                else return false;
            }else if(waited.shared_event){
                // 手動重設事件只讀共用訊號。自動重設事件以原子操作取用（不持命名空間鎖，lock_free_wait_object 關閉時交回協調者）：
                // FH6 的物理工作執行緒每幀等具名的自動重設事件。
                if(waited.kind!=WaitObject::Kind::Event)return false;
                if(waited.shared_event->manual_reset()){
                    if(!readonly_wait)return false;
                    if(waited.signaled())result=0;
                    else if(poll)result=0x102;
                    else return false;
                }else{
                    if(!runtime_.lock_free_wait_object(object->second))return false;
                    if(waited.shared_event->try_consume())result=0;
                    else if(poll)result=0x102;
                    else return false;
                }
            }else{
                std::atomic_ref signal(waited.count);
                if(waited.kind==WaitObject::Kind::Event){
                    if(waited.manual_reset){if(signal.load(std::memory_order_acquire))result=0;else if(poll)result=0x102;else return false;}
                    else{std::uint32_t expected=1;if(signal.compare_exchange_strong(expected,0,std::memory_order_acq_rel))result=0;else if(poll)result=0x102;else return false;}
                }else if(waited.kind==WaitObject::Kind::Semaphore){
                    auto available=signal.load(std::memory_order_acquire);
                    while(available && !signal.compare_exchange_weak(available,available-1,std::memory_order_acq_rel)){}
                    if(available)detail::debug_semaphore("w-take",first,available,available-1,tid);
                    if(available)result=0;else if(poll)result=0x102;else return false;
                }else return false;
            }
            }
        }
    }else if(parallel_wait_multiple_service(symbol)){
        if(x86_)return false;
        const auto count=static_cast<std::uint32_t>(first);const auto list=second;
        const bool all=static_cast<std::uint32_t>(arguments[2])!=0;const auto timeout=static_cast<std::uint32_t>(state.reg(Gpr::R9));
        if(!count || count>64)return false; // 錯誤參數由協調者回報。
        if(symbol=="WaitForMultipleObjectsEx"){
            // 第五個參數 bAlertable 在 [rsp+0x28]；可警示時 APC 由協調者投遞。
            auto* alertable=pointer(sp+0x28,4,1);if(!alertable || static_cast<std::uint32_t>(load(alertable,4)))return false;
        }
        auto* table=pointer(list,count*8,1);if(!table)return false;
        std::array<std::uint64_t,64> handles{};
        for(std::uint32_t i=0;i<count;++i){
            handles[i]=load(static_cast<const std::uint8_t*>(table)+i*8,8);
            for(std::uint32_t j=0;j<i;++j)if(handles[j]==handles[i])return false;
            const auto object=runtime_.wait_objects.find(handles[i]);
            if(object==runtime_.wait_objects.end() || !(object->second.access&0x100000U) || runtime_.wait_lock_descriptor(object->second)>=0)return false;
            const auto& waited=runtime_.wait_state(object->second);
            if(waited.shared_event || (waited.kind!=WaitObject::Kind::Event && waited.kind!=WaitObject::Kind::Semaphore))return false;
            if(all && (waited.kind!=WaitObject::Kind::Event || !waited.manual_reset))return false;
        }
        bool ready=false;
        if(all){
            ready=true;
            for(std::uint32_t i=0;i<count && ready;++i){
                auto& waited=runtime_.wait_state(runtime_.wait_objects.find(handles[i])->second);
                ready=std::atomic_ref(waited.count).load(std::memory_order_acquire)!=0;
            }
            if(ready)result=0;
        }else for(std::uint32_t i=0;i<count && !ready;++i){
            auto& waited=runtime_.wait_state(runtime_.wait_objects.find(handles[i])->second);
            std::atomic_ref signal(waited.count);
            if(waited.kind==WaitObject::Kind::Event){
                if(waited.manual_reset)ready=signal.load(std::memory_order_acquire)!=0;
                else{std::uint32_t expected=1;ready=signal.compare_exchange_strong(expected,0,std::memory_order_acq_rel);}
            }else{
                auto available=signal.load(std::memory_order_acquire);
                while(available && !signal.compare_exchange_weak(available,available-1,std::memory_order_acq_rel)){}
                ready=available!=0;
            }
            if(ready)result=i; // WAIT_OBJECT_0+i
        }
        if(!ready){if(timeout)return false;result=0x102;}
    }else if(parallel_event_service(symbol) || (!x86_ && parallel_nt_event_service(symbol))){
        // 診斷 X64ARM_TRACE_EVENT_REFUSE=1：worker 的 SetEvent／ResetEvent 交回協調者的原因分類，每 2000 次列一次累計
        //（0 物件不符 1 跨程序事件 2 執行緒池登記等待 3 等待完成封包 4 解析關閉 5 等待者離開 slot 且 slot 全滿 6 解析被拒）。
        static const bool refuse_trace=std::getenv("X64ARM_TRACE_EVENT_REFUSE")!=nullptr;
        static std::atomic<std::uint64_t> refuse_counts[7]{},refuse_total{};
        const auto refuse=[&](unsigned reason){
            if(refuse_trace){refuse_counts[reason].fetch_add(1,std::memory_order_relaxed);
                if(!(refuse_total.fetch_add(1,std::memory_order_relaxed)%2000)){std::fprintf(stderr,"[event_refuse] %s",std::string(symbol).c_str());for(unsigned i=0;i<7;++i)std::fprintf(stderr," r%u=%llu",i,static_cast<unsigned long long>(refuse_counts[i].load(std::memory_order_relaxed)));std::fprintf(stderr," slots=%zu/%u\n",active.size(),runtime_.processor_count);}}
            return false;};
        // NT 版（NtSetEvent／NtResetEvent）：只收事件物件，回傳 STATUS_SUCCESS，第二參數非 NULL 時寫回先前狀態（0／1）；
        // 輸出位址在任何副作用之前核對（不可寫、寫入時複製頁或與返回槽重疊時 pointer 回 NULL，交回協調者）。
        const bool nt=symbol.starts_with("Nt");const bool setting=symbol=="SetEvent" || symbol=="NtSetEvent";
        const auto event=runtime_.wait_objects.find(first);
        if(event==runtime_.wait_objects.end() || !(event->second.access&2U) ||
           (event->second.kind!=WaitObject::Kind::Event && event->second.kind!=WaitObject::Kind::MemoryResource) ||
           (nt && event->second.kind!=WaitObject::Kind::Event))return refuse(0);
        void* previous_out=nullptr;
        if(nt && second){previous_out=pointer(second,4,2);if(!previous_out)return refuse(0);}
        bool previous=false;
        if(event->second.shared_event){
            // 跨程序（具名）事件的 ResetEvent：共享狀態本身跨程序同步，重設不喚醒任何等待者，可在 worker 完成；SetEvent 仍交回協調者。
            // 仁王與 Steam 用戶端的重疊 I/O 每秒約 220 次，原本每次全停。X64ARM_WORKER_SHARED_RESET=0 關閉。
            static const bool shared_reset=[] {const auto* value=std::getenv("X64ARM_WORKER_SHARED_RESET");return !value || std::string_view(value)!="0";}();
            // SetEvent：本程序沒有執行緒在等同一個共享物件（SharedEvent::same_object 身分比對）、也沒有執行緒池登記等待或等待完成封包時，
            // 只設定共享訊號並通知其他程序（等同另一個程序設定），之後才開始的等待由協調者在鎖下重新核對就緒；否則交回協調者喚醒。
            // FH6 經保護層轉送的事件每秒上千次原本都要等協調者。X64ARM_WORKER_SHARED_SET=0 關閉。
            static const bool shared_set=[] {const auto* value=std::getenv("X64ARM_WORKER_SHARED_SET");return !value || std::string_view(value)!="0";}();
            if(event->second.kind!=WaitObject::Kind::Event)return refuse(1);
            if(setting){
                if(!shared_set)return refuse(1);
                const auto& shared_target=*event->second.shared_event;
                const auto same_object=[&](std::uint64_t handle){
                    if(handle==first)return true;
                    const auto other=runtime_.wait_objects.find(handle);
                    return other!=runtime_.wait_objects.end() && other->second.shared_event && other->second.shared_event->same_object(shared_target);
                };
                if(object_waited(same_object))return refuse(1);
                for(const auto& [id,wait]:registered_waits_){(void)id;if(same_object(wait.target))return refuse(2);}
                if(threadpool_wait_targets(same_object))return refuse(2);
                for(const auto& [id,wait]:wait_completion_packets_){(void)id;if(wait.phase==WaitCompletionPacketState::Phase::Armed && same_object(wait.target))return refuse(3);}
                previous=event->second.signaled();
                event->second.shared_event->set(true);
                trace_event_operation('s',first,tid,0);
                result=1;
            }else{
            if(!shared_reset)return refuse(1);
            previous=event->second.signaled();
            event->second.shared_event->set(false);
            trace_event_operation('r',first,tid,0);
            result=1;
            }
        }else{
        if(setting){
            // 與協調者本地 SetEvent 相同的「同一物件」判斷（detail::same_event_object）：同 handle 或共用狀態身分。
            const auto same_object=[&](std::uint64_t handle){
                return detail::matches_event_handle(runtime_.wait_objects,event->second,first,handle);
            };
            // 執行緒池登記的等待與等待完成封包只在完整排程輪詢，交回協調者。
            for(const auto& [id,wait]:registered_waits_){(void)id;if(same_object(wait.target))return refuse(2);}
            if(threadpool_wait_targets(same_object))return refuse(2);
            for(const auto& [id,wait]:wait_completion_packets_){(void)id;if(wait.phase==WaitCompletionPacketState::Phase::Armed && same_object(wait.target))return refuse(3);}
            // 有執行緒在等：與號誌釋放相同，等待者都停駐在自己的 slot（或有空 slot）時在 worker 設為已觸發並回報 CompletedResolve，
            // 由協調者稍後解析等待（自動重設事件在解析時由等待者取用）；等待者已離開 slot 且 slot 全滿時交回協調者同步喚醒。
            // Tales of Zestiria 4 vCPU 每秒約 220 次，原本每次等待協調者約 0.8 ms。X64ARM_PARALLEL_EVENT_RESOLVE=0 一律交回協調者。
            static const bool event_resolve=[] {const auto* value=std::getenv("X64ARM_PARALLEL_EVENT_RESOLVE");return !value || std::string_view(value)!="0";}();
            bool off_slot=false;
            const bool waiters=object_waited(same_object,&off_slot);
            if(waiters){
                const bool empty_slot=active.size()<runtime_.processor_count;
                if(!event_resolve)return refuse(4);
                // 等待者不在 slot 且 slot 全滿：交回協調者。這裡的全停同時負責把被喚醒者排上 vCPU；2026-12-01 試過改成只標記、稍後解析，
                // 仁王 4 vCPU 26.7／26.2 → 25.9／21.7 並出現 190 ms 長幀，已還原。要省這個全停得先有「只換下一個 slot」的及時派送。
                // 與號誌釋放共用 X64ARM_PARALLEL_ASYNC_WAKE_SLOTTED：=0 時離開 slot 的等待者也改非同步解析（CompletedResolve），
                // 設定者不必往返協調者（FH6 Continue 後的關鍵執行緒每秒約 1500～2700 次，每次約 18～21 µs）。
                static const bool slotted_only=[] {const auto* value=std::getenv("X64ARM_PARALLEL_ASYNC_WAKE_SLOTTED");return !value || std::string_view(value)!="0";}();
                if(slotted_only && off_slot && !empty_slot)return refuse(5);
                if(!complete_with_resolve(progress))return refuse(6);
            }
        }
        previous=std::atomic_ref(event->second.count).exchange(setting?1U:0U,std::memory_order_acq_rel)!=0;
        trace_event_operation(setting?'s':'r',first,tid,0);
        result=1;
        }
        if(nt){if(previous_out)put(previous_out,previous?1U:0U,4);result=0;thread.last_native_status=0;}
    }else if(symbol=="InitializeSRWLock" || symbol=="InitializeConditionVariable"){
        // 初始化只把字組設為 0（SRWLOCK_INIT／CONDITION_VARIABLE_INIT），與協調者路徑相同。有執行緒在等這個物件，或宿主仍保存
        // 該 SRW 的狀態時交回協調者（由它檢查重新初始化等待中的物件並清除宿主狀態）。Forza Horizon 6 片頭後主執行緒在自旋等待
        // 迴圈中每秒約 1500 次初始化區域 SRW，原本每次都排隊等協調者。
        const bool srw=symbol=="InitializeSRWLock";
        auto* word=pointer(first,unit,2);if(!word)return false;
        if(has_sync_waiter(srw?ThreadWaitKind::Slim:ThreadWaitKind::Condition,first,false))return false;
        if(srw && runtime_.slim_locks.count(first))return false;
        put(word,0,unit);result=0;
    }else if(symbol=="GetLastError" || symbol=="SetLastError"){
        auto* error=pointer(thread.teb+error_offset,4,symbol=="GetLastError"?1U:2U);if(!error)return false;
        // 原生 SetLastError 或客體直接寫入 TEB 後，以客體值為準。
        // 協調者的快取只在完整服務／排程邊界同步，不可蓋過 worker 的最新狀態。
        if(symbol=="GetLastError")result=load(error,4);
        else {put(error,static_cast<std::uint32_t>(first),4);if(current)last_error_=static_cast<std::uint32_t>(first);}
    }else if(symbol=="TlsGetValue" || symbol=="TlsGetValue2" || symbol=="TlsSetValue"){
        const auto index=static_cast<std::uint32_t>(first);const bool reading=symbol!="TlsSetValue";
        if(index>=runtime_.tls_used.size() || (!reading && !detail::tls_writable_index(index,runtime_.tls_used)) || !runtime_.image.base)return false;
        const auto offset=detail::tls_slot_offset(x86_,index);
        auto* slot=pointer(thread.teb+offset,unit,reading?1U:2U);if(!slot)return false;
        auto* error=symbol=="TlsGetValue"?pointer(thread.teb+error_offset,4,2):nullptr;
        if(symbol=="TlsGetValue" && !error)return false;
        if(reading){result=load(slot,unit);if(error){put(error,0,4);if(current)last_error_=0;}}
        // PE 的 TLS 真值位於 TEB；陣列只保留非 PE provider／狀態相容性，不能覆寫客體直接寫入。
        else {put(slot,second,unit);(current?runtime_.tls_values:thread.tls_values)[index]=second;result=1;}
    }else if(symbol=="FlsGetValue" || symbol=="FlsGetValue2" || symbol=="FlsSetValue"){
        const auto index=static_cast<std::uint32_t>(first);const bool reading=symbol!="FlsSetValue";
        if(index>=runtime_.fls_used.size() || !runtime_.fls_used[index])return false;
        auto* error=symbol=="FlsGetValue"?pointer(thread.teb+error_offset,4,2):nullptr;
        if(symbol=="FlsGetValue" && !error)return false;
        auto* mirror=!reading && fls_mirror_?pointer(thread.teb+0x1840+std::uint64_t{index}*8,8,2):nullptr;
        if(!reading && fls_mirror_ && !mirror)return false;
        auto& values=current?runtime_.fls_values:thread.fls_values;
        if(reading){result=values[index];if(error){put(error,0,4);if(current)last_error_=0;}}
        else {values[index]=second;if(mirror)put(mirror,second,8);detail::fls_trace_record(tid,index,second);result=1;}
    }else if(symbol=="InitOnceBeginInitialize" || symbol=="InitOnceExecuteOnce"){
        const bool begin=symbol=="InitOnceBeginInitialize";
        if(begin && (static_cast<std::uint32_t>(second)&~1U))return false;
        if(sp%16!=8 || sp>UINT64_MAX-40)return false;
        const auto home=memory.native_window(GuestAddress{sp+8},2);
        if(!home.data || home.after<32)return false;
        auto* object=pointer(first,8,3);if(!object)return false;
        const auto initialization=runtime_.once_initializations.find(first);
        if(initialization==runtime_.once_initializations.end())return false;
        const auto& once=initialization->second;
        // once 表只在全體交出狀態後修改；完成查詢不需要停止其他 worker。
        // 仍核對客體值，已歸零／重建的同址物件不得沿用前一個 context。
        if(!once.complete || once.owner || load(object,8)!=(once.context|UINT64_C(2)))return false;
        auto* pending=begin?pointer(state.reg(Gpr::R8),4,2):nullptr;
        const auto output=state.reg(Gpr::R9);
        auto* context=output?pointer(output,8,2):nullptr;
        if((begin && !pending) || (output && !context))return false;
        // 完成所有資格檢查後才按原 provider 順序寫入，保留輸出別名語義。
        if(pending)put(pending,0,4);
        if(context)put(context,once.context,8);
        // 此 context 已由 worker 執行；只清除原流程會清除的自身等待紀錄。
        auto& wait=thread.wait;
        if(!begin || (wait.kind==ThreadWaitKind::Once && !wait.handles.empty() && wait.handles[0]==first))wait={};
        result=1;
    }else if(symbol=="WakeConditionVariable" || symbol=="WakeAllConditionVariable"){
        if(!pointer(first,unit,2))return false;
        if(has_sync_waiter(ThreadWaitKind::Condition,first,true))return false;
    }else if(symbol=="WakeByAddressSingle" || symbol=="WakeByAddressAll"){
        if(has_sync_waiter(ThreadWaitKind::Address,first,true))return false;
    }else if(symbol=="_control87" || symbol=="_controlfp"){
        // x64 合法控制遮罩只修改呼叫者 MXCSR，沒有 errno、回呼或輸出指標。
        // 非法遮罩沿既有完整例外路徑；有效呼叫共用原數學 provider。
        if(static_cast<std::uint32_t>(second)&0x70000U)return false;
        if(sp%16!=8 || sp>UINT64_MAX-40)return false;
        const auto home=memory.native_window(GuestAddress{sp+8},2);
        if(!home.data || home.after<32)return false;
        if(invoke_math(state,memory,{"crt",symbol,2}))throw std::logic_error("浮點控制服務意外終止客體");
        std::atomic_thread_fence(std::memory_order_seq_cst);return true;
    }else if(srw_service(symbol)){
        // 字組編碼與協調者路徑／客體常式相同：bit0 獨占、bit1 宿主有等待者、bit2 起為共用持有數。
        // 只以原子 CAS 改字組，不碰執行緒表；與協調者的 CAS 迴圈及客體 lock cmpxchg 互相線性化。
        auto* word=pointer(first,unit,3);if(!word)return false;
        const auto teb=x86_?state.fs_base:state.gs_base;
        detail::srw_retry_attempted(teb,first); // 不交接喚醒的被喚醒者已重新嘗試（見 srw_retry_mark.hpp）
        const auto operate=[&]<class Word>(Word* storage){
        std::atomic_ref<Word> lock(*storage);
        const bool shared=symbol.ends_with("Shared");
        auto value=lock.load(std::memory_order_acquire);
        if(symbol.starts_with("Release")){
            // SRW 不交接（預設開啟，X64ARM_PARALLEL_SRW_RETRY=0 關閉）：有宿主等待者（bit1）時也在 worker 釋放（保留 bit1），回報 CompletedResolve；
            // 核心 poke 協調者解析等待（只把最早的等待者改回可執行，見 resolve_thread_waits）、喚醒停駐 slot，並以喚醒加權評估單 slot 搶占，
            // 被喚醒者及時上 vCPU，釋放者不必往返協調者。協調者本地釋放之後只喚醒停駐 slot、不評估搶占，2 vCPU 被喚醒者要等時間片輪替。
            static const bool retry=[] {const auto* value=std::getenv("X64ARM_PARALLEL_SRW_RETRY");return !value || std::string_view(value)!="0";}();
            bool wake=false;
            for(;;){
                // 未持有則交回原路徑回報錯誤；有等待者而不能延後解析時須由原服務喚醒。
                if(shared?(value&1) || !(value>>2):!(value&1)){detail::record_srw(detail::SrwEvent::WorkerDefer);return false;}
                // 共用釋放後仍有其他共用持有者：等待者（只會是等獨占的）還不能前進，不必喚醒也不必往返協調者；bit1 保留給最後一個釋放者。
                const bool still_shared=shared && (value>>2)>1;
                if((value&2) && !still_shared && (!retry || !complete_with_resolve(progress))){detail::record_srw(detail::SrwEvent::WorkerDefer);return false;}
                wake=(value&2)!=0 && !still_shared;
                if(lock.compare_exchange_weak(value,shared?value-Word{4}:value&~Word{1},std::memory_order_acq_rel,std::memory_order_acquire))break;
            }
            if(!shared)detail::srw_word::drop_held(memory,teb,first,x86_);
            detail::record_srw(wake?detail::SrwEvent::HostReleaseWake:detail::SrwEvent::WorkerRelease);
        }else{
            // 取得條件與原服務相同：bit1 存在時，未持有的鎖仍可插隊取得；但鎖由共用持有且有等待者時，共用取得者交由協調者
            // 核對是否有獨占等待者而排隊（RtlAcquireSRWLockShared 的 Waiting 規則）。Try 不等待，競爭即回 FALSE。
            static const bool fair=[] {const auto* value=std::getenv("X64ARM_LOCK_WAIT_FIFO");return !value || std::string_view(value)!="0";}();
            const bool attempt=symbol.starts_with("Try");const bool spin=!attempt && active.size()>1;
            for(unsigned round=0;;){
                if(shared && fair && !(value&1) && (value&2) && (value>>2)){detail::record_srw(detail::SrwEvent::WorkerDefer);return false;}
                if(!(value&1) && (shared || !(value>>2))){
                    if(shared && (value>>2)==(std::numeric_limits<Word>::max()>>2)){detail::record_srw(detail::SrwEvent::WorkerDefer);return false;}
                    if(std::atomic_ref<Word>(*storage).compare_exchange_weak(value,shared?value+4:value|1,std::memory_order_acq_rel,std::memory_order_acquire)){
                        if(!shared)detail::srw_word::note_held(memory,teb,first,x86_);
                        result=1;detail::record_srw(round?detail::SrwEvent::WorkerSpinAcquire:detail::SrwEvent::WorkerAcquire);break;
                    }
                    continue;
                }
                if(attempt){detail::record_srw(detail::SrwEvent::WorkerTryFail);break;}
                if(!spin || ++round>srw_spin_rounds()){detail::record_srw(detail::SrwEvent::WorkerDefer);return false;}
                if(let_writer_in(round)){
                    storage=static_cast<Word*>(pointer(first,unit,3));
                    if(!storage){detail::record_srw(detail::SrwEvent::WorkerDefer);return false;}
                }
                spin_pause();value=std::atomic_ref<Word>(*storage).load(std::memory_order_acquire);
            }
        }
        return true;
        };
        if(!(x86_?operate(static_cast<std::uint32_t*>(word)):operate(static_cast<std::uint64_t*>(word))))return false;
    }else if(crt_memory_worker_service(symbol) && (!x86_ || (crt_memory_x86_worker_enabled() && !symbol.ends_with("_s")))){
        // x86（2026-11-30 起）：memcpy／memmove／memset 的引數已由上方依 4 位元組堆疊槽讀入，與 x64 共用同一段實作；
        // _s 版本的第四個引數在這裡以 x64 暫存器讀取，x86 仍交回協調者。Tales of Zestiria 場景每秒約 7 萬次 memcpy
        // 原本都經協調者往返（worker 大半時間在等回覆）。X64ARM_PARALLEL_CRT_MEMORY_X86=0 只關閉 x86。
        // memcpy_s／memmove_s（含寬字元版）：容量與筆數以元素計（RDX 容量、R8 來源、R9 筆數），worker 只完成成功路徑；
        // NULL 指標、容量不足等要清除目的並走無效參數處理的錯誤路徑，在寫入前交回協調者（secure_memory_copy）。
        //（FINAL FANTASY VII REBIRTH 場景每幀約 20 次 memcpy_s，原本每次全停。）
        const bool secure=symbol.ends_with("_s");
        const std::uint64_t element=secure && symbol.starts_with('w')?2:1;
        const auto destination=first,source=secure?arguments[2]:second;
        std::uint64_t count=secure?state.reg(Gpr::R9):arguments[2];
        if(secure && count && (!destination || !source || second<count || count>UINT64_MAX/element))return false;
        count*=element;
        if(count){
            // 寫入不得覆蓋返回槽。超過 64 MiB 只接受完整私人連續區間，避免建立過長的片段表。
            if(count>memory.limit() || destination>UINT64_MAX-count || (destination<sp+unit && destination+count>sp))return false;
            thread_local NativeSegments target_scratch,source_scratch;
            NativeSegments::value_type target_single,source_single;
            const auto target_segments=crt_transfer_segments(memory,destination,count,2,target_single,target_scratch);
            if(target_segments.empty())return false;
            if(symbol=="memset"){
                for(const auto& [data,size]:target_segments)std::memset(data,static_cast<int>(static_cast<std::uint8_t>(second)),size);
            }else{
                if(source>UINT64_MAX-count)return false;
                const auto source_segments=crt_transfer_segments(memory,source,count,1,source_single,source_scratch);
                if(source_segments.empty())return false;
                // 目的在來源之後且重疊時由尾端往前分段複製，維持 memmove 語義；片段內交給 std::memmove。
                const bool backward=destination>source && destination<source+count;
                std::size_t ti=0,si=0,to=0,so=0;
                if(backward){ti=target_segments.size();si=source_segments.size();}
                for(auto remaining=count;remaining;){
                    if(!backward){
                        const auto part=std::min(target_segments[ti].second-to,source_segments[si].second-so);
                        std::memmove(target_segments[ti].first+to,source_segments[si].first+so,part);
                        to+=part;so+=part;remaining-=part;
                        if(to==target_segments[ti].second){++ti;to=0;}
                        if(so==source_segments[si].second){++si;so=0;}
                    }else{
                        if(!to)to=target_segments[--ti].second;
                        if(!so)so=source_segments[--si].second;
                        const auto part=std::min(to,so);
                        to-=part;so-=part;remaining-=part;
                        std::memmove(target_segments[ti].first+to,source_segments[si].first+so,part);
                    }
                }
            }
        }
        result=secure?0:destination;
    }else if(!x86_ && crt_string_copy_worker_service(symbol)){
        const bool wide=symbol.starts_with('w'),bounded=symbol=="strncpy" || symbol=="wcsncpy";
        if(!detail::copy_crt_string(memory,first,second,wide,bounded,arguments[2],sp,unit)){
            if(wide)return false;
            // 與 provider 相同先把來源讀進暫存（strncpy 在 NUL 之後補零、不一定有終止字元；strcpy 含 NUL），之後才寫目的，
            // 重疊範圍的結果也相同。全部驗證通過前沒有副作用，可由協調者完整重做。
            constexpr std::uint64_t provider_limit=UINT64_C(1048576);
            const auto destination=first,source=second,limit=bounded?arguments[2]:provider_limit+1;
            if(bounded && (limit>provider_limit || limit>UINT64_MAX-source))return false;
            thread_local std::vector<std::uint8_t> copied;thread_local NativeSegments target_segments;
            copied.clear();
            bool terminated=false;
            for(std::uint64_t offset=0;offset<limit && !terminated;){
                if(offset>UINT64_MAX-source)return false;
                const auto window=memory.native_window(GuestAddress{source+offset},1);
                if(!window.data || !window.after)return false;
                const auto part=std::min<std::uint64_t>(window.after,limit-offset);
                const auto* nul=static_cast<const std::uint8_t*>(std::memchr(window.data,0,static_cast<std::size_t>(part)));
                const auto used=nul?static_cast<std::uint64_t>(nul-window.data):part;
                copied.insert(copied.end(),window.data,window.data+used);
                terminated=nul!=nullptr;offset+=part;
            }
            if(bounded)copied.resize(static_cast<std::size_t>(limit),0);
            else{if(!terminated)return false;copied.push_back(0);}
            const std::uint64_t size=copied.size();
            if(size){
                if(destination>UINT64_MAX-size || (destination<sp+unit && destination+size>sp))return false;
                if(!collect_native_segments(memory,destination,size,2,target_segments))return false;
                std::size_t written=0;
                for(const auto& [data,part]:target_segments){std::memcpy(data,copied.data()+written,part);written+=part;}
            }
        }
        result=first;
    }else if(!x86_ && thread_priority_worker_service(symbol)){
        // 與 provider 相同的 handle 與存取權語義，但 pseudo handle 依呼叫者身分解析（thread_id／thread_access 以 threads_.current 解析，
        // worker 上指向別的執行緒）；實體 handle 的查表不依賴目前執行緒。
        const bool setting=symbol=="SetThreadPriority",pseudo=first==UINT64_MAX-1;
        const auto target_id=pseudo?tid:thread_id(first);
        if(!target_id || !((pseudo?thread.pseudo_access:thread_access(first))&(setting?0x420U:0x840U)))return false;
        std::atomic_ref priority(threads_.items.at(target_id).priority);
        if(setting){
            const auto value=std::bit_cast<std::int32_t>(static_cast<std::uint32_t>(second));
            if((value<-2 || value>2) && value!=-15 && value!=15)return false;
            if(priority.exchange(value,std::memory_order_relaxed)!=value && processes_)detail::bump_process_snapshot(*processes_); // 其他程序的執行緒快照含優先順序
            result=1;
        }else result=static_cast<std::uint32_t>(priority.load(std::memory_order_relaxed));
    }else if(!x86_ && msvcp_mutex_service(symbol)){
        // 版面與協調者 msvcp_sync_handlers 相同：+0 型別、+16 SRW 字組、+72 擁有者執行緒編號、+76 持有數。
        // SRW 字組以 worker SRW 的同一編碼 CAS（bit0 獨占、bit1 宿主有等待者）；擁有者與持有數只由持有者寫入。
        // 競爭超過自旋上限、釋放時有等待者或狀態不符，一律在改動前交回協調者原路徑（阻塞與喚醒由它負責）。
        const auto* descriptor=detail::runtime_stub_descriptor(stub_base_,state.rip);
        if(!descriptor)return false;
        auto object=first;
        if(msvcp_sync::indirect_handles(descriptor->family)){
            try{object=msvcp_sync::legacy_objects(*msvcp100_).address(memory,first,64);}
            catch(const MemoryFault&){return false;}
        }
        if(descriptor->family=="msvcp140.dll" &&
           msvcp_sync::modes(*msvcp100_).backend(object)!=msvcp_sync::MutexBackend::Srw)return false;
        auto* word=pointer(object+16,8,3);auto* owner=pointer(object+72,4,3);auto* count=pointer(object+76,4,3);auto* type=pointer(object,4,1);
        if(!word || !owner || !count || !type)return false;
        const bool timed=symbol=="_Mtx_timedlock";
        if(timed && second && (static_cast<std::uint32_t>(load(type,4))&~0x100U)!=1){
            try{
                if(!msvcp_wait_milliseconds(memory,second) && !msvcp_sync::immediate_try(memory,second))return false;
            }catch(const MemoryFault&){return false;}
        }
        std::atomic_ref<std::uint64_t> lock(*static_cast<std::uint64_t*>(word));
        const auto me=thread_identifier(tid);const auto held=static_cast<std::uint32_t>(load(count,4));
        const bool owned=held && static_cast<std::uint32_t>(load(owner,4))==me;
        if(symbol=="_Mtx_unlock"){
            if(!owned)return false;
            if(held>1)put(count,held-1U,4);
            else{
                auto value=lock.load(std::memory_order_acquire);
                if((value&2) || !(value&1)){detail::record_srw(detail::SrwEvent::WorkerDefer);return false;}
                put(owner,UINT32_MAX,4);put(count,0,4);
                // 期間出現等待者：仍持有鎖（他人不會改這兩欄），還原後交回協調者喚醒。
                while(!lock.compare_exchange_weak(value,value&~std::uint64_t{1},std::memory_order_acq_rel,std::memory_order_acquire))
                    if(value&2){put(owner,me,4);put(count,1,4);detail::record_srw(detail::SrwEvent::WorkerDefer);return false;}
                detail::record_srw(detail::SrwEvent::WorkerRelease);
            }
            result=0;
        }else if(owned){
            // 與協調者相同：遞迴或 plain 型別累加持有數，其餘回 _Busy（3）。
            const auto kind=static_cast<std::uint32_t>(load(type,4));
            if(((kind&~0x100U)!=1 && !(kind&0x100U)) || held==INT32_MAX)result=timed?2:3;
            else{put(count,held+1U,4);result=0;}
        }else{
            const bool attempt=symbol=="_Mtx_trylock",spin=!attempt && !timed && active.size()>1;
            auto value=lock.load(std::memory_order_acquire);
            for(unsigned round=0;;){
                if(!(value&1) && !(value>>2)){
                    if(lock.compare_exchange_weak(value,value|1,std::memory_order_acq_rel,std::memory_order_acquire)){
                        // 非持有者新取得：持有數一律為 1。不可沿用取得前讀到的 held——自旋期間前一持有者可能已釋放
                        // （持有數歸 0），寫成 held+1 會留下多出的一層，之後解鎖不會真正釋放，同一執行緒再 lock 時被判為
                        // 重複取得非遞迴鎖而回 _Busy（電馭判客 ICU 的 std::mutex 因此丟 system_error，遊戲以 exit 3 結束）。
                        put(owner,me,4);put(count,1U,4);result=0;
                        detail::record_srw(round?detail::SrwEvent::WorkerSpinAcquire:detail::SrwEvent::WorkerAcquire);break;
                    }
                    continue;
                }
                if(attempt){result=3;detail::record_srw(detail::SrwEvent::WorkerTryFail);break;}
                if(!spin || ++round>srw_spin_rounds()){detail::record_srw(detail::SrwEvent::WorkerDefer);return false;}
                spin_pause();value=lock.load(std::memory_order_acquire);
            }
        }
    }else if(parallel_peek_service(symbol)){
        // (lpMsg, hWnd, min, max, flags)：hWnd 為 0、-1 或本執行緒的視窗，合法篩選範圍與 PM_NOREMOVE／PM_REMOVE；MSG 須可寫。
        // 其餘（含錯誤回報）交回協調者。待處理項目與協調者路徑相同只看呼叫執行緒：屬於它的佇列訊息、送出回呼、WinEvent、
        // 送出訊息、滑鼠命中測試，以及 PM_REMOVE 時可回收的 shell 通知；hook 只在取出訊息時呼叫，空結果不涉及。
        // X64ARM_DEBUG_PEEK=1 每 65536 次在 stderr 列出交回原因累計。
        enum Reason {Arguments,Expired,Queue,Pending,Count};
        static std::array<std::atomic<std::uint64_t>,Count+1> reasons{};
        static const bool debug=std::getenv("X64ARM_DEBUG_PEEK")!=nullptr;
        const auto refuse=[&](Reason reason){
            if(debug){reasons[reason].fetch_add(1,std::memory_order_relaxed);
                if(!(reasons[Count].fetch_add(1,std::memory_order_relaxed)&65535U))
                    std::fprintf(stderr,"[peek] 交回：參數=%llu 期限=%llu 佇列=%llu 待處理=%llu\n",
                        static_cast<unsigned long long>(reasons[Arguments].load()),static_cast<unsigned long long>(reasons[Expired].load()),
                        static_cast<unsigned long long>(reasons[Queue].load()),static_cast<unsigned long long>(reasons[Pending].load()));}
            return false;
        };
        const auto window=second;
        if(debug && reasons[Arguments].load(std::memory_order_relaxed)<4){
            const auto* raw=pointer(sp+0x28,4,1);const auto owner=gui_.windows.find(window);
            std::fprintf(stderr,"[peek] 參數 msg=%llx hwnd=%llx min=%u max=%u flags=%llx 視窗執行緒=%llu 呼叫者=%llu msg可寫=%d\n",
                static_cast<unsigned long long>(first),static_cast<unsigned long long>(window),static_cast<std::uint32_t>(arguments[2]),
                static_cast<std::uint32_t>(state.reg(Gpr::R9)),static_cast<unsigned long long>(raw?load(raw,4):UINT64_MAX),
                static_cast<unsigned long long>(owner==gui_.windows.end()?0:owner->second.thread),static_cast<unsigned long long>(tid),pointer(first,48,2)!=nullptr);
        }
        if(x86_ || static_cast<std::uint32_t>(arguments[2])>65535 || static_cast<std::uint32_t>(state.reg(Gpr::R9))>65535 || sp>UINT64_MAX-0x2c)
            return refuse(Arguments);
        if(window && window!=UINT64_MAX){const auto owner=gui_.windows.find(window);if(owner==gui_.windows.end() || owner->second.thread!=tid)return refuse(Arguments);}
        // 旗標與協調者路徑相同：PM_REMOVE／PM_NOYIELD 與高 16 位元的 PM_QS_* 類別遮罩（遊戲常以 PM_QS_SENDMESSAGE 只處理送出訊息）。
        auto* raw_flags=pointer(sp+0x28,4,1);if(!raw_flags || !pointer(first,48,2))return refuse(Arguments);
        const auto flags=static_cast<std::uint32_t>(load(raw_flags,4));const auto categories=flags>>16;
        if((flags&0xfffcU) || (categories&~0x1dffU))return refuse(Arguments);
        const bool remove=flags&1U;
        if(detail::monotonic_ticks()>=gui_peek_idle_until_)return refuse(Expired);
        if(std::any_of(gui_.queue.begin(),gui_.queue.end(),[&](const auto& message){
               return gui_message_matches(message,tid) && (!categories || (gui_queue_category(message)&categories));}))return refuse(Queue);
        if(std::any_of(gui_.send_callbacks.begin(),gui_.send_callbacks.end(),[&](const auto& item){return item.thread==tid;}) ||
           std::any_of(gui_.event_queue.begin(),gui_.event_queue.end(),[&](const auto& item){
               const auto hook=gui_.event_hooks.find(item.hook);return hook==gui_.event_hooks.end() || hook->second.owner==tid;}) ||
           std::any_of(gui_.sent_messages.begin(),gui_.sent_messages.end(),[&](const auto& item){
               return item.second.receiver==tid && !item.second.active && !item.second.done;}) ||
           std::any_of(gui_.mouse_inputs.begin(),gui_.mouse_inputs.end(),[&](const auto& item){return item.second.thread==tid && !item.second.active;}) ||
           (remove && std::any_of(gui_.shell_deliveries.begin(),gui_.shell_deliveries.end(),[&](const auto& item){
               return item.second.thread==tid && item.second.consumed && !item.second.active && !item.second.locks;})))return refuse(Pending);
        result=0;
        detail::peek_idle_record(state,memory.native_borrow_generation(),static_cast<const std::uint8_t*>(static_cast<const void*>(stack)),flags,gui_peek_idle_until_);
    }else if(symbol=="GetCurrentThreadId" || msvcp_thread_id_worker_service(symbol))result=thread_identifier(tid);
    else if(x86_ && symbol=="_setjmp3"){
        // 與 invoke_x86_jump 的儲存格式相同：只讀暫存器、TEB 例外鏈與引數並寫入 64 位元組的 jmp_buf，沒有其他狀態。
        // 原本每次交回協調者並全停（Tales of Zestiria 每秒約 170 次，每次等待約 1.4 ms，同時停住其他 worker）。
        static const bool enabled=[] {const auto* value=std::getenv("X64ARM_PARALLEL_SETJMP");return !value || std::string_view(value)!="0";}();
        const auto count=std::bit_cast<std::int32_t>(static_cast<std::uint32_t>(second));
        if(!enabled || count>8)return false;
        auto* buffer=static_cast<std::uint8_t*>(pointer(first,64,2));if(!buffer)return false;
        std::array<std::uint32_t,8> extra{};
        for(int i=0;i<count;++i){const auto* slot=pointer(sp+(3U+static_cast<unsigned>(i))*4U,4,1);if(!slot)return false;extra[static_cast<unsigned>(i)]=static_cast<std::uint32_t>(load(slot,4));}
        const auto* chain=pointer(state.fs_base,4,1);if(!chain)return false;
        const auto registration=static_cast<std::uint32_t>(load(chain,4));
        std::uint32_t level=UINT32_MAX;
        if(registration!=UINT32_MAX){
            const auto* handler=pointer(std::uint64_t{registration}+4,4,1);if(!handler)return false;
            // 引擎的 nested-exception guard 是 8-byte record，沒有 scope／TryLevel。
            if(load(handler,4)!=callback_return_.value+0x90){const auto* scope=pointer(std::uint64_t{registration}+12,4,1);if(!scope)return false;level=static_cast<std::uint32_t>(load(scope,4));}
        }
        std::array<std::uint32_t,16> words{};
        words[0]=static_cast<std::uint32_t>(state.reg(Gpr::Rbp));words[1]=static_cast<std::uint32_t>(state.reg(Gpr::Rbx));words[2]=static_cast<std::uint32_t>(state.reg(Gpr::Rdi));
        words[3]=static_cast<std::uint32_t>(state.reg(Gpr::Rsi));words[4]=static_cast<std::uint32_t>(sp+4);words[5]=static_cast<std::uint32_t>(target);words[6]=registration;
        words[8]=0x56433230U;
        if(count>0)words[9]=extra[0];
        if(count>1)level=extra[1];
        for(int i=2;i<count && i<8;++i)words[10+static_cast<unsigned>(i-2)]=extra[static_cast<unsigned>(i)];
        words[7]=level;
        for(unsigned i=0;i<16;++i)put(buffer+i*4,words[i],4);
        result=0;
    }
    else if(symbol=="__RTCastToVoid" && rtti_cast_worker_service(symbol)){
        // 只有一個引數（物件）；完整物件位址由定位表算出。Tales of Zestiria 野外每秒約 50 次，原本每次經協調者。
        const auto value=rtti_cast_to_void(memory,first,x86_);if(!value)return false;
        result=*value;
    }
    else if(rtti_cast_worker_service(symbol)){
        // 引數：物件、vfDelta、來源型別、目標型別（R9）、isReference（[rsp+0x28]）。
        // Win32（cdecl）：目標型別在 [esp+16]、isReference 在 [esp+20]。Tales of Zestiria 每幀約 50～60 次，原本每次交回協調者（等待約 0.2 ms）。
        const auto* reference=pointer(sp+(x86_?20U:0x28U),4,1);if(!reference)return false;
        const void* target_slot=x86_?pointer(sp+16,4,1):nullptr;if(x86_ && !target_slot)return false;
        const auto value=x86_?rtti_dynamic_cast_x86(memory,first,second,arguments[2],load(target_slot,4)):rtti_dynamic_cast_x64(memory,first,second,arguments[2],state.reg(Gpr::R9));
        if(!value || (!*value && first && load(reference,4)))return false;
        result=*value;
    }else if(process_memory_worker_service(symbol)){
        constexpr unsigned base=72,extended=80; // PROCESS_MEMORY_COUNTERS／_EX（Win64）
        const auto bytes=static_cast<std::uint32_t>(arguments[2]);
        if(first!=UINT64_MAX || !second || bytes<base)return false;
        const unsigned size=bytes>=extended?extended:base;
        auto* output=static_cast<std::uint8_t*>(pointer(second,size,2));if(!output)return false;
        const auto usage=memory.usage();
        std::memset(output,0,size);put(output,size,4);
        put(output+8,usage.peak_committed,8);put(output+16,usage.committed,8);
        const auto quota=kernel_pool_quota();
        for(unsigned i=0;i<quota.size();++i)put(output+8+(2+i)*8,quota[i],8);
        put(output+8+6*8,usage.private_commit,8);put(output+8+7*8,usage.peak_private_commit,8);
        if(size==extended)put(output+8+8*8,usage.private_commit,8);
        result=1;
    }else if(cursor_info_worker_service(symbol)){
        const unsigned size=x86_?20:24,point=x86_?12:16;
        const auto stamp=detail::cursor_refresh_stamp().load(std::memory_order_acquire);
        if(!first || !stamp || detail::cursor_steady_ns()-stamp>8000000U)return false;
        auto* info=static_cast<std::uint8_t*>(pointer(first,size,3));if(!info || load(info,4)!=size)return false;
        put(info+4,gui_.cursor && gui_.cursor_count>=0?1U:0U,4);put(info+8,gui_.cursor,x86_?4:8);
        put(info+point,static_cast<std::uint32_t>(gui_.pointer_position[0]),4);put(info+point+4,static_cast<std::uint32_t>(gui_.pointer_position[1]),4);
        result=1;
    }else if(procedure_address_worker_service(symbol)){
        std::string_view text;std::uint16_t ordinal=0;
        if(second<=65535){
            ordinal=static_cast<std::uint16_t>(second);if(!ordinal)return false;
        }else{
            // 名稱在一段連續的原生視窗內（通常是唯讀資料區的常數字串）才在這裡比對；跨頁不連續、過長或空字串交回協調者。
            const auto window=memory.native_window(GuestAddress{second},1);if(!window.data)return false;
            const auto limit=static_cast<std::size_t>(std::min<std::uint64_t>(window.after,detail::ProcedureAddressCache::name_limit+1));
            const auto* begin=static_cast<const char*>(static_cast<const void*>(window.data));
            const auto* end=static_cast<const char*>(std::memchr(begin,0,limit));if(!end || end==begin)return false;
            text={begin,static_cast<std::size_t>(end-begin)};
        }
        const auto known=detail::ProcedureAddressCache::instance().find(this,first,text,ordinal);if(!known)return false;
        result=*known;
    }else if(key_state_worker_service(symbol)){
        const auto virtual_key=static_cast<std::uint32_t>(first);
        const auto& queue=thread.keyboard_queue_owner?threads_.items.at(thread.keyboard_queue_owner).keyboard_queue:thread.keyboard_queue;
        const auto byte=virtual_key<256?queue.keys[virtual_key]:0U;
        result=detail::key_state_result(byte);
    }
    else if(x86_ && symbol=="??Bid@locale@std@@QAEIXZ"){
        // 與 provider 的快路徑相同：id 非零直接回傳（官方實作也是先檢查再取 _Lockit）。Tales of Symphonia 每幀約 1500 次。
        const auto self=first&UINT32_MAX;if(!self)return false;
        const auto* cell=pointer(self,4,1);if(!cell)return false;
        result=load(cell,4);if(!result)return false;
    }
    else if(type_info_name_worker_service(symbol)){
        if(!first)return false;
        const auto* name_cell=pointer(type_info_member_name(symbol)?first+8:first,8,1);if(!name_cell)return false;
        result=load(name_cell,8);if(!result)return false;
    }
    else if(msvcp_exception_ptr_worker_service(symbol)){
        // exception_ptr｛記錄指標, 控制區指標｝：建立與空物件的解構都只把兩個字組清零（與 provider 相同的寫入）。
        auto* object=static_cast<std::uint8_t*>(pointer(first,16,3));if(!first || !object)return false;
        if(symbol=="?__ExceptionPtrDestroy@@YAXPEAX@Z" && load(object+8,8))return false; // 釋放控制區引用交回協調者。
        put(object,0,8);put(object+8,0,8);
    }
    else if(!x86_ && small_state_worker_service(symbol)){
        if(symbol=="VerSetConditionMask"){
            const auto types=static_cast<std::uint32_t>(second)&0xffU;result=first;
            if(types)result|=(arguments[2]&7U)<<(3U*(static_cast<unsigned>(std::bit_width(types))-1U));
        }else if(symbol=="GetCommandLineW"){
            if(!initialized_)return false;
            result=command_line_address_.value;
        }else if(symbol=="GetCommandLineA"){
            if(!runtime_.command_ansi)return false;
            result=runtime_.command_ansi;
        }else if(symbol=="GetErrorMode")result=runtime_.error_mode;
        else if(symbol=="GetThreadErrorMode")result=thread.error_mode.value_or(runtime_.error_mode);
        else{
            const auto mode=static_cast<std::uint32_t>(first);if(mode&~0x8003U)return false;
            if(second){auto* output=pointer(second,4,2);if(!output)return false;put(output,thread.error_mode.value_or(runtime_.error_mode),4);}
            thread.error_mode=mode;result=1;
        }
    }
    else if(!x86_ && etw_enabled_worker_service(symbol)){
        const auto registration=runtime_.event_providers.find(first);
        if(registration!=runtime_.event_providers.end() && !registration->second.classic && runtime_.traces.aggregate(first).enabled)return false;
        result=0;
    }
    else if(memory_probe_worker_service(symbol)){
        // 與協調者相同：長度為 0 視為有效、範圍越過位址上限視為無效，其餘逐區段核對權限（IsBadCodePtr 只看 1 位元組的讀取權限）。
        const auto limit=x86_?UINT64_C(0xffffffff):UINT64_MAX;
        const auto count=symbol=="IsBadCodePtr"?UINT64_C(1):second;
        if(count && (first>limit || count-1>limit-first))result=1;
        else try{memory.check(GuestAddress{first},static_cast<std::size_t>(count),symbol.find("Write")!=std::string_view::npos?Access::Write:Access::Read);}
        catch(const MemoryFault&){result=1;}
    }
    else if(process_query_worker_service(symbol)){
        // 與協調者服務相同的值與寫入內容（GetSystemInfo 共用 windows_system_info_layout.hpp），都不改 LastError。
        if(symbol=="GetCurrentProcessId")result=process_id();
        else if(symbol=="GetProcessHeap")result=process_heap;
        else if(symbol=="GetModuleHandleW" || symbol=="GetModuleHandleA"){
            if(first || !runtime_.image.base)return false; // 依名稱查模組需要載入器狀態，交回協調者。
            result=runtime_.image.base;
        }else if(symbol=="IsProcessorFeaturePresent")result=windows_processor_feature(static_cast<std::uint32_t>(first),x86_)?1:0;
        else if(symbol=="GetSystemInfo" || symbol=="GetNativeSystemInfo"){
            const auto info=system_info_bytes(x86_,symbol=="GetNativeSystemInfo",visible_processors(runtime_.processor_count,x86_).count(),user_address_limit()-1);
            auto* output=pointer(first,info.size,2);if(!output)return false;
            std::memcpy(output,info.bytes.data(),info.size);
        }else{
            // 主機時鐘：與 worker 上的 QueryPerformanceCounter 同一單調時間軸；機器時鐘有自己的鎖，可由多條 worker 同時讀取。
            if(!runtime_.machine_clock)return false;
            auto* output=pointer(first,8,2);if(!output)return false;
            put(output,runtime_.machine_clock->snapshot_at(detail::monotonic_ticks()).filetime,8);
        }
    }
else if(!x86_ && cng_hash_worker_enabled() && detail::cng_hash_worker_symbol(symbol)){
        const auto* descriptor=detail::runtime_stub_descriptor(stub_base_,state.rip);
        if(!descriptor || descriptor->family!="bcrypt.dll" || descriptor->arguments>7)return false;
        // Win64：前四個引數在暫存器，第五～七個在 [rsp+0x28]、[rsp+0x30]、[rsp+0x38]。
        std::array<std::uint64_t,7> values{first,second,arguments[2],state.reg(Gpr::R9),0,0,0};
        for(unsigned n=4;n<descriptor->arguments;++n){
            const auto* slot=pointer(sp+0x28+(n-4)*8,8,1);if(!slot)return false;
            values[n]=load(slot,8);
        }
        // 客體記憶體只經原生視窗（排除 COW、可執行頁、外部 backing）；輸出不得覆蓋返回位址槽。worker 持共用映射鎖，
        // 核對後到寫入前映射不會改變。
        struct Access final : detail::CngGuestAccess {
            GuestMemory& memory;std::uint64_t sp;
            Access(GuestMemory& memory_,std::uint64_t sp_):memory(memory_),sp(sp_){}
            bool read(std::uint64_t address,std::span<std::uint8_t> bytes) const override {
                if(address>UINT64_MAX-bytes.size())return false;
                for(std::size_t done=0;done<bytes.size();){
                    const auto window=memory.native_window(GuestAddress{address+done},1);
                    if(!window.data || !window.after)return false;
                    const auto part=static_cast<std::size_t>(std::min<std::uint64_t>(window.after,bytes.size()-done));
                    std::memcpy(bytes.data()+done,window.data,part);done+=part;
                }
                return true;
            }
            bool writable(std::uint64_t address,std::size_t size) const override {
                if(!size)return true;
                if(address>UINT64_MAX-size || sp>UINT64_MAX-8 || (address<sp+8 && address+size>sp))return false;
                for(std::uint64_t at=address,left=size;left;){
                    const auto window=memory.native_window(GuestAddress{at},2);
                    if(!window.data || !window.after)return false;
                    const auto part=std::min<std::uint64_t>(window.after,left);at+=part;left-=part;
                }
                return true;
            }
            void write(std::uint64_t address,std::span<const std::uint8_t> bytes) const override {
                for(std::size_t done=0;done<bytes.size();){
                    const auto window=memory.native_window(GuestAddress{address+done},2);
                    if(!window.data || !window.after)throw std::logic_error("CNG worker 寫入已核對的範圍失敗");
                    const auto part=static_cast<std::size_t>(std::min<std::uint64_t>(window.after,bytes.size()-done));
                    std::memcpy(window.data,bytes.data()+done,part);done+=part;
                }
            }
        } access(memory,sp);
        // 協調者在 invoke_crypto 全程持有同一把鎖；worker 不等待（協調者可能正等 worker 停下），取不到就交回協調者。
        std::unique_lock lock(detail::crypto_state_mutex(),std::try_to_lock);if(!lock.owns_lock())return false;
        const auto status=detail::cng_hash_worker_call(runtime_,symbol,values,access);
        if(!status)return false;
        result=*status;
    }else {
        const auto section_it=runtime_.critical_sections.find(first);if(section_it==runtime_.critical_sections.end())return false;
        const auto window=memory.native_window(GuestAddress{first},2);
        const auto bytes=x86_?24U:40U;
        if(!window.data || window.after<bytes)return false;
        auto* lock_count=pointer(first+unit,4,2);auto* recursion=pointer(first+unit+4,4,2);auto* owner=pointer(first+unit+8,unit,2);
        if(first>UINT64_MAX-bytes || !lock_count || !recursion || !owner)return false;
        auto& section=section_it->second;
        // kernel32 臨界區段依客體字組協定（windows_threads.cpp）：字組以 CAS 更新，與客體常式及協調者相容，不需宿主守衛。
        // 有等待者的完全釋放、他人持有時的 Enter 一律交回協調者（喚醒與阻塞由等待解析負責）。
        if(!section.guest || reinterpret_cast<std::uintptr_t>(lock_count)%4)return false;
        constexpr std::uint32_t free_word=UINT32_MAX,waiter_bit=0x40000000U,free_waiting=0x7fffffffU,count_mask=0x3fffffffU;
        std::atomic_ref word(*static_cast<std::uint32_t*>(lock_count));
        const auto me=thread_identifier(tid);
        const auto depth=static_cast<std::uint32_t>(load(recursion,4));
        detail::srw_retry_attempted(x86_?state.fs_base:state.gs_base,first); // 不交接喚醒的被喚醒者已重新嘗試或釋放（srw_retry_mark.hpp）
        if(symbol=="LeaveCriticalSection"){
            if(load(owner,unit)!=me || !depth)return false;
            if(depth>1){put(recursion,depth-1U,4);word.fetch_sub(1,std::memory_order_seq_cst);}
            else{
                auto value=word.load(std::memory_order_seq_cst);
                if(value&waiter_bit)return false;
                put(owner,0,unit);put(recursion,0,4);
                if(!word.compare_exchange_strong(value,free_word,std::memory_order_seq_cst)){put(owner,me,unit);put(recursion,1,4);return false;}
            }
        }else{
            auto value=word.load(std::memory_order_seq_cst);
            if(value==free_word){
                if(!word.compare_exchange_strong(value,0,std::memory_order_seq_cst))return false;
                put(recursion,1,4);put(owner,me,unit);result=1;
            }else if(value==free_waiting && critical_retry_waits_enabled()){
                // 不交接模式下被喚醒的等待者重新競爭：與 critical_acquire 相同保留等待者位元（計數 0），其他等待者仍由釋放者喚醒。
                if(!word.compare_exchange_strong(value,waiter_bit,std::memory_order_seq_cst))return false;
                put(recursion,1,4);put(owner,me,unit);result=1;
            }else if(value!=free_waiting && load(owner,unit)==me){
                if((value&count_mask)>=count_mask-1U || depth>=count_mask)return false;
                word.fetch_add(1,std::memory_order_seq_cst);put(recursion,depth+1U,4);result=1;
            }else if(symbol=="TryEnterCriticalSection" && value!=free_waiting)result=0;
            else{
                // 客體常駐 Leave 可能直接釋放字組。沿單槽等待登記設等待位元，讓真正的持有者走原釋放喚醒契約。
                if(!x86_ && use_object_wait_for_worker_retry<ResidentServiceProgress>())return false;
                if(symbol=="EnterCriticalSection" && detail::worker_critical_queue() && (!x86_ || detail::x86_single_slot_switch())){
                    const auto holder_id=load(owner,unit);
                    const bool running=active.size()>1 && value!=free_waiting && holder_id && any_live_thread([&](const auto& entry){
                        return thread_identifier(entry.first)==holder_id && entry.second.status==ThreadStatus::Runnable &&
                            (entry.first==threads_.current || on_slot(entry.second));});
                    bool acquired=false;
                    for(unsigned round=0;running && round<srw_spin_rounds();++round){
                        spin_pause();value=word.load(std::memory_order_seq_cst);
                        if(value==free_word){
                            if(word.compare_exchange_strong(value,0,std::memory_order_seq_cst)){acquired=true;break;}
                            continue;
                        }
                        if(value&waiter_bit)break; // 已有人排隊：排到後面，不越過他們。
                    }
                    if(!acquired)return false;
                    put(recursion,1,4);put(owner,me,unit);result=1;
                }else{
                // 只有持有者正取得 worker 時，等待服務進度才可能完成；持有者尚未排程時交回共用等待流程，
                // 不能讓等待者佔著 worker 睡到下一個排程期限，反過來阻止持有者執行 LeaveCriticalSection。
                const auto holder_tid=load(owner,unit);
                const auto holder=std::find_if(threads_.items.begin(),threads_.items.end(),[&](const auto& entry){return holder_tid && thread_identifier(entry.first)==holder_tid;});
                // 持有者停駐在自己的 slot 上等待（Sleep、物件等待）時也不會有進度：登記排隊並讓出 vCPU（原本佔著空等，等待順序也因此失真）。
                if(holder!=threads_.items.end() && holder->second.status==ThreadStatus::Runnable && (holder->first==threads_.current || on_slot(holder->second)))
                    progress=ResidentServiceProgress::Retry;
                return false;
                }
            }
        }
    }
    std::atomic_thread_fence(std::memory_order_seq_cst);
    state.rip=GuestAddress{target};
    // x86：Win32 服務是 stdcall（被呼叫端彈出引數）；CRT 的 memcpy／memmove／memset 是 cdecl，只彈出返回位址。
    const bool caller_cleans=x86_ && (symbol=="memcpy" || symbol=="memmove" || symbol=="memset" || symbol=="__RTDynamicCast" || symbol=="__RTCastToVoid" || symbol=="_setjmp3" ||
                                      symbol=="malloc" || symbol=="free" || symbol=="realloc");
    state.reg(Gpr::Rsp)=x86_?static_cast<std::uint32_t>(sp+4+(caller_cleans?0U:argument_count*4)):sp+8;
    state.reg(Gpr::Rax)=x86_?static_cast<std::uint32_t>(result):result;
    if(x86_ && symbol=="GetTickCount64")state.reg(Gpr::Rdx)=static_cast<std::uint32_t>(result>>32);
    // 經 worker 本地 syscall 框架進入的 NT 服務在 worker 完成時，返回位址是 syscall 返回入口（callbacks+0xe0）：與 finish_system_call 的
    // x64 路徑相同，就地還原呼叫者的返回位址格與 RSP／RCX／RDX／R11／RFLAGS，回到 syscall 下一指令，不必再往返協調者。返回入口本身不是
    // worker 服務：協調者完成的 NT 服務由核心的串接迴圈在同一次請求內結束框架（標成 worker 服務會讓那次續行改走全停）。
    // 框架不符、追蹤中或 instrumentation 框架維持在返回入口，由協調者照原路徑結束。
    if(!x86_ && target==callback_return_.value+0xe0 && detail::worker_syscall_frame_enabled() && !debugger_attached() && !runtime_.instrumentation_callback &&
       !thread.system_calls.empty()){
        const auto& frame=thread.system_calls.back();
        // Win32 包裝的尾呼叫框架（win32_bool）要轉換 NTSTATUS／LastError，由協調者的 finish_system_call 收尾。
        bool ready=!frame.instrumented && !frame.win32_bool && frame.traced_call==UINT32_MAX && frame.saved_memory.empty() && state.reg(Gpr::Rsp)==frame.expected_stack;
        void* slot=ready?pointer(frame.stack,8,2):nullptr;
        if(slot){
            put(slot,frame.caller,8);
            state.reg(Gpr::Rsp)=frame.resume_stack;state.reg(Gpr::Rcx)=frame.resume_rcx;state.reg(Gpr::Rdx)=frame.resume_rdx;
            state.reg(Gpr::R11)=frame.resume_r11;state.rflags=frame.flags;state.rip=GuestAddress{frame.resume};
            thread.system_calls.pop_back();++state.tsc;state.rep_compare={};
            detail::worker_exception_outcome(44);
        }else detail::worker_exception_outcome(45);
    }
    return true;
}
#endif
}
