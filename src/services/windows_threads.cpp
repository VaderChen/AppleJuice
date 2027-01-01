#include "host_policy.hpp"
#include "../platform/macos/metal_gpu_pace.hpp"
#include "x64arm/host_yield.hpp"
#include "windows_image_dump.hpp"
#include "remote_process_batch.hpp"
#include "callback_return_sites.hpp"
#include "visible_processors.hpp"
#include "crt_os_error.hpp"
#include "ansi_codepage.hpp"
#include "debug_semaphore.hpp"
#include "x64arm/startup_profile.hpp"
#include "x64arm/native_memory_scope.hpp"
#include "parallel_mapping_lock.hpp"
#include "kernel_clock_layout.h"
#include "page_protection_merge.hpp"
#include "process_snapshot_page.hpp"
#include <fstream>
#include <sstream>
#include <csignal>
#include <shared_mutex>
#include <chrono>
#include <array>
#include <cerrno>
#include <cfenv>
#include <ctime>
#include <fcntl.h>
#include <map>
#include <unordered_map>
#include <unordered_set>
#include <mutex>
#include <optional>
#include <charconv>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <thread>
#include <pthread.h>
#include <mach/mach.h>
#include <mach/thread_act.h>
#if !defined(_WIN32)
#include <unistd.h>
#endif
#include "x64arm/windows_services.hpp"
#include "cng_config_notify.hpp"
#include "cryptnet_cancel.hpp"
#include "windows_forced_thread_stop.hpp"
#include "mpr_state.hpp"
#include "srw_trace.hpp"
#include "srw_word.hpp"
#include "srw_retry_mark.hpp"
#include "resident_service_policy.hpp"
#include "guest_crt_state.h"
#include "msvcp_tss.hpp"
#include "guest_once_layout.h"
#include "service_callback_task.hpp"
#include "windows_loader_lock.hpp"
#include "x64arm/guest_address_policy.hpp"
#include "x64arm/windows_unwind.hpp"
#include "x64arm/thread_context.hpp"
#include "x64arm/security_access.hpp"
#include "x64arm/interpreter.hpp"
#include "x64arm/windows_security_attributes.hpp"
#include "x64arm/unicode.hpp"
#include <algorithm>
#include <atomic>
#include <bit>
#include "x64arm/platform.hpp"
#include "x64arm/shared_wake.hpp"
#include "socket_database.hpp"
#include "guest_io_completion_code.hpp"
#include "io_wait_policy.hpp"
#include "monotonic_clock.hpp"
#include "thread_ordering.hpp"
#include "socket_idle_watch.hpp"
#include "idle_cost.hpp"
#include <poll.h>
#include <sys/socket.h>
namespace x64arm::detail {bool api_ring_enabled() noexcept;std::vector<std::array<std::uint64_t,4>> api_ring_snapshot(std::uint64_t rsp);
std::vector<std::pair<std::uint64_t,std::array<std::uint64_t,4>>> api_ring_all();}
// 在寫鎖內登記 SRW、條件變數或位址等待後更新。worker 僅用此世代排除不可能有等待者的目標，
// 喚醒與逾時只會減少等待者，無須使其他目標的查詢失效。
namespace x64arm::detail {std::atomic<std::uint64_t>& sync_wait_epoch() noexcept {static std::atomic<std::uint64_t> value{1};return value;}}
namespace x64arm {
#ifdef X64ARM_HOST_SERVICES_PRESENTED_FRAMES
std::uint64_t WindowsServices::presented_frames() const noexcept {
#ifdef __APPLE__
    return host_present_count()+raster_present_count();
#else
    return 0;
#endif
}
#endif
namespace {

// 診斷（X64ARM_TRACE_THREAD_LIFE=1 或 X64ARM_TRACE_API_RING）：記錄強制結束執行緒的要求者、目標、結束碼與返回位址，
// 用來找出不經一般 API 追蹤的終止來源；只讀客體堆疊，不改變任何狀態。
void trace_forced_thread_request(const GuestState& state,GuestMemory& memory,std::uint64_t caller,std::uint64_t target,std::uint32_t code,const char* via){
    static const bool enabled=std::getenv("X64ARM_TRACE_THREAD_LIFE")!=nullptr || std::getenv("X64ARM_TRACE_API_RING")!=nullptr;
    if(!enabled)return;
    std::uint64_t return_address=0;
    try{return_address=memory.load(GuestAddress{state.reg(Gpr::Rsp)},64);}catch(const MemoryFault&){}
    std::fprintf(stderr,"[thread_life] t=%.3f 強制結束要求 via=%s caller=%llu target=%llu code=%#x rsp=%#llx ret=%#llx\n",
        std::chrono::duration<double>(std::chrono::system_clock::now().time_since_epoch()).count(),via,
        static_cast<unsigned long long>(caller),static_cast<unsigned long long>(target),code,
        static_cast<unsigned long long>(state.reg(Gpr::Rsp)),static_cast<unsigned long long>(return_address));
}

// 完整排程與 resident worker 選取共用防飢餓規則；只在既有排程邊界判定。
// 一般優先序的持鎖工作超過 50 ms 未取得執行機會時，須能與持續就緒的
// 競爭者輪替；MMCSS 的即時優先序仍可高於這個暫時提升。
bool dispatch_overdue(const GuestThread& thread,std::uint64_t now) {
    return now>=thread.last_dispatch_ticks && now-thread.last_dispatch_ticks>=UINT64_C(500000);
}
// 非自願失去 vCPU 的執行緒在 I/O 完成時優先返回（見 detail::keep_request_thread）。只提高一次派送順序不夠：交出工作的執行緒
// 幾乎都在喚醒者寬限內，寬限者之間仍依優先序排列，剛返回的低優先序執行緒幾十微秒後的下一次重選又會落選。因此返回後短暫保住 vCPU，
// 足以走完被打斷的短區段；沒有 I/O 完成時不影響排程。X64ARM_IO_RETURN_HOLD_US=<微秒>，預設 200。
std::uint64_t slot_hold_ticks() {
    static const std::uint64_t hold=[] {const auto* text=std::getenv("X64ARM_IO_RETURN_HOLD_US");return (text && *text?std::strtoull(text,nullptr,10):UINT64_C(200))*10U;}();
    return hold;
}
int dispatch_priority(const GuestThread& thread,std::uint32_t process_class,bool background,std::uint64_t now) {
    const auto priority=thread.effective_priority(process_class,background);
    return dispatch_overdue(thread,now) || thread.io_return() || now<thread.slot_hold_until?std::max(priority,15):priority;
}
// XAudio 在平行批次中的推進（見 resident_parallel_wakeup_ns）。X64ARM_AUDIO_XAUDIO_RESIDENT_WAKE=0 關閉。
bool xaudio_resident_wake() noexcept {
    static const bool enabled=[] {const auto* value=std::getenv("X64ARM_AUDIO_XAUDIO_RESIDENT_WAKE");return !value || std::string_view(value)!="0";}();
    return enabled;
}
// 到期的 XAudio 混音在狀態寫鎖下排入：poll_xaudio 只動 XAudio 自帶互斥鎖內的引擎狀態與宿主端回呼佇列，
// dispatch_wave_callbacks(reuse_only) 只把既有閒置工作執行緒標為可執行並登錄回呼批次（不建立執行緒、不寫客體記憶體、不改映射），
// 都屬於執行緒／等待狀態。原本每次到期都取完整寫鎖（FH6 每秒約 80 次，占等待解析完整寫鎖約七成），排空並擋住渲染執行緒的錄製服務。
// X64ARM_RESOLVE_XAUDIO_STATE=0 恢復完整寫鎖。
bool xaudio_resolve_state() noexcept {
    static const bool enabled=[] {const auto* value=std::getenv("X64ARM_RESOLVE_XAUDIO_STATE");return !value || std::string_view(value)!="0";}();
    return enabled;
}
// 宿主 GUI 事件的輪詢期限：AppKit 外部事件最多每毫秒抽一次，已到期的 GUI 計時器不延後。完整排程（wake_threads）與
// 協調者逾時的等待解析共用；明確的訊息 API 仍在各自服務內立即抽取。
template<class Gui> bool gui_poll_due(const Gui& gui,std::uint64_t clock,bool host_clock) {
    return !host_clock || clock>=gui.scheduler_poll_deadline ||
        std::any_of(gui.timers.begin(),gui.timers.end(),[&](const auto& timer){return timer.second.deadline<=clock;}) ||
        std::any_of(gui.joystick_captures.begin(),gui.joystick_captures.end(),[&](const auto& capture){return capture && capture->deadline<=clock;});
}
// 協調者逾時的等待解析是否依上述期限抽取宿主事件（X64ARM_RESIDENT_GUI_POLL_RATE=0 恢復每次逾時都抽）。
bool resident_gui_poll_rate() noexcept {
    static const bool enabled=[] {const auto* value=std::getenv("X64ARM_RESIDENT_GUI_POLL_RATE");return !value || std::string_view(value)!="0";}();
    return enabled;
}
// 臨界區段競爭改不交接（預設開啟，X64ARM_CRITICAL_RETRY=0 恢復交接）：阻塞的 Enter 以 CriticalRetry 等待，持有者釋放時只喚醒一位等待者
//（依進入順序），保留 API 入口讓它上 vCPU 後重新競爭，與 Windows 釋放時喚醒一個等待者、由其重新取得的行為相同。
// 原本的 Critical 等待在解析時直接把所有權交給尚未執行的等待者，其他正在執行、要同一把鎖的執行緒只能等它被排上 vCPU（鎖護送）。
bool critical_retry_waits() noexcept {
    static const bool enabled=[] {const auto* value=std::getenv("X64ARM_CRITICAL_RETRY");return !value || std::string_view(value)!="0";}();
    return enabled;
}
// SRW 競爭不交接（預設開啟，X64ARM_PARALLEL_SRW_RETRY=0 恢復交接，見下方沿革）：無限期的 Slim 等待在鎖可取得時只把進入順序最早的等待者（共用則連同其他共用等待者）
// 改回可執行，保留 AcquireSRWLock* 的 API 入口讓它上 vCPU 後重新取得，不替它取得。Windows 的 SRW 釋放同樣只喚醒、由被喚醒者自行重新取得，
// 執行中的執行緒可先取得（不護送）。原本的交接在等待者尚未排上 vCPU 時就持有鎖，其他要同一把鎖的執行緒全部排在它後面；
// 因此 SRW 的單槽換手與本地釋放（X64ARM_RESIDENT_BLOCK_SLIM、X64ARM_LOCAL_SYNC_WAKE）先前只能預設關閉、改走全停，全停又兼任排程點。
// 限時版本（TryAcquireSRWLockExclusiveFor）與條件變數醒來後的重新取得維持交接。
// 舊版不收停在服務入口的替換者，只能靠逾時輪替全停上 vCPU：SRW 全停大幅減少，但輪替全停增加，整體沒有改善。
// 核心支援 worker 入口後重新驗證：交接時每次有等待者的 SRW 釋放都被協調者本地路徑拒絕而全停，遊戲鎖在主執行緒與背景執行緒間
// 每次轉手都停住全部 vCPU；不交接時長幀與映射一致全停都減少，臨界區段同理。兩者改為預設開啟。
bool srw_retry_waits() noexcept {
    static const bool enabled=[] {const auto* value=std::getenv("X64ARM_PARALLEL_SRW_RETRY");return !value || std::string_view(value)!="0";}();
    return enabled;
}
// 鎖類等待（SRW、臨界區段、CRT 鎖、條件變數、WaitOnAddress）依進入順序交付，與 Windows 的等待佇列相同。原本照執行緒編號掃描，
// 編號小的等待者永遠先拿到：Forza Horizon 6 主執行緒與七個以上的背景執行緒搶同一把 SRW 時，一次餓 35～95 ms，就是公路上的長幀。
// X64ARM_LOCK_WAIT_FIFO=0 恢復原順序。CriticalRetry 沒有序號時維持全部喚醒；SocketSelect 與 ThreadOrdering 的 order 另有用途。
bool lock_wait_fifo() noexcept {
    static const bool enabled=[] {const auto* value=std::getenv("X64ARM_LOCK_WAIT_FIFO");return !value || std::string_view(value)!="0";}();
    return enabled;
}
bool lock_wait_kind(ThreadWaitKind kind) noexcept {
    return kind==ThreadWaitKind::Slim || kind==ThreadWaitKind::Critical || kind==ThreadWaitKind::CrtLock ||
        kind==ThreadWaitKind::Condition || kind==ThreadWaitKind::Address;
}
// worker slot 時間片：每有效優先序單位的 100 ns 數（預設 2500＝250 µs，一般優先序 2 ms）。
// X64ARM_PARALLEL_SLICE_TICKS=<100 ns> 供對照調整；集合選取與單槽搶占共用同一計法。
std::uint64_t parallel_slice_ticks() noexcept {
    static const std::uint64_t value=[] {const auto* text=std::getenv("X64ARM_PARALLEL_SLICE_TICKS");
        return text && *text?std::max<std::uint64_t>(1,std::strtoull(text,nullptr,10)):UINT64_C(2500);}();
    return value;
}

// 明確啟用的冷邊界診斷；每個 stream 最多 2 MiB，格式為固定八個 uint64。
// 前三筆固定為 header／計數／狀態；資料從 byte 192 開始。診斷失敗不得影響客體。
#if !defined(_WIN32)
class AdmissionTrace {
    using Record=std::array<std::uint64_t,8>;
    static_assert(sizeof(Record)==64);
    struct Environment {
        int error{errno};std::fenv_t fp{};bool saved{std::fegetenv(&fp)==0};
        ~Environment(){if(saved)std::fesetenv(&fp);errno=error;}
    };
    static std::uint64_t now() noexcept {
        return static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::nanoseconds>(
            std::chrono::steady_clock::now().time_since_epoch()).count());
    }
    static std::uint64_t cpu() noexcept {
        timespec value{};return clock_gettime(CLOCK_THREAD_CPUTIME_ID,&value)==0?
            std::uint64_t(value.tv_sec)*UINT64_C(1000000000)+std::uint64_t(value.tv_nsec):0;
    }
    struct State {
        static constexpr std::size_t capacity=(2*1024*1024-192)/64;
        std::mutex mutex;int fd{-1};bool failed{};
        std::array<Record,128> buffer{};
        // 各事件獨立限流／合併，避免 selected 緊接著的 release 記錄被餓掉。
        std::array<Record,32> previous{};std::array<std::uint64_t,32> next_sample{};
        std::array<bool,32> have_previous{};
        std::size_t buffered{},written{};
        std::uint64_t seen{},coalesced{},limited{},dropped{},errors{},cpu_ns{},last_flush{},last_seen{};
        bool opened{};
        bool write_at(const void* data,std::size_t size,std::size_t offset) noexcept {
            const auto* bytes=static_cast<const char*>(data);
            while(size){const auto n=::pwrite(fd,bytes,size,static_cast<off_t>(offset));
                if(n<0 && errno==EINTR)continue;
                if(n<=0){failed=true;++errors;return false;}
                bytes+=n;size-=static_cast<std::size_t>(n);offset+=static_cast<std::size_t>(n);
            }return true;
        }
        void open() noexcept {
            if(opened)return;opened=true;
            char path[1024];const auto* directory=std::getenv("X64ARM_TRACE_ADMISSION_DIRECTORY");
            const int size=std::snprintf(path,sizeof(path),"%s/admission-%d-provider.bin",directory?directory:"",int(::getpid()));
            if(size<0 || std::size_t(size)>=sizeof(path)){failed=true;++errors;return;}
            fd=::open(path,O_WRONLY|O_CREAT|O_EXCL|O_CLOEXEC,0600);
            if(fd<0){failed=true;++errors;return;}
            // 開檔完成後相鄰取樣，避免將磁碟延遲算入跨 stream 的時基偏差。
            const auto anchor=now();
            const auto wall=static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::nanoseconds>(
                std::chrono::system_clock::now().time_since_epoch()).count());
            const Record header{anchor,0,1,std::uint64_t(::getpid()),wall,64,2*1024*1024,1};
            write_at(header.data(),sizeof(header),0);last_flush=anchor;
        }
        void flush(std::uint64_t stamp,bool terminal=false) noexcept {
            if(fd<0 || failed)return;
            if(buffered){
                if(!write_at(buffer.data(),buffered*64,192+written*64))return;
                written+=buffered;buffered=0;
            }
            const Record counts{stamp,254,seen,coalesced,limited,dropped,errors,cpu_ns};
            const Record status{stamp,255,written,buffered,last_seen,terminal?1U:0U,0,0};
            if(write_at(counts.data(),64,64))write_at(status.data(),64,128);
            last_flush=stamp;
        }
        ~State(){Environment environment;flush(now(),true);if(fd>=0)::close(fd);}
    };
    static State& storage(){static State state;return state;}
public:
    static bool enabled() noexcept {
        static const bool value=[] {const auto* path=std::getenv("X64ARM_TRACE_ADMISSION_DIRECTORY");return path && *path;}();
        return value;
    }
    template<class Build> static void capture(std::uint64_t interval,std::uint64_t event,
            std::uint64_t provider,std::uint64_t current,Build&& build) noexcept {
        if(!enabled())return;
        Environment environment;if(!environment.saved)return;
        try{
            auto& state=storage();std::lock_guard lock(state.mutex);
            const auto begin=cpu(),stamp=now();state.open();++state.seen;state.last_seen=stamp;
            if(state.failed)return;
            if(event>=state.next_sample.size())++state.errors;
            else if(stamp<state.next_sample[event])++state.limited;
            else{
                state.next_sample[event]=stamp+interval;
                try{
                    const auto values=build();const Record record{stamp,event,provider,current,values[0],values[1],values[2],values[3]};
                    if(state.have_previous[event] && std::equal(record.begin()+1,record.end(),state.previous[event].begin()+1))++state.coalesced;
                    else if(state.written+state.buffered>=State::capacity)++state.dropped;
                    else{
                        state.previous[event]=record;state.have_previous[event]=true;
                        if(state.buffered==state.buffer.size())state.flush(stamp);
                        if(!state.failed)state.buffer[state.buffered++]=record;
                    }
                }catch(...){++state.errors;}
            }
            if(stamp>=state.last_flush && stamp-state.last_flush>=UINT64_C(100000000))state.flush(stamp);
            const auto end=cpu();if(begin && end>=begin)state.cpu_ns+=end-begin;
        }catch(...){}
    }
};
#else
class AdmissionTrace {
public:
    static bool enabled() noexcept {return false;}
    template<class Build> static void capture(std::uint64_t,std::uint64_t,
            std::uint64_t,std::uint64_t,Build&&) noexcept {}
};
#endif
bool resident_recipe_eligible(const HostServices& provider,GuestAddress address) {
#ifdef X64ARM_HOST_SERVICES_RESIDENT_CONTEXT_SCALAR
    if(provider.resident_context_scalar_service(address))return true;
#endif
#ifdef X64ARM_HOST_SERVICES_SCALAR_RECIPE
    return provider.resident_service(address) && provider.resident_scalar_service(address) &&
        provider.resident_scalar_recipe(address)!=0;
#else
    (void)provider;(void)address;return false;
#endif
}

// 只讀診斷視圖使用原本的優先序、游標與 affinity 選擇；不寫 processor_id、
// 不解析等待、不執行服務。排除數是本次快照，不把缺失時段當作無可跑工作。
template<class Threads,class Pending>
void trace_provider_admission(const WindowsServices& provider,const Threads& threads,const Pending& pending,
        unsigned processors,std::uint32_t process_priority,bool background,std::uint64_t cursor,bool stopped,
        std::uint64_t event) noexcept {
    if(!AdmissionTrace::enabled())return;
    AdmissionTrace::capture(UINT64_C(5000000),event,
        reinterpret_cast<std::uintptr_t>(static_cast<const HostServices*>(&provider)),threads.current,[&]{
        std::array<std::uint64_t,8> excluded{};std::uint64_t raw=0,selected=0,flags=0;
        const auto pack=[&](unsigned begin){std::uint64_t value=0;for(unsigned n=0;n<4;++n){
            if(excluded[begin+n]>0xffffU)flags|=UINT64_C(0x8000);
            value|=std::min<std::uint64_t>(excluded[begin+n],0xffffU)<<(16*n);
        }return value;};
        const auto finish=[&]{
            const auto first=pack(0);const auto second=pack(4);
            return std::array<std::uint64_t,4>{raw,selected,first,(second&UINT64_C(0x0000ffffffffffff))|(flags<<48)};
        };
        for(const auto& [id,thread]:threads.items){(void)id;
            if(thread.status!=ThreadStatus::Runnable)++excluded[0];
            else if(thread.suspended)++excluded[1];else ++raw;
        }
        if(threads.items.empty()){flags|=1;return finish();}
        if(threads.yield){flags|=2;return finish();}
        if(stopped){flags|=4;return finish();}
        const auto found=threads.items.find(threads.current);
        if(found==threads.items.end() || found->second.status!=ThreadStatus::Runnable || found->second.suspended){flags|=8;return finish();}
        const auto& current=found->second;
        auto available=processors==64?UINT64_MAX:(UINT64_C(1)<<processors)-1;
        const auto allowed=available&current.affinity;if(!allowed){flags|=16;return finish();}
        const auto processor=(allowed&(UINT64_C(1)<<current.ideal_processor))?current.ideal_processor:static_cast<std::uint32_t>(std::countr_zero(allowed));
        available&=~(UINT64_C(1)<<processor);selected=1;
        struct Candidate {int priority;bool wrapped;std::uint64_t id;const GuestThread* thread;};
        std::vector<Candidate> candidates;
        for(const auto& [id,thread]:threads.items)
            if(id!=threads.current && thread.status==ThreadStatus::Runnable && !thread.suspended)
                candidates.push_back({thread.effective_priority(process_priority,background),id<=cursor,id,&thread});
        std::sort(candidates.begin(),candidates.end(),[](const Candidate& a,const Candidate& b){
            if(a.priority!=b.priority)return a.priority>b.priority;if(a.wrapped!=b.wrapped)return !a.wrapped;return a.id<b.id;
        });
        for(std::size_t n=0;n<candidates.size();++n){
            if(!available){excluded[6]+=candidates.size()-n;break;}
            const auto& candidate=candidates[n];const auto& thread=*candidate.thread;
            const auto request=pending.find(candidate.id);
            if(request!=pending.end() && request->second==thread.context.rip){++excluded[2];continue;}
            if(thread.context.pending_cpu_trap){++excluded[3];continue;}
            if(provider.handles(thread.context.rip)
#ifdef X64ARM_HOST_SERVICES_PARALLEL_SERVICE
                && !provider.parallel_service(thread.context.rip) && !resident_recipe_eligible(provider,thread.context.rip)
#ifdef X64ARM_HOST_SERVICES_COORDINATED_SERVICE
                && detail::resident_mapping_service(provider.name(thread.context.rip))==detail::ResidentMappingService::None
#endif
#endif
                ){++excluded[4];continue;}
            const auto eligible=available&thread.affinity;if(!eligible){++excluded[5];continue;}
            const auto cpu=(eligible&(UINT64_C(1)<<thread.ideal_processor))?thread.ideal_processor:static_cast<std::uint32_t>(std::countr_zero(eligible));
            available&=~(UINT64_C(1)<<cpu);++selected;
        }
        return finish();
    });
}
#if !defined(_WIN32)
// 診斷：X64ARM_TRACE_THREAD_CYCLES 啟用時，統計排程器閒置區間（沒有可執行客體執行緒）及其結束原因。
struct IdleTrace {
    std::uint64_t periods{}, nanoseconds{}, signalled{}, signalled_ns{}, timer{}, timer_ns{}, longest_ns{};
    std::uint64_t buckets[6]{}; // <100µs、<500µs、<1ms、<5ms、<20ms、>=20ms 的次數
};
IdleTrace idle_trace;
// 診斷：X64ARM_TRACE_IDLE_TIMELINE=<目錄> 時，逐段記錄閒置起訖（Unix 微秒），供跨程序幀節拍對照。
std::FILE* idle_timeline_file() {
    static std::FILE* const file = [] () -> std::FILE* {
        const auto* directory = std::getenv("X64ARM_TRACE_IDLE_TIMELINE");
        if (!directory || !*directory)
            return nullptr;
        if(std::string_view(directory)=="stderr")return stderr; // 可由觀測器的記憶體 pipe 接收，避免磁碟停頓。
        auto* opened = std::fopen((std::string(directory) + "/idle-" + std::to_string(::getpid()) + ".txt").c_str(), "a");
        if (opened)
            std::setvbuf(opened, nullptr, _IOLBF, 0); // 程序可能被強制結束，逐行寫出。
        return opened;
    }();
    return file;
}
// 同一時間線另記單一客體執行緒連續占用排程器 10 ms 以上的區段（換人或閒置時結算）。
struct RunTrace {std::uint64_t thread{},boundaries{},wake_zero{},wake_set{},last_wake{},interrupts{},arms{};std::chrono::steady_clock::time_point start{};};
// 診斷：X64ARM_TRACE_SLOT_LOSS=<TEB 十六進位> 時，該執行緒在可執行狀態下失去 slot（單槽搶占受害、重選落選）各印一行，
// 時間與客體探針（X64ARM_TRACE_GUEST_PROBE）同為 steady_clock 奈秒，用來對齊載入時間線上的空檔。預設關閉。
// 交出工作（SetEvent／ReleaseSemaphore 成功）後保住 vCPU 的寬限（單調時鐘 100 ns）；X64ARM_WAKE_GRANT_GRACE_US=0 關閉。
// 診斷：X64ARM_WAKE_GRANT_GRACE_FILE=<檔案> 時每秒重讀檔案內的微秒值（同一場景內開關對照用；檔案不存在時沿用環境變數）。
std::uint64_t wake_grant_grace_ticks(){static const std::uint64_t grace=[] {const auto* value=std::getenv("X64ARM_WAKE_GRANT_GRACE_US");
    return (value && *value?std::strtoull(value,nullptr,10):UINT64_C(1000))*10U;}();
    static const char* const file=std::getenv("X64ARM_WAKE_GRANT_GRACE_FILE");
    if(!file)return grace;
    static std::atomic<std::uint64_t> cached{UINT64_MAX},checked{0};
    const auto now=detail::monotonic_ticks();
    if(now-checked.load(std::memory_order_relaxed)>=UINT64_C(10000000)){
        checked.store(now,std::memory_order_relaxed);
        std::uint64_t value=grace;
        if(std::FILE* in=std::fopen(file,"r")){unsigned long long us=0;if(std::fscanf(in,"%llu",&us)==1)value=us*10U;std::fclose(in);}
        cached.store(value,std::memory_order_relaxed);
    }
    const auto value=cached.load(std::memory_order_relaxed);return value==UINT64_MAX?grace:value;}
// 診斷（X64ARM_TRACE_PREEMPT_PLAN）：重選時寬限內的執行緒取得 slot、而更高優先序的候選落選的次數。
std::atomic<std::uint64_t> granted_displace_count{0};
std::uint64_t slot_loss_teb(){static const std::uint64_t teb=[] {const auto* value=std::getenv("X64ARM_TRACE_SLOT_LOSS");return value && *value?std::strtoull(value,nullptr,16):UINT64_C(0);}();return teb;}
// grant_us：現在距該執行緒上次交出工作的微秒數（負值＝判定時刻之後才交出；從未交出為 -1e9）。
void trace_slot_loss(const char* reason,std::uint64_t teb,int priority,std::uint64_t other_teb,int other_priority,bool granted,std::uint64_t grant_ticks,std::uint64_t now){
    std::fprintf(stderr,"slot_loss reason=%s teb=0x%llx prio=%d other=0x%llx other_prio=%d granted=%d grant_us=%.1f ns=%llu\n",reason,static_cast<unsigned long long>(teb),priority,
        static_cast<unsigned long long>(other_teb),other_priority,granted?1:0,grant_ticks?static_cast<double>(static_cast<std::int64_t>(now-grant_ticks))/10.0:-1e9,
        static_cast<unsigned long long>(std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count()));
}
// 診斷：X64ARM_TRACE_SLOT_LOSS=1 列出所有優先序 7 以下執行緒失去與重新取得 vCPU 的時刻（重新取得者附離開時間；hold＝仍在保留期限內，io＝由 I/O 完成觸發優先返回）。
void trace_slot_event(const char* event,const GuestThread& thread,std::uint64_t now,std::string_view at={}){
    if(slot_loss_teb()!=1 || thread.effective_priority(0x20,false)>7)return;
    std::fprintf(stderr,"slot_event %s teb=0x%llx rip=0x%llx at=%.*s st=%d off_us=%.1f hold=%d io=%d ns=%llu\n",event,static_cast<unsigned long long>(thread.teb),static_cast<unsigned long long>(thread.context.rip.value),
        static_cast<int>(at.size()),at.data(),static_cast<int>(thread.status),
        thread.interrupted()?static_cast<double>(static_cast<std::int64_t>(now-thread.slot_lost_ticks))/10.0:-1.0,now<thread.slot_hold_until?1:0,thread.io_return()?1:0,
        static_cast<unsigned long long>(std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count()));
}
// 執行緒取得 vCPU 的共同收尾：重選、搶占、阻塞換手與完整排程都經過這裡，由 I/O 完成帶回者才會一致取得保留時間。
void mark_dispatched(GuestThread& thread,std::uint64_t now,const char* path){
    if(thread.interrupted())trace_slot_event(path,thread,now);
    if(thread.io_return())thread.slot_hold_until=now+slot_hold_ticks();
    thread.wake_pending=false;thread.last_dispatch_ticks=now;
}
// 常駐轉譯碼只在回邊與未知的離開邊觀察同步請求，被要求停下的執行緒因此幾乎都停在同一類位置：剛從服務返回、正要以尾端跳躍離開的小函式。
// 真正的處理器會在任意指令被打斷，停在該處的機會只有幾奈秒；這裡卻集中到「已取得結果、呼叫者尚未存好」的瞬間，交接程式的極短空窗被放大數千倍。
// 停在函式尾端（x64 ABI：堆疊調整、POP，接著 RET 或 JMP）者先讓它走完再換下，重選時排在其他保留者之前。密集全停時每次重啟可能只前進到
// 下一個觀察點，因此一次延後涵蓋 0.5 ms。額度最多累積 4 次、每 1 ms 補回 1 次：連續的尾端呼叫最多多占一半時間，而剛用過一次的執行緒
// 不會整段失去保護（只容許 1 次時，全停把執行緒凍在同一條指令上，保留到期後就在原處被換下）。X64ARM_TAIL_HOLD=<累積次數>，0 關閉。
bool function_tail(const GuestMemory& memory,GuestAddress rip,bool continuing) {
    std::array<std::uint8_t,16> code{};
    if((rip.value&0xfffU)>0x1000U-code.size())return false; // 不為判斷跨頁讀取。
    try{memory.read(rip,code);}catch(const MemoryFault&){return false;}
    std::size_t at=0;
    if(code[0]==0x48 && code[1]==0x83 && code[2]==0xc4)at=4;                         // add rsp,imm8
    else if(code[0]==0x48 && code[1]==0x81 && code[2]==0xc4)at=7;                    // add rsp,imm32
    else if(code[0]==0x48 && code[1]==0x8d && code[2]==0x65)at=4;                    // lea rsp,[rbp+disp8]
    else if(code[0]==0x48 && code[1]==0x8d && code[2]==0xa5)at=7;                    // lea rsp,[rbp+disp32]
    else if(code[0]==0x49 && code[1]==0x8b && code[2]==0xe3)at=3;                    // mov rsp,r11
    while(at+2<code.size()){
        if(code[at]>=0x58 && code[at]<=0x5f && code[at]!=0x5c)++at;
        else if(code[at]==0x41 && code[at+1]>=0x58 && code[at+1]<=0x5f)at+=2;
        else break;
    }
    if(at+2>=code.size())return false;
    if(code[at]==0xc3 || code[at]==0xc2)return true;
    if(code[at]==0x48)++at;
    if(code[at]==0xff && ((code[at+1]>>3)&7U)==4U)return true;                       // 間接尾端跳躍
    return (at!=0 || continuing) && (code[at]==0xe9 || code[at]==0xeb);              // 單獨的直接跳躍也可能是迴圈，只在延後期間算。
}
// release＝停在交出工作或釋放鎖的服務入口（見 release_service），同樣先做完再換下，與尾端共用額度。
bool hold_function_tail(const GuestMemory& memory,GuestThread& thread,GuestAddress rip,std::uint64_t now,bool release=false) {
    static const std::uint64_t capacity=[] {const auto* value=std::getenv("X64ARM_TAIL_HOLD");return value && *value?std::strtoull(value,nullptr,10):UINT64_C(4);}();
    constexpr std::uint64_t interval=10000;
    const bool continuing=now-thread.tail_hold_ticks<UINT64_C(5000);const auto due=std::max(thread.tail_hold_due,now);
    if(!capacity || (!continuing && due-now>(capacity-1)*interval) || (!release && !function_tail(memory,rip,continuing)))return false;
    if(!continuing){thread.tail_hold_ticks=now;thread.tail_hold_due=due+interval;}
    // 只需走到下一個觀察點，保留時間比 I/O 返回者短，讓較高優先序的執行緒能盡快接手。
    thread.slot_hold_until=std::max(thread.slot_hold_until,now+std::min<std::uint64_t>(slot_hold_ticks(),500));trace_slot_event("tail",thread,now);
    return true;
}
RunTrace run_trace;
long long idle_timeline_unix_us(std::chrono::steady_clock::time_point point);
template<class Threads> void trace_run_switch(const Threads& threads, std::uint64_t next) {
    auto* timeline = idle_timeline_file();
    if (!timeline || run_trace.thread == next)
        return;
    const auto now = std::chrono::steady_clock::now();
    if (run_trace.thread && now - run_trace.start >= std::chrono::milliseconds(10)) {
        const auto found = threads.find(run_trace.thread);
        const auto name = found == threads.end() ? std::string{} : utf16_to_utf8(found->second.description);
        // 區段內經過的服務／語義邊界次數，及結算時其他可執行的執行緒（分辨無法搶占與主執行緒在等待）。
        std::string runnable;
        for (const auto& [id, thread] : threads)
            if (id != run_trace.thread && thread.status == ThreadStatus::Runnable && !thread.suspended)
                runnable += (runnable.empty() ? "" : ",") + std::to_string(id);
        const auto prefix=timeline==stderr?"timeline pid="+std::to_string(::getpid())+" ":std::string{};
        std::fprintf(timeline, "%srun %llu %lld %lld 0x%llx boundaries=%llu/%llu/%llu runnable=%s wake=%llu/%llu/%lluus priority=%d multimedia=%d %s\n", prefix.c_str(),static_cast<unsigned long long>(run_trace.thread),
                     idle_timeline_unix_us(run_trace.start), idle_timeline_unix_us(now),
                     static_cast<unsigned long long>(found == threads.end() ? 0 : found->second.entry),
                     static_cast<unsigned long long>(run_trace.boundaries), static_cast<unsigned long long>(run_trace.interrupts),
                     static_cast<unsigned long long>(run_trace.arms), runnable.empty() ? "-" : runnable.c_str(),
                     static_cast<unsigned long long>(run_trace.wake_zero), static_cast<unsigned long long>(run_trace.wake_set),
                     static_cast<unsigned long long>(run_trace.last_wake / 1000),
                     found==threads.end()?0:found->second.priority,
                     found==threads.end() || !found->second.multimedia.handle?0:
                         std::clamp(found->second.multimedia.base+found->second.multimedia.relative,
                                    found->second.multimedia.minimum,found->second.multimedia.maximum),name.c_str());
    }
    run_trace = {next, 0, 0, 0, 0, 0, 0, now};
}
long long idle_timeline_unix_us(std::chrono::steady_clock::time_point point) {
    const auto offset = std::chrono::system_clock::now().time_since_epoch() - std::chrono::steady_clock::now().time_since_epoch();
    return static_cast<long long>(std::chrono::duration_cast<std::chrono::microseconds>(point.time_since_epoch() + offset).count());
}
#endif
// 沿用明確啟用的排程時間線；一般執行不讀時鐘、不記錄輪詢細節。
class WakePollMeasurement {
    startup_profile::Scope profile_;
    idle_cost::Lap cost_; // X64ARM_TRACE_IDLE_COST：各段累計耗時（見 idle_cost.hpp）
#if !defined(_WIN32)
    std::FILE* file_{};
    const char* name_{};
    std::chrono::steady_clock::time_point start_{};
#endif
public:
    explicit WakePollMeasurement(const char* name):profile_("wake_poll",name),cost_("wake",name) {
#if !defined(_WIN32)
        file_=idle_timeline_file();name_=name;
        if(file_)start_=std::chrono::steady_clock::now();
#endif
    }
    ~WakePollMeasurement() {
#if !defined(_WIN32)
        if(!file_)return;
        const auto end=std::chrono::steady_clock::now();
        if(end-start_>=std::chrono::milliseconds(5)){
            const auto prefix=file_==stderr?"timeline pid="+std::to_string(::getpid())+" ":std::string{};
            std::fprintf(file_,"%spoll %s %lld %lld\n",prefix.c_str(),name_,idle_timeline_unix_us(start_),idle_timeline_unix_us(end));
        }
#endif
    }
};
// 每輪完整喚醒會經過數十個量測點。三種診斷都由程序啟動設定決定，
// 一般執行不必在每一段建構與解構剖析記錄。輪詢與等待解析仍完整執行。
class WakePollScope {
    std::optional<WakePollMeasurement> measurement_;
public:
    explicit WakePollScope(const char* name) {
        static const bool measure=[] {
            const auto* value=std::getenv("X64ARM_WAKE_POLL_LAZY");
            if(value && std::string_view(value)=="0")return true;
#if !defined(_WIN32)
            if(idle_timeline_file())return true;
#endif
            return idle_cost::enabled() || startup_profile::enabled();
        }();
        if(measure)measurement_.emplace(name);
    }
};
std::uint64_t external_wait_spin_ticks() {
    static const auto ticks = [] {
        const auto *raw = std::getenv("X64ARM_WAIT_SPIN_US");
        if (!raw)
            return UINT64_C(0);
        const auto *end = raw + std::strlen(raw);
        unsigned value = 0;
        const auto result = std::from_chars(raw, end, value);
        return result.ec == std::errc{} && result.ptr == end && value <= 1000 ? std::uint64_t{value} * 10 : UINT64_C(0);
    }();
    return ticks;
}
bool lazy_external_wait_enabled() noexcept {
    static const bool enabled=[] {const auto* value=std::getenv("X64ARM_LAZY_EXTERNAL_WAIT");return !value || std::string_view(value)!="0";}();
    return enabled;
}
// GUI 等待的共用喚醒橋接：協調者在 AppKit 事件等待中阻塞時，這條宿主執行緒等待 session 的 SharedWake 世代，
// 世代一改變就呼叫 NativeGui::interrupt_wait()（投遞不交給客體的喚醒事件），讓跨程序通知（共用物件、管道、handle 轉移）
// 與 GUI 事件一起叫醒同一個等待，不必每 1 ms 短輪詢。每次等待最多叫醒一次；晚到的喚醒事件只讓下一次等待提早返回。
// 程序內唯一、刻意不解構（程序結束時宿主執行緒可能仍在等待）。X64ARM_GUI_WAKE_BRIDGE=0 關閉。
class GuiWakeBridge {
public:
    static GuiWakeBridge* get(const std::shared_ptr<SharedWake>& wake,const std::shared_ptr<NativeGui>& gui){
        static const bool enabled=[] {const auto* value=std::getenv("X64ARM_GUI_WAKE_BRIDGE");return !value || std::string_view(value)!="0";}();
        if(!enabled || !lazy_external_wait_enabled() || !wake || !gui || !gui->supports_interrupt_wait())return nullptr;
        static std::mutex lock;static GuiWakeBridge* instance=nullptr;
        const std::lock_guard guard(lock);
        if(!instance)instance=new GuiWakeBridge(wake,gui);
        return instance->wake_==wake && instance->gui_.lock()==gui?instance:nullptr;
    }
    class Armed {
        GuiWakeBridge& bridge_;
    public:
        // reads 非空：只為這些管道的待命讀取武裝。session 喚醒世代由 session 內所有程序共用，其他程序之間的通訊
        // 也會推進它；世代改變時先以管道的無鎖提示確認其中之一可能有資料才叫醒 GUI 等待（每次叫醒要投遞一個
        // 原生事件並讓協調者完整輪詢一輪）。reads 為空時世代改變即叫醒。
        // transfer：本程序 handle 轉移通道的可讀旗標（監看執行緒在推進世代之前設定）。其他程序送來的請求（handle 快照、
        // DuplicateHandle、程序查詢）只推進世代、不寫入管道；只看管道會把它當成無關的世代改變略過，請求方要等這次 GUI
        // 等待逾時（上限 50 ms）。FH6 查系統 handle 清單時等 Steam GPU 程序回覆平均 39 ms 即此原因。
        // X64ARM_GUI_WAKE_TRANSFER=0 恢復只看管道。
        Armed(GuiWakeBridge& bridge,std::uint64_t epoch,std::vector<std::shared_ptr<NamedPipe>> reads={},
              std::shared_ptr<const std::atomic<bool>> transfer={}):bridge_(bridge){
            static const bool transfer_wake=[] {const auto* value=std::getenv("X64ARM_GUI_WAKE_TRANSFER");return !value || std::string_view(value)!="0";}();
            if(!transfer_wake)transfer.reset();
            {const std::lock_guard guard(bridge_.reads_lock_);bridge_.reads_.swap(reads);bridge_.transfer_.swap(transfer);}
            bridge_.epoch_.store(epoch,std::memory_order_release);bridge_.generation_.fetch_add(1,std::memory_order_release);
            bridge_.armed_.store(true,std::memory_order_seq_cst);bridge_.armed_.notify_one();
        }
        // 橋接執行緒只在持鎖時讀管道提示（提示欄位由協調者輪詢時改寫）：解除後取鎖清空，之後它不會再碰這些管道，
        // 管道的最後一份參考也一定在協調者上釋放。
        ~Armed(){
            bridge_.armed_.store(false,std::memory_order_release);
            std::vector<std::shared_ptr<NamedPipe>> reads;std::shared_ptr<const std::atomic<bool>> transfer;
            {const std::lock_guard guard(bridge_.reads_lock_);bridge_.reads_.swap(reads);bridge_.transfer_.swap(transfer);}
        }
        Armed(const Armed&)=delete;Armed& operator=(const Armed&)=delete;
    };
    // 診斷：叫醒 GUI 等待的次數與因管道沒有資料而略過的世代改變次數（執行緒傾印列出）。
    struct Counters {std::uint64_t fired{},skipped{};};
    static Counters counters() noexcept {return {fired_.load(std::memory_order_relaxed),skipped_.load(std::memory_order_relaxed)};}
private:
    GuiWakeBridge(std::shared_ptr<SharedWake> wake,const std::shared_ptr<NativeGui>& gui):wake_(std::move(wake)),gui_(gui){
        std::thread([this]{run();}).detach();
    }
    void run() noexcept {
#if defined(__APPLE__)
        pthread_setname_np("x64arm.gui.wake");
#endif
        for(;;){
            if(!armed_.load(std::memory_order_acquire)){armed_.wait(false,std::memory_order_acquire);continue;}
            // 同一次武裝內自行推進基準：略過無關的世代改變後以新世代繼續等。先讀世代、再看管道提示，
            // 之後才到的資料一定再推進世代，不會遺漏。
            const auto generation=generation_.load(std::memory_order_acquire);
            auto epoch=epoch_.load(std::memory_order_acquire);
            while(armed_.load(std::memory_order_acquire) && generation_.load(std::memory_order_acquire)==generation){
                if(const auto now=wake_->snapshot();now!=epoch){
                    if(!relevant()){epoch=now;skipped_.fetch_add(1,std::memory_order_relaxed);continue;}
                    if(armed_.exchange(false,std::memory_order_acq_rel)){
                        fired_.fetch_add(1,std::memory_order_relaxed);if(const auto gui=gui_.lock())gui->interrupt_wait();
                    }
                    break;
                }
                // 最多等 20 ms 再核對是否仍在等待；等待失敗時退讓 1 ms，避免空轉。
                if(!wake_->wait_for(epoch,20'000'000))std::this_thread::sleep_for(std::chrono::milliseconds(1));
            }
        }
    }
    // 未限定管道、已解除（管道清單已清空）都視為相關；解除後 armed_ 已為 false，不會真的叫醒。
    // 轉移通道有待處理的請求也相關（旗標在世代推進前設定，看到新世代時一定讀得到）。
    bool relevant() noexcept {
        const std::lock_guard guard(reads_lock_);
        return reads_.empty() || (transfer_ && transfer_->load(std::memory_order_acquire)) ||
               std::any_of(reads_.begin(),reads_.end(),[](const auto& pipe){return !pipe->read_would_block();});
    }
    std::shared_ptr<SharedWake> wake_;std::weak_ptr<NativeGui> gui_;
    std::atomic<std::uint64_t> epoch_{},generation_{};std::atomic<bool> armed_{false};
    std::mutex reads_lock_;std::vector<std::shared_ptr<NamedPipe>> reads_;std::shared_ptr<const std::atomic<bool>> transfer_;
    static inline std::atomic<std::uint64_t> fired_{},skipped_{};
};
#if defined(__APPLE__)
// socket 閒置監看的武裝範圍：期間 socket 事件會叫醒協調者（local 非空時呼叫它，否則推進共用喚醒）；等待結束（含例外）即解除。
// watch 為空時不做事。armed() 為 false（監看執行緒還沒回到待命，或它取走了尚未處理的 socket 事件）時呼叫端不要等待，
// 直接重跑排程。武裝後不到 socket_idle_min_wait_ticks 就有 socket 事件（流量密集）時進入靜默期：事件之後要重新登記並多跑
// 一輪完整輪詢，比短輪詢貴。
constexpr std::uint64_t socket_idle_min_wait_ticks = 40000; // 4 ms
class SocketIdleArmed {
    SocketIdleWatch *watch_;
    std::int64_t started_{};
    bool armed_{};
public:
    explicit SocketIdleArmed(SocketIdleWatch *target, std::function<void()> local = {}) : watch_(target) {
        if (!watch_)
            return;
        started_ = SocketIdleWatch::now_ns();
        armed_ = watch_->arm(std::move(local));
    }
    ~SocketIdleArmed() {
        if (armed_ && watch_->disarm() &&
            SocketIdleWatch::now_ns() - started_ < static_cast<std::int64_t>(socket_idle_min_wait_ticks * 100))
            watch_->defer();
    }
    bool armed() const noexcept { return !watch_ || armed_; }
    SocketIdleArmed(const SocketIdleArmed &) = delete;
    SocketIdleArmed &operator=(const SocketIdleArmed &) = delete;
};
// 這一輪排程略過 socket 就緒檢查（見 wake_threads 的 socket 閒置監看）；只在 wake_threads 執行期間為 true，協調者專用。
bool socket_poll_skipped = false;
#endif
std::uint64_t external_wait_poll_limit() {
    static const auto ticks = [] {
        const auto *raw = std::getenv("X64ARM_WAIT_POLL_US");
        if (!raw)
            return UINT64_C(10000);
        const auto *end = raw + std::strlen(raw);
        unsigned value = 0;
        const auto result = std::from_chars(raw, end, value);
        return result.ec == std::errc{} && result.ptr == end && value >= 50 && value <= 1000 ? std::uint64_t{value} * 10
                                                                                             : UINT64_C(10000);
    }();
    return ticks;
}
// 有界排程量測開關；時間片仍乘上客體優先序，API yield 與到期等待照常處理。
unsigned scheduler_quantum() noexcept {
    static const unsigned value = [] {
        const char *raw = std::getenv("X64ARM_SCHEDULER_QUANTUM");
        if (!raw)
            return 4096U;
        unsigned parsed = 0;
        const auto end = raw + std::strlen(raw);
        const auto result = std::from_chars(raw, end, parsed);
        return result.ec == std::errc{} && result.ptr == end && parsed >= 512 && parsed <= 262144 &&
                       std::has_single_bit(parsed)
                   ? parsed
                   : 4096U;
    }();
    return value;
}
bool adaptive_scheduler_budget() noexcept {
    static const bool enabled=std::getenv("X64ARM_SCHEDULER_QUANTUM")==nullptr;
    return enabled;
}
bool clock_scheduled_slices() noexcept {
    // 觀察批次只限制回到協調者的間隔；宿主時鐘模式由時間片及明確 yield 排程。
    // 顯式指令 quantum 保留原來的精確配額，開關用於同成品實際工作負載對照。
    static const bool enabled=[] {
        const auto* setting=std::getenv("X64ARM_SCHEDULER_CLOCK");
        return !setting || std::strcmp(setting,"0")!=0;
    }();
    return enabled && adaptive_scheduler_budget();
}
} // namespace
std::uint32_t WindowsServices::thread_context_bytes(std::uint64_t id, std::vector<std::uint8_t> &bytes, bool setting,
                                                    bool remote) {
    const auto size = x86_ ? 716U : 1232U;
    if (bytes.size() != size)
        return 87;
    const auto found = threads_.items.find(id);
    if (found == threads_.items.end())
        return 6;
    auto &thread = found->second;
    if (thread.status == ThreadStatus::Exited || !thread.suspended || (!remote && id == threads_.current))
        return 87;
    const auto offset = x86_ ? 0U : 48U;
    std::uint32_t flags{};
    for (unsigned i = 0; i < 4; ++i)
        flags |= std::uint32_t{bytes[offset + i]} << (8 * i);
    const auto architecture = x86_ ? 0x10000U : 0x100000U;
    if (!(flags & architecture))
        return 87;
    if (flags & ~(architecture | (x86_ ? 0x2fU : 0xfU)))
        return 50; // Debug／XSTATE 尚無 CPU 狀態後端。
    try {
        GuestMemory input;
        input.set_execution_mode(x86_ ? ExecutionMode::X86 : ExecutionMode::X64);
        input.map(GuestAddress{0x10000}, size, read_write, bytes);
        if (setting) {
            thread.context = read_context(input, 0x10000, thread.context);
            return 0;
        }
        input.map(GuestAddress{0x20000}, size, read_write);
        write_context(input, 0x20000, thread.context);
        const auto copy = [&](unsigned begin, unsigned length) {
            std::vector<std::uint8_t> part(length);
            input.read(GuestAddress{0x20000 + begin}, part);
            std::copy(part.begin(), part.end(), bytes.begin() + begin);
        };
        if (x86_) {
            if (flags & 1U)
                copy(180, 24);
            if (flags & 2U)
                copy(156, 24);
            if (flags & 4U)
                copy(140, 16);
            if (flags & 8U)
                copy(28, 112);
            if (flags & 0x20U)
                copy(204, 512);
        } else {
            if (flags & 1U) {
                copy(56, 2);
                copy(66, 6);
                copy(152, 8);
                copy(248, 8);
            }
            if (flags & 2U) {
                copy(120, 32);
                copy(160, 88);
            }
            if (flags & 4U) {
                constexpr std::array<unsigned, 4> segments{3, 0, 4, 5};
                for (unsigned i = 0; i < segments.size(); ++i) {
                    const auto at = 58 + i * 2;
                    const auto value = thread.context.segments[segments[i]];
                    bytes[at] = static_cast<std::uint8_t>(value);
                    bytes[at + 1] = static_cast<std::uint8_t>(value >> 8);
                }
            }
            if (flags & 8U) {
                copy(52, 4);
                copy(256, 512);
            }
        }
        return 0;
    } catch (const MemoryFault &) {
        return 998;
    } catch (const HostCallFault &) {
        return 50;
    } catch (const std::bad_alloc &) {
        return 8;
    }
}
std::span<const WindowsServiceDescriptor> thread_service_descriptors() {
    static constexpr WindowsServiceDescriptor table[]{
                                                      {"ntdll.dll", "NtCreateThread", 8},
                                                      {"ntdll.dll", "ZwCreateThread", 8},
                                                      {"ntdll.dll", "NtCreateThreadEx", 11},
                                                      {"ntdll.dll", "ZwCreateThreadEx", 11},
                                                      {"ntdll.dll", "RtlCreateUserThread", 10},
                                                      {"ntdll.dll", "NtTerminateThread", 2},
                                                      {"ntdll.dll", "ZwTerminateThread", 2},
                                                      {"ntdll.dll", "RtlExitUserThread", 1},
                                                      {"avrt.dll", "AvSetMmThreadCharacteristicsA", 2},
                                                      {"avrt.dll", "AvSetMmThreadCharacteristicsW", 2},
                                                      {"avrt.dll", "AvSetMmThreadPriority", 2},
                                                      {"avrt.dll", "AvRevertMmThreadCharacteristics", 1},
                                                      {"avrt.dll", "AvSetMmMaxThreadCharacteristicsA", 3},
                                                      {"avrt.dll", "AvSetMmMaxThreadCharacteristicsW", 3},
                                                      {"avrt.dll", "AvQuerySystemResponsiveness", 2},
                                                      {"avrt.dll", "AvRtCreateThreadOrderingGroup", 4},
                                                      {"avrt.dll", "AvRtCreateThreadOrderingGroupExA", 5},
                                                      {"avrt.dll", "AvRtCreateThreadOrderingGroupExW", 5},
                                                      {"avrt.dll", "AvRtDeleteThreadOrderingGroup", 1},
                                                      {"avrt.dll", "AvRtJoinThreadOrderingGroup", 3},
                                                      {"avrt.dll", "AvRtLeaveThreadOrderingGroup", 1},
                                                      {"avrt.dll", "AvRtWaitOnThreadOrderingGroup", 1},
                                                      {"kernel32.dll", "CreateIoCompletionPort", 4},
                                                      {"kernel32.dll", "PostQueuedCompletionStatus", 4},
                                                      {"kernel32.dll", "GetQueuedCompletionStatus", 5},
                                                      {"kernel32.dll", "GetQueuedCompletionStatusEx", 6},
                                                      {"kernel32.dll", "SetFileCompletionNotificationModes", 2},
                                                      {"kernel32.dll", "Module32First", 2},
                                                      {"kernel32.dll", "Module32Next", 2},
                                                      {"kernel32.dll", "Module32FirstW", 2},
                                                      {"kernel32.dll", "Module32NextW", 2},
                                                      {"kernel32.dll", "CreateToolhelp32Snapshot", 2},
                                                      {"kernel32.dll", "Heap32ListFirst", 2},
                                                      {"kernel32.dll", "Heap32ListNext", 2},
                                                      {"kernel32.dll", "Process32FirstW", 2},
                                                      {"kernel32.dll", "Process32NextW", 2},
                                                      {"kernel32.dll", "Process32First", 2},
                                                      {"kernel32.dll", "Process32Next", 2},
                                                      {"kernel32.dll", "Thread32First", 2},
                                                      {"kernel32.dll", "Thread32Next", 2},
                                                      {"kernel32.dll", "QueryThreadCycleTime", 2},
                                                      {"kernel32.dll", "OpenThread", 3},
                                                      {"kernel32.dll", "CreateThread", 6},
                                                      {"kernel32.dll", "CreateRemoteThread", 7},
                                                      {"kernel32.dll", "CreateRemoteThreadEx", 8},
                                                      {"kernel32.dll", "TerminateThread", 2},
                                                      {"kernel32.dll", "ExitThread", 1},
                                                      {"kernel32.dll", "GetCurrentThreadId", 0},
                                                      {"kernel32.dll", "GetCurrentThreadStackLimits", 2},
                                                      {"kernel32.dll", "SetThreadStackGuarantee", 1},
                                                      {"kernel32.dll", "SetThreadAffinityMask", 2},
                                                      {"kernel32.dll", "SetThreadIdealProcessor", 2},
                                                      {"kernel32.dll", "SetThreadIdealProcessorEx", 3},
                                                      {"kernel32.dll", "GetThreadIdealProcessorEx", 2},
                                                      {"kernel32.dll", "GetExitCodeThread", 2},
                                                      {"kernel32.dll", "GetThreadId", 1},
                                                      {"kernel32.dll", "GetProcessIdOfThread", 1},
                                                      {"kernel32.dll", "FreeLibraryAndExitThread", 2},
                                                      {"kernel32.dll", "SetThreadDescription", 2},
                                                      {"kernel32.dll", "GetThreadDescription", 2},
                                                      {"kernel32.dll", "SetThreadInformation", 4},
                                                      {"kernel32.dll", "GetThreadInformation", 4},
                                                      {"kernel32.dll", "SuspendThread", 1},
                                                      {"kernel32.dll", "ResumeThread", 1},
                                                      {"kernel32.dll", "GetThreadContext", 2},
                                                      {"kernel32.dll", "SetThreadContext", 2},
                                                      {"kernel32.dll", "Wow64GetThreadContext", 2},
                                                      {"kernel32.dll", "Wow64SetThreadContext", 2},
                                                      {"kernel32.dll", "Wow64SuspendThread", 1},
                                                      {"kernel32.dll", "SwitchToThread", 0},
                                                      {"kernel32.dll", "Sleep", 1},
                                                      {"kernel32.dll", "Beep", 2},
                                                      {"kernel32.dll", "SleepEx", 2},
                                                      {"kernel32.dll", "QueueUserAPC", 3},
                                                      {"kernel32.dll", "SignalObjectAndWait", 4},
                                                      {"kernel32.dll", "WaitForSingleObject", 2},
                                                      {"kernel32.dll", "WaitForMultipleObjects", 4},
                                                      {"kernel32.dll", "WaitForSingleObjectEx", 3},
                                                      {"kernel32.dll", "WaitForMultipleObjectsEx", 5},
                                                      {"kernel32.dll", "SetWaitableTimer", 6},
                                                      {"kernel32.dll", "SetWaitableTimerEx", 7},
                                                      {"kernel32.dll", "CancelWaitableTimer", 1},
#define VCOMP(name,args,wide) {"vcomp140.dll",#name,args,wide,0,0,true},
#include "vcomp_exports.inc"
#include "vcomp_lock_exports.inc"
#undef VCOMP
                                                      {"kernel32.dll", "InitializeCriticalSection", 1},
                                                      {"kernel32.dll", "InitializeCriticalSectionAndSpinCount", 2},
                                                      {"kernel32.dll", "InitializeCriticalSectionEx", 3},
                                                      {"crt", "__vcrt_InitializeCriticalSectionEx", 3},
                                                      {"kernel32.dll", "SetCriticalSectionSpinCount", 2},
                                                      {"kernel32.dll", "EnterCriticalSection", 1},
                                                      {"kernel32.dll", "TryEnterCriticalSection", 1},
                                                      {"kernel32.dll", "LeaveCriticalSection", 1},
                                                      {"kernel32.dll", "DeleteCriticalSection", 1},
                                                      {"kernel32.dll", "InitializeSRWLock", 1},
                                                      {"kernel32.dll", "AcquireSRWLockExclusive", 1},
                                                      {"kernel32.dll", "AcquireSRWLockShared", 1},
                                                      {"kernel32.dll", "TryAcquireSRWLockExclusive", 1},
                                                      {"kernel32.dll", "TryAcquireSRWLockShared", 1},
                                                      {"internal-sync", "TryAcquireSRWLockExclusiveFor", 2},
                                                      {"kernel32.dll", "ReleaseSRWLockExclusive", 1},
                                                      {"kernel32.dll", "ReleaseSRWLockShared", 1},
                                                      {"kernel32.dll", "InitializeConditionVariable", 1},
                                                      {"kernel32.dll", "SleepConditionVariableSRW", 4},
                                                      {"kernel32.dll", "SleepConditionVariableCS", 3},
                                                      {"kernel32.dll", "WakeConditionVariable", 1},
                                                      {"kernel32.dll", "WakeAllConditionVariable", 1},
                                                      {"kernel32.dll", "WaitOnAddress", 4},
                                                      {"kernel32.dll", "WakeByAddressSingle", 1},
                                                      {"kernel32.dll", "WakeByAddressAll", 1},
                                                      {"kernel32.dll", "InitOnceExecuteOnce", 4},
                                                      {"kernel32.dll", "InitOnceInitialize", 1},
                                                      {"kernel32.dll", "InitOnceBeginInitialize", 4},
                                                      {"kernel32.dll", "InitOnceComplete", 3},
                                                      {"ucrtbase.dll", "_beginthreadex", 6,0,0,0,true},
                                                      {"ucrtbase.dll", "_beginthread", 3,0,0,0,true},
                                                      {"crt", "_beginthreadex", 6},
                                                      {"crt", "_resetstkoflw", 0},
                                                      {"crt", "_endthreadex", 1},
                                                      {"crt", "_beginthread", 3},
                                                      {"crt", "_endthread", 0}};
    return table;
}
std::uint64_t WindowsServices::open_local_thread(std::uint64_t id, std::uint32_t rights, bool inherit) {
    // OpenThread 與 NtGetNextThread 共用：依執行緒物件的 DACL 計算授與權限，失敗丟出 SecurityDescriptorError。
    std::vector<std::uint8_t> *local{};
    int native = -1, lock = -1;
    bool thread = false;
    const auto handle = runtime_.allocate_wait_handle();
    runtime_.process_thread_handles.emplace(handle, std::pair{id, false});
    struct Provisional {
        RuntimeState &runtime;
        std::uint64_t handle;
        ~Provisional() { runtime.process_thread_handles.erase(handle); }
    } provisional{runtime_, handle};
    const auto error = process_security_location(handle, 0, local, native, lock, thread);
    if (error)
        throw SecurityDescriptorError{error};
    SharedEventLock guard(lock);
    const auto granted =
        kernel_security_access(native >= 0 ? shared_object_security(native, true) : *local, rights, true);
    const auto result = runtime_.allocate_wait_handle();
    runtime_.process_thread_handles.emplace(result, std::pair{id, inherit});
    runtime_.thread_handle_access[result] = granted;
    runtime_.handle_flags[result] = inherit ? 1U : 0U;
    return result;
}
std::uint64_t WindowsServices::thread_id(std::uint64_t handle) const {
    if (handle == (x86_ ? UINT32_MAX - 1 : UINT64_MAX - 1))
        return threads_.current;
    const auto found = runtime_.process_thread_handles.find(handle);
    return found != runtime_.process_thread_handles.end() && threads_.items.contains(found->second.first)
               ? found->second.first
               : 0;
}
namespace {
template<class Live> bool slim_writer_in(const Live& live,std::uint64_t address) {
    if(!lock_wait_fifo())return false;
    for(const auto& [id,thread]:live){
        (void)id;const auto& wait=thread->wait;
        if(thread->status!=ThreadStatus::Waiting || thread->suspended || wait.shared)continue;
        if((wait.kind==ThreadWaitKind::Slim && !wait.handles.empty() && wait.handles[0]==address) ||
           (wait.kind==ThreadWaitKind::Condition && !wait.critical && wait.signaled && wait.handles.size()>1 && wait.handles[1]==address))return true;
    }
    return false;
}
}
bool WindowsServices::slim_writer_waiting(std::uint64_t address) const {
    std::unique_lock<std::mutex> lock;
    return slim_writer_in(resident_thread_index(lock).live,address);
}
// 優先權繼承：高優先權執行緒等臨界區段或 SRW 時，持有者暫時升到等待者的優先權，不被中間優先權的執行緒換下。vCPU 比 Windows 上
// 常見的核心數少，低優先權的持有者容易被擠掉：Forza Horizon 6 主執行緒（11）等背景載入執行緒（8）持有的鎖，50～100 ms 裡持有者只有
// 約六成時間在執行。每次鎖類等待登記、交付與釋放時由協調者重算；鏈狀等待（持有者自己也在等鎖）最多傳遞 8 層。
void WindowsServices::refresh_lock_inheritance(GuestMemory& memory,const GuestThread* extra,const ThreadWait* extra_wait) noexcept {
    static const bool enabled=[] {const auto* value=std::getenv("X64ARM_LOCK_INHERIT");return !value || std::string_view(value)!="0";}();
    if(!enabled)return;
    try{
    struct Edge {const GuestThread* waiter;const ThreadWait* wait;std::uint64_t address;std::uint32_t tag;bool slim;};
    struct Owner {GuestThread* thread;int priority;};
    std::vector<Edge> edges;std::vector<GuestThread*> boosted;
    const auto add=[&](const GuestThread* waiter,const ThreadWait& wait){
        const bool condition=wait.kind==ThreadWaitKind::Condition && wait.signaled && wait.handles.size()>1;
        if(wait.handles.empty() || !(wait.kind==ThreadWaitKind::Slim || wait.kind==ThreadWaitKind::Critical || wait.kind==ThreadWaitKind::CriticalRetry || condition))return;
        edges.push_back({waiter,&wait,wait.handles[condition?1:0],0,false});
    };
    if(extra && extra_wait)add(extra,*extra_wait);
    {
        std::unique_lock<std::mutex> lock;
        for(const auto& [id,entry]:resident_thread_index(lock).live){
            (void)id;
            if(entry->inherited_priority)boosted.push_back(const_cast<GuestThread*>(entry));
            if(entry!=extra && entry->status==ThreadStatus::Waiting && !entry->suspended)add(entry,entry->wait);
        }
    }
    if(edges.empty() && boosted.empty()){lock_inheritance_active_=false;return;}
    for(auto& edge:edges){
        try{
            if(edge.wait->kind==ThreadWaitKind::Slim || (edge.wait->kind==ThreadWaitKind::Condition && !edge.wait->critical))
                edge.slim=(memory.load(GuestAddress{edge.address},x86_?32:64)&1U)!=0; // 獨占持有者由各執行緒的持有記錄找出（見下方）。
            else if(const auto section=runtime_.critical_sections.find(edge.address);section!=runtime_.critical_sections.end())
                edge.tag=section->second.guest?static_cast<std::uint32_t>(memory.load(GuestAddress{edge.address+(x86_?12U:16U)},32)):
                    section->second.owner?thread_identifier(section->second.owner):0U;
        }catch(...){}
    }
    std::erase_if(edges,[](const Edge& edge){return !edge.tag && !edge.slim;});
    std::vector<Owner> owners;std::vector<std::uint32_t> tags;
    if(!edges.empty()){
        std::unique_lock<std::mutex> lock;
        for(const auto& [id,entry]:resident_thread_index(lock).live){
            const auto tid=entry->public_id?entry->public_id:static_cast<std::uint32_t>(id);
            std::uint64_t checked=0;bool held=false; // 同一把鎖通常有多個等待者：每條執行緒只查一次。
            for(auto& edge:edges)if(edge.slim && !edge.tag && edge.waiter!=entry){
                if(edge.address!=checked){checked=edge.address;held=detail::srw_word::holds(memory,entry->teb,edge.address,x86_);}
                if(held)edge.tag=tid;
            }
            if(std::any_of(edges.begin(),edges.end(),[&](const Edge& edge){return edge.tag==tid && edge.waiter!=entry;})){
                owners.push_back({const_cast<GuestThread*>(entry),0});tags.push_back(tid);}
        }
    }
    const auto own=[&](const GuestThread& thread){return thread.own_priority(runtime_.process_priority_class,runtime_.process_background,thread.dynamic_priority_boost);};
    for(unsigned round=0,changed=1;changed && round<8;++round){
        changed=0;
        for(const auto& edge:edges){
            int priority=own(*edge.waiter);
            for(const auto& owner:owners)if(owner.thread==edge.waiter)priority=std::max(priority,owner.priority);
            for(std::size_t i=0;i<owners.size();++i)if(tags[i]==edge.tag && owners[i].priority<priority){owners[i].priority=priority;changed=1;}
        }
    }
    for(auto* thread:boosted)if(std::none_of(owners.begin(),owners.end(),[&](const Owner& owner){return owner.thread==thread;}))thread->inherited_priority=0;
    bool active=false;
    for(const auto& owner:owners){
        owner.thread->inherited_priority=owner.priority>own(*owner.thread)?owner.priority:0;
        active=active || owner.thread->inherited_priority;
    }
    lock_inheritance_active_=active;
    }catch(...){} // 只影響排程先後；記憶體不足時略過這次重算。
}
bool WindowsServices::acquire_slim_word(GuestMemory &memory, std::uint64_t address, std::uint64_t id, bool shared) {
    // 依字組編碼取得：bit0 獨占、bit1 等待者、bit2 起共用數。最後一位等待者離開時清除 bit1；
    // 取不到時設 bit1，讓客體快速路徑的釋放改進宿主，再由等待解析授予。
    const std::uint8_t width = x86_ ? 32 : 64;
    for (;;) {
        const auto word = memory.load(GuestAddress{address}, width);
        std::uint64_t next;
        if (!(word & 1) && (shared || !(word >> 2))) {
            next = shared ? word + 4 : word | 1;
            const bool others = any_live_thread([&](const auto &entry) {
                const auto &thread = entry.second;
                const auto &wait = thread.wait;
                return entry.first != id && thread.status == ThreadStatus::Waiting &&
                       ((wait.kind == ThreadWaitKind::Slim && wait.handles[0] == address) ||
                        (wait.kind == ThreadWaitKind::Condition && !wait.critical && wait.handles.size() > 1 &&
                         wait.handles[1] == address && (wait.signaled || wait.deadline <= runtime_.clock_ticks)));
            });
            if (!others) next &= ~UINT64_C(2);
            if (memory.atomic_rmw(GuestAddress{address}, width, GuestMemory::AtomicRmw::CompareExchange, next, word) == word) {
                if (!shared)
                    if (const auto holder = threads_.items.find(id); holder != threads_.items.end()) detail::srw_word::note_held(memory, holder->second.teb, address, x86_);
                return true;
            }
            continue;
        }
        if (word & 2) return false;
        next = word | 2;
        if (memory.atomic_rmw(GuestAddress{address}, width, GuestMemory::AtomicRmw::CompareExchange, next, word) == word) return false;
    }
}
std::uint32_t WindowsServices::thread_identifier(std::uint64_t id)const{
    const auto found=threads_.items.find(id);if(found==threads_.items.end())return 0;
    return found->second.public_id?found->second.public_id:static_cast<std::uint32_t>(id);
}
void WindowsServices::initialize_stack_guard(GuestMemory& memory,std::uint64_t base,std::uint64_t size,ThreadStackGuard& guard){
    // 既有後端預先提交整個 stack；底部保護頁仍攔截耗盡，保證區保留實際可寫 backing。
    if(size<8192 || (base&4095U) || !memory.query(GuestAddress{base}))return;
    detail::PageProtectionMap changed;changed.emplace(base,RuntimeState::PageProtection{0x104U,4U});
    memory.protect(GuestAddress{base},4096,0);
    detail::merge_page_protections(runtime_.virtual_page_protections,changed);guard.armed=true;
}
std::uint32_t WindowsServices::configure_stack_guarantee(GuestState& state,GuestMemory& memory,std::uint32_t requested,bool reset,std::uint32_t& previous){
    auto& thread=threads_.items.at(threads_.current);
    auto* guard=&thread.stack_guard;auto base=thread.stack_base,size=thread.stack_size;
    if(thread.fiber){auto& fiber=threads_.fibers.at(thread.fiber);guard=&fiber.stack_guard;base=fiber.stack_base;size=fiber.stack_size;}
    previous=guard->guarantee;
    const auto rounded=(static_cast<std::uint64_t>(requested)+4095)&~UINT64_C(4095);
    if(rounded>UINT32_MAX || size<8192 || rounded>size-8192)return 87;
    const auto guarantee=std::max(rounded,static_cast<std::uint64_t>(guard->guarantee));
    const auto old_protection=runtime_.virtual_page_protections.find(base+guard->guarantee);
    if(reset && guard->armed && !guard->overflow && guarantee==guard->guarantee && old_protection!=runtime_.virtual_page_protections.end() && (old_protection->second.mode&0x100U))return 0;
    if(!reset && (!requested || guarantee==guard->guarantee))return 0;
    const auto page=base+guarantee;
    // 恢復前必須已展開到保護頁上方；不能把目前 API 框架改成不可讀寫。
    if((reset || !guard->overflow) && state.reg(Gpr::Rsp)<page+8192)return 8;
    // 新保護頁先放暫存表，權限變更成功後才更新共用表（不整份複製全程序的頁保護表）。
    detail::PageProtectionMap changed;
    if(reset || !guard->overflow)changed.emplace(page,RuntimeState::PageProtection{0x104U,4U});
    std::vector<GuestMemory::Mapping> ranges;
    if(guard->armed && base+guard->guarantee!=page)ranges.push_back({GuestAddress{base+guard->guarantee},4096,read_write});
    if(reset || !guard->overflow)ranges.push_back({GuestAddress{page},4096,0});
    memory.protect_ranges(ranges);
    if(guard->armed)runtime_.virtual_page_protections.erase(base+guard->guarantee);
    detail::merge_page_protections(runtime_.virtual_page_protections,changed);
    guard->guarantee=static_cast<std::uint32_t>(guarantee);
    if(reset){guard->overflow=false;guard->armed=true;}else guard->armed=!guard->overflow;
    memory.store(GuestAddress{thread.teb+(x86_?8U:16U)},x86_?32:64,guard->limit(base));
    memory.store(GuestAddress{thread.teb+(x86_?0xf78U:0x1748U)},32,guard->guarantee);
    return 0;
}
bool WindowsServices::release_stack_guard(GuestState& state,GuestMemory& memory,std::uint64_t address){
    if(threads_.items.empty())return false;
    auto& thread=threads_.items.at(threads_.current);
    auto* guard=&thread.stack_guard;auto base=thread.stack_base;
    if(thread.fiber){auto& fiber=threads_.fibers.at(thread.fiber);guard=&fiber.stack_guard;base=fiber.stack_base;}
    const auto page=base+guard->guarantee;
    const auto protection=runtime_.virtual_page_protections.find(page);
    if(!guard->armed || address<page || address-page>=4096 || protection==runtime_.virtual_page_protections.end() || !(protection->second.mode&0x100U))return false;
    memory.protect(GuestAddress{page},4096,read_write);runtime_.virtual_page_protections.erase(page);
    guard->armed=false;guard->overflow=true;
    memory.store(GuestAddress{thread.teb+(x86_?8U:16U)},x86_?32:64,base);
    (void)state;return true;
}
std::uint64_t WindowsServices::thread_from_identifier(std::uint32_t identifier)const{
    if(!identifier)return 0;
    for(const auto& [id,thread]:threads_.items){(void)thread;if(thread_identifier(id)==identifier)return id;}
    return 0;
}
void WindowsServices::cancel_waitable_timer_apcs(std::uint64_t identity){
    if(!identity)return;for(auto& [id,thread]:threads_.items){(void)id;std::erase_if(thread.apcs,[&](const auto& callback){return callback.waitable_timer==identity;});}
}
std::uint64_t WindowsServices::coalesce_waitable_timer(const WaitObject& timer)const{
    auto result=timer.timer_nominal_due;const auto delay=static_cast<std::uint64_t>(timer.timer_tolerance)*10000;
    const auto last=delay>UINT64_MAX-result?UINT64_MAX:result+delay;
    for(const auto& [id,other]:runtime_.wait_states){(void)id;if(&other==&timer || other.kind!=WaitObject::Kind::Timer || !other.active || other.due<timer.timer_nominal_due || other.due>last)continue;if(result==timer.timer_nominal_due || other.due<result)result=other.due;}
    return result;
}
ExecutionPolicy WindowsServices::execution_policy(const GuestState &state) const {
    // TEB 是 context 與 guest thread 的穩定身分；平行批次啟動前由協調執行緒查詢。
    if(runtime_.process_background || runtime_.process_priority_class==0x40)return detail::eased_execution_policy();
    auto control=runtime_.process_power_control,state_mask=runtime_.process_power_state;
    const auto teb = x86_ ? state.fs_base : state.gs_base;
    // 重新綁定 worker 時頻繁查詢：先以 context 位址找到執行緒並核對 TEB，對不上才依 TEB 走訪。
    const GuestThread *owner = nullptr;
    {
        std::unique_lock<std::mutex> lock;
        const auto &index = resident_thread_index(lock);
        if (const auto found = index.contexts.find(&state); found != index.contexts.end())
            if (const auto thread = threads_.items.find(found->second); thread != threads_.items.end() && thread->second.teb == teb)
                owner = &thread->second;
    }
    // 協調執行緒以獨立的 GuestState 執行目前執行緒，索引裡只有各執行緒保存的 context：先核對目前執行緒。
    if (!owner)
        if (const auto current = threads_.items.find(threads_.current); current != threads_.items.end() && current->second.teb == teb)
            owner = &current->second;
    if (!owner)
        for (const auto &[id, thread] : threads_.items) {
            (void)id;
            if (thread.teb == teb) {
                owner = &thread;
                break;
            }
        }
    // 執行緒級 EcoQoS 在 Windows 只影響核心選擇與時脈，不改排程優先權；它與其他執行緒共用 vCPU，沿用程序本身的等級，
    // 也省去輪替時反覆切換等級。明確關閉節流（HighQoS）仍提高等級。
    if (owner && (owner->power_control & 1U) && (detail::background_execution_allowed() || !(owner->power_state & 1U))) {
        control = owner->power_control;
        state_mask = owner->power_state;
    }
    if(control&1U)return state_mask&1U?detail::eased_execution_policy():ExecutionPolicy::Responsive;
    // MMCSS 的即時工作也映射宿主 QoS；只改實際執行該客體的 worker，明確電源設定優先。
    if(owner && owner->multimedia.handle &&
       owner->effective_priority(runtime_.process_priority_class,runtime_.process_background)>=16)
        return ExecutionPolicy::Interactive;
    // 已呈現畫面的程序（遊戲等前景繪圖程式）：一般優先序類別的客體以 USER_INTERACTIVE 承載（Windows 對前景程式同樣提高排程優先）。
    // 宿主另有滿載工作（編譯、轉檔）時，DEFAULT 會被搶占或排到效率核，USER_INITIATED 仍會被擠出 4～5 ms 的停頓；
    // 最高互動級才不受影響。同一程序的客體一律同級，輪替時不必逐次改設。背景的客體程式另由 ForegroundShare 讓路。
    // X64ARM_INTERACTIVE_QOS=0 關閉；X64ARM_PRESENT_QOS=initiated 改回 USER_INITIATED 對照。
    static const bool interactive=[] {const auto* value=std::getenv("X64ARM_INTERACTIVE_QOS");return !value || std::string_view(value)!="0";}();
    static const bool normal_qos=[] {const auto* value=std::getenv("X64ARM_NORMAL_QOS");return !value || std::string_view(value)!="0";}();
    static const auto present_policy=[] {const auto* value=std::getenv("X64ARM_PRESENT_QOS");
        return value && std::string_view(value)=="initiated"?ExecutionPolicy::Responsive:ExecutionPolicy::Interactive;}();
#ifdef __APPLE__
    const bool native_presented=host_present_count()!=0; // Direct3D 9、OpenGL 與 Vulkan 的呈現不設定 present_thread_。
#else
    constexpr bool native_presented=false;
#endif
    const bool presented=interactive && (native_presented || __atomic_load_n(&present_thread_,__ATOMIC_RELAXED)!=0);
    const bool foreground_normal=normal_qos &&
        (!owner || owner->effective_priority(runtime_.process_priority_class,runtime_.process_background)>=0);
    return runtime_.process_priority_class==0x4000?ExecutionPolicy::Utility:
        runtime_.process_priority_class==0x8000?ExecutionPolicy::Responsive:
        runtime_.process_priority_class==0x80?ExecutionPolicy::Interactive:
        presented?present_policy:foreground_normal?ExecutionPolicy::Responsive:ExecutionPolicy::Automatic;
}
void WindowsServices::set_processor_count(GuestMemory &memory, unsigned count) {
    if (!count || count > (x86_ ? 32U : 64U) || count > host_physical_processors())
        throw std::invalid_argument("平行客體核心數超過宿主實體核心或目前架構限制");
    runtime_.processor_count = count;
    runtime_.process_affinity = count == 64 ? UINT64_MAX : (UINT64_C(1) << count) - 1;
    for (auto &[id, thread] : threads_.items) {
        (void)id;
        thread.affinity = runtime_.process_affinity;
    }
    // 客體看到的處理器數（CPUID、PEB、KUSER、登錄、WMI 等）用可見邏輯處理器數；排程槽位仍是 count（見 visible_processors.hpp）。
    const auto visible = visible_processors(count, x86_).count();
    memory.set_processor_count(visible);
    if(const auto kernel=runtime_.modules.find("ntoskrnl.exe");
       kernel!=runtime_.modules.end() && runtime_.builtin_images.contains(kernel->second)){
        const std::array value{static_cast<std::uint8_t>(visible)};
        memory.update_readonly(builtin_constant_address("ntoskrnl.exe","KeNumberProcessors"),value);
    }
    // PEB NumberOfProcessors：Windows 程式與客體臨界區段常式（多處理器才自旋）讀取。
    if (peb_base_.value && memory.mapped(GuestAddress{peb_base_.value}))
        memory.store(GuestAddress{peb_base_.value + (x86_ ? 0x64 : 0xb8)}, 32, visible);
    // KUSER_SHARED_DATA ActiveProcessorCount 與 PEB 一致。
    if (memory.mapped(GuestAddress{0x7ffe0000})) {
        const std::array<std::uint8_t, 4> value{static_cast<std::uint8_t>(visible), static_cast<std::uint8_t>(visible >> 8), 0, 0};
        memory.update_readonly(GuestAddress{0x7ffe03c0}, value);
    }
    notify_concurrency_changed();
}
bool WindowsServices::apply_image_process_affinity(GuestMemory &memory, GuestState &state, std::uint64_t image_mask) {
    // Windows 建立程序時把 EXE Load Config 的 ProcessAffinityMask 記入 PEB（ActiveProcessAffinityMask），
    // 再設為程序 affinity；遮罩以客體可見處理器表示，與系統遮罩沒有交集時忽略（維持原本的 affinity）。
    const auto visible = visible_processors(runtime_.processor_count, x86_);
    const auto effective = image_mask & visible.mask();
    if (!effective || !set_process_affinity(state, visible.fold(effective)))
        return false;
    if (peb_base_.value)
        memory.store(GuestAddress{peb_base_.value + (x86_ ? 0xc0U : 0x138U)}, x86_ ? 32 : 64, effective);
    return true;
}
bool WindowsServices::set_process_affinity(GuestState &state, std::uint64_t mask) {
    const auto system = runtime_.processor_count == 64 ? UINT64_MAX : (UINT64_C(1) << runtime_.processor_count) - 1;
    if (!mask || (mask & ~system))
        return false;
    runtime_.process_affinity = mask;
    for (auto &[id, thread] : threads_.items) {
        thread.affinity = mask;
        auto &context = id == threads_.current ? state : thread.context;
        if (!(mask & (UINT64_C(1) << context.processor_id)))
            context.processor_id = static_cast<std::uint32_t>(std::countr_zero(mask));
    }
    notify_concurrency_changed();
    return true;
}
WindowsServices::ResidentThreadIndex& WindowsServices::resident_thread_index(std::unique_lock<std::mutex>& lock) const {
    auto& index = resident_threads_;
    lock = std::unique_lock(index.mutex);
    // 已結束的執行緒仍保留節點。建立失敗而移除節點時另外標示失效，防止下一次建立恢復原表大小。
    if (index.stale || index.prune || index.size != threads_.items.size()) {
        auto& items = const_cast<ThreadRuntime&>(threads_).items; // 索引本身可由 const 查詢重建，走訪者依自己的權限讀寫節點。
        std::vector<ResidentThreadIndex::Node> nodes;
        std::size_t size = index.stale || !index.nodes ? SIZE_MAX : index.size;
        if (size != SIZE_MAX) {
            nodes.reserve(index.nodes->size() + 1);
            for (const auto node : *index.nodes)
                if (node->second.status != ThreadStatus::Exited)
                    nodes.push_back(node);
            for (auto node = items.upper_bound(index.last_id); node != items.end(); ++node) {
                index.contexts.emplace(&node->second.context, node->first);
                if (node->second.status != ThreadStatus::Exited)
                    nodes.push_back(node);
                ++size;
            }
        }
        if (size != items.size()) { // 第一次、曾移除節點，或新節點不在尾端：整張重建。
            nodes.clear();
            index.contexts.clear();
            for (auto node = items.begin(); node != items.end(); ++node) {
                index.contexts.emplace(&node->second.context, node->first);
                if (node->second.status != ThreadStatus::Exited)
                    nodes.push_back(node);
            }
        }
        index.live.clear();
        for (const auto node : nodes)
            index.live.emplace_back(node->first, &node->second);
        index.nodes = std::make_shared<const std::vector<ResidentThreadIndex::Node>>(std::move(nodes));
        index.last_id = items.empty() ? 0 : items.rbegin()->first;
        index.size = items.size();
        index.stale = index.prune = false;
        static const bool trace = std::getenv("X64ARM_TRACE_THREAD_INDEX") != nullptr;
        if (trace)
            std::fprintf(stderr, "[thread_index] pid=%d threads=%zu live=%zu\n", ::getpid(), index.size, index.live.size());
    }
    return index;
}
namespace {
void signal_condition(ThreadWait& wait) {
    // 通知後只等重新取得原鎖。鎖競爭跨過原期限也不能把成功改為逾時。
    wait.signaled=true;
    wait.deadline=UINT64_MAX;
}
// 等待參照的臨界區段標記「可能有等待者」（見 CriticalSection::waiters_hint）。
void mark_critical_waiters(std::map<std::uint64_t,CriticalSection>& sections,const ThreadWait& wait){
    std::uint64_t address=0;
    if((wait.kind==ThreadWaitKind::Critical || wait.kind==ThreadWaitKind::CriticalRetry ||
        (wait.kind==ThreadWaitKind::CrtLockRetry && wait.critical)) && !wait.handles.empty())address=wait.handles[0];
    else if(wait.kind==ThreadWaitKind::Condition && wait.critical && wait.handles.size()>1)address=wait.handles[1];
    if(!address)return;
    if(const auto found=sections.find(address);found!=sections.end())found->second.waiters_hint=true;
}
}
// kernel32 臨界區段的客體字組協定（與 guest_thread_x64.s 的 Enter／Leave／TryEnter 常式相同）：
// LockCount＝-1 未持有；持有時低 30 位元為遞迴次數−1、bit30 表示宿主有等待者；0x7fffffff 為未持有但有等待者。
// 擁有者以公開 TID 寫在 OwningThread、遞迴次數寫在 RecursionCount，由持有者在取得後寫入、完全釋放前清除。
// 客體常式只在無等待者時以 lock cmpxchg 取得／釋放；有等待者的釋放一律進宿主喚醒。字組以 CAS 更新，
// 平行 worker 的客體快速路徑可能同時改寫，CAS 失敗就以新值重新判定。
namespace {
constexpr std::uint32_t critical_free=UINT32_MAX,critical_waiters=0x40000000U,critical_free_waiting=0x7fffffffU,critical_count=0x3fffffffU;
std::uint64_t critical_stall_threshold_us(){
    static const auto threshold=[] {const auto* text=std::getenv("X64ARM_TRACE_CRITICAL_STALLS");
        return text?std::clamp<std::uint64_t>(std::strtoull(text,nullptr,10),1,1000000)*1000:0;}();
    return threshold;
}
}
void WindowsServices::trace_critical_wait_begin(std::uint64_t id,const GuestState& state,GuestMemory& memory,std::uint64_t address){
    if(!critical_stall_threshold_us())return;
    CriticalWaitDiagnostic record;record.started_us=startup_profile::unix_us();record.address=address;
    try{record.caller=memory.load(GuestAddress{state.reg(Gpr::Rsp)},x86_?32:64);}catch(...){}
    critical_wait_diagnostics_[id]=record;
    trace_critical_wait_sample(id,memory);
}
void WindowsServices::trace_critical_wait_sample(std::uint64_t id,GuestMemory& memory){
    if(!critical_stall_threshold_us())return;
    const auto found=critical_wait_diagnostics_.find(id);
    if(found==critical_wait_diagnostics_.end() || found->second.dependency_owner)return;
    auto& record=found->second;
    const auto section=runtime_.critical_sections.find(record.address);
    if(section==runtime_.critical_sections.end())return;
    std::uint64_t owner=section->second.owner;
    if(section->second.guest){
        try{
            const GuestAddress word{record.address+(x86_?4:8)};
            const auto before=memory.load(word,32);
            const auto public_owner=memory.load(GuestAddress{record.address+(x86_?12:16)},x86_?32:64);
            if(before==critical_free || before==critical_free_waiting || before!=memory.load(word,32))return;
            owner=0;
            for(const auto& [key,thread]:threads_.items){(void)thread;if(thread_identifier(key)==public_owner){owner=key;break;}}
        }catch(...){return;}
    }
    const auto thread=threads_.items.find(owner);
    if(thread==threads_.items.end())return;
    if(!record.initial_owner){record.initial_owner=owner;record.initial_owner_wait=thread->second.status==ThreadStatus::Waiting?static_cast<int>(thread->second.wait.kind):-1;}
    // 只讀協調者已保存的「等待」狀態；不把執行中執行緒的舊 RIP 當成現場。
    if(thread->second.status!=ThreadStatus::Waiting || thread->second.wait.kind!=ThreadWaitKind::ShaderRetry)return;
    const auto shader=shader_waits_.find(owner);
    if(shader==shader_waits_.end())return;
    record.dependency_us=startup_profile::unix_us();record.dependency_owner=owner;record.dependency_ticket=shader->second.second;
}
void WindowsServices::trace_critical_wait_end(std::uint64_t id){
    if(!critical_stall_threshold_us())return;
    const auto found=critical_wait_diagnostics_.find(id);if(found==critical_wait_diagnostics_.end())return;
    const auto record=found->second;critical_wait_diagnostics_.erase(found);
    const auto ended=startup_profile::unix_us();if(ended-record.started_us<critical_stall_threshold_us())return;
    std::fprintf(stderr,"critical_wait pid=%llu thread=%llu lock=0x%llx caller=0x%llx start_unix_us=%llu end_unix_us=%llu duration_us=%llu initial_owner=%llu initial_owner_wait=%d dependency_unix_us=%llu dependency_owner=%llu dependency_ticket=0x%llx\n",
        static_cast<unsigned long long>(process_id()),static_cast<unsigned long long>(id),static_cast<unsigned long long>(record.address),
        static_cast<unsigned long long>(record.caller),static_cast<unsigned long long>(record.started_us),static_cast<unsigned long long>(ended),
        static_cast<unsigned long long>(ended-record.started_us),static_cast<unsigned long long>(record.initial_owner),record.initial_owner_wait,
        static_cast<unsigned long long>(record.dependency_us),static_cast<unsigned long long>(record.dependency_owner),static_cast<unsigned long long>(record.dependency_ticket));
}
// X64ARM_GUEST_CS=0：臨界區段回到宿主欄位模型（同時停用客體常式），供同成品對照。
bool WindowsServices::guest_critical_enabled(){static const bool enabled=[] {const auto* value=std::getenv("X64ARM_GUEST_CS");return !value || std::string_view(value)!="0";}();return enabled;}
bool WindowsServices::critical_held(GuestMemory& memory,std::uint64_t address,const CriticalSection& section){
    if(!section.guest)return section.owner!=0;
    const auto word=static_cast<std::uint32_t>(memory.load(GuestAddress{address+(x86_?4:8)},32));
    return word!=critical_free && word!=critical_free_waiting;
}
bool WindowsServices::critical_owned_by(GuestMemory& memory,std::uint64_t address,const CriticalSection& section,std::uint64_t thread){
    if(!section.guest)return section.owner==thread;
    return critical_held(memory,address,section) && memory.load(GuestAddress{address+(x86_?12:16)},x86_?32:64)==thread_identifier(thread);
}
std::uint32_t WindowsServices::critical_recursion(GuestMemory& memory,std::uint64_t address,const CriticalSection& section){
    if(!section.guest)return section.recursion;
    return critical_held(memory,address,section)?static_cast<std::uint32_t>(memory.load(GuestAddress{address+(x86_?8:12)},32)):0U;
}
bool WindowsServices::critical_acquire(GuestMemory& memory,std::uint64_t address,CriticalSection& section,std::uint64_t thread,bool queue){
    // 取得（含遞迴）成功回 true；取不到時 queue 為真則設等待者位元，讓持有者的釋放進宿主喚醒。
    const GuestAddress word{address+(x86_?4:8)},recursion{address+(x86_?8:12)},owner{address+(x86_?12:16)};const std::uint8_t width=x86_?32:64;
    if(!section.guest){
        if(section.owner && section.owner!=thread)return false;
        if(section.recursion==UINT32_MAX)throw HostCallFault("critical section 遞迴過深");
        section.owner=thread;++section.recursion;
        memory.store(word,32,section.recursion-1U);memory.store(recursion,32,section.recursion);memory.store(owner,width,thread_identifier(section.owner));
        return true;
    }
    const auto tid=thread_identifier(thread);
    auto value=static_cast<std::uint32_t>(memory.load(word,32));
    const auto exchange=[&](std::uint32_t next){
        const auto seen=static_cast<std::uint32_t>(memory.atomic_rmw(word,32,GuestMemory::AtomicRmw::CompareExchange,next,value));
        if(seen==value)return true;
        value=seen;return false;
    };
    for(;;){
        if(value==critical_free || value==critical_free_waiting){
            // 未持有但有等待者時保留等待者位元：其他等待者仍在，最後一位離開時由宿主清除。
            if(!exchange(value==critical_free?0U:critical_waiters))continue;
            memory.store(recursion,32,1);memory.store(owner,width,tid);return true;
        }
        if(memory.load(owner,width)==tid){
            const auto depth=static_cast<std::uint32_t>(memory.load(recursion,32));
            if((value&critical_count)>=critical_count-1U || depth>=critical_count)throw HostCallFault("critical section 遞迴過深");
            if(!exchange(value+1U))continue;
            memory.store(recursion,32,depth+1U);return true;
        }
        if(!queue || (value&critical_waiters))return false;
        if(exchange(value|critical_waiters))return false;
    }
}
bool WindowsServices::critical_wait_needed(GuestMemory& memory,std::uint64_t address,CriticalSection& section,std::uint64_t thread){
    // 單槽阻塞前的判定：由其他執行緒持有才需等待，並先設等待者位元；未持有或自己持有交回一般路徑。
    if(!section.guest)return section.owner && section.owner!=thread;
    const GuestAddress word{address+(x86_?4:8)};
    auto value=static_cast<std::uint32_t>(memory.load(word,32));
    for(;;){
        if(value==critical_free || value==critical_free_waiting)return false;
        if(memory.load(GuestAddress{address+(x86_?12:16)},x86_?32:64)==thread_identifier(thread))return false;
        if(value&critical_waiters)return true;
        const auto seen=static_cast<std::uint32_t>(memory.atomic_rmw(word,32,GuestMemory::AtomicRmw::CompareExchange,value|critical_waiters,value));
        if(seen==value)return true;
        value=seen;
    }
}
bool WindowsServices::critical_release(GuestMemory& memory,std::uint64_t address,CriticalSection& section){
    // 釋放一層；呼叫端已確認持有。回傳是否需要解析等待者（完全釋放且有等待者）。
    const GuestAddress word{address+(x86_?4:8)},recursion{address+(x86_?8:12)},owner{address+(x86_?12:16)};const std::uint8_t width=x86_?32:64;
    if(!section.guest){
        if(!--section.recursion)section.owner=0;
        memory.store(word,32,section.recursion-1U);memory.store(recursion,32,section.recursion);memory.store(owner,width,thread_identifier(section.owner));
        return !section.owner;
    }
    const auto depth=static_cast<std::uint32_t>(memory.load(recursion,32));
    if(depth>1){memory.store(recursion,32,depth-1U);(void)memory.atomic_rmw(word,32,GuestMemory::AtomicRmw::Add,UINT32_MAX);return false;}
    memory.store(owner,width,0);memory.store(recursion,32,0);
    auto value=static_cast<std::uint32_t>(memory.load(word,32));
    for(;;){
        const auto next=(value&critical_waiters)?critical_free_waiting:critical_free;
        const auto seen=static_cast<std::uint32_t>(memory.atomic_rmw(word,32,GuestMemory::AtomicRmw::CompareExchange,next,value));
        if(seen==value)return (value&critical_waiters)!=0;
        value=seen;
    }
}
void WindowsServices::critical_settle_waiters(GuestMemory& memory,std::uint64_t address,CriticalSection& section){
    // 解析後沒有任何等待者時清除等待者位元，之後的取得／釋放回到客體快速路徑。
    if(!section.guest)return;
    const bool waiting=any_live_thread([&](const auto& entry){
        const auto& thread=entry.second;const auto& wait=thread.wait;
        if(thread.status!=ThreadStatus::Waiting)return false;
        if(wait.kind==ThreadWaitKind::Critical || wait.kind==ThreadWaitKind::CriticalRetry || (wait.kind==ThreadWaitKind::CrtLockRetry && wait.critical))return !wait.handles.empty() && wait.handles[0]==address;
        return wait.kind==ThreadWaitKind::Condition && wait.critical && wait.handles.size()>1 && wait.handles[1]==address;
    });
    if(waiting)return;
    const GuestAddress word{address+(x86_?4:8)};
    auto value=static_cast<std::uint32_t>(memory.load(word,32));
    while((value&critical_waiters) && value!=critical_free){
        const auto next=value==critical_free_waiting?critical_free:(value&~critical_waiters);
        const auto seen=static_cast<std::uint32_t>(memory.atomic_rmw(word,32,GuestMemory::AtomicRmw::CompareExchange,next,value));
        if(seen==value)break;
        value=seen;
    }
}
void WindowsServices::critical_adopt_external_release(GuestMemory& memory,std::uint64_t address,CriticalSection& section){
    const GuestAddress word{address+(x86_?4:8)},recursion{address+(x86_?8:12)},owner{address+(x86_?12:16)};const std::uint8_t width=x86_?32:64;
    if(memory.load(owner,width) || memory.load(recursion,32))return; // 期間已有新擁有者，不搶它的鎖
    if(!section.guest){if(section.owner){section.owner=0;section.recursion=0;memory.store(word,32,critical_free);}return;}
    // lock dec 之後留下「持有中、擁有者 0」的值（等待者位元可能被借位吃掉）：改成未持有且有等待者，由等待解析取得、無人等待時再清除。
    auto value=static_cast<std::uint32_t>(memory.load(word,32));
    while(value!=critical_free && value!=critical_free_waiting){
        const auto seen=static_cast<std::uint32_t>(memory.atomic_rmw(word,32,GuestMemory::AtomicRmw::CompareExchange,critical_free_waiting,value));
        if(seen==value)break;
        value=seen;
    }
}
bool WindowsServices::critical_adopt_external_wait(GuestMemory& memory,std::uint64_t address,CriticalSection& section,std::uint64_t thread){
    const GuestAddress word{address+(x86_?4:8)},recursion{address+(x86_?8:12)},owner{address+(x86_?12:16)};const std::uint8_t width=x86_?32:64;
    if(!section.guest){
        // 宿主欄位模型：字組由宿主改寫，遞增不會留下；內嵌 Leave 已清欄位、宿主仍記為持有時接手釋放，之後走一般取得。
        if(section.owner && section.owner!=thread && !memory.load(owner,width) && !memory.load(recursion,32)){section.owner=0;section.recursion=0;}
        return false;
    }
    auto value=static_cast<std::uint32_t>(memory.load(word,32));
    for(;;){
        if(value==critical_free || value==critical_free_waiting)return false; // 擁有者經引擎釋放，遞增已被丟棄：走一般取得
        // 交接：未持有且有等待者時遞增成 0x80000000，或內嵌 Leave 已放掉（擁有者 0、計數 0）：由本執行緒取得。
        // bit31 只來自「未持有且有等待者」（0x7fffffff）上的遞增；引擎等待者可能再加上等待者位元成 0xc0000000。交接後一律清掉 bit31、
        // 保留等待者位元（0x40000000）：內嵌 Leave 的 lock dec 才會得到非負值並呼叫 RtlpUnWaitCriticalSection 喚醒引擎等待者。
        const bool handoff=value==0x80000000U || (!memory.load(owner,width) && (value&critical_count)==0);
        const auto next=handoff?((value&0x80000000U)?((value&~0x80000000U)|critical_waiters):value):((value&critical_count)?value-1U:value);
        const auto seen=static_cast<std::uint32_t>(memory.atomic_rmw(word,32,GuestMemory::AtomicRmw::CompareExchange,next,value));
        if(seen!=value){value=seen;continue;}
        if(handoff){memory.store(recursion,32,1);memory.store(owner,width,thread_identifier(thread));return true;}
        return false; // 已扣回呼叫端的遞增，交給一般取得（需要時等待）
    }
}
WindowsServices::LiveThreadItems WindowsServices::live_items() const {
    std::unique_lock<std::mutex> lock;
    return LiveThreadItems{resident_thread_index(lock).nodes};
}
std::vector<std::pair<std::uint64_t, GuestThread *>> WindowsServices::live_threads() {
    // 迴圈本體可能再查詢索引，只在鎖內複製快照；表中節點不移除，指標在程序期間有效。
    std::vector<std::pair<std::uint64_t, GuestThread *>> result;
    std::unique_lock<std::mutex> lock;
    const auto &index = resident_thread_index(lock);
    result.reserve(index.live.size());
    for (const auto &[id, thread] : index.live)
        result.emplace_back(id, const_cast<GuestThread *>(thread));
    return result;
}
bool WindowsServices::concurrent_guest_threads() const noexcept {
    if (debugger_stopped())
        return false;
    // 常駐服務邊界每次都查詢（強制平行時主執行緒約 5%）；世代號未變時沿用最近結果，每 8 次才重新走訪。
    // 過期只會讓本地單客體執行稍晚交回平行集合，不影響正確性。X64ARM_CONCURRENT_CACHE=0 每次走訪。
    static const bool cache_enabled=[] {const auto* value=std::getenv("X64ARM_CONCURRENT_CACHE");return !value || std::string_view(value)!="0";}();
    const auto epoch=concurrency_epoch();
    if(cache_enabled && concurrent_cache_.epoch.load(std::memory_order_relaxed)==epoch &&
       concurrent_cache_.countdown.fetch_sub(1,std::memory_order_relaxed)-1U<8U)
        return concurrent_cache_.value.load(std::memory_order_relaxed);
    const bool value=[&]{
    unsigned runnable = 0, exited = 0;
    std::unique_lock<std::mutex> lock;
    auto &index = resident_thread_index(lock);
    for (const auto &[id, thread] : index.live) {
        (void)id;
        if (thread->status == ThreadStatus::Exited)
            ++exited;
        else if (thread->status == ThreadStatus::Runnable && !thread->suspended && ++runnable >= 2)
            return true;
    }
    if (exited * 2 > index.live.size())
        index.prune = true;
    return false;
    }();
    if(cache_enabled){
        concurrent_cache_.value.store(value,std::memory_order_relaxed);
        concurrent_cache_.countdown.store(8,std::memory_order_relaxed);
        concurrent_cache_.epoch.store(epoch,std::memory_order_relaxed);
    }
    return value;
}
namespace detail {bool worker_critical_object_waits() noexcept;}
namespace detail {const char* vcpu_sample_path() noexcept;void vcpu_sample_batch(std::span<GuestState* const>,const std::uint64_t*) noexcept;}
namespace detail {
// 位址等待（WaitOnAddress）沒有替換者時停駐 slot，WakeByAddress* 有等待者時由協調者本地喚醒，不全停（驗證中，
// X64ARM_RESIDENT_PARK_ADDRESS=1 才啟用，2026-12-09）。工作系統以位址等待讓閒置工作執行緒睡眠的程式（Unity 的工作佇列等）
// 每次等待與喚醒原本各全停一次，多核下每秒可達數千次。
// slot 0 停駐遇到重選時不撤銷等待（位址等待沒有物件狀態可保留通知，回 API 入口重做期間不改值的喚醒會遺失），改以虛假喚醒完成呼叫
//（見 resident_unpark）：WaitOnAddress 的契約允許沒有對應喚醒就返回，呼叫端必須重新比對。
bool resident_address_parking() noexcept {
    static const bool value=[] {const auto* text=std::getenv("X64ARM_RESIDENT_PARK_ADDRESS");return text && std::string_view(text)=="1";}();
    return value;
}
}
namespace {
// slot 停駐範圍：0 關閉、1 全部可停駐的等待、2 只停駐 Sleep（X64ARM_RESIDENT_PARK_SLOT=sleep）、3 Sleep 與物件等待（預設，=objects 同義）。
// Sleep 只有到期時間、沒有喚醒物件：協調者的期限本來就涵蓋等待中執行緒的到期時間，到期解析後原地續跑，
// 不涉及只在完整排程輪詢的外部完成（檔案 I/O、GPU fence 事件等）。2026-10-28 電馭判客 720p 交錯對照
// 31.13 → 32.18 fps（+3.4%，1% low 亦較好）：沒有替換者的 Sleep 原本全停（映射一致性），改為只停該 slot。
int resident_park_mode() noexcept {
    static const int mode=[] {const auto* value=std::getenv("X64ARM_RESIDENT_PARK_SLOT");
        if(!value)return 3;const std::string_view text(value);return text=="1"?1:text=="sleep"?2:text=="objects"?3:0;}();
    return mode;
}
// 停駐中的物件等待距上次完整輪詢的上限（100 ns 單位；X64ARM_RESIDENT_PARK_POLL_MS，預設 2 ms）。
std::uint64_t resident_park_poll_ticks() noexcept {
    static const std::uint64_t ticks=[] {const auto* value=std::getenv("X64ARM_RESIDENT_PARK_POLL_MS");
        return std::max<std::uint64_t>(1,value?std::strtoull(value,nullptr,10):2)*10000;}();
    return ticks;
}
// 3（預設）：另停駐物件等待（WaitForSingleObject／WaitForMultipleObjects）；等待由協調者的解析決定結果與所有權（號誌計數、
// mutex），不需重新執行 API。條件變數、臨界區段與 SRW 等待醒來要重新取得鎖，不停駐。外部完成（檔案 I/O 等）只在完整排程輪詢，
// 由 resident_runnable_waiting 的保險限制遺失喚醒的延遲。2026-10-28 電馭判客 720p 交錯對照 31.37 → 33.42 fps（+6.5%）。
// 物件等待登記時沒有副作用，resident_unpark 撤銷後回到 API 入口重做是安全的。條件變數不同：單槽路徑登記時已釋放 SRW，撤銷後重新執行
// SleepConditionVariableSRW 會因鎖未持有而中止（模式 1 的 10-28 症狀與此相符）；要停駐 Condition，須先讓 slot 0 不必撤銷等待就能重選集合。
// 診斷：X64ARM_TRACE_SLEEP_CALLER=<返回位址（十六進位）>：從該呼叫點進入的非零 Sleep 逐次列出執行緒、毫秒數與宿主時間，
// 用來判斷應用程式以「Sleep 次數」計算的逾時（例如最多 10 次 Sleep(100)）是否真的用完。協調者與 slot 停駐兩條路徑共用；只讀客體堆疊。
void trace_sleep_caller(const GuestState& state,GuestMemory& memory,std::uint64_t thread,std::uint32_t milliseconds) noexcept {
    static const std::uint64_t caller=[] {const auto* value=std::getenv("X64ARM_TRACE_SLEEP_CALLER");return value && *value?std::strtoull(value,nullptr,16):0ULL;}();
    if(!caller || memory.execution_mode()==ExecutionMode::X86)return;
    try{
        if(memory.load(GuestAddress{state.reg(Gpr::Rsp)},64)!=caller)return;
        std::fprintf(stderr,"[sleep_caller] thread=%llu ms=%u host_us=%lld\n",static_cast<unsigned long long>(thread),milliseconds,
            static_cast<long long>(std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::system_clock::now().time_since_epoch()).count()));
    }catch(...){}
}
bool resident_parkable(ThreadWaitKind kind) noexcept {
    const auto mode=resident_park_mode();
    // Win64 臨界區段只登記等待者。還未取得所有權時可撤銷登記並從原 API 續跑。
    // SRW 取得競爭（Slim）不停駐：2026-11-20 Control 乾淨對照，無替換者時改為停駐 slot 雖使全停 −43%，
    // 移動 FPS 卻由 39.4～39.9 降到 36.8～37.5、長幀增加（被喚醒者要等輪替才上 vCPU），已撤回。
    const bool critical=kind==ThreadWaitKind::Critical && detail::worker_critical_object_waits();
    // 完成埠等待登記時沒有副作用（尚未取走封包），slot 0 撤銷後回到 API 入口重做與物件等待相同。
    return mode==1 || kind==ThreadWaitKind::Sleep || (mode==3 && (kind==ThreadWaitKind::Objects || kind==ThreadWaitKind::Completion || critical));
}
}
namespace {
// 診斷：X64ARM_TRACE_RESCHEDULE=1 每秒印出全停重排各段的時間：收尾（after_resident_parallel）、收尾到重選集合之間（核心以完整路徑
// 處理待辦服務）、重選集合（parallel_contexts）。只由協調者呼叫。
struct RescheduleTrace {std::uint64_t calls{},after_ns{},between_ns{},between_calls{},contexts_ns{},after_end{},next{};};
RescheduleTrace& reschedule_trace() noexcept {static RescheduleTrace value;return value;}
bool reschedule_trace_enabled() noexcept {static const bool value=std::getenv("X64ARM_TRACE_RESCHEDULE")!=nullptr;return value;}
}
namespace detail {const WindowsServiceDescriptor* runtime_stub_descriptor(GuestAddress stub_base,GuestAddress address) noexcept;}
namespace {
// 診斷紀錄用：執行緒停在服務入口時的名稱；沒有開啟紀錄時不查表。
std::string_view slot_event_service(GuestAddress stub_base,const GuestThread& thread){
    if(slot_loss_teb()!=1)return {};
    const auto* descriptor=detail::runtime_stub_descriptor(stub_base,thread.context.rip);
    return descriptor?std::string_view(descriptor->symbol):std::string_view{};
}
}
namespace {
// 停在這些服務入口的執行緒正要交出工作或釋放鎖：呼叫不會阻塞，做完才換下。此時請求多半已放進佇列、鎖仍在手上，換下會讓消費者
// 先處理完還沒登記好的工作，或讓其他執行緒空等這把鎖。
bool release_service(GuestAddress stub_base,GuestAddress rip) {
    static const std::unordered_set<std::string_view> names{"SetEvent","NtSetEvent","ZwSetEvent","ReleaseSemaphore","NtReleaseSemaphore","ZwReleaseSemaphore",
        "ReleaseMutex","NtReleaseMutant","ZwReleaseMutant","PostQueuedCompletionStatus","LeaveCriticalSection","RtlLeaveCriticalSection",
        "ReleaseSRWLockExclusive","ReleaseSRWLockShared","RtlReleaseSRWLockExclusive","RtlReleaseSRWLockShared",
        "WakeConditionVariable","WakeAllConditionVariable","RtlWakeConditionVariable","RtlWakeAllConditionVariable",
        "WakeByAddressSingle","WakeByAddressAll","RtlWakeAddressSingle","RtlWakeAddressAll"};
    const auto* descriptor=detail::runtime_stub_descriptor(stub_base,rip);
    return descriptor && names.contains(descriptor->symbol);
}
}
std::vector<GuestState *> WindowsServices::parallel_contexts(GuestState &state) {
    struct Timing {std::uint64_t start;~Timing(){
        if(!start)return;auto& t=reschedule_trace();const auto now=clock_gettime_nsec_np(CLOCK_UPTIME_RAW);t.contexts_ns+=now-start;
        if(now>=t.next){
            if(t.next)std::fprintf(stderr,"[reschedule] calls=%llu after_us=%.1f between_us=%.1f(%llu) contexts_us=%.1f per_call_us=%.1f/%.1f/%.1f\n",
                static_cast<unsigned long long>(t.calls),static_cast<double>(t.after_ns)/1e3,static_cast<double>(t.between_ns)/1e3,static_cast<unsigned long long>(t.between_calls),static_cast<double>(t.contexts_ns)/1e3,
                static_cast<double>(t.after_ns)/1e3/static_cast<double>(std::max<std::uint64_t>(t.calls,1)),static_cast<double>(t.between_ns)/1e3/static_cast<double>(std::max<std::uint64_t>(t.between_calls,1)),
                static_cast<double>(t.contexts_ns)/1e3/static_cast<double>(std::max<std::uint64_t>(t.between_calls,1)));
            const auto next=now+UINT64_C(1000000000);t=RescheduleTrace{};t.next=next;
        }}} timing{[&]()->std::uint64_t{
        if(!reschedule_trace_enabled())return 0;auto& t=reschedule_trace();const auto now=clock_gettime_nsec_np(CLOCK_UPTIME_RAW);
        if(t.after_end){t.between_ns+=now-t.after_end;++t.between_calls;t.after_end=0;}
        return now;}()};
    if(AdmissionTrace::enabled())trace_provider_admission(*this,threads_,resident_service_requests_,runtime_.processor_count,
        runtime_.process_priority_class,runtime_.process_background,parallel_cursor_,debugger_stopped(),1);
    parallel_thread_count_ = 0;
    resident_preempt_pending_ = nullptr; // 重新選取集合時，未完成的單 slot 搶占已由核心作廢。
    if (threads_.items.empty() || threads_.yield || debugger_stopped())
        return {};
    const auto mask = runtime_.processor_count == 64 ? UINT64_MAX : (UINT64_C(1) << runtime_.processor_count) - 1;
    auto &current = threads_.items.at(threads_.current);
    if (current.status != ThreadStatus::Runnable || current.suspended)
        return {};
    auto available = mask;
    const auto allowed = available & current.affinity;
    if (!allowed)
        return {};
    // 只能在單一處理器上執行的可執行執行緒（SetThreadAffinityMask 釘住）：那顆處理器保留給它們，可用多顆處理器的執行緒
    // 有其他選擇時避開。原本一律取理想處理器或最低位，不受限的運算執行緒占住處理器 0 後，釘在處理器 0 的主執行緒
    // 每次重選都排不進去（Tales of Symphonia 影片播放：主執行緒 100% 就緒卻 0% 執行，四條解碼執行緒占滿 4 個 vCPU）。
    // 全部執行緒都各自釘住（保留位元涵蓋所有選擇）時沿用原本的選法。X64ARM_PARALLEL_PINNED_RESERVE=0 關閉作對照。
    static const bool pinned_reserve=[] {const auto* value=std::getenv("X64ARM_PARALLEL_PINNED_RESERVE");return !value || std::string_view(value)!="0";}();
    std::uint64_t pinned=0;
    if(pinned_reserve)for (const auto& [id,entry] : live_threads())
        if (id != threads_.current && entry->status == ThreadStatus::Runnable && !entry->suspended)
            if(const auto only=mask & entry->affinity;std::has_single_bit(only))pinned|=only;
    const auto choose_processor=[&](std::uint64_t eligible,std::uint32_t ideal){
        const auto own=std::has_single_bit(eligible)?eligible:UINT64_C(0);
        const auto preferred=eligible & ~(pinned & ~own);const auto choices=preferred?preferred:eligible;
        return static_cast<std::uint32_t>((choices & (UINT64_C(1) << ideal)) ? ideal : static_cast<std::uint32_t>(std::countr_zero(choices)));
    };
    state.processor_id = choose_processor(allowed,current.ideal_processor);
    available &= ~(UINT64_C(1) << state.processor_id);
    std::vector<GuestState *> result{&state};
    parallel_thread_ids_[parallel_thread_count_++] = threads_.current;
    // 等待協調者處理 API／例外的 context 不占 worker。依有效優先序分派，
    // 同優先序從游標之後輪替；MMCSS 喚醒後尚未完成的工作仍保有優先權。
    // 先篩出可執行的候選（遊戲常有數十條執行緒，同時 Runnable 的只有少數），每條只算一次有效優先序；
    // 排序鍵＝（優先序高者先，游標之後的 ID 先輪替），與原本「依游標旋轉後穩定排序」的順序相同。
    // 同優先序內：剛喚醒尚未 dispatch 者先（對應 Windows 等待完成的優先序提升），其次是上一輪已在 worker slot 且
    // 時間片未到期者（保留原 slot，不因每次集合重選就輪替；DQ3 每秒上萬次集合會讓每條執行緒只跑約百微秒），
    // 最後才依游標輪替。時間片與 schedule 相同以 250 µs × 有效優先序計（一般優先序 2 ms），到期後回到輪替。
    // X64ARM_PARALLEL_STICKY=0 恢復每次輪替；X64ARM_PARALLEL_SLICE_TICKS=<每優先序單位，100 ns> 供對照調整。
    static const bool sticky_enabled=[] {const auto* value=std::getenv("X64ARM_PARALLEL_STICKY");return !value || std::string_view(value)!="0";}();
    const auto slice_ticks=parallel_slice_ticks();
    const auto now_ticks=detail::monotonic_ticks();
    struct Candidate {std::int32_t priority;bool woken,sticky,wrapped;unsigned granted;std::uint64_t id;GuestThread* thread;};
    std::vector<Candidate> candidates;
    // 剛以 SetEvent／ReleaseSemaphore 喚醒其他執行緒、仍在寬限內者（見 resident_preempt_plan 的 X64ARM_WAKE_GRANT_GRACE_US）重選時
    // 先保住 slot：送出請求的低優先序載入執行緒不在送出後立刻被擠下，被喚醒者改由其他 slot 或下一次重選取得 vCPU。
    // 剛才還在 vCPU 上（已派送、未被擠下）而停在函式尾端者排在最前。目前客體固定在 slot 0，不在候選內；被 schedule 換下的前一個客體則在。
    const auto wake_grant_grace=wake_grant_grace_ticks();
    const auto tail_stop=[&](GuestThread& thread){
        if(!resident_memory_ || !thread.last_dispatch_ticks || thread.wake_pending || thread.interrupted())return false;
        const bool release=release_service(stub_base_,thread.context.rip);
        return (release || !x86_) && hold_function_tail(*resident_memory_,thread,thread.context.rip,now_ticks,release);
    };
    for (const auto& [id,entry] : live_threads())
        if (id != threads_.current && entry->status == ThreadStatus::Runnable && !entry->suspended)
            candidates.push_back({dispatch_priority(*entry,runtime_.process_priority_class,runtime_.process_background,now_ticks),entry->wake_pending,
                sticky_enabled && entry->parallel_slice_deadline>now_ticks,id<=parallel_cursor_,
                tail_stop(*entry)?2U:entry->io_return() || now_ticks<entry->slot_hold_until ||
                    (wake_grant_grace && entry->wake_grant_ticks && now_ticks-entry->wake_grant_ticks<wake_grant_grace)?1U:0U,id,entry});
    std::sort(candidates.begin(),candidates.end(),[](const Candidate& left,const Candidate& right){
        if(left.granted!=right.granted)return left.granted>right.granted;
        if(left.priority!=right.priority)return left.priority>right.priority;
        if(left.woken!=right.woken)return left.woken;
        if(left.sticky!=right.sticky)return left.sticky;
        if(left.wrapped!=right.wrapped)return !left.wrapped;
        return left.id<right.id;
    });
    for (const auto& candidate : candidates) {
        if(!available)break;
        const auto id=candidate.id;auto &thread = *candidate.thread;
        const auto pending_service=resident_service_requests_.find(id);
        if (id == threads_.current || thread.status != ThreadStatus::Runnable || thread.suspended ||
            (pending_service!=resident_service_requests_.end() && pending_service->second==thread.context.rip) ||
            thread.context.pending_cpu_trap || (handles(thread.context.rip)
#ifdef X64ARM_HOST_SERVICES_PARALLEL_SERVICE
            && !parallel_service(thread.context.rip)
            && !resident_recipe_eligible(*this,thread.context.rip)
#ifdef X64ARM_HOST_SERVICES_COORDINATED_SERVICE
            && detail::resident_mapping_service(name(thread.context.rip))==detail::ResidentMappingService::None
#endif
#endif
            ))
            continue;
        const auto eligible = available & thread.affinity;
        if (!eligible)
            continue;
        thread.context.processor_id = choose_processor(eligible,thread.ideal_processor);
        available &= ~(UINT64_C(1) << thread.context.processor_id);
        result.push_back(&thread.context);
        parallel_thread_ids_[parallel_thread_count_++] = id;
        // 保留原 slot 的執行緒不推進輪替游標，也不重設時間片；新取得 slot 者從現在起算一個時間片。
        if(!candidate.sticky){
            parallel_cursor_ = id;
            thread.parallel_slice_deadline=now_ticks+slice_ticks*static_cast<unsigned>(std::max(
                thread.effective_priority(runtime_.process_priority_class,runtime_.process_background),1));
        }
        mark_dispatched(thread,now_ticks,"reselect");trace_event_operation('d',thread.context.processor_id,id,thread.context.rip.value);
    }
    // 選入者的 last_dispatch_ticks 就是 now_ticks；其餘仍可執行的候選記下失去 vCPU 的時刻。被喚醒後還沒上過 vCPU 者不算。
    for(const auto& candidate:candidates)
        if(candidate.thread->last_dispatch_ticks!=now_ticks && !candidate.woken){if(!candidate.thread->interrupted())trace_slot_event("drop",*candidate.thread,now_ticks,slot_event_service(stub_base_,*candidate.thread));candidate.thread->lose_slot(now_ticks);}
    if(const auto traced=slot_loss_teb()){
        static bool traced_selected=false;bool seen=false;
        for(const auto& candidate:candidates){
            if(candidate.thread->teb!=traced)continue;
            const bool selected=std::find(result.begin(),result.end(),&candidate.thread->context)!=result.end();
            if(traced_selected && !selected){
                // 落選當下停在哪個服務入口（guest＝在客體碼中、被更高優先序擠下；其他＝停在需要協調者的服務）。
                const auto* descriptor=detail::runtime_stub_descriptor(stub_base_,candidate.thread->context.rip);
                const std::string reason="reselect:"+(descriptor?std::string(descriptor->symbol):std::string("guest"));
                trace_slot_loss(reason.c_str(),traced,candidate.priority,candidate.thread->context.rip.value,0,candidate.granted,candidate.thread->wake_grant_ticks,now_ticks);
            }
            traced_selected=selected;seen=true;
        }
        // 目前執行緒固定在 slot 0；不在候選內（等待、停駐）時不算落選。
        if(current.teb==traced)traced_selected=true;else if(!seen)traced_selected=false;
    }
    static const bool trace_displace=std::getenv("X64ARM_TRACE_PREEMPT_PLAN")!=nullptr;
    if(trace_displace){
        int highest_left=INT32_MIN;
        for(const auto& candidate:candidates)
            if(!candidate.granted && std::find(result.begin(),result.end(),&candidate.thread->context)==result.end())highest_left=std::max(highest_left,candidate.priority);
        for(const auto& candidate:candidates)
            if(candidate.granted && candidate.priority<highest_left && std::find(result.begin(),result.end(),&candidate.thread->context)!=result.end())
                granted_displace_count.fetch_add(1,std::memory_order_relaxed);
    }
    // 停駐模式：還有空的 vCPU 時，把可由等待解析完成呼叫的等待中客體也選入。它們入場即停駐、喚醒後原地續跑，
    // 不必醒來後換手搶 slot（執行緒數不超過 vCPU 時每條執行緒固定持有自己的 slot，與 1:1 宿主執行緒相同）。
    // 只收物件、臨界區段、Sleep、SRW、條件變數與位址等待；可投遞 APC 的 alertable 等待、I/O 與其他特殊等待留給完整排程。
    static const bool admit_waiting = [] {const auto* value=std::getenv("X64ARM_RESIDENT_PARK_ADMIT");return !value || std::string_view(value)!="0";}();
    // 只有目前執行緒可執行時是否仍收等待者：收了就會為停駐 slot 開平行批次，目前執行緒改在 worker 上執行，
    // 只能在協調者完成的服務（x86 的 D3DX、CRT 等沒有本地協調路徑者）每次都要全停重排；不收則沿單一客體的本地控制器
    // 直接呼叫服務，等待者醒來由 ResidentPopulationStop 合作停止後重選集合。2026-11-14 FF8（x86）2 vCPU：收入時
    // 19.3 FPS、CPU 81 秒（每秒約 2.8 萬次拒絕全停、1.8 萬次批次重建），不收（等同 x86 停駐關閉時）30.0、27 秒。
    // x64 的高頻服務多有本地或 worker 路徑，維持原行為；X64ARM_RESIDENT_PARK_ADMIT_ALONE=0／1 統一指定供對照。
    static const int admit_alone_setting = [] {const auto* value=std::getenv("X64ARM_RESIDENT_PARK_ADMIT_ALONE");
        return !value ? -1 : std::string_view(value)=="1" ? 1 : 0;}();
    const bool admit_alone = admit_alone_setting < 0 ? !x86_ : admit_alone_setting == 1;
    if (available && admit_waiting && resident_block_parking() && (admit_alone || result.size() >= 2)) {
        for (const auto &[id, entry] : live_threads()) {
            if (!available || parallel_thread_count_ >= parallel_thread_ids_.size())
                break;
            auto &thread = *entry;
            const auto kind = thread.wait.kind;
            if (id == threads_.current || thread.status != ThreadStatus::Waiting || thread.suspended ||
                thread.context.pending_cpu_trap || thread.wait.alertable || !resident_parkable(kind) ||
                (kind != ThreadWaitKind::Objects && kind != ThreadWaitKind::Critical && kind != ThreadWaitKind::Sleep &&
                 kind != ThreadWaitKind::Slim && kind != ThreadWaitKind::Condition && kind != ThreadWaitKind::Address) ||
                std::find(result.begin(), result.end(), &thread.context) != result.end())
                continue;
            const auto eligible = available & thread.affinity;
            if (!eligible)
                continue;
            thread.context.processor_id =
                static_cast<std::uint32_t>(((eligible & (UINT64_C(1) << thread.ideal_processor))
                                                ? thread.ideal_processor
                                                : static_cast<std::uint32_t>(std::countr_zero(eligible))));
            available &= ~(UINT64_C(1) << thread.context.processor_id);
            result.push_back(&thread.context);
            parallel_thread_ids_[parallel_thread_count_++] = id;
        }
    }
    if(detail::vcpu_sample_path())detail::vcpu_sample_batch(result,parallel_thread_ids_.data());
    return result;
}
void WindowsServices::after_parallel_instructions(GuestState &state, GuestMemory &memory,
                                                  std::span<const std::uint64_t> counts) {
    if (counts.size() != parallel_thread_count_)
        throw std::logic_error("原生批次計數與已選執行緒不一致");
    std::uint64_t others = 0;
    for (std::size_t n = 1; n < counts.size(); ++n) {
        others += counts[n];
        threads_.items.at(parallel_thread_ids_[n]).cycles += counts[n];
    }
    parallel_thread_count_ = 0;
    if (others)
        retired(memory, others);
    // 其他 worker 可以自旋到時間片到期；零進度的協調 context 仍須先完成慢路徑，
    // 否則跨頁原子操作／未接納指令會在每次集合後被搶占而永久飢餓。
    if (!counts.empty() && counts[0])
        after_instructions(state, memory, counts[0]);
}
#ifdef X64ARM_HOST_SERVICES_MEMORY_WATCH
std::uint64_t WindowsServices::memory_watch_thread_id(const GuestState& state) const noexcept {
    // 排程索引屬於引擎內部；客體紀錄須與 GetCurrentThreadId 的公開身分一致。
    return thread_identifier(resident_context_key(state));
}
#endif
#ifdef X64ARM_HOST_SERVICES_RESIDENT_PARALLEL
std::uint64_t WindowsServices::resident_context_key(const GuestState& state) const noexcept {
    // 每條 worker 反覆查同幾個 context（工作集監看下每次本地直譯都要知道客體執行緒）：先查本執行緒的快取，不取共用鎖。
    // 只快取索引內的 context；協調者目前客體的活體狀態不在表中，仍以 threads_.current 為準。
    struct Identity {std::uint64_t epoch{};const GuestState* state{};std::uint64_t key{};};
    static thread_local std::array<Identity,8> identities{};
    const auto address=reinterpret_cast<std::uintptr_t>(&state);
    auto& cached=identities[((address>>6)^(address>>12)^(address>>15))&7U];
    const auto epoch=resident_threads_.identity_epoch.load(std::memory_order_acquire);
    if(cached.epoch==epoch && cached.state==&state)return cached.key;
    std::unique_lock<std::mutex> lock;
    const auto& index=resident_thread_index(lock);
    const auto found=index.contexts.find(&state);
    if(found==index.contexts.end())return threads_.current;
    cached={epoch,&state,found->second};
    return found->second;
}
namespace {
// 診斷：X64ARM_TRACE_PREEMPT_PLAN=1 時依服務統計留給協調者的待辦（victim：單槽搶占的受害者；stop：全停收存）與擋住單槽輪替的候選
//（plan）。只由協調者在狀態寫鎖下更新，每秒隨搶占計畫印出前幾名。
std::map<std::string,std::uint64_t>& preempt_plan_entries() {static std::map<std::string,std::uint64_t> value;return value;}
bool trace_preempt_plan() noexcept {static const bool value=std::getenv("X64ARM_TRACE_PREEMPT_PLAN")!=nullptr;return value;}
}
#ifdef X64ARM_HOST_SERVICES_RESIDENT_SERVICE_REQUEST
void WindowsServices::resident_service_request(std::uint64_t key,GuestAddress rip) {
    if(trace_preempt_plan())++preempt_plan_entries()[std::string(resident_preempt_pending_?"victim:":"stop:")+std::string(name(rip))];
    if(threads_.items.contains(key))resident_service_requests_[key]=rip;
}
#endif
#ifdef X64ARM_HOST_SERVICES_RESIDENT_CONTROL_REQUEST
void WindowsServices::resident_control_request(std::uint64_t key,GuestAddress rip,bool pending) {
    if(pending){
        if(threads_.items.contains(key))resident_service_requests_[key]=rip;
    }else{
        const auto found=resident_service_requests_.find(key);
        if(found!=resident_service_requests_.end() && found->second==rip)resident_service_requests_.erase(found);
    }
}
#endif
#ifdef X64ARM_HOST_SERVICES_RESIDENT_CONTROL_DRAIN
bool WindowsServices::resident_select_control_request(GuestState& state,GuestMemory& memory) {
    if(!resident_execution_depth_ || parallel_workers()<2 || debugger_stopped())return false;
    for(const auto& [id,entry]:live_threads()){
        const auto& thread=*entry;
        if(id==threads_.current || thread.status!=ThreadStatus::Runnable || thread.suspended)continue;
        const auto pending=resident_service_requests_.find(id);
        if((pending==resident_service_requests_.end() || pending->second!=thread.context.rip) &&
           (!handles(thread.context.rip) || parallel_service(thread.context.rip) ||
            resident_recipe_eligible(*this,thread.context.rip)))continue;
        // schedule 已按輪替順序優先選取相同類別的控制待辦，並保存目前
        // GuestState、TLS／FLS、回呼及例外；不另設省略狀態交換的捷徑。
        const auto previous=threads_.current;
        // 這是客體已交出完整狀態的排程邊界，並非 API 內尚未提交的結果。
        // 原生 LastError／TLS 常式可能剛寫過 TEB；先接手最新值，避免
        // schedule 把協調者的舊 last_error_ 寫回客體。Win32／Win64 共用契約。
        if(runtime_.image.base)
            last_error_=static_cast<std::uint32_t>(memory.load(
                GuestAddress{x86_?state.fs_base+0x34:state.gs_base+0x68},32));
        schedule(state,memory,true);
        return threads_.current!=previous;
    }
    return false;
}
#endif
#ifdef X64ARM_HOST_SERVICES_RESIDENT_PREEMPT
namespace detail {ParallelMappingLock& parallel_mapping_mutex() noexcept;}
namespace {
// x86 客體的單槽搶占、阻塞換手與停駐：寬度（TEB、handle 陣列、SRW／條件變數字組）依客體指標寬度，
// 與完整路徑相同。x86 的 Sleep(0) 讓出原本每次全停（Tomb Raider 2013 1080p 重場景主執行緒被停約 24 萬次）。
// 2026-11-09 TR2013 1080p 中畫質 2 vCPU 交錯兩對：全開平均 65.5／68.9、最低完整秒 40／40，全停 74.9／75.7、43／46；
// 只關讓出 70.2／42、只關停駐 70.0／40，仍低於全停（全停兼任排程點，少了全停的被喚醒者未及時上 vCPU）。
// 2026-11-14 補上 x86 臨界區段客體碼、D3D11 命令串流並關閉常駐 heap 後重測，退步已不存在：1080p 極高畫質
// 2 vCPU 85.8→99.9（最低完整秒 64→75）、4 vCPU 77.4→97.6（46→70，全停每秒約 26,000 次、每次 5.6 µs 原占 14.5% 牆鐘）。
// 改為預設全開；X64ARM_X86_RESIDENT_SLOT=0 恢復全停、=yield 只開 Sleep(0)／SwitchToThread 的單槽讓出
//（阻塞換手、停駐與搶占仍走全停）供對照；寬度修正與 x64 相同路徑共用。
int x86_resident_slot_mode() noexcept {
    static const int mode=[] {const auto* value=std::getenv("X64ARM_X86_RESIDENT_SLOT");
        if(!value)return 2;const std::string_view text(value);return text=="0"?0:text=="yield"?1:2;}();
    return mode;
}
bool x86_resident_slot_enabled() noexcept {return x86_resident_slot_mode()==2;}
}
namespace detail {bool x86_single_slot_switch() noexcept {return x86_resident_slot_enabled();}}
namespace {
bool preempt_current_enabled() noexcept {
#ifdef X64ARM_HOST_SERVICES_RESIDENT_SLOT_COMMIT
    static const bool enabled=[] {const auto* value=std::getenv("X64ARM_RESIDENT_PREEMPT_CURRENT");
        return !value || std::string_view(value)!="0";}();
    return enabled;
#else
    return false;
#endif
}
bool slot_entry_eligible(const HostServices& services,GuestAddress rip) {
    if(!services.handles(rip))return true;
#ifdef X64ARM_HOST_SERVICES_RESIDENT_SLOT_COMMIT
    // 由核心在送出及交接時各核對一次實際發布的入口，不在換手中新增或搬動轉譯表。
    static const bool enabled=[] {const auto* value=std::getenv("X64ARM_RESIDENT_SLOT_SERVICES");
        return !value || std::string_view(value)!="0";}();
    return enabled && (services.parallel_service(rip) || resident_recipe_eligible(services,rip));
#else
    return false;
#endif
}
}
// 停在協調者專屬入口、但協調者通常能在其他 worker 執行期間完成的客體：換上 slot 後由核心照「剛抵達該服務」處理（見核心同名契約），
// 不必為了派送它全停。包含執行緒池與已登錄等待的回呼啟動、回呼返回，以及被搶占時停在執行緒查詢服務的執行緒。
// X64ARM_RESIDENT_SLOT_REDELIVER=0 恢復全停（對照）。只由協調者執行緒呼叫，請求表也只由它修改。
bool WindowsServices::resident_slot_redeliver(const GuestState& guest) const noexcept {
    return handles(guest.rip) && slot_redeliver_entry(resident_context_key(guest),guest);
}
bool WindowsServices::slot_redeliver_entry(std::uint64_t key,const GuestState& guest) const noexcept {
    static const bool enabled=[] {const auto* value=std::getenv("X64ARM_RESIDENT_SLOT_REDELIVER");return !value || std::string_view(value)!="0";}();
    if(!enabled || guest.pending_cpu_trap || !handles(guest.rip))return false;
    const auto pending=resident_service_requests_.find(key);
    if((pending==resident_service_requests_.end() || pending->second!=guest.rip) && slot_entry_eligible(*this,guest.rip))return false;
    if(guest.rip==callback_return_)return true;
    const auto* descriptor=detail::runtime_stub_descriptor(stub_base_,guest.rip);
    if(!descriptor)return false;
    const auto symbol=descriptor->symbol;
    if(descriptor->family=="internal-threadpool")return symbol=="WaitDispatch";
    if(descriptor->family=="ntdll.dll")return symbol=="NtQueryInformationThread" || symbol=="ZwQueryInformationThread" || symbol=="NtOpenThread" ||
        symbol=="ZwOpenThread" || symbol=="NtClose" || symbol=="ZwClose";
    // 等執行緒池回呼、取消登錄或刪除計時器完成的執行緒，喚醒後從原入口重新檢查。
    return descriptor->family=="kernel32.dll" && (symbol=="CloseHandle" || symbol=="UnregisterWaitEx" || symbol=="DeleteTimerQueueTimer" ||
        symbol=="WaitForThreadpoolWorkCallbacks" || symbol=="WaitForThreadpoolTimerCallbacks" || symbol=="WaitForThreadpoolWaitCallbacks");
}
// 協調者信箱逾時、所有 slot 都在運算時的本地處理（X64ARM_RESIDENT_PREEMPT_SLOT=1 開啟，核心同名開關一併開啟）：
// 以單一 slot 換手取代時間片輪替的全體靜止。重型輪詢（獨占映射鎖、宿主時鐘、wake_threads 的 I/O／計時器／音訊週期）
// 限頻：距上次完整輪詢未滿 X64ARM_RESIDENT_PREEMPT_POLL_US（預設 4000）時只取讀鎖選人；逾時路徑剛做過
// resident_resolve_waits，等待解析已反映在執行緒表，本地協調服務改表時持獨占鎖，讀鎖足以排除。
// 選人沿 parallel_contexts 的順序（dispatch_priority 含 50 ms 防飢餓、剛喚醒者先、游標輪替）。替換者可搶占
// active[1..] 中：有效優先序較低者；剛喚醒者視同 Windows 等待完成的優先序提升，可搶占同優先序；同優先序則只換
// 平行時間片已到期者（依期限最早）。都不符時：有親和性允許、同優先序但時間片未到期的 slot 就回報不需要
//（plan.replacement 為空），等最早到期的時間片再判斷，不停止 worker；沒有可換的 slot，或只有停在協調者服務入口、
// 待處理慢出口、CPU trap 的客體，才設定 plan.replacement 交回全停輪替。其他 slot 無法接手時才考慮 slot 0，
// 由提交階段交換完整狀態。選人時不得改映射、程式碼或 active 客體的狀態。
bool WindowsServices::resident_preempt_plan(GuestMemory& memory,std::span<GuestState* const> active,ResidentPreemptPlan& plan) {
    idle_cost::Lap cost("resident","preempt_plan");
    static const bool enabled=[] {const auto* value=std::getenv("X64ARM_RESIDENT_PREEMPT_SLOT");return value && std::string_view(value)=="1";}();
    if(!enabled || (x86_ && !x86_resident_slot_enabled()) || active.size()<2 || threads_.yield || debugger_stopped() || !runtime_.host_clock || !trace_services_.empty())return false;
    static const std::uint64_t poll_ticks=[] {const auto* value=std::getenv("X64ARM_RESIDENT_PREEMPT_POLL_US");
        return (value && *value?std::strtoull(value,nullptr,10):UINT64_C(4000))*10U;}();
    // 尚未嘗試過的重疊檔案 I/O 在輪詢時才執行，到期的 WASAPI 週期也只在完整輪詢推進：這兩種維持 1 ms。
    static const auto urgent_ticks=std::min<std::uint64_t>(poll_ticks,UINT64_C(10000));
    const auto poll_due=[&]{
        const auto since=detail::monotonic_ticks()-resident_full_poll_ticks_;
        if(since>=poll_ticks)return true;
        if(since<urgent_ticks)return false;
        return wasapi_wakeup_ns()==1 || std::any_of(pending_file_io_.begin(),pending_file_io_.end(),
            [](const auto& io){return !io.done && !(io.attempted && io.result.pending);});
    };
    // 計時器佇列、執行緒池與工作項目只由完整排程派送；下面的輪詢會重設完整輪詢時間，要先判斷。沒有可搶占的候選時以 plan.replacement 要求全停。
    const bool full_dispatch=detail::console_interrupt_pending() || resident_callback_dispatch_due(detail::monotonic_ticks());
    auto& mapping=detail::parallel_mapping_mutex();
    std::unique_lock<detail::ParallelMappingLock> exclusive{mapping,std::defer_lock};
    std::shared_lock<detail::ParallelMappingLock> shared{mapping,std::defer_lock};
    if(poll_due()){const detail::ParallelMappingLock::SiteLabel label("搶占計畫的完整輪詢");exclusive.lock();retired(memory,0);wake_threads(memory);}
    else shared.lock();
    const auto now=detail::monotonic_ticks();
    const auto is_active=[&](const GuestThread& thread){return std::find(active.begin(),active.end(),&thread.context)!=active.end();};
    const auto priority_of=[&](const GuestThread& thread){return thread.effective_priority(runtime_.process_priority_class,runtime_.process_background);};
    // 診斷：X64ARM_TRACE_THREAD_STATE=1 每 1 ms 取樣所有客體執行緒的狀態（在 slot 上、可執行未上 slot、等待種類與等待物件），
    // 每 5 秒印出樣本最多的執行緒分布，用來找關鍵路徑上的執行緒在等什麼。只由協調者呼叫，持共用或獨占映射鎖讀狀態。
    static const bool trace_state=std::getenv("X64ARM_TRACE_THREAD_STATE")!=nullptr;
    if(trace_state){
        static std::uint64_t next_sample=0,next_report=0;
        static std::unordered_map<std::uint64_t,std::map<std::string,std::uint64_t>> state_samples;
        if(now>=next_sample){
            next_sample=now+UINT64_C(10000);
            for(const auto& [id,entry]:live_threads()){
                const auto& thread=*entry;std::string key;
                if(id==threads_.current || is_active(thread))key=thread.status==ThreadStatus::Waiting?"slot-wait":"run";
                else if(thread.status==ThreadStatus::Runnable){
                    if(handles(thread.context.rip))key="ready-service";
                    else{
                        char text[48];std::snprintf(text,sizeof text,"ready-p%d%s%s",dispatch_priority(thread,runtime_.process_priority_class,runtime_.process_background,now),
                            thread.context.pending_cpu_trap?"-trap":"",std::has_single_bit(thread.affinity&((UINT64_C(1)<<runtime_.processor_count)-1))?"-pinned":"");
                        key=text;
                    }
                }
                else if(thread.status==ThreadStatus::Waiting){
                    key="wait"+std::to_string(static_cast<int>(thread.wait.kind));
                    if(thread.wait.kind==ThreadWaitKind::Objects && !thread.wait.handles.empty()){
                        const auto object=runtime_.wait_objects.find(thread.wait.handles[0]);
                        key+=object==runtime_.wait_objects.end()?":other":":obj"+std::to_string(static_cast<int>(object->second.kind));
                        char text[32];std::snprintf(text,sizeof text,":%llx",static_cast<unsigned long long>(thread.wait.handles[0]));key+=text;
                        if(thread.wait.handles.size()>1)key+="+"+std::to_string(thread.wait.handles.size()-1);
                    }else if((thread.wait.kind==ThreadWaitKind::Critical || thread.wait.kind==ThreadWaitKind::CriticalRetry) && !thread.wait.handles.empty()){
                        // 臨界區段：鎖位址、持有者（公開 TID）與它當下的狀態，分辨是鎖內工作長，還是持有者拿不到 slot。
                        const auto section=thread.wait.handles[0];std::uint64_t holder=0;std::string holder_state="?";
                        try{holder=memory.load(GuestAddress{section+(x86_?12:16)},x86_?32:64);}catch(...){}
                        for(const auto& [other_id,other]:live_threads())if(holder && thread_identifier(other_id)==holder){
                            holder_state=other_id==threads_.current || is_active(*other)?(other->status==ThreadStatus::Waiting?"slot-wait":"run"):other->status==ThreadStatus::Runnable?"ready":
                                "wait"+std::to_string(static_cast<int>(other->wait.kind));break;
                        }
                        char text[64];std::snprintf(text,sizeof text,":%llx<%llx:%s",static_cast<unsigned long long>(section),static_cast<unsigned long long>(holder),holder_state.c_str());key+=text;
                    }
                }else key="other"+std::to_string(static_cast<int>(thread.status));
                ++state_samples[id][key];
            }
            // X64ARM_TRACE_READY_TID=<客體執行緒 ID（十六進位）>：該執行緒可執行卻沒有 slot 時，記下每個 slot 的占用者
            //（ID、有效優先序、run／slot-wait 停駐等待）與該執行緒自己的優先序，報告時列出最常見的占用者。
            static const std::uint64_t ready_tid=[] {const auto* value=std::getenv("X64ARM_TRACE_READY_TID");return value && *value?std::strtoull(value,nullptr,16):UINT64_C(0);}();
            if(ready_tid)if(const auto focus=threads_.items.find(ready_tid);focus!=threads_.items.end() && focus->first!=threads_.current &&
                            focus->second.status==ThreadStatus::Runnable && !is_active(focus->second) && !handles(focus->second.context.rip)){
                auto& occupants=state_samples[UINT64_MAX];
                char own[96];std::snprintf(own,sizeof own,"self-prio%d-aff%llx-ideal%u%s",dispatch_priority(focus->second,runtime_.process_priority_class,runtime_.process_background,now),
                    static_cast<unsigned long long>(focus->second.affinity),focus->second.ideal_processor,focus->second.context.pending_cpu_trap?"-trap":"");++occupants[own];
                for(const auto* context:active){
                    const auto occupant=threads_.items.find(resident_context_key(*context));if(occupant==threads_.items.end())continue;
                    char text[64];std::snprintf(text,sizeof text,"cpu%u=%llx:p%d:%s",context->processor_id,static_cast<unsigned long long>(occupant->first),
                        dispatch_priority(occupant->second,runtime_.process_priority_class,runtime_.process_background,now),
                        occupant->second.status==ThreadStatus::Waiting?"park":"run");
                    ++occupants[text];
                }
            }
        }
        if(now>=next_report){
            if(next_report){
                std::vector<std::pair<std::uint64_t,std::uint64_t>> busy;
                for(const auto& [id,states]:state_samples){if(id==UINT64_MAX)continue;std::uint64_t active_samples=0;for(const auto& [k,v]:states)if(k=="run" || k.starts_with("ready"))active_samples+=v;busy.emplace_back(active_samples,id);}
                if(const auto occupants=state_samples.find(UINT64_MAX);occupants!=state_samples.end()){
                    std::vector<std::pair<std::uint64_t,std::string>> parts;for(const auto& [k,v]:occupants->second)parts.emplace_back(v,k);std::sort(parts.rbegin(),parts.rend());
                    std::string line;for(std::size_t j=0;j<std::min<std::size_t>(parts.size(),14);++j)line+=" "+parts[j].second+"="+std::to_string(parts[j].first);
                    std::fprintf(stderr,"[ready_occupants]%s\n",line.c_str());
                }
                std::sort(busy.rbegin(),busy.rend());
                for(std::size_t i=0;i<std::min<std::size_t>(busy.size(),10);++i){
                    const auto& states=state_samples[busy[i].second];std::uint64_t total=0;for(const auto& [k,v]:states)total+=v;
                    std::vector<std::pair<std::uint64_t,std::string>> parts;for(const auto& [k,v]:states)parts.emplace_back(v,k);std::sort(parts.rbegin(),parts.rend());
                    std::string line;for(std::size_t j=0;j<std::min<std::size_t>(parts.size(),8);++j){char text[96];std::snprintf(text,sizeof text," %s=%.0f%%",parts[j].second.c_str(),100.0*static_cast<double>(parts[j].first)/static_cast<double>(std::max<std::uint64_t>(total,1)));line+=text;}
                    const auto found=threads_.items.find(busy[i].second);
                    std::fprintf(stderr,"[thread_state] tid=%llx aff=%llx ideal=%u prio=%d samples=%llu%s\n",static_cast<unsigned long long>(busy[i].second),
                        found==threads_.items.end()?0ULL:static_cast<unsigned long long>(found->second.affinity),found==threads_.items.end()?0U:found->second.ideal_processor,
                        found==threads_.items.end()?0:priority_of(found->second),static_cast<unsigned long long>(total),line.c_str());
                }
            }
            state_samples.clear();next_report=now+UINT64_C(50000000);
        }
    }
    GuestThread* best=nullptr;GuestThread* scheduled=nullptr;std::uint64_t best_id=0;int best_priority=0;bool best_wrapped=true,best_woken=false;
    for(const auto& [id,entry]:live_threads()){
        auto& thread=*entry;
        // 目前執行緒的活體狀態在協調者持有的 GuestState（slot 0），thread.context 只是舊副本，不可當替換者。
        if(id==threads_.current || thread.status!=ThreadStatus::Runnable || thread.suspended || is_active(thread) ||
           &thread.context==resident_preempt_pending_)continue;
        // 讀鎖預選時不查請求表；發出中斷後在狀態寫鎖下再確認，不能把必須交給協調者的服務送回 worker。
        const auto pending_control=[&]{
            if(!exclusive.owns_lock())return false;
            const auto pending=resident_service_requests_.find(id);
            return pending!=resident_service_requests_.end() && pending->second==thread.context.rip;
        };
        if(thread.context.pending_cpu_trap || ((pending_control() || !slot_entry_eligible(*this,thread.context.rip)) && !slot_redeliver_entry(id,thread.context))){
            if(!scheduled || thread.last_dispatch_ticks<scheduled->last_dispatch_ticks)scheduled=&thread;
            continue;
        }
        const int priority=dispatch_priority(thread,runtime_.process_priority_class,runtime_.process_background,now);
        const bool wrapped=id<=parallel_cursor_;
        if(!best || priority>best_priority || (priority==best_priority && (thread.wake_pending>best_woken ||
           (thread.wake_pending==best_woken && ((!wrapped && best_wrapped) || (wrapped==best_wrapped && id<best_id)))))){
            best=&thread;best_id=id;best_priority=priority;best_wrapped=wrapped;best_woken=thread.wake_pending;
        }
    }
    // 診斷：X64ARM_TRACE_PREEMPT_PLAN=1 每秒印出搶占計畫各結果的次數（交回全停輪替的原因）。
    const bool trace_plan=trace_preempt_plan();
    struct PlanTrace {std::uint64_t calls{},no_best{},scheduled{},waiting_slice{},slot0{},no_victim{},wanted{},granted_skip{},granted_block{},next{};};
    static PlanTrace plan_trace;
    const auto plan_note=[&](std::uint64_t PlanTrace::*field){
        if(!trace_plan)return;++plan_trace.calls;++(plan_trace.*field);
        if(now>=plan_trace.next){
            std::fprintf(stderr,"[preempt_plan] calls=%llu no_best=%llu scheduled=%llu waiting_slice=%llu slot0_higher=%llu no_victim=%llu wanted=%llu granted_skip=%llu granted_block=%llu granted_displace=%llu\n",
                static_cast<unsigned long long>(plan_trace.calls),static_cast<unsigned long long>(plan_trace.no_best),static_cast<unsigned long long>(plan_trace.scheduled),
                static_cast<unsigned long long>(plan_trace.waiting_slice),static_cast<unsigned long long>(plan_trace.slot0),static_cast<unsigned long long>(plan_trace.no_victim),
                static_cast<unsigned long long>(plan_trace.wanted),static_cast<unsigned long long>(plan_trace.granted_skip),static_cast<unsigned long long>(plan_trace.granted_block),
                static_cast<unsigned long long>(granted_displace_count.exchange(0,std::memory_order_relaxed)));
            std::fputs("[preempt_slots]",stderr);
            for(std::size_t k=0;k<active.size();++k)std::fprintf(stderr," slot%zu=thread%llu/cpu%u",k,
                static_cast<unsigned long long>(resident_context_key(*active[k])),active[k]->processor_id);
            std::fputc('\n',stderr);
            std::vector<std::pair<std::uint64_t,std::string>> entries;
            for(const auto& [entry,count]:preempt_plan_entries())entries.emplace_back(count,entry);
            std::sort(entries.rbegin(),entries.rend());preempt_plan_entries().clear();
            std::fputs("[preempt_entries]",stderr);
            for(std::size_t k=0;k<std::min<std::size_t>(entries.size(),24);++k)std::fprintf(stderr," %s=%llu",entries[k].second.c_str(),static_cast<unsigned long long>(entries[k].first));
            std::fputc('\n',stderr);
            plan_trace=PlanTrace{};plan_trace.next=now+UINT64_C(10000000);
        }
    };
    // 只在能直接交給 worker 的候選間計算優先序，會讓槽外的服務、慢出口或 trap 永遠排不到。
    // 沿用完整排程的防飢餓期限。即使其他槽仍能互換，也要讓協調者有機會排空最久未派送的待辦。
    // 這裡只要求完整輪替，不把服務入口交給 worker，也不改變實際派送的優先序。
    if(!best || (scheduled && dispatch_overdue(*scheduled,now))){
        if(scheduled)plan.replacement=&scheduled->context;
        else if(full_dispatch)plan.replacement=active.front();
        if(trace_plan && scheduled)++preempt_plan_entries()[std::string(best?"plan-overdue:":"plan:")+(scheduled->context.pending_cpu_trap?std::string("trap"):
            handles(scheduled->context.rip)?std::string(name(scheduled->context.rip)):std::string("control"))];
        plan_note(scheduled?&PlanTrace::scheduled:&PlanTrace::no_best);
        return false;
    }
    const int boosted=best_priority+(best_woken?1:0);
    // 剛以 SetEvent／ReleaseSemaphore 交出工作的呼叫者在寬限內（預設 1 ms）不當受害者（有其他可搶的 slot 就換別人，沒有就等下一次計畫）。
    // 多核 Windows 上被喚醒者派到閒置或理想處理器，送出請求的執行緒繼續跑；這裡原本固定換掉優先序最低者，而送出請求的載入執行緒常是最低者，
    // 送出後就被換下數毫秒，期間 I/O 執行緒把請求全部完成，載入器回來後自己做最後一次計數、沒有人觸發完成回呼
    //（FINAL FANTASY VII REBIRTH 讀檔卡住：子項第 1 組 15 個槽位、尾端空槽位由載入器直接遞增；連續送出時 I/O 執行緒已醒著，
    // 所以不論有無等待者都給寬限）。X64ARM_WAKE_GRANT_GRACE_US=0 關閉。
    const auto wake_grant_grace=wake_grant_grace_ticks();
    const auto wake_granted=[&](const GuestThread& thread){return now<thread.slot_hold_until || (wake_grant_grace && thread.wake_grant_ticks && now-thread.wake_grant_ticks<wake_grant_grace);};
    std::size_t victim=SIZE_MAX;int victim_priority=0;std::uint64_t victim_deadline=0;bool waiting_slice=false,granted_skipped=false;
    for(std::size_t k=1;k<active.size();++k){
        const auto found=threads_.items.find(resident_context_key(*active[k]));
        // 停駐 slot（客體在等待）由停駐喚醒與阻塞換手處理，核心也只換運算中的 slot。
        if(found==threads_.items.end() || found->second.status!=ThreadStatus::Runnable ||
           !(best->affinity&(UINT64_C(1)<<active[k]->processor_id)))continue;
        if(wake_granted(found->second)){if(priority_of(found->second)<=boosted){++plan_trace.granted_skip;granted_skipped=true;}waiting_slice=true;continue;}
        const int priority=priority_of(found->second);const auto deadline=found->second.parallel_slice_deadline;
        // 較高優先序者不搶；同等者時間片未到期也不搶。兩者都表示有 slot 可等（較低者靠 dispatch_priority 的防飢餓提升）。
        if(priority>boosted || (priority==boosted && deadline>now)){waiting_slice=true;continue;}
        if(victim==SIZE_MAX || priority<victim_priority || (priority==victim_priority && deadline<victim_deadline)){
            victim=k;victim_priority=priority;victim_deadline=deadline;
        }
    }
    if(victim==SIZE_MAX){
        if(trace_plan && granted_skipped)++plan_trace.granted_block;
        // 只有 slot 0 符合親和性時，同優先序也必須輪替。沿用目前客體的絕對時間片與喚醒寬限。
        int current_priority=INT32_MAX;
        const auto current=threads_.items.find(threads_.current);
        if(current!=threads_.items.end() && !wake_granted(current->second))current_priority=priority_of(current->second);
        if(preempt_current_enabled() && current!=threads_.items.end() && !resident_current_parked_ &&
           current->second.status==ThreadStatus::Runnable && !current->second.suspended &&
           !debugger_attached() && !startup_profile::enabled() && active.front()->processor_id<64 &&
           (best->affinity&(UINT64_C(1)<<active.front()->processor_id))){
            const auto due=std::max(threads_.slice_deadline,threads_.preempt_not_before);
            if(boosted>current_priority || (boosted==current_priority && now>=due)){
                plan.victim=0;plan.replacement=resident_preempt_pending_=&best->context;
                plan_note(&PlanTrace::wanted);return true;
            }
            if(boosted==current_priority && due!=UINT64_MAX)waiting_slice=true;
        }
        if(!waiting_slice || boosted>current_priority)plan.replacement=&best->context;
        else if(scheduled)plan.replacement=&scheduled->context;
        else if(full_dispatch)plan.replacement=active.front();
        plan_note(!waiting_slice?&PlanTrace::no_victim:boosted>current_priority?&PlanTrace::slot0:&PlanTrace::waiting_slice);
        return false;
    }
    plan_note(&PlanTrace::wanted);
    if(slot_loss_teb())if(const auto lost=threads_.items.find(resident_context_key(*active[victim]));lost!=threads_.items.end() && lost->second.teb==slot_loss_teb())
        trace_slot_loss("preempt",lost->second.teb,victim_priority,best->teb,boosted,wake_granted(lost->second),lost->second.wake_grant_ticks,now);
    plan.replacement=&best->context;plan.victim=victim;
    resident_preempt_pending_=&best->context;
    return true;
}
#ifdef X64ARM_HOST_SERVICES_RESIDENT_BLOCK
namespace detail {const WindowsServiceDescriptor* runtime_stub_descriptor(GuestAddress stub_base,GuestAddress address) noexcept;}
// worker slot 的阻塞等待（WaitFor*、Sleep(n)、非 alertable SleepEx）：與完整路徑相同地建立 ThreadWait 並標成等待，
// 但不呼叫 schedule（目前客體屬協調者），改由核心只換掉這個 slot。之後一般等待解析以 complete_call 完成呼叫，
// 與完整路徑把 context 留在服務入口的契約相同。先選好替換者、驗證全部參數，任何不符（無效 handle、存取權、
// APC、NT 原生等待的延續、沒有替換者）都在改狀態前回 false，交回全停路徑。X64ARM_RESIDENT_BLOCK_SLOT=0 關閉。
namespace {
// 診斷：X64ARM_TRACE_BLOCK_SLOT=1 依 API 統計單槽換手結果（換手、停駐、無可接手者、其他拒絕；slot 0 另計），
// 每 2^16 次與程序結束時輸出。此處只能判定協調者的處理結果，實際全停仍以核心時間帳為準。
struct BlockSlotTrace {
    struct Entry {std::uint64_t swapped{},current{},none{},none_current{},refused{},parked{},relocking{},resumed{};};
    std::mutex mutex;std::map<std::string,Entry> counts;std::uint64_t total{};
    ~BlockSlotTrace(){dump();}
    void record(std::string_view symbol,int outcome,bool current){
        const std::lock_guard lock(mutex);auto& entry=counts[std::string(symbol)];
        if(outcome==0){++entry.swapped;if(current)++entry.current;}else if(outcome==1){++entry.none;if(current)++entry.none_current;}
        else if(outcome==3)++entry.parked;else if(outcome==4)++entry.relocking;else if(outcome==5)++entry.resumed;else ++entry.refused;
        if(!(++total&0xffffU))dump();
    }
    void dump(){
        std::fprintf(stderr,"[block_slot] pid=%d total=%llu\n",static_cast<int>(::getpid()),static_cast<unsigned long long>(total));
        for(const auto& [name,entry]:counts)std::fprintf(stderr,"[block_slot]   swapped=%llu slot0=%llu parked=%llu no_replacement=%llu no_replacement_slot0=%llu refused=%llu relocking=%llu resumed=%llu %s\n",
            static_cast<unsigned long long>(entry.swapped),static_cast<unsigned long long>(entry.current),static_cast<unsigned long long>(entry.parked),
            static_cast<unsigned long long>(entry.none),static_cast<unsigned long long>(entry.none_current),static_cast<unsigned long long>(entry.refused),
            static_cast<unsigned long long>(entry.relocking),static_cast<unsigned long long>(entry.resumed),name.c_str());
    }
};
}
bool WindowsServices::resident_block_service(GuestState& state,GuestMemory& memory,std::span<GuestState* const> active,GuestState*& replacement) {
    static const bool trace_block=std::getenv("X64ARM_TRACE_BLOCK_SLOT")!=nullptr;
    if(trace_block){
        static BlockSlotTrace trace;
        const auto* descriptor=detail::runtime_stub_descriptor(stub_base_,state.rip);
        const bool current=resident_context_key(state)==threads_.current;
        int outcome=2;
        // x64 在交出狀態時先讀取 DWORD，換手後 RCX 可能已是另一位客體的值。x86 不額外讀取客體堆疊。
        std::string_view name=descriptor?descriptor->symbol:std::string_view{};
        if(!x86_ && name=="Sleep")name=static_cast<std::uint32_t>(state.reg(Gpr::Rcx))?"Sleep(n)":"Sleep(0)";
        struct Record {BlockSlotTrace& trace;std::string_view name;const int& outcome;bool current;
            ~Record(){if(!name.empty())trace.record(name,outcome,current);}} record{trace,name,outcome,current};
        const bool swapped=resident_block_service_impl(state,memory,active,replacement,&outcome);
        if(swapped && outcome==2)outcome=0;
        return swapped;
    }
    return resident_block_service_impl(state,memory,active,replacement,nullptr);
}
// 僅從 x64 的同步狀態寫鎖內呼叫。完整檢查交接條件，不修改等待者或客體記憶體。
std::optional<std::uint64_t> WindowsServices::resident_condition_target(GuestMemory& memory,const GuestState& state,
        const GuestThread& thread,std::span<GuestState* const> active,std::uint64_t condition) {
    // 只有在可以交付到通知者的處理器時才提前授鎖。多位等待者交回完整排程，
    // 避免拆開廣播，或跳過 WakeConditionVariable 原本會選到的第一位。
    std::optional<std::uint64_t> target_id;
    {
        std::unique_lock<std::mutex> lock;
        for(const auto& [id,other]:resident_thread_index(lock).live){
            const auto& wait=other->wait;
            if(other->status!=ThreadStatus::Waiting || wait.kind!=ThreadWaitKind::Condition ||
               wait.handles.size()!=2 || wait.handles[0]!=condition)continue;
            if(target_id || wait.signaled || other->suspended || id==threads_.current)return std::nullopt;
            target_id=id;
        }
    }
    if(!target_id)return std::nullopt;
    auto& target=threads_.items.at(*target_id);
    // 排除其他槽與尚未提交的搶占，才可讀取等待者的暫存器。以成功喚醒後的優先序判斷。
    if(state.processor_id>=64 || !(target.affinity&(UINT64_C(1)<<state.processor_id)) ||
       std::find(active.begin(),active.end(),&target.context)!=active.end() ||
       &target.context==resident_preempt_pending_ || target.context.pending_cpu_trap ||
       resident_service_requests_.contains(*target_id) ||
       target.effective_priority(runtime_.process_priority_class,runtime_.process_background,
                                 target.boost_after_wake(runtime_.priority_boost_disabled))<
       thread.effective_priority(runtime_.process_priority_class,runtime_.process_background))return std::nullopt;
    auto& wait=target.wait;
    const auto address=wait.handles[1];
    try{
        memory.check(GuestAddress{condition},8U,Access::Write);
        const unsigned bytes=wait.critical?40U:8U;
        memory.check(GuestAddress{address},bytes,Access::Write);
        if(memory.is_copy_on_write(GuestAddress{address}) || memory.is_copy_on_write(GuestAddress{address+bytes-1}))return std::nullopt;
        if(wait.critical && !runtime_.critical_sections.contains(address))return std::nullopt;
        (void)WindowsCall(target.context,memory,0); // 與 complete_call 相同的返回框架檢查。
        const GuestAddress next{memory.load(GuestAddress{target.context.reg(Gpr::Rsp)},64)};
        if(!slot_entry_eligible(*this,next))return std::nullopt;
    }catch(const MemoryFault&){return std::nullopt;}catch(const HostCallFault&){return std::nullopt;}
    return target_id;
}
// 等待者停駐在自己的 slot 上時，通知後由核心原地續跑（wake_parked），不需要全停重選集合，也沒有把鎖交給不在 vCPU 上的執行緒而形成
// 護送的問題。選擇順序與 WakeConditionVariable 完整路徑相同：單一喚醒取最先睡眠者。通知對象不在 slot 上時不改任何狀態，
// 交回原本的換手或全停路徑。條件變數字組不可寫同樣交回完整路徑回報。
bool WindowsServices::resident_notify_parked_condition(GuestMemory& memory,std::span<GuestState* const> active,std::uint64_t condition,bool all) {
    std::vector<GuestThread*> targets;
    {
        std::unique_lock<std::mutex> lock;
        for(const auto& [id,entry]:resident_thread_index(lock).live){
            auto* other=const_cast<GuestThread*>(entry);
            const auto& wait=other->wait;
            if(other->status!=ThreadStatus::Waiting || wait.kind!=ThreadWaitKind::Condition || wait.handles.size()!=2 ||
               wait.handles[0]!=condition || wait.signaled)continue;
            if(other->suspended)return false;
            if(all || targets.empty())targets.push_back(other);
            else if(lock_wait_fifo() && wait.order<targets.front()->wait.order)targets.front()=other;
        }
    }
    for(const auto* target:targets){
        const bool parked=target==&threads_.items.at(threads_.current)?resident_current_parked_:
            std::find(active.begin(),active.end(),&target->context)!=active.end();
        if(!parked)return false;
    }
    try{memory.check(GuestAddress{condition},x86_?4U:8U,Access::Write);}catch(const MemoryFault&){return false;}
    if(targets.empty())return true;
    if(lock_wait_fifo())std::stable_sort(targets.begin(),targets.end(),[](const auto* left,const auto* right){return left->wait.order<right->wait.order;});
    for(auto* target:targets){
        signal_condition(target->wait);
        if(lock_wait_fifo())target->wait.order=++object_wait_order_; // 醒來後排到該鎖的隊尾。
    }
    (void)resolve_thread_waits(memory,ThreadWakeScope::Condition,condition);
    return true;
}
bool WindowsServices::resident_block_service_impl(GuestState& state,GuestMemory& memory,std::span<GuestState* const> active,GuestState*& replacement,int* outcome) {
    // 不論是否提早交回完整路徑都先消耗；回 false 時 SetEvent 由完整路徑完成一次。
    const bool handoff_requested=std::exchange(mutex_wake_handoff_,nullptr)==&state;
    static const bool enabled=[] {const auto* value=std::getenv("X64ARM_RESIDENT_BLOCK_SLOT");return !value || std::string_view(value)!="0";}();
    if(!enabled || (x86_ && !x86_resident_slot_mode()) || !runtime_.host_clock || !trace_services_.empty() || startup_profile::enabled() || debugger_stopped() || threads_.yield)return false;
    if(state.rip==callback_return_)return (!x86_ || x86_resident_slot_enabled()) && resident_registered_return(state,memory,active,replacement,outcome);
    const auto* descriptor=detail::runtime_stub_descriptor(stub_base_,state.rip);
    if(!descriptor || descriptor->family!="kernel32.dll")return false;
    const auto symbol=descriptor->symbol;
    if(threadpool_ && symbol.starts_with("WaitForThreadpool"))return (!x86_ || x86_resident_slot_enabled()) && resident_threadpool_wait(state,memory,active,replacement,outcome);
    const bool wait_service=symbol=="WaitForSingleObject" || symbol=="WaitForSingleObjectEx" ||
        symbol=="WaitForMultipleObjects" || symbol=="WaitForMultipleObjectsEx";
    // SleepConditionVariableSRW 同樣登記等待後換手（電馭判客 Benchmark 每秒數百次原本全停）；X64ARM_RESIDENT_BLOCK_CONDITION=0 交回全停。
    static const bool block_condition=[] {const auto* value=std::getenv("X64ARM_RESIDENT_BLOCK_CONDITION");return !value || std::string_view(value)!="0";}();
    const bool condition_service=block_condition && symbol=="SleepConditionVariableSRW";
    // SleepConditionVariableCS 比照辦理（X64ARM_RESIDENT_BLOCK_CONDITION_CS=0 交回全停）：工作系統以臨界區段＋條件變數等工作完成的程式
    //（Detroit: Become Human 每秒約 900 次）原本每次全停。
    static const bool block_condition_cs=[] {const auto* value=std::getenv("X64ARM_RESIDENT_BLOCK_CONDITION_CS");return !value || std::string_view(value)!="0";}();
    const bool condition_cs_service=block_condition && block_condition_cs && symbol=="SleepConditionVariableCS";
    // 僅有一個同伴時全停成本較小，直接換手反而增加逾時輪替。以本批實際槽數決定，0／1 供對照。
    static const auto handoff=[] {
        const auto* value=std::getenv("X64ARM_RESIDENT_CONDITION_HANDOFF");
        return value?std::optional<bool>{*value=='1'}:std::nullopt;
    }();
    const bool condition_notify=symbol=="WakeConditionVariable" || symbol=="WakeAllConditionVariable";
    const bool condition_wake=!x86_ && condition_notify && handoff.value_or(active.size()>2);
    // 等待者停駐在 slot 上時就地通知（見 resident_notify_parked_condition）。原本每次全停：Geekbench Text Processing 4 vCPU 每輪約 670 次。
    // X64ARM_RESIDENT_NOTIFY_PARKED=0 恢復全停。
    static const bool notify_parked=[] {const auto* value=std::getenv("X64ARM_RESIDENT_NOTIFY_PARKED");return !value || std::string_view(value)!="0";}();
    const bool parked_wake=notify_parked && condition_notify && (!x86_ || x86_resident_slot_enabled());
    // 本地路徑判定持互斥鎖的 SetEvent 會喚醒等待者：比照 Windows 喚醒加權把這個 vCPU 交給被喚醒者（見本地路徑註解）。
    const bool signal_handoff=handoff_requested && symbol=="SetEvent";
    // SRW 取得競爭與 WaitOnAddress：與臨界區段相同登記等待後把 vCPU 交給替換者（Slim／Address 不停駐，沒有替換者仍走全停）。
    // 原本每次全停。全停兼任排程點、SRW 交接所有權會形成護送，《古墓奇兵：暗影》2 vCPU 對照偏負：預設關閉，X64ARM_RESIDENT_BLOCK_SLIM=1 開啟。
    // 不交接的重試語義（srw_retry_waits）下沒有護送，SRW 預設也走單槽換手；WaitOnAddress 仍須明確開啟。
    static const bool block_slim_explicit=[] {const auto* value=std::getenv("X64ARM_RESIDENT_BLOCK_SLIM");return value && std::string_view(value)=="1";}();
    static const bool block_slim=[] {const auto* value=std::getenv("X64ARM_RESIDENT_BLOCK_SLIM");return value?std::string_view(value)=="1":srw_retry_waits();}();
    const bool slim_service=block_slim && (symbol=="AcquireSRWLockExclusive" || symbol=="AcquireSRWLockShared");
    const bool address_service=(block_slim_explicit || detail::resident_address_parking()) && symbol=="WaitOnAddress";
    // GetQueuedCompletionStatus：有封包就當場取走，沒有就登記完成埠等待後換手或停駐，不必全停。Chromium 的 IO 執行緒每次事件迴圈
    // 都先以逾時 0 查詢、再無限等待；Steam 商店頁捲動時網頁程序約 13 秒有 1.75 萬次，每次全停約 24 µs，主執行緒跟著停下。
    // X64ARM_RESIDENT_BLOCK_COMPLETION=0 恢復全停。
    static const bool block_completion=[] {const auto* value=std::getenv("X64ARM_RESIDENT_BLOCK_COMPLETION");return !value || std::string_view(value)!="0";}();
    const bool completion_extended=symbol=="GetQueuedCompletionStatusEx";
    const bool completion_service=block_completion && (completion_extended || symbol=="GetQueuedCompletionStatus");
    if(!wait_service && !condition_service && !condition_cs_service && !condition_wake && !parked_wake && !signal_handoff && !slim_service && !address_service && !completion_service &&
       symbol!="Sleep" && symbol!="SleepEx" && symbol!="SwitchToThread" && symbol!="EnterCriticalSection")return false;
    const auto key=resident_context_key(state);
    const auto found=threads_.items.find(key);
    // slot 0 的目前客體活體狀態在協調者的 GuestState；換手時以 switch_resident_current 保存／載入（與 schedule 相同），
    // 其他 slot 的 context 就是 GuestThread::context。X64ARM_RESIDENT_BLOCK_CURRENT=0 讓 slot 0 交回全停路徑。
    static const bool block_current=[] {const auto* value=std::getenv("X64ARM_RESIDENT_BLOCK_CURRENT");return !value || std::string_view(value)!="0";}();
    const bool current=key==threads_.current;
    if(found==threads_.items.end() || found->second.teb!=(x86_?state.fs_base:state.gs_base) || (current?!block_current:&found->second.context!=&state))return false;
    auto& thread=found->second;
    if(thread.status!=ThreadStatus::Runnable || thread.suspended)return false;
    // 目前客體的回呼框架在 runtime_.callbacks（schedule 換出時才存回 GuestThread）。
    const auto& callbacks=current?runtime_.callbacks:thread.callbacks;
    if(!callbacks.empty() && callbacks.back().continuation==Continuation::NativeOperation)return false;
    // 讓出不改變其他執行緒的就緒狀態。先挑選已離開 slot 的候選，縮短一般讀者不能進入的時間。
    // x64 的時間參數已在交回的暫存器內。x86 需讀堆疊、SetEvent 要先喚醒，仍於鎖內選人。
    const auto select_replacement=[&]{return select_resident_replacement(active,state.processor_id,key);};
    const bool plain_yield=symbol=="SwitchToThread" ||
        (!x86_ && (symbol=="Sleep" || symbol=="SleepEx") && !static_cast<std::uint32_t>(state.reg(Gpr::Rcx)));
    auto* const yield_target=plain_yield?select_replacement():nullptr;
    // worker 單純讓出時，原槽已交回、候選尚未取得槽。只改本槽暫存器和協調者的派送欄位，
    // active 指標由 resident_commit_slot 另行發布。與 worker 的本地讓出相同，不必每次都重寫共用時間頁。
    // 宿主時鐘快照只在同一 TickCount 內沿用最多 100 µs。需要更新時間頁、切換目前客體、
    // 清除待辦或停駐時仍要排空一般讀者。x86 保留原有堆疊取參路徑。
    static const bool shared_yield=[] {const auto* value=std::getenv("X64ARM_SHARED_SLOT_YIELD");return !value || *value!='0';}();
    auto& mapping=detail::parallel_mapping_mutex();
    std::shared_lock read_guard{mapping,std::defer_lock};
    std::optional<detail::ParallelMappingLock::StateWriter> write_guard;
    if(shared_yield && plain_yield && !x86_ && !current && !runtime_.lowio_standard_dirty && !resident_service_requests_.contains(key)){
        const auto now=detail::monotonic_ticks();
        if(now-runtime_.clock_ticks<1000 && now/X64ARM_KERNEL_TICK_INCREMENT==shared_user_tick_)read_guard.lock();
    }
    // 完成埠沒有封包時先走一次等待解析（鎖外預檢，有可推進的管道 I/O 才取鎖）：登記等待前已到達的資料與完整路徑相同會先投遞。
    if(completion_service && !x86_)
        if(const auto port=runtime_.completion_ports.find(state.reg(Gpr::Rcx));port!=runtime_.completion_ports.end() && port->second.packets.empty())
            (void)resident_resolve_waits(memory);
    // Ex 與沒有客體常式時由 provider 直接寫呼叫端的輸出緩衝，要取完整寫鎖；其餘只改本槽暫存器與排程狀態。
    if(!read_guard.owns_lock())write_guard.emplace(mapping,completion_service && (completion_extended || !guest_io_completion_.value));
    const WindowsCall arg(state,memory,*descriptor);
    // 客體指標寬度：SRW／條件變數字組、handle 陣列元素與返回位址（x86 為 4 位元組）。
    const std::uint8_t pointer_bits=x86_?32:64;const unsigned pointer_bytes=x86_?4U:8U;
    if(write_guard)retired(memory,0);
    if(parked_wake && resident_notify_parked_condition(memory,active,arg(0),symbol=="WakeAllConditionVariable")){
        // 通知者繼續持有 vCPU；仍持有鎖時，被通知者在釋放時由等待解析取得，醒來的 slot 由核心在下一輪續跑。
        arg.return_to(state,0);++state.tsc;state.rep_compare={};
        resident_service_requests_.erase(key);replacement=&state;return true;
    }
    if(condition_notify && !condition_wake)return false;
    if(condition_wake){
        const auto condition=arg(0);
        const auto target_id=resident_condition_target(memory,state,thread,active,condition);
        if(!target_id)return false;
        auto& target=threads_.items.at(*target_id);
        // 和完整路徑共用重新取鎖、優先序提升及完成等待的操作。從通知開始不可再拒絕或重播。
        signal_condition(target.wait);
        (void)resolve_thread_waits(memory,ThreadWakeScope::Condition,condition,target_id);
        arg.return_to(state,0);++state.tsc;state.rep_compare={};
        resident_service_requests_.erase(key);
        replacement=&state;
        // 通知者可能仍持有鎖，此時讓它繼續執行，釋放時才由原本的等待解析取得鎖。
        if(target.status==ThreadStatus::Runnable){
            thread.parallel_slice_deadline=0;
            if(current)switch_resident_current(state,memory,*target_id);
            else replacement=&target.context;
        }else if(outcome)*outcome=4;
        return true;
    }
    // 讓出（Sleep(0)、SleepEx(0)、SwitchToThread）：呼叫立即完成、執行緒保持 Runnable，只把這個 slot 交給下一個
    // 可執行者；沒有可替換者時以自身續跑（SwitchToThread 回傳 0）。Windows Vista 起 Sleep(0) 讓給任何就緒執行緒。
    // alertable SleepEx 有待處理 APC 時交回完整路徑。X64ARM_RESIDENT_YIELD_SLOT=0 恢復全停。
    // 對 NULL handle 等待：立即失敗，但客體多半在迴圈裡等別的執行緒，順便把 vCPU 讓給可執行者（見 parallel_null_wait_service）。
    static const bool null_wait_yield=[] {const auto* value=std::getenv("X64ARM_PARALLEL_NULL_WAIT");return !value || std::string_view(value)!="0";}();
    const bool null_wait=null_wait_yield && symbol=="WaitForSingleObject" && !arg(0);
    // NULL handle 的自旋等待停駐：同一執行緒 2 ms 內又在有人等 vCPU 時對 NULL 等待，代表它在工作佇列裡空轉（例如建立失敗的 semaphore），
    // 只讓出 vCPU 仍是可執行者，很快又排回來空轉，與真正做事的執行緒輪流佔用 vCPU。改為以 Sleep 類等待停駐最多 X64ARM_PARALLEL_NULL_WAIT_PARK_US
    //（預設 200 µs），期間 ReleaseSemaphore(NULL, n) 喚醒 n 位（等同那個 semaphore 本來的作用）；結果仍是 WAIT_FAILED／ERROR_INVALID_HANDLE，
    // Windows 不保證這個失敗多快返回。單次的錯誤路徑照常立即失敗。X64ARM_PARALLEL_NULL_WAIT_PARK=0 關閉。
    static const bool null_park_enabled=[] {const auto* value=std::getenv("X64ARM_PARALLEL_NULL_WAIT_PARK");return !value || std::string_view(value)!="0";}();
    static const std::uint64_t null_park_ticks=[] {const auto* value=std::getenv("X64ARM_PARALLEL_NULL_WAIT_PARK_US");
        return value && *value?std::max<std::uint64_t>(1,std::strtoull(value,nullptr,10))*10:UINT64_C(2000);}();
    const auto null_now=null_wait?detail::monotonic_ticks():0;
    const bool null_park=null_wait && null_park_enabled && !x86_ && thread.null_wait_ticks && null_now-thread.null_wait_ticks<UINT64_C(20000);
    if(null_wait)thread.null_wait_ticks=null_now;
    // 重複讓出仍保持就緒，讓新工作可立即取用這些執行緒。舊停駐策略會把同一批 worker 一起移出
    // 就緒集合，直到計時器到期才逐一搶占。X64ARM_PARALLEL_SLEEP0_PARK=1 保留舊行為供對照。
    static const bool sleep0_park_enabled=[] {const auto* value=std::getenv("X64ARM_PARALLEL_SLEEP0_PARK");return value && *value=='1';}();
    static const std::uint64_t sleep0_park_ticks=[] {const auto* value=std::getenv("X64ARM_PARALLEL_SLEEP0_PARK_US");
        return value && *value?std::max<std::uint64_t>(1,std::strtoull(value,nullptr,10))*10:UINT64_C(2000);}();
    const bool sleep_zero=(symbol=="Sleep" || (symbol=="SleepEx" && !static_cast<std::uint32_t>(arg(1)))) &&
        !static_cast<std::uint32_t>(arg(0));
    bool sleep0_park=false;
    if(sleep_zero){
        const auto now=detail::monotonic_ticks();
        thread.sleep_zero_streak=thread.sleep_zero_ticks && now-thread.sleep_zero_ticks<UINT64_C(2000)?std::min<std::uint32_t>(thread.sleep_zero_streak+1,1U<<20):0U;
        thread.sleep_zero_ticks=now;
        sleep0_park=sleep0_park_enabled && thread.sleep_zero_streak>=16 && sleep_zero_last_thread_ && sleep_zero_last_thread_!=key &&
            now-sleep_zero_last_ticks_<UINT64_C(1000) && resident_block_parking() && resident_parkable(ThreadWaitKind::Sleep);
        if(sleep0_park_enabled){sleep_zero_last_ticks_=now;sleep_zero_last_thread_=key;}
    }
    const bool yield=!sleep0_park && (signal_handoff || (null_wait && !null_park) || symbol=="SwitchToThread" || ((symbol=="Sleep" || symbol=="SleepEx") && !static_cast<std::uint32_t>(arg(0))));
    // x86 只開讓出（X64ARM_X86_RESIDENT_SLOT=yield）：事件交接、NULL 等待與各種阻塞仍交回全停。
    if(x86_ && !x86_resident_slot_enabled() && (!yield || signal_handoff || null_wait))return false;
    if(yield){
        static const bool yield_slot=[] {const auto* value=std::getenv("X64ARM_RESIDENT_YIELD_SLOT");return !value || std::string_view(value)!="0";}();
        // 可警示 SleepEx 有 APC 或待處理的警示時交回完整路徑（派送 APC、消耗警示）。
        if(!yield_slot || (symbol=="SleepEx" && static_cast<std::uint32_t>(arg(1)) &&
           (!thread.apcs.empty() || (!alerted_threads_.empty() && alerted_threads_.contains(key)))))return false;
        bool woke=true;
        if(signal_handoff){
            const auto event=runtime_.wait_objects.find(arg(0));
            if(event==runtime_.wait_objects.end() || event->second.shared_event || !(event->second.access&2U) ||
               (event->second.kind!=WaitObject::Kind::Event && event->second.kind!=WaitObject::Kind::MemoryResource))return false;
            event->second.set_signal(true);
            trace_event_operation('S',arg(0),key,memory.load(GuestAddress{state.reg(Gpr::Rsp)},pointer_bits));
            woke=resolve_thread_waits(memory,ThreadWakeScope::Objects);
        }
        auto* best=plain_yield?yield_target:(woke?select_replacement():nullptr);
        // Windows 的喚醒加權只在被喚醒者優先序不低於執行中執行緒時才搶占；Sleep(0) 讓出後呼叫者仍就緒，
        // 排程器不會改選優先序較低者（與 worker 端判斷相同，X64ARM_PARALLEL_SLEEP_ZERO_PRIORITY=0 恢復不分優先序）。
        static const bool sleep_by_priority=[] {const auto* value=std::getenv("X64ARM_PARALLEL_SLEEP_ZERO_PRIORITY");return !value || std::string_view(value)!="0";}();
        if((signal_handoff || (sleep_by_priority && symbol!="SwitchToThread" && !null_wait)) && best &&
           best->effective_priority(runtime_.process_priority_class,runtime_.process_background)<
           thread.effective_priority(runtime_.process_priority_class,runtime_.process_background))best=nullptr;
        // 連續 Sleep(0) 都選不到可換手的對象（候選停在服務入口、有待辦服務等，只有完整排程能讓它前進），但確實有可執行的執行緒
        // 沒排上 vCPU：原地續跑會讓呼叫者以每秒數十萬次經協調者空轉，而那些執行緒永遠等不到排程點（FINAL FANTASY XIII 的間歇性
        // 長停頓：畫面停住、Sleep 每秒約 22 萬次）。尚未改動任何狀態，交回完整路徑由 schedule 重新分配。X64ARM_PARALLEL_SLEEP0_STARVE=0 關閉。
        static const bool sleep0_starve=[] {const auto* value=std::getenv("X64ARM_PARALLEL_SLEEP0_STARVE");return !value || std::string_view(value)!="0";}();
        // 成功讓出已經有進展，不能讓下一次候選恰好被別槽選走就觸發全停。
        // 舊停駐策略另依連續呼叫次數決定停駐，保留其原計數方式供對照。
        if(sleep_zero && best && !sleep0_park_enabled)thread.sleep_zero_streak=0;
        if(sleep0_starve && !best && sleep_zero && thread.sleep_zero_streak>=16){
            for(const auto& [id,other]:live_items()){
                if(id==key || id==threads_.current || other.status!=ThreadStatus::Runnable || other.suspended)continue;
                if(std::find(active.begin(),active.end(),&other.context)!=active.end())continue;
                thread.sleep_zero_streak=0;return false;
            }
        }
        if(null_wait){memory.store(GuestAddress{x86_?state.fs_base+0x34:state.gs_base+0x68},32,6);if(current)last_error_=6;}
        arg.return_to(state,null_wait?0xffffffffU:signal_handoff?1U:symbol=="SwitchToThread"?(best?1U:0U):0U);
        ++state.tsc;state.rep_compare={};
        if(write_guard)resident_service_requests_.erase(key);
        thread.parallel_slice_deadline=0;
        if(!best && outcome)*outcome=5;
        if(best && current){switch_resident_current(state,memory,resident_context_key(best->context));replacement=&state;return true;}
        if(best){mark_dispatched(*best,detail::monotonic_ticks(),"swap");trace_event_operation('D',state.processor_id,resident_context_key(best->context),best->context.rip.value);}
        replacement=best?&best->context:&state;
        return true;
    }
    if(read_guard.owns_lock()){
        // Sleep(0) 連續讓出改為停駐。此時尚未發布等待，也未借用物件表或客體指標。
        read_guard.unlock();
        write_guard.emplace(mapping);
        retired(memory,0);
    }
    ThreadWait wait;
    // 條件變數睡眠要先釋放 SRW：確定可換手（或停駐）後才寫入字組，寫入失敗時尚未改任何狀態。
    // wake 表示釋放前已有宿主等待者（bit1）：登記完條件等待後在同一獨占鎖下解析 Slim 等待，把鎖交給它們（完整路徑由 schedule 的解析完成）。
    struct {std::uint64_t address{},expected{},next{};bool pending{},wake{};} srw_release;
    std::uint64_t critical_release_pending=0; // SleepConditionVariableCS：確定換手後要釋放的臨界區段位址。
    // SRW 取得：字組編碼與完整路徑相同（bit0 獨占、bit1 宿主等待者、bit2 起共用持有數）。可取得就立即以 CAS 取得並完成呼叫；
    // 否則以 CAS 設 bit1 後登記 Slim 等待（持有者之後的釋放一律進宿主喚醒，見 provider 的 Release 分支）。
    // 回傳 0 已取得、1 已排隊（bit1 已設）、2 不可取得且未排隊、3 共用持有數溢位（交回完整路徑回報）。
    const auto slim_step=[&](std::uint64_t address,bool shared,bool queue)->int{
        auto value=memory.load(GuestAddress{address},pointer_bits);
        for(;;){
            // 鎖由共用持有且已有獨占等待者時，共用取得者排隊（RtlAcquireSRWLockShared 的 Waiting 規則），寫者才不會餓死。
            const bool free=!(value&1U) && (shared?!((value&2U) && (value>>2) && slim_writer_waiting(address)):!(value>>2));
            std::uint64_t next=0;
            if(free){
                if(shared && (value>>2)==(x86_?UINT64_C(0x3fffffff):UINT64_C(0x3fffffffffffffff)))return 3;
                next=shared?value+4:value|1U;
            }else if(!queue)return 2;
            else if(value&2U)return 1;
            else next=value|2U;
            const auto seen=memory.atomic_rmw(GuestAddress{address},pointer_bits,GuestMemory::AtomicRmw::CompareExchange,next,value);
            if(seen==value){
                if(free && !shared)detail::srw_word::note_held(memory,thread.teb,address,x86_);
                detail::record_srw(free?detail::SrwEvent::HostAcquire:detail::SrwEvent::HostQueue);return free?0:1;}
            value=seen;
        }
    };
    // 呼叫已在此完成（取得 SRW、位址值已不同）：不換手，這個 slot 以自身續跑。
    const auto complete_here=[&](std::uint64_t value){
        arg.return_to(state,value);++state.tsc;state.rep_compare={};
        resident_service_requests_.erase(key);replacement=&state;return true;
    };
    struct {std::uint64_t address{};bool shared{},pending{};} slim_queue;
    if(null_park){
        // 結果已確定：LastError 先寫好，等待完成時回 WAIT_FAILED（見 resolve_thread_waits 的 null_wait）。
        wait.kind=ThreadWaitKind::Sleep;wait.null_wait=true;wait.deadline=runtime_.clock_ticks+null_park_ticks;
        memory.store(GuestAddress{state.gs_base+0x68},32,6);if(current)last_error_=6;
    }else if(sleep0_park){
        wait.kind=ThreadWaitKind::Sleep;wait.deadline=runtime_.clock_ticks+sleep0_park_ticks;
    }else if(condition_service){
        // 與完整路徑相同：釋放 SRW（共用模式減一個持有者、獨占清 bit0）後登記 Condition 等待，喚醒時由等待解析重新取得。
        // 旗標非法、逾時 0、未持有或記憶體不可寫，交回完整路徑。
        const auto condition=arg(0),address=arg(1);const auto flags=static_cast<std::uint32_t>(arg(3)),timeout=static_cast<std::uint32_t>(arg(2));
        if((flags&~1U) || !timeout)return false;
        try{memory.check(GuestAddress{condition},pointer_bytes,Access::Write);memory.check(GuestAddress{address},pointer_bytes,Access::Write);}catch(...){return false;}
        const bool shared=flags&1U;const auto word=memory.load(GuestAddress{address},pointer_bits);
        if(!(word&1U) && !(word>>2))return false;
        // 模式與實際持有不符時依實際持有釋放（與完整路徑及 Windows 相同），醒來仍依旗標的模式重新取得。
        const bool release_reader=!(word&1U); // 未獨占即為共用持有（上方已排除未持有）
        // 字組有宿主等待者（bit1）：未開啟 X64ARM_RESIDENT_BLOCK_SLIM 時沿用舊行為交回完整路徑。
        if((word&2U) && !block_slim)return false;
        wait.kind=ThreadWaitKind::Condition;wait.handles={condition,address};wait.shared=shared;wait.critical=false;
        wait.deadline=timeout==UINT32_MAX?UINT64_MAX:runtime_.clock_ticks+std::uint64_t{timeout}*10000;
        srw_release={address,word,release_reader?word-4:word&~UINT64_C(1),true,(word&2U)!=0};
    }else if(condition_cs_service){
        // 與完整路徑相同的前提：臨界區段已登記、由本執行緒持有且只取得一次；逾時 0、未持有（完整路徑另有略過釋放的相容行為）或
        // 記憶體不可寫都交回完整路徑。確定可換手或停駐後才釋放（見下方 critical_release_pending），釋放與登記等待之間沒有客體排程切點。
        const auto condition=arg(0),address=arg(1);const auto timeout=static_cast<std::uint32_t>(arg(2));
        if(!timeout)return false;
        try{memory.check(GuestAddress{condition},pointer_bytes,Access::Write);memory.check(GuestAddress{address},x86_?24:40,Access::Write);}catch(...){return false;}
        const auto section=runtime_.critical_sections.find(address);
        if(section==runtime_.critical_sections.end() || !critical_owned_by(memory,address,section->second,key) ||
           critical_recursion(memory,address,section->second)!=1)return false;
        wait.kind=ThreadWaitKind::Condition;wait.handles={condition,address};wait.shared=false;wait.critical=true;
        wait.deadline=timeout==UINT32_MAX?UINT64_MAX:runtime_.clock_ticks+std::uint64_t{timeout}*10000;
        critical_release_pending=address;
    }else if(slim_service){
        const auto address=arg(0);const bool shared=symbol.ends_with("Shared");
        try{memory.check(GuestAddress{address},pointer_bytes,Access::Write);}catch(...){return false;}
        detail::srw_retry_attempted(x86_?state.fs_base:state.gs_base,address);
        const auto step=slim_step(address,shared,false);
        if(step==0)return complete_here(0);
        if(step==3)return false;
        wait.kind=ThreadWaitKind::Slim;wait.handles={address};wait.shared=shared;wait.deadline=UINT64_MAX;
        slim_queue={address,shared,true};
    }else if(address_service){
        // WaitOnAddress：值不同立即成功；相同時登記位址等待。比對、登記與 worker 端 WakeByAddress 的「有沒有等待者」判斷由獨占映射鎖串行，
        // 不會漏掉喚醒。逾時 0 與參數錯誤交回完整路徑。
        const auto address=arg(0),compare=arg(1),size=arg(2);const auto timeout=static_cast<std::uint32_t>(arg(3));
        if((size!=1 && size!=2 && size!=4 && size!=8) || !timeout)return false;
        const auto width=static_cast<std::uint8_t>(size*8);std::uint64_t current_value=0,compare_value=0;
        try{memory.check(GuestAddress{address},size,Access::Read);memory.check(GuestAddress{compare},size,Access::Read);
            current_value=memory.load(GuestAddress{address},width);compare_value=memory.load(GuestAddress{compare},width);}catch(...){return false;}
        if(current_value!=compare_value)return complete_here(1);
        wait.kind=ThreadWaitKind::Address;wait.handles={address};
        wait.deadline=timeout==UINT32_MAX?UINT64_MAX:runtime_.clock_ticks+std::uint64_t{timeout}*10000;
    }else if(completion_service){
        const auto handle=arg(0);const auto timeout=static_cast<std::uint32_t>(arg(4));const auto count=static_cast<std::uint32_t>(arg(2));
        const auto port=runtime_.completion_ports.find(handle);
        // 錯誤回報、可警示等待與埠上已有等待者（封包先給先到的等待者）都交回完整路徑。
        if(port==runtime_.completion_ports.end() || !(port->second.access&2U) || !arg(1) || !arg(2) || !arg(3) ||
           (completion_extended && (!count || count>65536 || static_cast<std::uint32_t>(arg(5)))))return false;
        try{
            memory.check(GuestAddress{arg(1)},completion_extended?std::uint64_t{count}*4*pointer_bytes:4,Access::Write);
            if(!completion_extended)memory.check(GuestAddress{arg(2)},pointer_bytes,Access::Write);
            memory.check(GuestAddress{arg(3)},completion_extended?4:pointer_bytes,Access::Write);
        }catch(...){return false;}
        const bool empty=port->second.packets.empty();
        if(!empty || !timeout){
            for(const auto& [id,other]:live_items()){
                (void)id;if(other.status==ThreadStatus::Waiting && other.wait.kind==ThreadWaitKind::Completion && !other.wait.handles.empty() && other.wait.handles[0]==handle)return false;}
            if(empty){
                // 逾時 0 的空查詢本來就可能早於非同步 I/O 完成。連續空查而從不等待的客體沒有其他排程點，
                // 距上次完整輪詢超過 2 ms 時交回完整路徑，外部完成（檔案、網路）的投遞延遲因此有上限。
                if(thread.completion_poll_streak<UINT32_MAX)++thread.completion_poll_streak;
                if(thread.completion_poll_streak>4 && detail::monotonic_ticks()-resident_full_poll_ticks_>=UINT64_C(20000))return false;
            }else thread.completion_poll_streak=0;
            const auto entry=state;CompletionResult completion;
            try{completion=poll_completion(state,memory,handle,completion_extended,!timeout);}catch(...){state=entry;return false;}
            if(!completion.ready){state=entry;return false;}
            if(completion.error){memory.store(GuestAddress{x86_?state.fs_base+0x34:state.gs_base+0x68},32,completion.error);if(current)last_error_=completion.error;}
            ++io_wait_stats_.immediate;
            if(!completion.guest_return)arg.return_to(state,completion.value);
            ++state.tsc;state.rep_compare={};resident_service_requests_.erase(key);replacement=&state;return true;
        }
        thread.completion_poll_streak=0;
        wait.kind=ThreadWaitKind::Completion;wait.handles={handle};wait.all=completion_extended;
        wait.deadline=timeout==UINT32_MAX?UINT64_MAX:runtime_.clock_ticks+std::uint64_t{timeout}*10000;
    }else if(symbol=="EnterCriticalSection"){
        // 臨界區段競爭：與 provider 相同地以 Critical 等待阻塞（擁有者釋放時由等待解析直接取得並完成呼叫）。
        // 無競爭、遞迴或 loader lock 交回一般路徑。
        const auto address=arg(0);
        detail::srw_retry_attempted(x86_?state.fs_base:state.gs_base,address);
        if(address==peb_base_.value+0x800)return false;
        const auto section=runtime_.critical_sections.find(address);
        // 由其他執行緒持有才阻塞；客體字組協定下同時設等待者位元，持有者的釋放會進宿主喚醒。
        if(section==runtime_.critical_sections.end())return false;
        if(!critical_wait_needed(memory,address,section->second,key)){
            // 協調者處理時鎖已釋放（或是自己持有的遞迴）：與完整路徑相同當場取得並完成呼叫，不為此全停。
            //《古墓奇兵：暗影》中畫質 4 vCPU Benchmark 中段 EnterCriticalSection 每秒約 820 次全停，其他 slot 損失約 8%。
            // X64ARM_RESIDENT_CRITICAL_ACQUIRE=0 交回原本的全停路徑。
            static const bool acquire_free=[] {const auto* value=std::getenv("X64ARM_RESIDENT_CRITICAL_ACQUIRE");return !value || std::string_view(value)!="0";}();
            if(!acquire_free)return false;
            bool acquired=false;
            try{acquired=critical_acquire(memory,address,section->second,key,false);}catch(...){return false;} // 遞迴過深等錯誤由完整路徑回報。
            return acquired?complete_here(0):false;
        }
        wait.kind=critical_retry_waits()?ThreadWaitKind::CriticalRetry:ThreadWaitKind::Critical;wait.handles={address};
        if(critical_retry_waits())wait.order=++object_wait_order_;
    }else if(wait_service){
        const bool multiple=symbol.find("Multiple")!=std::string_view::npos;
        const auto count=multiple?static_cast<std::uint32_t>(arg(0)):1U,timeout=static_cast<std::uint32_t>(arg(multiple?3:1));
        if(!timeout || !count || count>64)return false; // 逾時 0 由同步家族本地路徑處理；錯誤回報走完整路徑。
        wait.all=multiple && static_cast<std::uint32_t>(arg(2));
        wait.alertable=symbol.ends_with("Ex") && static_cast<std::uint32_t>(arg(multiple?4:2));
        wait.deadline=timeout==UINT32_MAX?UINT64_MAX:runtime_.clock_ticks+std::uint64_t{timeout}*10000;
        wait.handles.reserve(count);
        for(unsigned i=0;i<count;++i)wait.handles.push_back(multiple?memory.load(GuestAddress{arg(1)+i*pointer_bytes},pointer_bits):arg(0));
        bool all_ready=true,ready_now=false;
        // 協調者處理時物件已就緒（worker 立即結果沒接到：mutex、執行緒等種類，或在交給協調者的途中才觸發）：原本一律全停後由完整路徑重排。
        // 非 slot 0 的客體在此登記等待（保留先進先出順序）並立即解析，輪到它就直接完成呼叫、以自身續跑；被先到的等待者取走時撤銷登記
        //（物件等待登記沒有副作用），交回原本的全停路徑。《古墓奇兵：暗影》中畫質 4 vCPU 第三段 WaitForSingleObject 每秒約 150 次全停。
        // X64ARM_RESIDENT_READY_WAIT=0 關閉。
        static const bool ready_wait=[] {const auto* value=std::getenv("X64ARM_RESIDENT_READY_WAIT");return !value || std::string_view(value)!="0";}();
        for(std::size_t i=0;i<wait.handles.size();++i){
            const auto handle=wait.handles[i];
            if(std::find(wait.handles.begin(),wait.handles.begin()+static_cast<std::ptrdiff_t>(i),handle)!=wait.handles.begin()+static_cast<std::ptrdiff_t>(i))return false;
            // 只登記尚不能完成的等待。共用命名空間物件須在共用鎖下判斷：單一 handle 時在這裡取鎖核對後放開，
            // 之後與完整路徑登記的等待相同由等待解析在鎖下重查與消耗，跨程序通知經 SharedWake 喚醒協調者（核心的 external_wake）。
            // 多個 handle 的 WaitAll 原子性與鎖選擇留給完整路徑。X64ARM_LOCAL_SHARED_WAIT=0 交回完整路徑。
            bool ready=false;
            if(const auto object=runtime_.wait_objects.find(handle);object!=runtime_.wait_objects.end()){
                static const bool shared_wait=[] {const auto* value=std::getenv("X64ARM_LOCAL_SHARED_WAIT");return !value || std::string_view(value)!="0";}();
                const auto lock_descriptor=runtime_.wait_lock_descriptor(object->second);
                if(!(object->second.access&0x100000) || (lock_descriptor>=0 && (!shared_wait || wait.handles.size()>1)))return false;
                const SharedEventLock shared_lock(lock_descriptor);
                ready=runtime_.wait_ready(object->second,wait.handles,wait.all,key);
            }else if(const auto target=thread_id(handle)){
                if(!(thread_access(handle)&0x100000))return false;
                ready=threads_.items.at(target).status==ThreadStatus::Exited;
            }else if(multiple || !resident_file_wait_pending(handle))return false;
            if(ready && !wait.all){if(current || !ready_wait)return false;ready_now=true;}
            all_ready&=ready;
        }
        // WaitAll 即使部分就緒仍可單槽停駐；訊號等整組就緒才由共用解析器消耗。
        if(wait.all && all_ready){if(current || !ready_wait)return false;ready_now=true;}
        if(ready_now){
            if(wait.alertable && !thread.apcs.empty())return false;
            wait.order=object_wait_entry_order(thread,state);
            thread.wait=std::move(wait);thread.status=ThreadStatus::Waiting;
            (void)resolve_thread_waits(memory,ThreadWakeScope::Objects); // 依共用解析器消耗（自動重設、號誌計數、mutex 所有權與 WaitAll 原子性）並完成呼叫。
            if(thread.status==ThreadStatus::Runnable){
                state.rep_compare={};resident_service_requests_.erase(key);thread.parallel_slice_deadline=0;
                replacement=&state;return true;
            }
            thread.wait={};thread.status=ThreadStatus::Runnable; // 先到的等待者取走了：撤銷登記，回到 API 入口由完整路徑重做。
            return false;
        }
    }else{
        const bool alertable=symbol=="SleepEx" && static_cast<std::uint32_t>(arg(1));
        const auto milliseconds=static_cast<std::uint32_t>(arg(0));
        if(!milliseconds || alertable)return false;
        trace_sleep_caller(state,memory,key,milliseconds);
        wait.kind=ThreadWaitKind::Sleep;
        auto delay=std::uint64_t{milliseconds}*10000;
        if((runtime_.process_power_control&runtime_.process_power_state&4U) && delay)delay=(delay+156249)/156250*156250;
        wait.deadline=milliseconds==UINT32_MAX?UINT64_MAX:runtime_.clock_ticks+delay;
    }
    if(wait.alertable && !thread.apcs.empty())return false;
    // NT 原生可警示等待（Win32 等待直接位於 NtWaitFor*／NtSignalAndWait 的服務框架下）交給完整路徑：登記時標記 native_alert，
    // 已有或之後到達的 NtAlertThread 警示由等待解析以 STATUS_ALERTED 結束。
    if(wait.alertable){
        const auto& frames=current?runtime_.callbacks:thread.callbacks;
        if(!frames.empty() && frames.back().continuation==Continuation::NativeOperation)return false;
    }
    // 等鎖讓出的 vCPU 優先給持有者：先算好繼承的優先權再選替換者。
    if(wait.kind==ThreadWaitKind::Slim || wait.kind==ThreadWaitKind::Critical || wait.kind==ThreadWaitKind::CriticalRetry)refresh_lock_inheritance(memory,&thread,&wait);
    auto* best=plain_yield?yield_target:select_replacement();
    // 條件變數等待（SRW／CS）不在 resident_parkable 內，是因為 slot 0 停駐遇到全停重選時要撤銷等待、回到 API 入口重做，而登記時
    // 鎖已釋放，重做會中止。其他 slot 的停駐不撤銷（resident_unpark 只清旗標，執行緒留在等待表、由一般喚醒完成呼叫），可以停駐。
    // 原本沒有替換者就全停：Tales of Zestiria 野外渲染執行緒每幀一次 SleepConditionVariableCS，每次全停約 3 ms（其他 vCPU 一起停）。
    // X64ARM_RESIDENT_PARK_CONDITION=0 恢復全停。
    static const bool park_condition=[] {const auto* value=std::getenv("X64ARM_RESIDENT_PARK_CONDITION");return !value || std::string_view(value)!="0";}();
    // slot 0 同樣可以停駐：全停重選時不撤銷，載回後標記仍在等待，由批次收尾排程換人（見 resident_unpark、after_resident_parallel），
    // 與完整路徑登記等待後呼叫 schedule 相同。X64ARM_RESIDENT_PARK_CONDITION_CURRENT=0 只讓 slot 0 恢復全停。
    static const bool park_condition_current=[] {const auto* value=std::getenv("X64ARM_RESIDENT_PARK_CONDITION_CURRENT");return !value || std::string_view(value)!="0";}();
    const bool condition_park=park_condition && (!current || park_condition_current) && wait.kind==ThreadWaitKind::Condition;
    // 位址等待比照辦理（見 resident_address_parking）。
    const bool address_park=detail::resident_address_parking() && wait.kind==ThreadWaitKind::Address;
    // SRW 競爭而沒有替換者：這個 vCPU 沒有別的事可做，全停登記等待卻會讓其他 vCPU（通常包含持鎖者）一起停下，喚醒時還要再重排一次。
    // 改讓呼叫者留在服務入口重試，由 worker 再自旋一輪；同一次競爭最多 X64ARM_RESIDENT_SLIM_RESPIN 次（預設 4，0 關閉），仍取不到才全停，
    // 持鎖者長時間阻塞時多等的時間因此有上限。只由協調者執行緒存取，以處理器編號與執行緒辨識同一次競爭。
    static const unsigned slim_respin=[] {const auto* value=std::getenv("X64ARM_RESIDENT_SLIM_RESPIN");return value && *value?static_cast<unsigned>(std::strtoul(value,nullptr,10)):4U;}();
    if(!best && slim_queue.pending && slim_respin && state.processor_id<64 && slot_entry_eligible(*this,state.rip)){
        struct Respin {std::uint64_t thread{},address{},ticks{};unsigned count{};};
        static thread_local std::array<Respin,64> respins{};
        auto& entry=respins[state.processor_id];
        const auto now=detail::monotonic_ticks();
        // 上一次重試後超過 200 µs 才又競爭，視為另一次競爭。
        if(entry.thread!=key || entry.address!=slim_queue.address || now-entry.ticks>UINT64_C(2000))entry={key,slim_queue.address,now,0};
        if(entry.count<slim_respin){
            ++entry.count;entry.ticks=now;resident_service_requests_.erase(key);
            if(outcome)*outcome=5;
            replacement=&state;return true;
        }
        entry={};
    }
    if(!best && (!resident_block_parking() || !(resident_parkable(wait.kind) || condition_park || address_park))){if(outcome)*outcome=1;return false;}
    // 沒有其他 slot 在運算時，完成埠等待不停駐：全停不影響任何人，完整排程的閒置分支才有 socket／管道的事件監看，停駐會改成定期輪詢。
    if(!best && wait.kind==ThreadWaitKind::Completion && std::none_of(active.begin(),active.end(),[&](const GuestState* context){
           if(context==&state)return false;
           const auto other=threads_.items.find(resident_context_key(*context));
           return other!=threads_.items.end() && other->second.status==ThreadStatus::Runnable && !other->second.suspended;})){if(outcome)*outcome=1;return false;}
    if(wait.kind==ThreadWaitKind::Completion)++io_wait_stats_.waits;
    if(srw_release.pending && memory.atomic_rmw(GuestAddress{srw_release.address},pointer_bits,GuestMemory::AtomicRmw::CompareExchange,srw_release.next,srw_release.expected)!=srw_release.expected)
        return false; // 字組在核對後被改寫（客體常式並行取得等待位元）：尚未登記等待，交回完整路徑。
    if(srw_release.pending)detail::srw_word::drop_held(memory,thread.teb,srw_release.address,x86_);
    if(critical_release_pending){
        // 條件變數（CS）：釋放臨界區段，有其他執行緒在等它就先交給它們（與完整路徑相同的順序）。
        const auto section=runtime_.critical_sections.find(critical_release_pending);
        if(section==runtime_.critical_sections.end())return false;
        if(critical_release(memory,critical_release_pending,section->second)){
            resolve_thread_waits(memory,ThreadWakeScope::Critical,critical_release_pending);
            critical_settle_waiters(memory,critical_release_pending,section->second);
        }
    }
    if(slim_queue.pending){
        // 確定可換手後才設 bit1；持有者若已在核對後釋放就直接取得、不換手。
        const auto step=slim_step(slim_queue.address,slim_queue.shared,true);
        if(step==3)return false;
        if(step==0)return complete_here(0);
    }
    if(wait_service && !null_park){
        wait.order=object_wait_entry_order(thread,state);
        for(const auto handle:wait.handles)trace_event_operation('B',handle,key,memory.load(GuestAddress{state.reg(Gpr::Rsp)},pointer_bits));
    }else trace_event_operation('b',static_cast<std::uint64_t>(wait.kind),key,wait.handles.empty()?0:wait.handles.front());
    if(!wait.order && lock_wait_fifo() && lock_wait_kind(wait.kind))wait.order=object_wait_entry_order(thread,state);
    thread.wait=std::move(wait);thread.status=ThreadStatus::Waiting;thread.parallel_slice_deadline=0;
    if(thread.wait.kind==ThreadWaitKind::Slim || thread.wait.kind==ThreadWaitKind::Condition || thread.wait.kind==ThreadWaitKind::Address)
        detail::sync_wait_epoch().fetch_add(1,std::memory_order_release);
    if(thread.wait.kind==ThreadWaitKind::Critical || thread.wait.kind==ThreadWaitKind::CriticalRetry)
        trace_critical_wait_begin(key,state,memory,thread.wait.handles[0]);
    if(null_park)null_park_.parked.fetch_add(1,std::memory_order_acq_rel);
    mark_critical_waiters(runtime_.critical_sections,thread.wait);
    // 條件睡眠釋放的 SRW 原本就有宿主等待者：把鎖交給它們（本執行緒的條件等待尚未被通知，不會被選中）。
    if(srw_release.wake)(void)resolve_thread_waits(memory,ThreadWakeScope::Slim,srw_release.address);
    if(!best){
        // 沒有可接手此 vCPU 的客體：slot 停駐（核心保留 worker、不停其他 slot），等待解析完成呼叫後原地續跑。
        // slot 0 先把活體狀態存回執行緒表，等待解析才寫得到同一份 context。
        if(current)park_resident_current(state,memory);
        static const bool debug_park=std::getenv("X64ARM_DEBUG_PARK")!=nullptr; // 暫時診斷
        if(debug_park)std::fprintf(stderr,"[debug_park] 停駐 key=%llu current=%d api=%s deadline=%llu clock=%llu\n",static_cast<unsigned long long>(key),current?1:0,
            std::string(symbol).c_str(),static_cast<unsigned long long>(thread.wait.deadline),static_cast<unsigned long long>(runtime_.clock_ticks));
        replacement=nullptr;if(outcome)*outcome=3;return true;
    }
    if(current){switch_resident_current(state,memory,resident_context_key(best->context));replacement=&state;return true;}
    mark_dispatched(*best,detail::monotonic_ticks(),"swap");trace_event_operation('D',state.processor_id,resident_context_key(best->context),best->context.rip.value);
    replacement=&best->context;
    return true;
}
#endif
// 從可執行、不在任何 slot、沒有待辦服務的客體中，依有效優先序、剛喚醒者優先與輪替選出可接手 processor 的替換者。
// 只有協調者選人、更新待辦服務與更換 slot。候選的排程欄位與已交出的 context 在選人到提交之間不會由 worker 改寫。
// active 的 slot 0 是協調者的 GuestState，目前執行緒以 threads_.current 排除。選人不碰客體映射，實際變更仍取寫鎖。
GuestThread* WindowsServices::select_resident_replacement(std::span<GuestState* const> active,std::uint32_t processor,std::uint64_t exclude) {
    const auto is_active=[&](const GuestThread& other){return std::find(active.begin(),active.end(),&other.context)!=active.end();};
    GuestThread* best=nullptr;std::uint64_t best_id=0;int best_priority=0;bool best_wrapped=true,best_woken=false;
    // 選人只查入口資格，不呼叫服務或重入索引。直接走訪現有索引，避免每次換手在寫鎖內配置及複製全體快照。
    std::unique_lock<std::mutex> lock;
    const auto& index=resident_thread_index(lock);
    for(const auto& [id,entry]:index.live){
        const auto& other=*entry;
        // active 上的暫存器仍可能由原生執行緒更新，排除後才可讀 trap 與 RIP。
        if(id==threads_.current || id==exclude || other.status!=ThreadStatus::Runnable || other.suspended || is_active(other) ||
           &other.context==resident_preempt_pending_ || other.context.pending_cpu_trap)continue;
        if(processor>=64 || !(other.affinity&(UINT64_C(1)<<processor)))continue;
        const auto pending=resident_service_requests_.find(id);
        if(((pending!=resident_service_requests_.end() && pending->second==other.context.rip) || !slot_entry_eligible(*this,other.context.rip)) &&
           !slot_redeliver_entry(id,other.context))continue;
        const int priority=other.effective_priority(runtime_.process_priority_class,runtime_.process_background);const bool wrapped=id<=parallel_cursor_;
        if(!best || priority>best_priority || (priority==best_priority && (other.wake_pending>best_woken ||
           (other.wake_pending==best_woken && ((!wrapped && best_wrapped) || (wrapped==best_wrapped && id<best_id)))))){
            best=const_cast<GuestThread*>(entry);best_id=id;best_priority=priority;best_wrapped=wrapped;best_woken=other.wake_pending;
        }
    }
    return best;
}
// schedule 換人段落的保存半段：目前客體的 GuestState、回呼、排序、例外堆疊、TLS／FLS 存回其 GuestThread。
// 原生 LastError 常式可能剛寫過 TEB，先以 TEB 為準。
void WindowsServices::save_resident_current(GuestState& state,GuestMemory& memory) {
    auto& source=threads_.items.at(threads_.current);
    if(state.gs_base || state.fs_base)
        last_error_=static_cast<std::uint32_t>(memory.load(GuestAddress{x86_?state.fs_base+0x34:state.gs_base+0x68},32));
    source.context=state;
    source.callbacks=std::move(runtime_.callbacks);
    source.sorts=std::move(runtime_.sorts);
    source.exceptions=std::move(exceptions_.stack);
    source.fls_values=runtime_.fls_values;
    source.tls_values=runtime_.tls_values;
}
namespace detail {
// 診斷：X64ARM_TRACE_FLS=1 時回報 FLS 值不一致——換手載入前 runtime_ 有未存回執行緒表的值（遺失寫入），或執行緒結束時
// 要傳給 FLS 回呼的值與該執行緒最後一次 FlsSetValue 不同（雙人成行曾以 vcruntime 配置中的 −1 標記呼叫 steamclient 回呼）。
bool fls_trace_enabled() noexcept {static const bool value=std::getenv("X64ARM_TRACE_FLS")!=nullptr;return value;}
namespace {
std::mutex& fls_trace_mutex() noexcept {static std::mutex value;return value;}
std::map<std::pair<std::uint64_t,std::size_t>,std::uint64_t>& fls_trace_table() noexcept {static std::map<std::pair<std::uint64_t,std::size_t>,std::uint64_t> value;return value;}
}
void fls_trace_record(std::uint64_t thread,std::size_t slot,std::uint64_t value) noexcept {
    if(!fls_trace_enabled())return;
    try{const std::lock_guard lock(fls_trace_mutex());fls_trace_table()[{thread,slot}]=value;}catch(...){}
}
std::optional<std::uint64_t> fls_trace_lookup(std::uint64_t thread,std::size_t slot) noexcept {
    try{const std::lock_guard lock(fls_trace_mutex());const auto found=fls_trace_table().find({thread,slot});
        if(found!=fls_trace_table().end())return found->second;}catch(...){}
    return std::nullopt;
}
}
namespace {
bool trace_fls_values() noexcept {return detail::fls_trace_enabled();}
}
// 載入半段：目標成為目前客體，載入其狀態並重設時間片；TSC 沿用協調者的連續計數。
void WindowsServices::load_resident_current(GuestState& state,GuestMemory& memory,std::uint64_t target_id) {
    auto& target=threads_.items.at(target_id);
    if(trace_fls_values() && threads_.current!=target_id)
        if(const auto outgoing=threads_.items.find(threads_.current);outgoing!=threads_.items.end())
            for(std::size_t i=0;i<runtime_.fls_used.size();++i)
                if(runtime_.fls_used[i] && outgoing->second.fls_values[i]!=runtime_.fls_values[i])
                    std::fprintf(stderr,"[fls_mismatch] load outgoing=%llu target=%llu slot=%zu runtime=0x%llx saved=0x%llx parked=%d\n",
                        static_cast<unsigned long long>(threads_.current),static_cast<unsigned long long>(target_id),i,
                        static_cast<unsigned long long>(runtime_.fls_values[i]),static_cast<unsigned long long>(outgoing->second.fls_values[i]),
                        resident_current_parked_?1:0);
    const auto tsc=state.tsc;
    const auto slot_processor=state.processor_id;
    threads_.current=target_id;
    state=target.context;
    state.tsc=tsc;
    // 這是同一 resident slot 的換手；目標先前執行過的 processor_id 不代表目前的 vCPU。
    // 與非目前 slot 的 resident_preempt_commit 相同，保留被接手 slot 的 CPU 身分，
    // 否則 slot 0 與另一個 worker 可能同時標成同一 CPU，親和性排程隨之失真。
    // =0 僅供同成品診斷對照。
    static const bool bind_processor=[] {const auto* value=std::getenv("X64ARM_RESIDENT_SLOT_PROCESSOR_BINDING");return !value || std::string_view(value)!="0";}();
    if(bind_processor)state.processor_id=slot_processor;
    const auto mask=target.affinity&(runtime_.processor_count==64?UINT64_MAX:(UINT64_C(1)<<runtime_.processor_count)-1);
    if(!(mask&(UINT64_C(1)<<state.processor_id)))state.processor_id=static_cast<std::uint32_t>(std::countr_zero(mask));
    runtime_.callbacks=std::move(target.callbacks);
    runtime_.sorts=std::move(target.sorts);
    exceptions_.stack=std::move(target.exceptions);sync_msvc_uncaught(memory);
    runtime_.fls_values=target.fls_values;
    runtime_.tls_values=target.tls_values;
    runtime_.errno_cell=target.errno_cell;
    last_error_=static_cast<std::uint32_t>(memory.load(GuestAddress{target.teb+(x86_?0x34:0x68)},32));
    const auto priority=target.effective_priority(runtime_.process_priority_class,runtime_.process_background);
    const auto now=detail::monotonic_ticks();
    threads_.remaining=0;
    threads_.slice_deadline=now<=UINT64_MAX-UINT64_C(2500)*static_cast<unsigned>(priority)-1?now+UINT64_C(2500)*static_cast<unsigned>(priority):UINT64_MAX;
    mark_dispatched(target,now,"current");target.dynamic_priority_boost=0;trace_event_operation('D',state.processor_id,target_id,target.context.rip.value);
    threads_.yield=false;
    prepare_debug_execution(state,memory);
}
// 與 schedule 換人段落相同的保存／載入。只在協調者持獨占映射鎖、目標不在任何 slot 時呼叫；不輪詢、
// 不解析等待、不選人（呼叫端已選定）。
void WindowsServices::switch_resident_current(GuestState& state,GuestMemory& memory,std::uint64_t target_id) {
    notify_concurrency_changed();
    save_resident_current(state,memory);
    load_resident_current(state,memory,target_id);
}
// switch_resident_current 的保存半段：目前客體在 slot 0 停駐，其活體狀態（含回呼、排序、例外、TLS／FLS）存回執行緒表，
// threads_.current 不變。等待解析以 complete_call 寫入的就是這份 context；續跑前 resident_unpark 載回。
void WindowsServices::park_resident_current(GuestState& state,GuestMemory& memory) {
    save_resident_current(state,memory);
    resident_current_parked_=true;
}
bool WindowsServices::resident_block_parking() const noexcept {
    // 單槽換手同樣只在主機時鐘、無偵錯／追蹤時啟用（x86 見 x86_resident_slot_enabled）。全部等待停駐（=1）2026-10-26 起預設關閉：微量測的分工／匯合在
    // 8～12 vCPU 快 50～100%，但電馭判客 4 vCPU 啟動大部分時間閒置（標題視窗 25→119 秒）；10-28 重測時遊戲在開窗前以
    //「條件變數的 SRW lock 尚未持有」中止，停駐後的條件變數／SRW 狀態仍有問題。預設只停駐 Sleep（見 resident_park_mode）。
    return resident_park_mode() && (!x86_ || x86_resident_slot_enabled()) && runtime_.host_clock && trace_services_.empty() && !startup_profile::enabled();
}
bool WindowsServices::resident_context_runnable(const GuestState& state) const {
    const auto found=threads_.items.find(resident_context_key(state));
    return found!=threads_.items.end() && found->second.status==ThreadStatus::Runnable && !found->second.suspended;
}
void WindowsServices::resident_unpark(GuestState& state,GuestMemory& memory) {
    const detail::ParallelMappingLock::StateWriter mapping_guard{detail::parallel_mapping_mutex()};
    const auto key=resident_context_key(state);
    const auto found=threads_.items.find(key);
    if(found==threads_.items.end())return;
    auto& thread=found->second;
    static const bool debug_park=std::getenv("X64ARM_DEBUG_PARK")!=nullptr; // 暫時診斷
    if(debug_park)std::fprintf(stderr,"[debug_park] 續跑 key=%llu status=%d slot0=%d\n",static_cast<unsigned long long>(key),static_cast<int>(thread.status),
        (resident_current_parked_ && key==threads_.current && &state!=&thread.context)?1:0);
    if(resident_current_parked_ && key==threads_.current && &state!=&thread.context){
        resident_current_parked_=false;
        // 重選集合時仍在等待（核心只在全停後這樣呼叫）：先解析一次等待，已到期或已就緒者直接完成呼叫；
        // 仍在等待就撤銷停駐時登記的等待（尚未取得任何物件，沒有副作用），客體留在 API 入口，
        // 由重排程沿原本的完整路徑重新執行並正常阻塞（與停駐前「沒有替換者就全停」相同）。
        if(thread.status==ThreadStatus::Waiting){
            if(runtime_.host_clock)retired(memory,0);
            (void)resolve_thread_waits(memory,ThreadWakeScope::All);
        }
        // 位址等待不撤銷：以虛假喚醒完成呼叫（返回 TRUE，呼叫端重新比對後再等），通知不會落在撤銷與重做之間。
        if(thread.status==ThreadStatus::Waiting && thread.wait.kind==ThreadWaitKind::Address && !thread.wait.handles.empty()){
            thread.wait.signaled=true;thread.wait.deadline=UINT64_MAX;
            (void)resolve_thread_waits(memory,ThreadWakeScope::Address,thread.wait.handles.front());
        }
        // 條件變數睡眠登記時已釋放鎖，不能撤銷後從 API 入口重做：保留等待與已收到的通知，由緊接的批次收尾換人。
        // 已登錄等待的工作執行緒停在派送入口，登錄尚未就緒時重做會違反契約，同樣保留等待。
        if(thread.status==ThreadStatus::Waiting && (thread.wait.kind==ThreadWaitKind::Condition || thread.wait.kind==ThreadWaitKind::RegisteredWait)){
            load_resident_current(state,memory,key);resident_current_blocked_=true;notify_concurrency_changed();return;
        }
        if(thread.status==ThreadStatus::Waiting){
            if(thread.wait.kind==ThreadWaitKind::Objects || (lock_wait_fifo() && lock_wait_kind(thread.wait.kind))){thread.revoked_wait.order=thread.wait.order;thread.revoked_wait.rip=thread.context.rip.value;thread.revoked_wait.rsp=thread.context.gpr[4];}
            const auto critical=(thread.wait.kind==ThreadWaitKind::Critical || thread.wait.kind==ThreadWaitKind::CriticalRetry) &&
                !thread.wait.handles.empty()?thread.wait.handles.front():0;
            thread.wait={};thread.status=ThreadStatus::Runnable;
            if(critical){
                const auto section=runtime_.critical_sections.find(critical);
                if(section!=runtime_.critical_sections.end())critical_settle_waiters(memory,critical,section->second);
            }
        }
        load_resident_current(state,memory,key);notify_concurrency_changed();return;
    }
    mark_dispatched(thread,detail::monotonic_ticks(),"schedule");thread.dynamic_priority_boost=0;trace_event_operation('D',state.processor_id,key,state.rip.value);
    notify_concurrency_changed();
}
GuestState* WindowsServices::resident_idle_replacement(GuestState& parked,GuestMemory& memory,std::span<GuestState* const> active) {
    if(!resident_block_parking())return nullptr;
    // 協調者每輪進入信箱等待前、每次本地服務回覆後都對每個停駐 slot 問一次（雙人成行每秒約 16 萬次），絕大多數沒有候選。
    // 同一趟走訪完成預檢與選人，不重複取索引及複製快照。X64ARM_RESIDENT_IDLE_PRECHECK=0 保留鎖內選人。
    static const bool precheck=[] {const auto* value=std::getenv("X64ARM_RESIDENT_IDLE_PRECHECK");return !value || std::string_view(value)!="0";}();
    const auto key=resident_context_key(parked);
    auto* best=precheck?select_resident_replacement(active,parked.processor_id,key):nullptr;
    if(precheck && !best)return nullptr;
    // 非目前槽補位且無須消耗優先序提升時，不改目前客體、等待或就緒集合。只選人，
    // 由緊接著的 resident_commit_slot 一次發布指標、派送時間與 wake_pending。
#ifdef X64ARM_HOST_SERVICES_RESIDENT_SLOT_COMMIT
    if(best && key!=threads_.current && !best->dynamic_priority_boost && detail::ParallelMappingLock::split_dispatch()){
        notify_concurrency_changed(); // 補位後仍須重算時間片與未上槽者的期限。
        return &best->context;
    }
#endif
    const detail::ParallelMappingLock::StateWriter mapping_guard{detail::parallel_mapping_mutex()};
    if(!precheck)best=select_resident_replacement(active,parked.processor_id,key);
    if(!best)return nullptr;
    if(resident_current_parked_ && key==threads_.current && &parked!=&threads_.items.at(key).context){
        // slot 0：停駐者已保存；目標成為目前客體並載入協調者的 GuestState。
        resident_current_parked_=false;notify_concurrency_changed();
        load_resident_current(parked,memory,resident_context_key(best->context));return &parked;
    }
    mark_dispatched(*best,detail::monotonic_ticks(),"parked");best->dynamic_priority_boost=0;
    notify_concurrency_changed();
    return &best->context;
}
// 計時器佇列、執行緒池計時器與等待、排隊的工作項目要配工作執行緒，只由完整排程派送。客體持續運算且沒有服務需要全停時，
// 完整排程可能很久不發生，到期的回呼會一路拖到別的等待逾時（一條執行緒運算、主執行緒等計時器回呼時等滿 5 秒）。
// 距上次完整排程超過 2 ms 且確實有可派送的項目才要求全停；完整排程本來就頻繁的程式不受影響。
namespace {constexpr std::uint64_t resident_callback_grace_ticks=20000;}
bool WindowsServices::resident_callback_dispatch_due(std::uint64_t now) const {
    if(!runtime_.host_clock || now-resident_full_poll_ticks_<resident_callback_grace_ticks)return false;
    if(!pending_work_items_.empty() && !pool_workers_full() && pool_work_runnable()<std::max(1U,runtime_.processor_count))return true;
    if(wave_dispatch_pending() && !pool_workers_full())return true;
    if(!timer_workers_exhausted_)for(const auto& [handle,timer]:queue_timers_){(void)handle;if(!timer.closing && !timer.expired && timer.deadline<=now)return true;}
    return threadpool_dispatch_due(now);
}
// 協調者應醒來核對上述項目的時間；沒有時為 UINT64_MAX。項目清單每毫秒最多走訪一次（單 worker 時每次冷出口都會呼叫）。
std::uint64_t WindowsServices::resident_callback_wake_ticks(std::uint64_t now,bool running) const {
    if(!runtime_.host_clock || (queue_timers_.empty() && !threadpool_ && pending_work_items_.empty()))return UINT64_MAX;
    auto& cache=callback_wake_;
    if(now-cache.checked>=10000 || cache.full_poll!=resident_full_poll_ticks_){
        cache={now,resident_full_poll_ticks_,threadpool_next_deadline(),!pending_work_items_.empty() || threadpool_waits_armed() || threadpool_dispatch_due(now),
            local_signal_callbacks() && idle_wait_worker_available(std::max(UINT64_C(65536),runtime_.image.stack_size))};
        if(!timer_workers_exhausted_)for(const auto& [handle,timer]:queue_timers_){(void)handle;if(!timer.closing && !timer.expired)cache.next=std::min(cache.next,timer.deadline);}
    }
    // 沒有客體在運算時由閒置分支與外部喚醒處理發訊，只看期限，不定期醒來。
    if(!running)return cache.next;
    const auto floor=resident_full_poll_ticks_+resident_callback_grace_ticks;
    // 有閒置工作執行緒時由等待解析就地派送（pool_dispatch_ready），準時醒來即可；沒有時才等保險間隔要求全停。
    if(callback_poll_hint_ && cache.reuse)return now+1;
    auto due=cache.polled?std::max(floor,callback_poll_ticks_+resident_callback_grace_ticks):UINT64_MAX;
    if(cache.next!=UINT64_MAX)due=std::min(due,cache.reuse?cache.next:std::max(cache.next,floor));
    return due<=now?now+5000:due; // 已到期但全停被時間片延後時，每 0.5 ms 再核對。
}
// 停駐中的完成埠等待要不要靠完整排程輪詢：待命的管道讀取由等待解析在世代改變時輕量完成，只有其他種類（連線、寫入、目錄、
// 序列埠）、網路與裝置要求才需要。只等本程序投遞的工作佇列由投遞端直接喚醒。
bool WindowsServices::completion_poll_needed() const {
    const auto& network=runtime_.network;
    if(!device_requests_.empty() || !network.pending_socket_io.empty() || !network.pending_accepts.empty() || !network.pending_lookups.empty() ||
       !network.resolvers.empty() || !network.pending_icmp.empty() || !wait_completion_packets_.empty())return true;
    return std::any_of(pending_file_io_.begin(),pending_file_io_.end(),[&](const auto& io){
        if(io.done)return false;
        if(io.kind!=PendingFileIo::Kind::Read || !io.attempted)return true;
        const auto file=files_.find(io.handle);return file==files_.end() || !file->second.pipe;
    });
}
bool WindowsServices::resident_runnable_waiting(std::span<GuestState* const> active) const {
    // 主控台 Ctrl+C（含虛擬主控台轉送）待處理：需要全停，由完整排程的 service_console_interrupt 處理。
    if(detail::console_interrupt_pending())return true;
    if(resident_callback_dispatch_due(detail::monotonic_ticks()))return true;
    std::unique_lock<std::mutex> lock;const auto& index=resident_thread_index(lock);
    for(const auto& [id,thread]:index.live){
        if(id==threads_.current || thread->status!=ThreadStatus::Runnable || thread->suspended)continue;
        if(std::find(active.begin(),active.end(),&thread->context)==active.end())return true;
    }
    // 物件等待停駐的保險：檔案 I/O、音訊等外部完成只在完整排程（wake_threads）輪詢；停駐中的物件等待距上次完整輪詢超過
    // X64ARM_RESIDENT_PARK_POLL_MS（預設 2）時回報需要全體重排，遺失喚醒的延遲因此有上限（協調者在時間片內重排）。
    const auto mode=resident_park_mode();
    if(mode==1 || mode==3){
        const auto now=detail::monotonic_ticks();
        if(now-resident_full_poll_ticks_>resident_park_poll_ticks())
            for(const auto& [id,thread]:index.live){
                (void)id;
                if(thread->status==ThreadStatus::Waiting && (thread->wait.kind==ThreadWaitKind::Objects ||
                   (thread->wait.kind==ThreadWaitKind::Completion && now-resident_full_poll_ticks_>5*resident_park_poll_ticks() && completion_poll_needed())) &&
                   std::find(active.begin(),active.end(),&thread->context)!=active.end())return true;
            }
    }
    return false;
}
namespace {
// select／WSAPoll 等待的就緒檢查間隔（100 ns 單位）。X64ARM_SOCKET_SELECT_POLL_US 調整，0 表示每輪排程都查（舊行為）。
std::uint64_t socket_select_poll_ticks() noexcept {
    static const std::uint64_t ticks=[] {const auto* value=std::getenv("X64ARM_SOCKET_SELECT_POLL_US");return (value?std::strtoull(value,nullptr,10):250ULL)*10ULL;}();
    return ticks;
}
}
bool WindowsServices::socket_poll_due(std::uint64_t thread) const noexcept {
    const auto found=socket_poll_due_.find(thread);
    return found==socket_poll_due_.end() || found->second<=runtime_.clock_ticks;
}
bool WindowsServices::wait_may_be_ready(const std::vector<std::uint64_t>& handles,bool all,std::uint64_t thread_id){
    bool any=false,every=true;
    for(const auto handle:handles){
        bool possible=true;
        if(const auto object=runtime_.wait_objects.find(handle);object!=runtime_.wait_objects.end()){
            // 共用 event／semaphore 的狀態可能掛在 identity 狀態上（號誌、計時器的 handle 與狀態分開）：一律經 wait_state 讀原子訊號，
            // 否則具名號誌會被當成「可能就緒」，每輪排程都取命名空間鎖。
            if(const auto& signal=runtime_.wait_state(object->second);signal.shared_event)possible=signal.signaled();
            else if(runtime_.wait_lock_descriptor(object->second)<0)possible=runtime_.wait_ready(object->second,handles,all,thread_id);
            // 共用 mutex：先用不取命名空間鎖的提示排除他程序持有中的情況，避免每輪排程都與其他程序爭命名空間鎖。
            else if(object->second.kind==WaitObject::Kind::Mutex)if(const auto& mutex=runtime_.mutex_objects.at(object->second.mutex);mutex.shared)possible=mutex.shared->available_hint(thread_id);
        }else if(const auto target=this->thread_id(handle))possible=threads_.items.at(target).status==ThreadStatus::Exited;
        else if(const auto child=process_signaled(handle))possible=*child;
        else if(const auto file=file_io_signaled(handle))possible=*file;
        else if(const auto key=registry_key_signaled(handle))possible=*key;
        any|=possible;every&=possible;
        if(all?!every:any)break;
    }
    return all?every:any;
}
namespace {
// 轉移通道可讀、且有客體執行緒正在運算（或等 slot）：協調者以輕量排空處理。全部閒置時交給核心的外部喚醒完整重排——
// 輕量路徑先解析的話，醒來的執行緒要等時間片輪替才取得 slot，反而比完整重排慢（閒置時一來一回 0.12 → 1.4 ms）。
// 有已嘗試、仍待對端的管道重疊 I/O（Mojo 等以重疊讀取＋完成埠收訊息的通道）。檔案表也可能由 worker 上的本地協調服務
// 在獨占映射鎖下修改，這裡取讀鎖走訪；locked 表示呼叫端已持獨占鎖。
// session 喚醒世代由 session 內所有程序共用，其他程序之間的通訊也會推進它，世代改變不代表本程序的管道有資料。
// 這裡只認「待命讀取可能有資料」：以管道的無鎖提示確認佇列與連線狀態自上次鎖內判定 pending 後有沒有變。
// 沒有無鎖提示的種類（連線、寫入等待對端消耗、Flush）不走輕量輪詢，留給完整排程，否則每次世代改變都要全停一次。
bool pending_pipe_io(const auto& pending,const auto& files,bool locked) noexcept {
    std::shared_lock<detail::ParallelMappingLock> guard{detail::parallel_mapping_mutex(),std::defer_lock};
    if(!locked)guard.lock();
    for(const auto& io:pending){
        if(io.done || !io.attempted || !io.result.pending || io.result.error)continue;
        using Kind=typename std::remove_cvref_t<decltype(io)>::Kind;
        if(io.kind!=Kind::Read && !(io.kind==Kind::Transact && io.written))continue;
        const auto file=files.find(io.handle);
        if(file!=files.end() && file->second.pipe && !file->second.pipe->read_would_block())return true;
    }
    return false;
}
bool any_runnable(const auto& live) noexcept {
    for(const auto& [id,thread]:live){(void)id;if(thread->status==ThreadStatus::Runnable && !thread->suspended)return true;}
    return false;
}
// 跨程序 handle 轉移的輕量排空期限（X64ARM_RESIDENT_TRANSFER_POLL_US，微秒；預設 200；0 關閉，只在完整排程排空）。
std::uint64_t resident_transfer_poll_ns() noexcept {
    static const std::uint64_t value=[] {const auto* text=std::getenv("X64ARM_RESIDENT_TRANSFER_POLL_US");
        return (text && *text?std::strtoull(text,nullptr,10):200)*1000;}();
    return value;
}
// 管道重疊 I/O 的輕量輪詢期限（X64ARM_RESIDENT_PIPE_POLL_US，預設 200；0 關閉）。
std::uint64_t resident_pipe_poll_ns() noexcept {
    static const std::uint64_t value=[] {const auto* text=std::getenv("X64ARM_RESIDENT_PIPE_POLL_US");
        return (text && *text?std::strtoull(text,nullptr,10):200)*1000;}();
    return value;
}
bool transfer_light_due(const HandleTransferState* transfer,const auto& live) noexcept {
    return resident_transfer_poll_ns() && transfer && detail::transfer_light_pending(*transfer) && any_runnable(live);
}
}
namespace {
// 診斷：X64ARM_TRACE_RESOLVE_PRECHECK=1 依原因累計常駐等待解析預檢的結果（只在協調執行緒呼叫），每 5 秒輸出一次。
// 預檢判定待解析時協調者要取獨占映射鎖、讓全部 worker 停下；某個原因常駐時，用來找下一個要加前置判斷的地方。
enum PrecheckReason : unsigned {
    PrecheckSkipped,PrecheckDirty,PrecheckXaudio,PrecheckPipe,PrecheckTransfer,PrecheckKmt,PrecheckGpuDone,PrecheckGpuNoFlag,PrecheckTimer,
    PrecheckDeadline,PrecheckApc,PrecheckGuiDue,PrecheckGuiHandles,PrecheckSleepRetry,PrecheckObjectsEmpty,PrecheckObjectsReady,PrecheckSignaled,
    PrecheckHostTask,PrecheckPresent,PrecheckShader,PrecheckSocket,PrecheckLockWord,PrecheckRegistered,precheck_kind_base
};
constexpr std::array<std::string_view,precheck_kind_base> precheck_reason_names{
    "skipped","lowio_dirty","xaudio","pipe","transfer","kmt","gpu_done","gpu_noflag","timer","deadline","apc","gui_due","gui_handles",
    "sleep_retry","objects_empty","objects_ready","signaled","host_task","present","shader","socket","lock_word","registered"};
bool precheck_pending(unsigned reason) {
    static const bool trace=std::getenv("X64ARM_TRACE_RESOLVE_PRECHECK")!=nullptr;
    if(!trace)return true;
    static std::array<std::uint64_t,precheck_kind_base+64> counts{};static std::uint64_t total{};
    static auto next=std::chrono::steady_clock::now()+std::chrono::seconds(5);
    ++counts[std::min<std::size_t>(reason,counts.size()-1)];++total;
    if(const auto now=std::chrono::steady_clock::now();now>=next){
        std::fprintf(stderr,"[resolve_precheck] total=%llu",static_cast<unsigned long long>(total));
        for(std::size_t index=0;index<counts.size();++index)if(counts[index]){
            if(index<precheck_kind_base)std::fprintf(stderr," %.*s=%llu",static_cast<int>(precheck_reason_names[index].size()),precheck_reason_names[index].data(),static_cast<unsigned long long>(counts[index]));
            else std::fprintf(stderr," kind%zu=%llu",index-precheck_kind_base,static_cast<unsigned long long>(counts[index]));
        }
        std::fprintf(stderr,"\n");counts.fill(0);total=0;next=now+std::chrono::seconds(5);
    }
    return true;
}
// 已登錄等待（RegisterWaitForSingleObject、執行緒池等待）在常駐批次中的推進：等待解析的預檢改看已登錄等待本身（目標發訊或逾時），
// 不再把閒置的工作執行緒一律視為待解析；鎖下的等待解析以完整排程的同一流程推進它們。X64ARM_RESOLVE_PRECHECK_REGISTERED=0 恢復舊行為
// （只在完整排程推進，閒置工作執行緒讓預檢一律待解析）。
bool resident_registered_waits() noexcept {
    static const bool enabled=[] {const auto* value=std::getenv("X64ARM_RESOLVE_PRECHECK_REGISTERED");return !value || std::string_view(value)!="0";}();
    return enabled;
}
}
namespace detail { extern thread_local bool registered_poll_resident; }
bool WindowsServices::resident_resolve_waits_pending(GuestMemory& memory) {
    if(xaudio_resident_wake() && (xaudio_wakeup_ns()==1 || (wave_dispatch_pending() && idle_wait_worker_available(std::max(UINT64_C(65536),runtime_.image.stack_size)))))
        return precheck_pending(PrecheckXaudio);
    // session 喚醒世代改變、有待完成的管道重疊 I/O 且有客體在運算：鎖下輪詢管道。
    if(resident_pipe_poll_ns() && handle_transfers_ && !pending_file_io_.empty()){
        if(const auto wake=mapping_wake()){
            // 先擷取世代再檢查管道：檢查途中才寫入的資料會再推進世代，留待下一次。
            const auto epoch=wake->snapshot();auto& seen=detail::transfer_pipe_epoch(*handle_transfers_);
            if(epoch!=seen){
                if(!pending_pipe_io(pending_file_io_,files_,false))seen=epoch; // 這個世代沒有本程序可讀的管道資料。
                else{
                    std::unique_lock<std::mutex> lock;const auto& index=resident_thread_index(lock);
                    if(any_runnable(index.live))return precheck_pending(PrecheckPipe);
                }
            }
        }
    }
    // 轉移通道可讀（對方的請求或回覆）且有客體在運算：鎖下輕量排空。
    if(handle_transfers_ && detail::transfer_light_pending(*handle_transfers_)){
        std::unique_lock<std::mutex> lock;const auto& index=resident_thread_index(lock);
        if(transfer_light_due(handle_transfers_.get(),index.live))return precheck_pending(PrecheckTransfer);
    }
    // 只在協調執行緒、不持映射鎖時呼叫：等待表、物件表、GUI 佇列與 Present 等待表只由協調執行緒修改，worker 只改客體
    // 記憶體字組與原子訊號。各種類沿用 resolve_thread_waits 鎖下的前置判斷（物件用 wait_may_be_ready、Sleep 只看期限與
    // 策略重試、條件變數／位址只看訊號、Present 重試看顯示緩衝）；其他種類一律視為待解析，所以只會多報，不會漏掉
    // 鎖下會解析的等待。
    const auto now=runtime_.clock_ticks;
    if(gpu_signal_wakeup_ns()){
        // 與 poll_gpu_signals(try_only) 相同只嘗試取圖形鎖；取不到時鎖下也會略過。
        std::unique_lock<GraphicsMutex> graphics_lock(graphics_mutex(),std::defer_lock);
        if(graphics_lock.try_lock()){
            if(kmt_shared_waits(true))return precheck_pending(PrecheckKmt);
            for(const auto& signal:gpu_signals_)if(!signal.done || signal.done->load(std::memory_order_acquire))return precheck_pending(signal.done?PrecheckGpuDone:PrecheckGpuNoFlag);
        }
    }
    // 已登錄等待：與 poll_registered_waits 相同的鎖外判斷（目標已發訊、執行緒已結束、子程序已結束或逾時）。等待表只由協調者
    // 或全停時修改，這裡可直接讀；共用事件以原子訊號探查，真正消耗仍在鎖下重查。
    if(resident_registered_waits())for(const auto& [handle,wait]:registered_waits_){
        (void)handle;if(!wait.armed || wait.active || wait.ready || wait.closing)continue;
        if(wait.deadline<=now)return precheck_pending(PrecheckRegistered);
        if(const auto object=runtime_.wait_objects.find(wait.target);object!=runtime_.wait_objects.end()){
            if(runtime_.wait_state(object->second).signaled())return precheck_pending(PrecheckRegistered);
        }else if(const auto id=thread_id(wait.target)){
            if(threads_.items.at(id).status==ThreadStatus::Exited)return precheck_pending(PrecheckRegistered);
        }else if(const auto result=process_signaled(wait.target)){if(*result)return precheck_pending(PrecheckRegistered);}
    }
    if(resident_registered_waits() && pool_dispatch_ready(now))return precheck_pending(PrecheckRegistered);
    // 到期的計時器只有鎖下才會轉為訊號（advance_waitable_timers）；wait_ready 看的是訊號，所以在這裡先看期限，否則前置判斷會永遠略過。
    for(const auto handle:runtime_.wait_objects.timers()){
        const auto found=runtime_.wait_objects.find(handle);if(found==runtime_.wait_objects.end())continue;
        const auto& object=runtime_.wait_state(found->second);
        if(object.active && object.due<=now)return precheck_pending(PrecheckTimer);
    }
    // GUI 輸入等待：宿主事件依輪詢期限抽取（未到期限時鎖下也不抽），所以只有期限已到、MsgWait 的物件可能就緒時才待解析。
    // 客體 PostMessage／SendMessage 造成的就緒最晚在下一次期限（約 1 ms）解析，與 worker 端空閒 PeekMessage 的延遲相同。
    std::optional<bool> gui_due;
    std::unique_lock<std::mutex> lock;const auto& index=resident_thread_index(lock);
    for(const auto& [id,thread]:index.live){
        if(thread->status!=ThreadStatus::Waiting)continue;
        const auto& wait=thread->wait;
        // 已登錄等待的工作執行緒（RegisterWaitForSingleObject、執行緒池等待與工作項目的閒置執行緒）與服務控制等待：鎖下的解析
        // 只派送可警示等待的 APC，就緒與逾時都由完整排程（wake_threads 的 poll_registered_waits／poll_guest_services）推進，
        // 期限到了在鎖下也不會變化。原本落到預設分支一律待解析：只要有一條這種執行緒（Forza Horizon 6 常駐數條），每次預檢都取
        // 獨占映射鎖、讓全部 worker 停下（Continue 後每秒約 9000 次，worker 約 15% 時間在等讀鎖）。X64ARM_RESOLVE_PRECHECK_REGISTERED=0 關閉。
        if(resident_registered_waits() && (wait.kind==ThreadWaitKind::RegisteredWait || wait.kind==ThreadWaitKind::ServiceControl)){
            if(wait.alertable && !thread->apcs.empty())return precheck_pending(PrecheckApc);
            continue;
        }
        if(wait.deadline<=now)return precheck_pending(PrecheckDeadline);
        if(wait.alertable && !thread->apcs.empty())return precheck_pending(PrecheckApc);
        switch(wait.kind){
        case ThreadWaitKind::GuiInput:
            if(!gui_due)gui_due=!native_gui_ || !resident_gui_poll_rate() || gui_poll_due(gui_,now,runtime_.host_clock);
            if(*gui_due || (!wait.handles.empty() && wait_may_be_ready(wait.handles,wait.all,id)))return precheck_pending(*gui_due?PrecheckGuiDue:PrecheckGuiHandles);
            break;
        case ThreadWaitKind::Sleep:
            if(!thread->callbacks.empty() && thread->callbacks.back().continuation==Continuation::PolicyRetry)return precheck_pending(PrecheckSleepRetry);
            break;
        case ThreadWaitKind::Completion:
            // 期限已在上方判斷；埠還在且沒有封包時，鎖下的 poll_completion 也不會有結果。封包只由協調者投遞。
            if(resident_registered_waits() && !wait.handles.empty())
                if(const auto port=runtime_.completion_ports.find(wait.handles[0]);port!=runtime_.completion_ports.end() && port->second.packets.empty())break;
            return precheck_pending(precheck_kind_base+static_cast<unsigned>(wait.kind));
        case ThreadWaitKind::Objects:
            if(wait.handles.empty() || wait_may_be_ready(wait.handles,wait.all,id))return precheck_pending(wait.handles.empty()?PrecheckObjectsEmpty:PrecheckObjectsReady);
            break;
        case ThreadWaitKind::Condition:case ThreadWaitKind::Address:
            if(wait.signaled)return precheck_pending(PrecheckSignaled);
            break;
        case ThreadWaitKind::OpenGlSync:{
            const auto task=host_task_waits_.find(id);
            if(task==host_task_waits_.end() || task->second->load(std::memory_order_acquire))return precheck_pending(PrecheckHostTask);
            break;}
        case ThreadWaitKind::RemoteSnapshot:{
            const auto target=remote_snapshot_waits_.find(id);
            if(target==remote_snapshot_waits_.end() || target->second->done || !target->second->items || !handle_transfers_ ||
               detail::remote_process_batch_replied(*handle_transfers_,*target->second->items))return precheck_pending(precheck_kind_base+static_cast<unsigned>(wait.kind));
            break;}
        case ThreadWaitKind::PresentRetry:{
            const auto target=present_waits_.find(id);
            if(target==present_waits_.end() || target->second->graphics_present_ready())return precheck_pending(PrecheckPresent);
            break;}
        case ThreadWaitKind::ShaderRetry:{
            if(const auto task=host_task_waits_.find(id);task!=host_task_waits_.end()){if(task->second->load(std::memory_order_acquire))return precheck_pending(PrecheckShader);break;}
            const auto target=shader_waits_.find(id);
            if(target==shader_waits_.end() || target->second.first->graphics_shader_ticket_ready(target->second.second))return precheck_pending(PrecheckShader);
            break;}
        case ThreadWaitKind::SocketSelect:
            // 只在節流期限到時才待解析（實際就緒檢查仍在鎖下）；否則只要有執行緒等 select，每次預檢都會取獨占映射鎖、
            // 讓全部 worker 停下（戴夫 4 vCPU 約每秒 3700 次，4 核反而比 2 核慢一倍）。
            if(socket_poll_due(id))return precheck_pending(PrecheckSocket);
            break;
        case ThreadWaitKind::Slim:
        case ThreadWaitKind::Critical:case ThreadWaitKind::CriticalRetry:{
            // SRW／臨界區段等待：鎖下的解析只在客體鎖字組可取得時喚醒，取不到時補設等待者位元（之後持有者的釋放一律進宿主，
            // 再觸發解析）。所以字組顯示「仍被持有且已設等待者位元」時鎖下也不會有變化，不必取獨占映射鎖。其餘情況（可取得、
            // 等待者位元未設、非客體字組的臨界區段、讀取失敗）照舊待解析。映射與臨界區段表只由協調者修改，這裡鎖外讀取安全。
            // Forza Horizon 6 載入時常有執行緒長時間等同一把鎖，原本每次預檢都取獨占鎖（每秒約 6000 次）。X64ARM_RESOLVE_PRECHECK_LOCKS=0 關閉。
            static const bool lock_words=[] {const auto* value=std::getenv("X64ARM_RESOLVE_PRECHECK_LOCKS");return !value || std::string_view(value)!="0";}();
            if(!lock_words || wait.handles.empty())return precheck_pending(PrecheckLockWord);
            try{
                if(wait.kind==ThreadWaitKind::Slim){
                    const auto word=memory.load(GuestAddress{wait.handles[0]},x86_?32:64);
                    // 共用等待者排在獨占等待者後面時，鎖仍由其他共用者持有就不會前進。
                    if(!(word&1) && (wait.shared?!((word&2) && (word>>2) && slim_writer_in(index.live,wait.handles[0])):!(word>>2)))return precheck_pending(PrecheckLockWord);
                    if(!(word&2))return precheck_pending(PrecheckLockWord);
                }else{
                    const auto section=runtime_.critical_sections.find(wait.handles[0]);
                    if(section==runtime_.critical_sections.end() || !section->second.guest)return precheck_pending(PrecheckLockWord);
                    const auto word=static_cast<std::uint32_t>(memory.load(GuestAddress{wait.handles[0]+(x86_?4:8)},32));
                    if(word==critical_free || word==critical_free_waiting || !(word&critical_waiters))return precheck_pending(PrecheckLockWord);
                    if(memory.load(GuestAddress{wait.handles[0]+(x86_?12:16)},x86_?32:64)==thread_identifier(id))return precheck_pending(PrecheckLockWord);
                }
            }catch(const MemoryFault&){return precheck_pending(PrecheckLockWord);}
            break;}
        default:
            return precheck_pending(precheck_kind_base+static_cast<unsigned>(wait.kind)); // 臨界區段、SRW、GUI 輸入、檔案／網路 I/O 等維持鎖下的完整判斷（含補設等待者位元）。
        }
    }
    return !precheck_pending(PrecheckSkipped);
}
bool WindowsServices::wait_resolves_state_only(const ThreadWait& wait) const {
    switch(wait.kind){
    case ThreadWaitKind::Objects:case ThreadWaitKind::Critical:case ThreadWaitKind::CriticalRetry:
    case ThreadWaitKind::CrtLock:case ThreadWaitKind::CrtLockRetry:case ThreadWaitKind::Condition:case ThreadWaitKind::Slim:
    case ThreadWaitKind::Address:case ThreadWaitKind::Once:case ThreadWaitKind::LoaderRetry:case ThreadWaitKind::HeapRetry:
    case ThreadWaitKind::GuiInput:case ThreadWaitKind::GuiSend:case ThreadWaitKind::SocketSelect:case ThreadWaitKind::RegisteredWait:case ThreadWaitKind::ServiceControl:
    case ThreadWaitKind::PresentRetry:case ThreadWaitKind::ShaderRetry:case ThreadWaitKind::RemoteSnapshot:case ThreadWaitKind::ThreadpoolCompletion:
    case ThreadWaitKind::RegisteredWaitCompletion:case ThreadWaitKind::TimerQueueCompletion:case ThreadWaitKind::Sleep:
        return true;
    case ThreadWaitKind::Completion:{
        // 沒有封包且未到期時不寫任何東西；x64 單一封包由客體常式寫出（只改暫存器）。其餘會寫呼叫端的輸出指標。
        if(wait.handles.empty())return false;
        const auto port=runtime_.completion_ports.find(wait.handles[0]);
        if(port==runtime_.completion_ports.end())return false;
        if(port->second.packets.empty() && wait.deadline>runtime_.clock_ticks)return true;
        return wait.handles.size()==1 && !wait.all && guest_io_completion_.value!=0;
    }
    default:return false; // 跨程序轉移、建立程序／執行緒、除錯事件、檔案 I/O 等會寫客體輸出或改 handle 表。
    }
}
namespace detail {
// 等待解析取完整寫鎖的原因（service counts 的 resolve_full 列）：0 關閉、1 GUI 事件、2 標準串流、3 偵錯停止、4 XAudio、5 管道、
// 6 handle 轉移、7 KMT 共用等待、8 GPU 通知；32＋n 為等待種類 n（ThreadWaitKind）無法只改狀態完成的執行緒。只由協調者遞增。
std::array<std::uint64_t,96>& resolve_full_reasons() noexcept {static std::array<std::uint64_t,96> value{};return value;}
}
bool WindowsServices::resident_resolve_needs_full(GuestMemory& memory,bool gui_pump) {
    (void)memory;
    const auto full=[](unsigned reason){++detail::resolve_full_reasons()[std::min<std::size_t>(reason,95)];return true;};
    // X64ARM_RESOLVE_STATE_WRITER=0 一律取完整寫鎖（對照）。
    static const bool enabled=[] {const auto* value=std::getenv("X64ARM_RESOLVE_STATE_WRITER");return !value || std::string_view(value)!="0";}();
    // 與鎖下各段相同的前提，在鎖外先看一次；判斷後才到期的重活在狀態寫鎖下略過，下一次預檢會再報待解析。
    if(!enabled)return full(0);
    if(gui_pump)return full(1);
    if(runtime_.lowio_standard_dirty)return full(2);
    if(debugger_stopped())return full(3);
    if(!xaudio_resolve_state() && xaudio_resident_wake() && xaudio_wakeup_ns()==1)return full(4);
    if(resident_pipe_poll_ns() && handle_transfers_ && !pending_file_io_.empty())
        if(const auto wake=mapping_wake();wake && wake->snapshot()!=detail::transfer_pipe_epoch(*handle_transfers_))return full(5);
    if(handle_transfers_ && detail::transfer_light_pending(*handle_transfers_))return full(6);
    if(gpu_signal_wakeup_ns()){
        // 取不到圖形鎖時，狀態寫鎖下的輪詢也只套用只改狀態的通知。
        std::unique_lock<GraphicsMutex> graphics_lock(graphics_mutex(),std::defer_lock);
        if(graphics_lock.try_lock()){
            if(kmt_shared_waits(true))return full(7);
            for(const auto& signal:gpu_signals_)if(!signal.state_only && (!signal.done || signal.done->load(std::memory_order_acquire)))return full(8);
        }
    }
    std::unique_lock<std::mutex> lock;const auto& index=resident_thread_index(lock);
    for(const auto& [id,thread]:index.live){
        (void)id;
        if(thread->status==ThreadStatus::Waiting && !wait_resolves_state_only(thread->wait))return full(32+static_cast<unsigned>(thread->wait.kind));
    }
    return false;
}
bool WindowsServices::resident_resolve_waits(GuestMemory& memory) {
    // 預檢本身已涵蓋物件就緒狀態。即使不必取寫鎖，也已完成前次限頻所延後的檢查。
    resident_object_wake_deferred_=false;
    // 與單槽換手相同在獨占映射鎖下推進時鐘並解析等待（逾時、已就緒物件），不輪詢外部裝置、不切換目前客體。
    // 先在鎖外判斷有沒有任何等待可能被推進；都沒有就不取鎖、不走訪：期限多為輪詢（GPU 完成 250 µs、等 slot 的 runnable
    // 5 ms 輪替），每次取獨占鎖都要等 worker 讀者排空、並讓渲染執行緒的 worker 服務停等（雙人成行協調者約 8.5% 在這裡，
    // 取鎖排空約占一半）。時間頁仍照常刷新（update_readonly 不改映射）。X64ARM_RESIDENT_RESOLVE_PRECHECK=0 關閉。
    static const bool precheck=[] {const auto* value=std::getenv("X64ARM_RESIDENT_RESOLVE_PRECHECK");return !value || std::string_view(value)!="0";}();
    ++resolve_wait_stats_.calls;
    idle_cost::Lap cost("resident","resolve_precheck"); // 診斷：常駐等待解析各段
    if(precheck && !runtime_.lowio_standard_dirty){
        if(runtime_.host_clock)retired(memory,0);
        if(!resident_resolve_waits_pending(memory)){++resolve_wait_stats_.skipped;return false;}
    }else if(precheck)precheck_pending(PrecheckDirty);
    // 有執行緒等 GUI 輸入、且到了輪詢期限才抽宿主事件；先在不持獨占映射鎖時向 Cocoa 預抽（nextEventMatchingMask 每次約
    // 40 µs，持鎖期間 worker 上的服務全部等讀鎖），持鎖後 pump_gui 的 poll_for(0) 直接取用。GUI 表只由協調者修改，鎖外可讀；
    // 時鐘已由上方預檢刷新。
    const bool gui_pump=native_gui_ && any_live_thread([](const auto& entry){
        return entry.second.status==ThreadStatus::Waiting && entry.second.wait.kind==ThreadWaitKind::GuiInput;}) &&
        (!resident_gui_poll_rate() || gui_poll_due(gui_,runtime_.clock_ticks,runtime_.host_clock));
    static const bool prefetch_gui=[] {const auto* value=std::getenv("X64ARM_GUI_PREFETCH");return !value || std::string_view(value)!="0";}();
    cost.next("resolve_prefetch");
    if(gui_pump && prefetch_gui && resident_gui_poll_rate())native_gui_->prefetch_events();
    cost.next("resolve_lock");
    // 抽 GUI 事件、管道 I/O、handle 轉移與會寫客體輸出緩衝的等待需要完整寫鎖；只有同步物件、期限、計時器與到期的 XAudio 混音
    //（只重用閒置工作執行緒派送，見 xaudio_resolve_state）時取狀態寫鎖，不排空正在錄製的 D3D11／D3D12 服務（此類解析很頻繁，
    // 會讓繪圖執行緒反覆停等）。
    const bool full=resident_resolve_needs_full(memory,gui_pump);
    ++(full?resolve_wait_stats_.full:resolve_wait_stats_.state);
    const detail::ParallelMappingLock::StateWriter mapping_guard{detail::parallel_mapping_mutex(),full};
    struct StateOnlyScope{bool& flag;~StateOnlyScope(){flag=false;}} state_only_scope{resolve_state_only_};
    resolve_state_only_=!full;
    cost.next("resolve_signals");
    dump_threads_on_signal(memory);
    // 記下的 Ctrl+C 不在這裡處理（要建立客體執行緒或等其他程序回覆）：resident_runnable_waiting 回報需要全停，交給完整排程。
    if(runtime_.host_clock)retired(memory,0);
    // GPU 完成通知（D3D12／D3D11 fence、讀回）：與 wake_threads 的週期輪詢相同只嘗試取圖形鎖（提交執行緒持鎖重播時略過，
    // 下次逾時再套用），套用後由下方的等待解析喚醒等 fence 事件的客體，不必全停。原本只在全停後的完整排程套用，
    // 協調者每 0.25 ms 為輪詢 GPU 醒來就全停一次。X64ARM_RESIDENT_LOCAL_GPU_SIGNALS=0 關閉（對照用）。
    static const bool local_gpu=[] {const auto* value=std::getenv("X64ARM_RESIDENT_LOCAL_GPU_SIGNALS");return !value || std::string_view(value)!="0";}();
    if(local_gpu && gpu_signal_wakeup_ns())poll_gpu_signals(memory,true,!full);
    // 跨程序 handle 轉移的輕量排空（見 resident_parallel_wakeup_ns）：handle 匯入／匯出、回覆與確認只改 handle 表與回覆表，
    // 與本地協調服務相同在獨占映射鎖下處理；需要完整狀態的請求留在佇列，等完整排程。回覆收進回覆表後由下方的等待解析完成呼叫。
    // 管道重疊 I/O（見 resident_parallel_wakeup_ns）：世代改變時以排程輪詢的同一流程完成讀寫、投遞完成封包，下方的等待解析再喚醒等待者。
    if(full && resident_pipe_poll_ns() && handle_transfers_ && !pending_file_io_.empty()){
        if(const auto wake=mapping_wake()){
            const auto epoch=wake->snapshot();auto& seen=detail::transfer_pipe_epoch(*handle_transfers_);
            if(epoch!=seen && pending_pipe_io(pending_file_io_,files_,true)){
                bool computing=false;
                {std::unique_lock<std::mutex> lock;const auto& index=resident_thread_index(lock);computing=any_runnable(index.live);}
                if(computing){seen=epoch;poll_file_io(memory,true);}
            }
        }
    }
    if(full && handle_transfers_ && detail::transfer_light_pending(*handle_transfers_)){
        bool due=false;
        {std::unique_lock<std::mutex> lock;const auto& index=resident_thread_index(lock);due=transfer_light_due(handle_transfers_.get(),index.live);}
        if(due){const detail::TransferLightScope light(*handle_transfers_);poll_handle_transfers(memory,true);}
    }
    // 與 wake_threads 相同：有執行緒等 GUI 輸入時抽取宿主事件（協調者即宿主主執行緒）。平行批次中 worker 持續運算時
    // 不會經過完整排程，等 GUI 的執行緒只能靠這裡被解析（Steam 強制平行曾因此觸發 stalled cross-thread pipe）。
    cost.next("resolve_pump_gui");
    if(gui_pump){
        gui_.scheduler_poll_deadline=runtime_.clock_ticks+10000;
        pump_gui(memory,false);
    }
    cost.next("resolve_waits");
    // 服務本地化後全停變少，計時器不能再靠完整排程順帶推進：只有運算執行緒與等待者時，到期訊號會一路拖到等待逾時。
    advance_waitable_timers();
    // 已登錄等待：目標發訊或逾時就把工作執行緒轉為可執行（與完整排程的 poll_registered_waits 同一流程，但不補啟動排隊的工作項目——
    // 那會建立執行緒，留給完整排程）。原本只在完整排程推進：一條執行緒持續運算、其他執行緒都在等待時沒有服務邊界，回呼永遠不送達。
    bool registered_fired=false;
    if(resident_registered_waits() && !registered_waits_.empty()){
        const auto ready=[this]{std::size_t count=0;for(const auto& [handle,wait]:registered_waits_){(void)handle;count+=wait.ready;}return count;};
        const auto before=ready();
        struct Scope{Scope(){detail::registered_poll_resident=true;}~Scope(){detail::registered_poll_resident=false;}} scope;
        poll_registered_waits(memory);
        registered_fired=ready()>before;
    }
    // 執行緒池工作、計時器佇列與排隊的工作項目：有閒置工作執行緒就在這裡派送，不必等完整排程。
    if(resident_registered_waits() && (callback_poll_hint_ || pool_dispatch_ready(runtime_.clock_ticks)))registered_fired=dispatch_pool_callbacks(memory) || registered_fired;
    // XAudio 混音（見 resident_parallel_wakeup_ns）：到期就排入 Work，並以既有的閒置工作執行緒派送；不在批次中建立執行緒。
    bool audio_started=false;
    if((full || xaudio_resolve_state()) && xaudio_resident_wake()){
        if(xaudio_wakeup_ns()==1)poll_xaudio();
        if(wave_dispatch_pending())audio_started=dispatch_wave_callbacks(memory,true);
    }
    const auto changed=resolve_thread_waits(memory,ThreadWakeScope::All) || audio_started || registered_fired;
    if(changed)++resolve_wait_stats_.changed;
    static const bool debug_park=std::getenv("X64ARM_DEBUG_PARK")!=nullptr; // 暫時診斷
    if(debug_park)std::fprintf(stderr,"[debug_park] 解析等待 changed=%d clock=%llu monotonic=%llu\n",changed?1:0,
        static_cast<unsigned long long>(runtime_.clock_ticks),static_cast<unsigned long long>(detail::monotonic_ticks()));
    return changed;
}
#ifdef X64ARM_HOST_SERVICES_RESIDENT_DEFER_PREEMPT
// 單槽搶占的受害者停在函式尾端時先走一小段、停在交出工作的服務入口時先完成它，再換下（見 hold_function_tail）。只有協調者寫入這些排程欄位。
ResidentPreemptDeferral WindowsServices::resident_defer_preempt(GuestMemory& memory,const GuestState& slot) {
    const bool release=release_service(stub_base_,slot.rip);
    if(x86_ && !release)return ResidentPreemptDeferral::None;
    // 其他 worker 仍在執行，可能就地改映射：讀客體指令前先排除映射寫者。
    const std::shared_lock<detail::ParallelMappingLock> guard{detail::parallel_mapping_mutex()};
    const auto victim=threads_.items.find(resident_context_key(slot));
    if(victim==threads_.items.end() || victim->second.status!=ThreadStatus::Runnable || victim->second.suspended ||
       !hold_function_tail(memory,victim->second,slot.rip,detail::monotonic_ticks(),release))return ResidentPreemptDeferral::None;
    return release?ResidentPreemptDeferral::CompleteService:ResidentPreemptDeferral::Advance;
}
#endif
#ifdef X64ARM_HOST_SERVICES_RESIDENT_SLOT_COMMIT
bool WindowsServices::resident_commit_slot(GuestMemory& memory,GuestState*& slot,GuestState& replacement) {
    // 阻塞和閒置換手已在狀態寫鎖內處理等待、優先序與目前客體。此處只改已交出的處理器編號、
    // 協調者專用的派送時間與 active 指標。與其他寫者和查詢 active 的 worker 互斥即可。
    // 搶占則可能切換目前客體、載入回呼及 TEB，仍要排空一般讀者。
    const auto publish=[&]{
        resident_preempt_commit(*slot,replacement);
        slot=&replacement;
        return true;
    };
    if(resident_preempt_pending_!=&replacement && detail::ParallelMappingLock::split_dispatch()){
        // 同址續跑（含 slot 0 在狀態寫鎖內已載入新客體）沒有指標要發布。只更新協調者的時間片，
        // 不重寫 active 陣列或 processor_id，不排空正在比對其他槽的讀者。
        if(slot==&replacement){
            resident_preempt_commit(*slot,replacement);
            return true;
        }
        const detail::ParallelMappingLock::DispatchWriter guard{detail::parallel_mapping_mutex()};
        return publish();
    }
    const detail::ParallelMappingLock::StateWriter guard{detail::parallel_mapping_mutex()};
    if(resident_preempt_pending_==&replacement){
        const auto key=resident_context_key(replacement);
        const auto found=threads_.items.find(key);
        if(found==threads_.items.end() || &found->second.context!=&replacement || key==threads_.current ||
           found->second.status!=ThreadStatus::Runnable || found->second.suspended || slot->processor_id>=64 ||
           !(found->second.affinity&(UINT64_C(1)<<slot->processor_id)) || replacement.pending_cpu_trap)return false;
        const auto pending=resident_service_requests_.find(key);
        if(((pending!=resident_service_requests_.end() && pending->second==replacement.rip) || !slot_entry_eligible(*this,replacement.rip)) &&
           !slot_redeliver_entry(key,replacement))return false;
        if(resident_context_key(*slot)==threads_.current){
            auto& current=threads_.items.at(threads_.current);
            if(resident_current_parked_ || current.status!=ThreadStatus::Runnable || current.suspended ||
               current.teb!=(x86_?slot->fs_base:slot->gs_base) || debugger_attached() ||
               (!runtime_.callbacks.empty() && runtime_.callbacks.back().continuation==Continuation::NativeOperation) ||
               (!found->second.callbacks.empty() && found->second.callbacks.back().continuation==Continuation::NativeOperation))return false;
            current.parallel_slice_deadline=0;
            switch_resident_current(*slot,memory,key);
            parallel_cursor_=key;
            found->second.parallel_slice_deadline=threads_.slice_deadline;
            resident_preempt_pending_=nullptr;
            return true;
        }
    }
    return publish();
}
#endif
void WindowsServices::resident_preempt_commit(GuestState& victim,GuestState& replacement) {
    if(&replacement==resident_preempt_pending_)resident_preempt_pending_=nullptr;
    if(&replacement!=&victim)replacement.processor_id=victim.processor_id;
    // 與 parallel_contexts 相同：新取得 slot 者從現在起算一個時間片、消費喚醒提升；被換下者不再保留原 slot。
    // 讀鎖排除持獨占鎖改表的本地協調服務。
    auto& mapping=detail::parallel_mapping_mutex();
    std::shared_lock mapping_guard{mapping,std::defer_lock};
    if(!mapping.held_exclusive())mapping_guard.lock();
    const auto now=detail::monotonic_ticks();
    // 交換前後的兩個鍵來自同一份索引；slot 0 原地換人時兩個位址也相同。
    std::unique_lock<std::mutex> index_lock;
    const auto& contexts=resident_thread_index(index_lock).contexts;
    const auto key_for=[&](const GuestState& state){
        const auto it=contexts.find(&state);
        return it==contexts.end()?threads_.current:it->second;
    };
    const auto previous=key_for(victim);
    const auto key=&victim==&replacement?previous:key_for(replacement);
    index_lock.unlock();
    if(const auto found=threads_.items.find(previous);found!=threads_.items.end()){
        found->second.parallel_slice_deadline=0;
        if(previous!=key){trace_slot_event("preempted",found->second,now,slot_event_service(stub_base_,found->second));found->second.lose_slot(now);}
    }
    if(const auto found=threads_.items.find(key);found!=threads_.items.end()){
        auto& thread=found->second;parallel_cursor_=key;
        thread.parallel_slice_deadline=now+parallel_slice_ticks()*static_cast<unsigned>(std::max(
            thread.effective_priority(runtime_.process_priority_class,runtime_.process_background),1));
        mark_dispatched(thread,now,"commit");if(previous!=key)trace_event_operation('D',replacement.processor_id,key,replacement.rip.value);
    }
}
#endif
namespace {
// 時間片絕對期限可獨立比較；關閉時沿用相對 5 ms 期限。
// 跨程序通知與等待期限屬正確性契約，不受此時間片策略開關影響。
bool resident_preempt_enabled() noexcept {
    // 2026-10-24 起預設開啟：DQ3 遊戲內幀率穩定（不再掉到 8～9 fps）、Steam 啟動在變動範圍內；=0 恢復相對 5 ms 期限。
    static const bool enabled=[] {const auto* setting=std::getenv("X64ARM_RESIDENT_PREEMPT");return !setting || std::string_view(setting)!="0";}();
    return enabled;
}
bool resident_external_wake_enabled() noexcept {
    // X64ARM_RESIDENT_EXTERNAL_WAKE=0 僅供診斷對照；預設保留跨程序事件中斷。
    static const bool enabled=[] {const auto* setting=std::getenv("X64ARM_RESIDENT_EXTERNAL_WAKE");return !setting || std::string_view(setting)!="0";}();
    return enabled;
}
// 跨程序 IPC、管道與共用物件的通知都推進同一個 session 喚醒世代。
class SharedWakeSource final : public ResidentExternalWake {
    std::shared_ptr<SharedWake> wake_;std::shared_ptr<GpuSignalWake> gpu_;
    // 協調者要閒置前才查詢，所以同時標記閒置：之後的 Signal 會推進共用喚醒。
    bool ready(std::uint64_t observed) const noexcept {gpu_->enter_idle();return wake_->snapshot()!=observed || gpu_->pending();}
public:
    SharedWakeSource(std::shared_ptr<SharedWake> wake,std::shared_ptr<GpuSignalWake> gpu):wake_(std::move(wake)),gpu_(std::move(gpu)){}
    bool wait_changed(std::uint64_t observed,std::uint64_t nanoseconds) const noexcept override {
        if(wake_->snapshot()!=observed || gpu_->pending())return true;
        if(wake_->wait_for(observed,nanoseconds))return wake_->snapshot()!=observed;
        // 沒有位址等待可用：以至多 2 ms 的片段睡眠並核對，世代改變後不會整段睡完才返回（呼叫端可能給很長的片段）。
        for(auto remaining=nanoseconds;remaining && wake_->snapshot()==observed;){
            const auto slice=std::min<std::uint64_t>(remaining,2000000);
            std::this_thread::sleep_for(std::chrono::nanoseconds(slice));remaining-=slice;
        }
        return wake_->snapshot()!=observed;
    }
    bool changed(std::uint64_t observed) const noexcept override {return ready(observed);}
};
// 只有一個客體執行緒時沒有等待者可被一般跨程序通知喚醒，常駐框架只為主控台 Ctrl+C 武裝：SIGINT 處理常式、虛擬主控台轉接與
// 其他程序送來的轉移請求（同主控台成員分送的 CTRL_C_EVENT 是 kind 20 通知）推進同一個喚醒世代。世代改變時只在本程序有待處理的
// Ctrl+C 或本程序的轉移通道可讀（監看執行緒的旗標，排空前保持）才中斷運算；其他程序的通知繼續等到期限。
class ConsoleInterruptSource final : public ResidentExternalWake {
    std::shared_ptr<SharedWake> wake_;
    std::shared_ptr<const std::atomic<bool>> transfer_;
    bool pending() const noexcept {return detail::console_interrupt_pending() || (transfer_ && transfer_->load(std::memory_order_acquire));}
public:
    ConsoleInterruptSource(std::shared_ptr<SharedWake> wake,std::shared_ptr<const std::atomic<bool>> transfer):wake_(std::move(wake)),transfer_(std::move(transfer)){}
    const std::shared_ptr<const std::atomic<bool>>& transfer() const noexcept {return transfer_;}
    bool wait_changed(std::uint64_t,std::uint64_t nanoseconds) const noexcept override {
        const auto limit=std::chrono::nanoseconds(std::min<std::uint64_t>(nanoseconds,UINT64_C(86400000000000)));
        const auto deadline=std::chrono::steady_clock::now()+limit;
        for(;;){
            const auto seen=wake_->snapshot();
            if(pending())return true;
            const auto now=std::chrono::steady_clock::now();if(now>=deadline)return false;
            const auto remaining=static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::nanoseconds>(deadline-now).count());
            // 沒有位址等待可用時以至多 2 ms 的片段睡眠核對。
            if(!wake_->wait_for(seen,remaining) && wake_->snapshot()==seen && !pending())
                std::this_thread::sleep_for(std::chrono::nanoseconds(std::min<std::uint64_t>(remaining,2000000)));
        }
    }
    bool changed(std::uint64_t) const noexcept override {return pending();}
};
}
std::shared_ptr<const ResidentExternalWake> WindowsServices::resident_external_wake(std::uint64_t& observed) const {
    // 只有一個客體執行緒時沒有可被外部事件喚醒的等待者。
#if !defined(_WIN32)
    if(idle_timeline_file())++run_trace.arms; // 核心查詢外部喚醒來源的次數，與絕對時間片計時器分開。
#endif
    if(!resident_external_wake_enabled() || !runtime_.host_clock || threads_.items.empty())return {};
    if(threads_.items.size()<2){
        // 單一執行緒：只在客體以 SetConsoleCtrlHandler 註冊了處理常式（它要在新客體執行緒上及時執行），或本程序轉接虛擬主控台時，
        // 武裝主控台專用來源。武裝會讓核心改產可中斷版型（回邊與呼叫的中斷檢查）並讓計時器執行緒每 2 ms 醒來，單核運算會退步；
        // 沒有處理常式時（含 SetConsoleCtrlHandler(NULL,TRUE) 忽略）維持無中斷版型：預設結束在服務邊界由 console_interrupt_pending
        // →service_console_interrupt 處理，完全沒有服務呼叫的純運算期間由連按兩次 Ctrl+C（處理常式恢復 SIG_DFL）結束。
        // 有處理常式但 SIGINT 是繼承的 SIG_IGN（未安裝處理常式）時，其他成員以 GenerateConsoleCtrlEvent 或分送的 Ctrl+C 仍經轉移通道
        // 到達：轉移監看存在就以它武裝。
        // 沒有主控台（GUI、DETACHED_PROCESS 或 FreeConsole 之後）時處理常式收不到 CTRL_C_EVENT，不武裝；AllocConsole／AttachConsole 後
        // 每次武裝前重新判斷，自動恢復。
        const bool console_handler_armed=console_identity_ && !runtime_.console_handlers.empty() &&
            (detail::console_interrupt_installed() || handle_transfer_request_flag());
        if(pseudo_consoles_.empty() && !console_handler_armed)return {};
        // 轉移監看在第一次完整輪詢時才建立：旗標出現（或改變）時重建來源。
        auto transfer=handle_transfer_request_flag();
        if(!resident_console_source_ || static_cast<const ConsoleInterruptSource&>(*resident_console_source_).transfer()!=transfer){
            auto wake=mapping_wake();if(!wake)return {};
            resident_console_source_=std::make_shared<ConsoleInterruptSource>(std::move(wake),std::move(transfer));
        }
        observed=resident_external_polled_;
        return resident_console_source_;
    }
    if(!resident_external_source_){
        auto wake=mapping_wake();if(!wake)return {};
        resident_external_source_=std::make_shared<SharedWakeSource>(std::move(wake),gpu_signal_wake_);
    }
    gpu_signal_wake_->enter_idle(); // 中斷計時器停在共用喚醒上等待：Signal 一律推進。
    observed=resident_external_polled_;
    return resident_external_source_;
}
#ifdef X64ARM_HOST_SERVICES_RESIDENT_IDLE_WAKE
// 協調者閒置等待時的外部喚醒：與搶占無關。renderer／browser／GPU 程序只靠 Mojo 管道與跨程序事件互通，
// 所有客體執行緒都在等待時，對方送來的資料只會推進 session 喚醒世代，不會產生信箱請求；只依期限等待時，
// Steam 熱啟動曾因此整個程序樹閒置 5～20 秒，直到某個客體計時器到期。X64ARM_RESIDENT_IDLE_WAKE=0 關閉。
std::shared_ptr<const ResidentExternalWake> WindowsServices::resident_idle_wake(std::uint64_t& observed) const {
    static const bool enabled=[] {const auto* setting=std::getenv("X64ARM_RESIDENT_IDLE_WAKE");return !setting || std::string_view(setting)!="0";}();
    gpu_signal_wake_->leave_idle();
    if(!enabled || !runtime_.host_clock || threads_.items.size()<2)return {};
    if(!resident_external_source_){
        auto wake=mapping_wake();if(!wake)return {};
        resident_external_source_=std::make_shared<SharedWakeSource>(std::move(wake),gpu_signal_wake_);
    }
    observed=resident_external_polled_;
    return resident_external_source_;
}
void WindowsServices::request_resident_poll() {threads_.yield=true;threads_.interrupt_poll=true;}
#endif
void WindowsServices::after_resident_parallel(GuestState& state,GuestMemory& memory) {
    struct Timing {std::uint64_t start;~Timing(){if(!start)return;auto& t=reschedule_trace();const auto now=clock_gettime_nsec_np(CLOCK_UPTIME_RAW);++t.calls;t.after_ns+=now-start;t.after_end=now;}}
        timing{reschedule_trace_enabled()?clock_gettime_nsec_np(CLOCK_UPTIME_RAW):0};
    // 必須在下方提早返回之前：完整排程之後的語義回退與 COW 不取映射鎖就改區域表。
    d3d11_stream_quiesced();
    parallel_thread_count_=0;
    resident_memory_=&memory;
    if(std::exchange(resident_current_blocked_,false)){
        // 目前客體停在條件變數睡眠（登記已完成、鎖已釋放）：與完整路徑相同，由 schedule 保存它並換上可執行者。
        graphics_service_epilogue_=false;resident_service_requests_.erase(threads_.current);
        if(const auto current=threads_.items.find(threads_.current);current!=threads_.items.end() && current->second.status!=ThreadStatus::Runnable){
            schedule(state,memory);return;
        }
    }
    // D3D11 裝置內容方法不喚醒其他執行緒、不釋放鎖，其後不跑完整收尾（其他服務照常每次收尾）：等待解析與排程由其他服務、常駐中斷計時器（時間片、等待期限、
    // 外部事件）承接。DQ3 實測：完全略過時遊戲內最快、讀檔時段音訊欠載最少；每 100 µs（讀時鐘的 ISB 約占
    // 主執行緒 4%）、每 16 次或依近似時鐘收尾，讀檔時段都出現較長的停格與音訊欠載。
    if(std::exchange(graphics_service_epilogue_,false))return;
    after_instructions(state,memory,0);
}
void WindowsServices::after_resident_interrupt(GuestState& state,GuestMemory& memory) {
    // 中斷只為其他 runnable、等待期限或外部事件而武裝：直接做完整排程（輪詢外部事件、解析逾時、
    // 輪替），不等時間片到期；否則期限已過的下一次武裝會立刻再中斷，直到時間片結束。
    threads_.yield=true;threads_.interrupt_poll=true;graphics_service_epilogue_=false;
#if !defined(_WIN32)
    if(idle_timeline_file())++run_trace.interrupts;
#endif
    after_resident_parallel(state,memory);
}
// 診斷用：列出每條未結束客體執行緒的狀態、等待種類、剩餘期限、目前 RIP／API 與等待中的物件。只讀排程表，不改狀態。
namespace detail {
// 診斷：X64ARM_TRACE_VCPU_SAMPLES=<檔案>：背景執行緒每隔 X64ARM_TRACE_VCPU_SAMPLE_US（預設 1000）微秒讀一次各 vCPU 宿主執行緒的
// PC／LR，連同當時派送到該 vCPU 的客體執行緒（D／d 派送點記錄）寫入檔案；配合原生 PC 對照表（X64ARM_AOT_NATIVE_PC_MAP_DIRECTORY）
// 與呈現紀錄，可依客體執行緒與時間（例如長幀）還原轉譯碼熱點。宿主取樣（sample）只分得出宿主執行緒，客體執行緒會在 vCPU 間移動。
// 讀取暫存器會短暫停住目標執行緒，只供診斷。worker 在自己的服務入口登錄（processor_id → 本執行緒），協調者（宿主主執行緒）
// 只在單槽時執行客體碼，另以編號 63 取樣（擁有者 0）。批次選取時整表重寫各 vCPU 的擁有者（含入場即停駐者），換手（D）時更新。
// 每個取樣時點另記 id 0～255 客體執行緒的狀態（每條 2 位元：1 派送、2 開始等待、3 被喚醒尚未派送、0 未知），分 4 筆、每筆 64 條。
// 檔名附加 .<pid>：同一工作階段的其他客體程序也帶相同設定，共用檔案會互相覆寫。
// 檔案格式（小端，每筆 4×u64）：檔頭 {0x5650435553414d50, steady 奈秒, system 奈秒, 間隔微秒}；
// vCPU 紀錄 {steady 奈秒, PC, LR, 客體執行緒 id<<8 | vCPU 編號}，其後兩筆框架指標鏈的返回位址 {f0,f1,f2,編號<<8|0xfc}、{f3,f4,f5,編號<<8|0xfb}
//（暫停目標執行緒、只在其堆疊範圍內走訪；轉譯碼的 x29 是客體暫存器，範圍檢查會停止走訪）；編號 62 為 D3D12 提交執行緒、61 為 D3D11 命令串流執行緒；
// 圖形鎖紀錄 {steady 奈秒, 持有者編號（255 為其他宿主執行緒、254 為未持有）, 等待者數, 0xfa}；
// 原生 MMU 故障紀錄 {steady 奈秒, 累計精確恢復故障數, 累計工作集首次觸頁就地重試數, 0xf9}；原生 MMU 基底 {基底 0, 1, 2, 0xf7}（每秒一筆）；
// 停在訊號入口（_sigtramp：x2 訊號、x3 siginfo、x4 ucontext，皆在該執行緒堆疊內）的 vCPU 樣本，於 0xfb 之後另記
// {故障位址, 故障 PC, 訊號 | si_code<<8 | ESR<<16, 編號<<8 | 0xf8}；狀態紀錄 {steady 奈秒, 低 32 條, 高 32 條, 組別<<8 | 0xfd}。
const char* vcpu_sample_path() noexcept;
namespace {
struct VcpuSampler {
    std::array<std::atomic<std::uint64_t>,64> owner{};
    std::array<std::atomic<std::uint32_t>,64> port{};
    std::array<std::atomic<std::uint64_t>,64> stack_low{},stack_high{},tsd{};
    std::array<std::atomic<std::uint8_t>,4096> state{};
    std::atomic<std::uint32_t> coordinator{0};
    std::atomic<const GraphicsMutex*> graphics{nullptr};
    std::atomic<const std::uintptr_t*> mmu_bases{nullptr};
};
VcpuSampler& vcpu_sampler() noexcept {static VcpuSampler value;return value;}
std::uint64_t vcpu_sample_steady() noexcept {
    return static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count());
}
void vcpu_sampler_start(){
    static std::once_flag once;
    std::call_once(once,[]{
        std::thread([]{
            pthread_setname_np("x64arm.vcpu.sampler");
            const auto interval=[] {const auto* value=std::getenv("X64ARM_TRACE_VCPU_SAMPLE_US");const auto parsed=value?std::strtoull(value,nullptr,10):0ULL;
                return parsed>=100 && parsed<=1000000?parsed:1000ULL;}();
            const auto file=std::string(vcpu_sample_path())+"."+std::to_string(::getpid());
            std::FILE* out=std::fopen(file.c_str(),"wb");if(!out)return;
            const std::array<std::uint64_t,4> header{UINT64_C(0x5650435553414d50),vcpu_sample_steady(),
                static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::system_clock::now().time_since_epoch()).count()),interval};
            std::fwrite(header.data(),sizeof header,1,out);
            auto& sampler=vcpu_sampler();std::vector<std::array<std::uint64_t,4>> batch;batch.reserve(8192);auto flushed=vcpu_sample_steady();

            for(;;){
                std::this_thread::sleep_for(std::chrono::microseconds(interval));
                const auto coordinator=sampler.coordinator.load(std::memory_order_relaxed);
                {
                    const auto now=vcpu_sample_steady();
                    batch.push_back({now,NativeMemoryScope::fault_count(),NativeMemoryScope::watch_touch_count(),0xf9});
                    if(const auto* graphics=sampler.graphics.load(std::memory_order_relaxed)){
                        const auto holder=graphics->owner_snapshot();std::uint64_t index=254;
                        if(holder){index=255;for(unsigned n=0;n<64;++n)if(sampler.tsd[n].load(std::memory_order_relaxed)==holder){index=n;break;}}
                        batch.push_back({now,index,graphics->waiter_snapshot(),0xfa});
                    }
                    for(unsigned group=0;group<4;++group){
                        std::array<std::uint64_t,2> packed{};
                        for(unsigned n=0;n<64;++n)packed[n/32]|=static_cast<std::uint64_t>(sampler.state[group*64+n].load(std::memory_order_relaxed)&3)<<((n%32)*2);
                        batch.push_back({now,packed[0],packed[1],(static_cast<std::uint64_t>(group)<<8)|0xfd});
                    }
                }
                for(unsigned processor=0;processor<64;++processor){
                    const auto target=processor==63?coordinator:sampler.port[processor].load(std::memory_order_relaxed);
                    if(!target)continue;
                    arm_thread_state64_t registers{};mach_msg_type_number_t count=ARM_THREAD_STATE64_COUNT;
                    if(thread_suspend(target)!=KERN_SUCCESS)continue;
                    const bool read=thread_get_state(target,ARM_THREAD_STATE64,reinterpret_cast<thread_state_t>(&registers),&count)==KERN_SUCCESS;
                    std::array<std::uint64_t,6> frames{};std::array<std::uint64_t,3> fault{};
                    if(read){
                        const auto low=sampler.stack_low[processor].load(std::memory_order_relaxed),high=sampler.stack_high[processor].load(std::memory_order_relaxed);
                        auto frame=static_cast<std::uint64_t>(arm_thread_state64_get_fp(registers));
                        for(std::size_t depth=0;depth<frames.size();++depth){
                            if(frame<low || frame+16>high || (frame&15))break;
                            const auto* slot=reinterpret_cast<const std::uint64_t*>(frame);
                            frames[depth]=slot[1]&UINT64_C(0x00007fffffffffff);
                            if(slot[0]<=frame)break;
                            frame=slot[0];
                        }
                        const auto signal=registers.__x[2],info_at=registers.__x[3],context_at=registers.__x[4];
                        if((signal==SIGSEGV || signal==SIGBUS) && info_at>=low && info_at+sizeof(siginfo_t)<=high && context_at>=low && context_at+sizeof(ucontext_t)<=high){
                            const auto* info=reinterpret_cast<const siginfo_t*>(info_at);
                            const auto* context=reinterpret_cast<const ucontext_t*>(context_at);
                            const auto machine=reinterpret_cast<std::uint64_t>(context->uc_mcontext);
                            if(info->si_signo==static_cast<int>(signal) && machine>=low && machine+sizeof(*context->uc_mcontext)<=high)
                                fault={reinterpret_cast<std::uint64_t>(info->si_addr),static_cast<std::uint64_t>(arm_thread_state64_get_pc(context->uc_mcontext->__ss)),
                                    signal|(static_cast<std::uint64_t>(static_cast<std::uint32_t>(info->si_code)&0xffU)<<8)|
                                    (static_cast<std::uint64_t>(context->uc_mcontext->__es.__esr)<<16)};
                        }
                    }
                    thread_resume(target);
                    if(!read)continue;
                    batch.push_back({vcpu_sample_steady(),static_cast<std::uint64_t>(arm_thread_state64_get_pc(registers)),
                        static_cast<std::uint64_t>(arm_thread_state64_get_lr(registers)),
                        ((processor==63?0:sampler.owner[processor].load(std::memory_order_relaxed))<<8)|processor});
                    batch.push_back({frames[0],frames[1],frames[2],(static_cast<std::uint64_t>(processor)<<8)|0xfc});
                    batch.push_back({frames[3],frames[4],frames[5],(static_cast<std::uint64_t>(processor)<<8)|0xfb});
                    if(fault[0] || fault[1])batch.push_back({fault[0],fault[1],fault[2],(static_cast<std::uint64_t>(processor)<<8)|0xf8});
                }
                const auto now=vcpu_sample_steady();
                if(batch.size()>=8000 || now-flushed>=UINT64_C(1000000000)){
                    if(const auto* bases=sampler.mmu_bases.load(std::memory_order_relaxed))batch.push_back({bases[0],bases[1],bases[2],0xf7});
                    if(!batch.empty())std::fwrite(batch.data(),sizeof batch.front(),batch.size(),out);
                    std::fflush(out);batch.clear();flushed=now;
                }
            }
        }).detach();
    });
}
}
const char* vcpu_sample_path() noexcept {
    static const char* const value=[]()->const char* {const auto* path=std::getenv("X64ARM_TRACE_VCPU_SAMPLES");return path && *path?path:nullptr;}();
    return value;
}
void vcpu_sample_register(unsigned processor,int) noexcept {
    if(!vcpu_sample_path() || processor>=63)return;
    thread_local int registered=-1;
    if(registered==static_cast<int>(processor))return;
    registered=static_cast<int>(processor);
    const auto high=reinterpret_cast<std::uint64_t>(pthread_get_stackaddr_np(pthread_self()));
    vcpu_sampler().stack_high[processor].store(high,std::memory_order_relaxed);
    vcpu_sampler().stack_low[processor].store(high-pthread_get_stacksize_np(pthread_self()),std::memory_order_relaxed);
    vcpu_sampler().tsd[processor].store(GraphicsMutex::caller_id(),std::memory_order_relaxed);
    vcpu_sampler().port[processor].store(pthread_mach_thread_np(pthread_self()),std::memory_order_relaxed);
    try{vcpu_sampler_start();}catch(...){}
}
void vcpu_sample_register_coordinator(const GraphicsMutex* graphics) noexcept {
    if(!vcpu_sample_path() || !pthread_main_np())return;
    thread_local bool registered=false;if(registered)return;registered=true;
    const auto high=reinterpret_cast<std::uint64_t>(pthread_get_stackaddr_np(pthread_self()));
    vcpu_sampler().stack_high[63].store(high,std::memory_order_relaxed);
    vcpu_sampler().stack_low[63].store(high-pthread_get_stacksize_np(pthread_self()),std::memory_order_relaxed);
    vcpu_sampler().tsd[63].store(GraphicsMutex::caller_id(),std::memory_order_relaxed);
    vcpu_sampler().graphics.store(graphics,std::memory_order_relaxed);
    vcpu_sampler().coordinator.store(pthread_mach_thread_np(pthread_self()),std::memory_order_relaxed);
    try{vcpu_sampler_start();}catch(...){}
}
// 非 vCPU 的宿主執行緒（D3D12 提交 62、D3D11 命令串流 61）：同樣取樣 PC 與堆疊，擁有者固定為 0。
void vcpu_sample_register_named(unsigned index) noexcept {
    if(!vcpu_sample_path() || index>=63)return;
    const auto high=reinterpret_cast<std::uint64_t>(pthread_get_stackaddr_np(pthread_self()));
    auto& sampler=vcpu_sampler();
    sampler.stack_high[index].store(high,std::memory_order_relaxed);
    sampler.stack_low[index].store(high-pthread_get_stacksize_np(pthread_self()),std::memory_order_relaxed);
    sampler.tsd[index].store(GraphicsMutex::caller_id(),std::memory_order_relaxed);
    sampler.port[index].store(pthread_mach_thread_np(pthread_self()),std::memory_order_relaxed);
    try{vcpu_sampler_start();}catch(...){}
}
void vcpu_sample_memory(const std::uintptr_t* bases) noexcept {vcpu_sampler().mmu_bases.store(bases,std::memory_order_relaxed);}
void vcpu_sample_owner(std::uint64_t processor,std::uint64_t thread) noexcept {
    if(processor<63)vcpu_sampler().owner[processor].store(thread,std::memory_order_relaxed);
}
void vcpu_sample_thread_state(std::uint64_t thread,std::uint8_t state) noexcept {
    if(thread<4096)vcpu_sampler().state[thread].store(state,std::memory_order_relaxed);
}
// 批次選取後整表重寫：未選入的 vCPU 擁有者清為 0（閒置），避免沿用離開者。
void vcpu_sample_batch(std::span<GuestState* const> contexts,const std::uint64_t* ids) noexcept {
    auto& sampler=vcpu_sampler();std::uint64_t used=0;
    for(std::size_t n=0;n<contexts.size();++n){
        const auto processor=contexts[n]->processor_id;if(processor>=63)continue;
        sampler.owner[processor].store(ids[n],std::memory_order_relaxed);used|=UINT64_C(1)<<processor;
        if(ids[n]<4096)sampler.state[ids[n]].store(1,std::memory_order_relaxed);
    }
    for(unsigned processor=0;processor<61;++processor)if(!(used&(UINT64_C(1)<<processor)))sampler.owner[processor].store(0,std::memory_order_relaxed);
}
}
namespace {
struct EventOperationRecord {std::uint64_t ticks{},handle{},caller{};char operation{};};
struct EventOperationLog {std::array<EventOperationRecord,4096> records{};std::uint64_t next{};};
std::mutex event_operation_lock;
std::map<std::uint64_t,EventOperationLog> event_operation_logs;
}
void WindowsServices::trace_event_operation(char operation,std::uint64_t handle,std::uint64_t thread,std::uint64_t caller) const {
    static const bool enabled=std::getenv("X64ARM_TRACE_THREAD_DUMP")!=nullptr;
    if(detail::vcpu_sample_path()){
        if(operation=='D' || operation=='d'){detail::vcpu_sample_owner(handle,thread);detail::vcpu_sample_thread_state(thread,1);}
        else if(operation=='B' || operation=='b')detail::vcpu_sample_thread_state(thread,2);
        else if(operation=='w' || operation=='t' || operation=='v' || operation=='u')detail::vcpu_sample_thread_state(thread,3);
    }
    // 診斷：X64ARM_TRACE_EVENT_WAIT_CALLER=<返回位址（十六進位）>：從該呼叫點進入等待的 handle 列入觀察，之後對它們的
    // 設定／重設／等待／取得即時印到 stderr（不受每執行緒紀錄環的筆數限制），用來找出應喚醒某個等待者的設定者與次數。
    static const std::uint64_t watch_caller=[] {const auto* value=std::getenv("X64ARM_TRACE_EVENT_WAIT_CALLER");return value && *value?std::strtoull(value,nullptr,16):0ULL;}();
    if(!enabled && !watch_caller)return;
    // 診斷：X64ARM_TRACE_THREAD_DUMP_TRIGGER=<檔案>：檔案出現後才開始記錄（每 0.2 秒最多查一次），避免記錄成本改變讀檔期的執行緒先後。
    static const char* const trigger=std::getenv("X64ARM_TRACE_THREAD_DUMP_TRIGGER");
    if(trigger && !watch_caller){
        static std::atomic<bool> armed{};static std::atomic<std::uint64_t> next_check{};
        if(!armed.load(std::memory_order_relaxed)){
            const auto now=detail::monotonic_ticks();
            if(now<next_check.load(std::memory_order_relaxed))return;
            next_check.store(now+UINT64_C(2000000),std::memory_order_relaxed);
            if(::access(trigger,F_OK))return;
            armed.store(true,std::memory_order_relaxed);
        }
    }
    const std::lock_guard guard(event_operation_lock);
    if(watch_caller){
        static std::set<std::uint64_t> watched;
        if(operation=='B' && caller==watch_caller)watched.insert(handle);
        if(watched.contains(handle))std::fprintf(stderr,"[event_watch] us=%llu op=%c handle=%llx thread=%llu caller=%llx\n",
            static_cast<unsigned long long>(detail::monotonic_ticks()/10),operation,static_cast<unsigned long long>(handle),static_cast<unsigned long long>(thread),static_cast<unsigned long long>(caller));
        if(!enabled)return;
    }
    auto& log=event_operation_logs[thread];
    log.records[log.next++%log.records.size()]={detail::monotonic_ticks(),handle,caller,operation};
}
// 物件等待的進入序號：被撤銷後在同一呼叫點重新進入時沿用原位置，其餘排到隊尾。
std::uint64_t WindowsServices::object_wait_entry_order(GuestThread& thread,const GuestState& state) {
    const auto revoked=std::exchange(thread.revoked_wait,{});
    return revoked.order && revoked.rip==state.rip.value && revoked.rsp==state.gpr[4]?revoked.order:++object_wait_order_;
}
// 只算反覆使用的鎖：從建立起一直持有、沒有釋放過的鎖（Unreal 引擎的主執行緒整個行程都持有單一執行個體的具名 mutex）沒有其他人會等，
// 不會形成持鎖換手要避免的情況。原本也算進來，主執行緒每次 SetEvent 都交出 vCPU（FINAL FANTASY VII REBIRTH 每幀約 60 次）。
// X64ARM_MUTEX_WAKE_HANDOFF_ANY=1 恢復舊判斷供對照。
bool WindowsServices::owns_local_mutex(std::uint64_t thread) const {
    static const bool any=[] {const auto* value=std::getenv("X64ARM_MUTEX_WAKE_HANDOFF_ANY");return value && std::string_view(value)=="1";}();
    return std::any_of(runtime_.mutex_objects.begin(),runtime_.mutex_objects.end(),[&](const auto& entry){
        return !entry.second.shared && entry.second.owner==thread && (any || entry.second.reused);});
}
bool WindowsServices::mutex_has_waiters(std::uint64_t mutex) const {
    for(const auto& [id,thread]:live_items()){
        (void)id;if(thread.status!=ThreadStatus::Waiting)continue;
        for(const auto handle:thread.wait.handles){
            const auto object=runtime_.wait_objects.find(handle);
            if(object!=runtime_.wait_objects.end() && object->second.kind==WaitObject::Kind::Mutex && object->second.mutex==mutex)return true;
        }
    }
    return false;
}
// 互斥鎖釋放到無人持有時，第一個等待者立即成為擁有者（Windows 的 mutant 交接）：不留「已釋放、尚無擁有者」的空窗讓後到者插隊。
void WindowsServices::hand_off_released_mutex(GuestMemory& memory,std::uint64_t mutex) {
    static const bool enabled=[] {const auto* value=std::getenv("X64ARM_MUTEX_HANDOFF");return !value || std::string_view(value)!="0";}();
    if(enabled && mutex_has_waiters(mutex))(void)resolve_thread_waits(memory,ThreadWakeScope::Objects);
    // 釋放鎖的下一步常是接著取另一把鎖（把工作放進佇列後才登記計數）：多核 Windows 上釋放者繼續跑，被交接的執行緒要過喚醒延遲才動。
    // 單一 vCPU 若在這個邊界換人，對方會先處理完剛放入的工作，計數減到不存在的項目，等待者永遠等不到完成事件（咲稻姬讀檔停滯）。
    // 緊接的邊界不換人（含等待期限與時間片）；下一次等待照常輪替，那時呼叫端已取得它要的鎖。X64ARM_RELEASE_PREEMPT_GRACE_US=0 關閉。
    static const std::uint64_t release_grace=[] {const auto* value=std::getenv("X64ARM_RELEASE_PREEMPT_GRACE_US");return value && *value?std::strtoull(value,nullptr,10)*10U:UINT64_C(500);}();
    if(release_grace)threads_.preempt_not_before=detail::monotonic_ticks()+release_grace;
}
void WindowsServices::trace_guest_thread_waits(std::FILE* out,const GuestMemory* memory) const {
#if !defined(_WIN32)
    const auto ticks=detail::monotonic_ticks();
    for(const auto& [id,thread]:threads_.items){
        if(thread.status==ThreadStatus::Exited)continue;
        std::fprintf(out,"  id=%llu tid=0x%llx prio=%d status=%d suspended=%d kind=%d remaining_ms=%lld name=%s rip=0x%llx api=%s\n",
            static_cast<unsigned long long>(id),static_cast<unsigned long long>(thread_identifier(id)),thread.effective_priority(runtime_.process_priority_class,runtime_.process_background),static_cast<int>(thread.status),thread.suspended?1:0,static_cast<int>(thread.wait.kind),
            thread.wait.deadline==UINT64_MAX?-1LL:static_cast<long long>((thread.wait.deadline>ticks?thread.wait.deadline-ticks:0)/10000),
            utf16_to_utf8(thread.description).c_str(),static_cast<unsigned long long>(thread.context.rip.value),
            handles(thread.context.rip)?std::string(name(thread.context.rip)).c_str():"");
        // 僅既有診斷快照讀取：區分防飢餓資格、親和性、未完成控制請求與 CPU 陷阱，
        // 避免只由 Runnable 或舊 RIP 推論實際卡點；不改任何排程狀態。
        const auto pending=resident_service_requests_.find(id);
        std::fprintf(out,"    scheduling: dispatch_prio=%d last_dispatch_age_ms=%llu affinity=0x%llx processor_saved=%u pending_rip=0x%llx trap=%d preempt_pending=%d current=%d\n",
            dispatch_priority(thread,runtime_.process_priority_class,runtime_.process_background,ticks),
            static_cast<unsigned long long>((ticks>=thread.last_dispatch_ticks?ticks-thread.last_dispatch_ticks:0)/10000),
            static_cast<unsigned long long>(thread.affinity),thread.context.processor_id,
            static_cast<unsigned long long>(pending==resident_service_requests_.end()?0:pending->second.value),
            thread.context.pending_cpu_trap?1:0,&thread.context==resident_preempt_pending_?1:0,id==threads_.current?1:0);
        if(detail::api_ring_enabled()){
            const auto now_ms=static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count());
            for(const auto& item:detail::api_ring_snapshot(thread.context.reg(Gpr::Rsp))){const GuestAddress entry{item[0]&~(3ULL<<62)};
                std::fprintf(out,"    api_ring age_ms=%llu %s%s a0=%llx a1=%llx\n",static_cast<unsigned long long>(now_ms-item[3]),(item[0]>>63)?"w:":((item[0]>>62)&1U)?"c:":"",handles(entry)?std::string(name(entry)).c_str():"?",
                    static_cast<unsigned long long>(item[1]),static_cast<unsigned long long>(item[2]));}
        }
        if(memory){
            // 僅在明確啟用的等待診斷中記錄快照；可辨識自旋鎖指標，不暫停或修改客體。
            std::fputs("    registers:",out);
            static constexpr const char* register_names[]{"rax","rcx","rdx","rbx","rsp","rbp","rsi","rdi","r8","r9","r10","r11","r12","r13","r14","r15"};
            for(unsigned index=0;index<16;++index)
                std::fprintf(out," %s=%llx",register_names[index],static_cast<unsigned long long>(thread.context.gpr[index]));
            std::fputc('\n',out);
            // 起始常式與堆疊頂端 24 個 qword（離線再依模組範圍篩出返回位址）；讀不到的頁停止。
            std::fprintf(out,"    entry=0x%llx rsp=0x%llx stack=",static_cast<unsigned long long>(thread.entry),static_cast<unsigned long long>(thread.context.gpr[4]));
            for(unsigned i=0;i<24;++i){
                try{std::fprintf(out,"%llx ",static_cast<unsigned long long>(memory->load(GuestAddress{thread.context.gpr[4]+i*8ULL},64)));}
                catch(...){break;}
            }
            std::fputc('\n',out);
            // 診斷：X64ARM_THREAD_DUMP_MEMORY=「項目,項目…」，項目為「暫存器+位移:長度」或「[暫存器+位移]+位移:長度」（一層解參考，位移為十六進位，
            // 長度為十進位位元組、上限 256）。依各執行緒保存的暫存器傾印客體記憶體，用來讀出自旋迴圈所等待的旗標或遮罩；只讀取。
            static const std::string spec=[] {const auto* value=std::getenv("X64ARM_THREAD_DUMP_MEMORY");return value?std::string(value):std::string();}();
            if(!spec.empty()){
                const auto reg_value=[&](std::string_view name,std::uint64_t& value){
                    for(unsigned index=0;index<16;++index)if(name==register_names[index]){value=thread.context.gpr[index];return true;}
                    if(name=="rip"){value=thread.context.rip.value;return true;}
                    // 「0x」開頭為絕對客體位址（例如讀取執行期才解密的程式碼）；只在第一條執行緒列出，避免重複。
                    if(name.starts_with("0x")){
                        if(&thread!=&threads_.items.begin()->second)return false;
                        const auto parsed=std::from_chars(name.data()+2,name.data()+name.size(),value,16);
                        return parsed.ec==std::errc{} && parsed.ptr==name.data()+name.size();
                    }
                    return false;
                };
                const auto hex=[](std::string_view text,std::uint64_t& value){
                    if(text.starts_with("0x"))text.remove_prefix(2);
                    if(text.empty())return false;
                    const auto parsed=std::from_chars(text.data(),text.data()+text.size(),value,16);
                    return parsed.ec==std::errc{} && parsed.ptr==text.data()+text.size();
                };
                std::size_t begin=0;
                while(begin<spec.size()){
                    const auto end=std::min(spec.find(',',begin),spec.size());std::string_view item(spec.data()+begin,end-begin);begin=end+1;
                    std::size_t length=8;
                    if(const auto colon=item.find(':');colon!=item.npos){
                        unsigned parsed=0;const auto text=item.substr(colon+1);
                        if(std::from_chars(text.data(),text.data()+text.size(),parsed).ec==std::errc{})length=std::min(256U,parsed);
                        item=item.substr(0,colon);
                    }
                    std::uint64_t address=0;bool valid=true;
                    const auto base_and_offset=[&](std::string_view expr,std::uint64_t& value){
                        const auto plus=expr.find('+');std::uint64_t offset=0;
                        if(!reg_value(expr.substr(0,plus),value))return false;
                        if(plus!=expr.npos){if(!hex(expr.substr(plus+1),offset))return false;value+=offset;}
                        return true;
                    };
                    if(item.starts_with('[')){
                        const auto close=item.find(']');
                        if(close==item.npos || !base_and_offset(item.substr(1,close-1),address))valid=false;
                        else try{
                            address=memory->load(GuestAddress{address},64);
                            const auto rest=item.substr(close+1);std::uint64_t offset=0;
                            if(rest.starts_with('+')){if(hex(rest.substr(1),offset))address+=offset;else valid=false;}
                        }catch(...){valid=false;}
                    }else valid=base_and_offset(item,address);
                    if(!valid){std::fprintf(out,"    memory %.*s：無法解析\n",static_cast<int>(item.size()),item.data());continue;}
                    std::vector<std::uint8_t> bytes(length);
                    try{memory->read(GuestAddress{address},bytes);}catch(...){std::fprintf(out,"    memory %.*s @%llx：無法讀取\n",static_cast<int>(item.size()),item.data(),static_cast<unsigned long long>(address));continue;}
                    std::fprintf(out,"    memory %.*s @%llx =",static_cast<int>(item.size()),item.data(),static_cast<unsigned long long>(address));
                    for(std::size_t i=0;i+8<=bytes.size();i+=8){std::uint64_t word=0;std::memcpy(&word,bytes.data()+i,8);std::fprintf(out," %016llx",static_cast<unsigned long long>(word));}
                    for(std::size_t i=bytes.size()/8*8;i<bytes.size();++i)std::fprintf(out," %02x",bytes[i]);
                    std::fputc('\n',out);
                }
            }
        }
        for(const auto handle:thread.wait.handles){
            const auto object=runtime_.wait_objects.find(handle);
            if(object==runtime_.wait_objects.end()){
                // 臨界區段：印出鎖字組、遞迴次數與擁有者 TID（對照各執行緒列的 tid），找出卡住的持有者。
                const auto section=runtime_.critical_sections.find(handle);
                if(memory && section!=runtime_.critical_sections.end()){
                    try{
                        std::fprintf(out,"    critical=0x%llx guest=%d word=0x%x recursion=%u owner_tid=0x%llx host_owner=%llu\n",static_cast<unsigned long long>(handle),section->second.guest?1:0,
                            static_cast<unsigned>(memory->load(GuestAddress{handle+(x86_?4:8)},32)),static_cast<unsigned>(memory->load(GuestAddress{handle+(x86_?8:12)},32)),
                            static_cast<unsigned long long>(memory->load(GuestAddress{handle+(x86_?12:16)},x86_?32:64)),static_cast<unsigned long long>(section->second.owner));
                        continue;
                    }catch(...){}
                }
                if(memory && thread.wait.kind==ThreadWaitKind::Condition){
                    // 條件變數等待：handles＝{條件變數, 鎖}；印出已通知／逾時旗標與兩個客體字組（SRW 字組 bit0 獨占、bit1 等待、>>2 共用數）。
                    try{
                        const auto word=memory->load(GuestAddress{handle},x86_?32:64);const bool lock=handle!=thread.wait.handles.front();
                        std::fprintf(out,"    %s=0x%llx word=0x%llx signaled=%d timed_out=%d critical=%d shared=%d\n",lock?"lock":"condition",
                            static_cast<unsigned long long>(handle),static_cast<unsigned long long>(word),thread.wait.signaled?1:0,thread.wait.timed_out?1:0,
                            thread.wait.critical?1:0,thread.wait.shared?1:0);
                        continue;
                    }catch(...){}
                }
                if(memory && thread.wait.kind==ThreadWaitKind::Slim){
                    try{
                        const auto word=memory->load(GuestAddress{handle},x86_?32:64);
                        std::fprintf(out,"    srw=0x%llx word=0x%llx exclusive=%u waiters=%u readers=%llu\n",
                            static_cast<unsigned long long>(handle),static_cast<unsigned long long>(word),
                            unsigned(word&1),unsigned((word>>1)&1),static_cast<unsigned long long>(word>>2));
                        // 獨占持有者記在各執行緒的 TEB（srw_word.hpp）。鎖字組仍為獨占卻沒有存活的持有者，代表持有者已結束或釋放遺失。
                        for(const auto& [other,entry]:live_items())if(entry.teb && entry.status!=ThreadStatus::Exited){
                            std::uint64_t held=0;try{held=memory->load(GuestAddress{detail::srw_word::held_cell(entry.teb,handle,x86_)},x86_?32:64);}catch(...){}
                            if(held==handle)std::fprintf(out,"      srw_holder=%llu status=%d\n",static_cast<unsigned long long>(other),static_cast<int>(entry.status));
                        }
                        continue;
                    }catch(...){}
                }
                if(const auto target=thread_id(handle)){
                    // 執行緒 handle：印出目標執行緒與狀態，找出等誰結束。
                    std::fprintf(out,"    handle=0x%llx thread=%llu status=%d\n",static_cast<unsigned long long>(handle),
                        static_cast<unsigned long long>(target),static_cast<int>(threads_.items.at(target).status));continue;
                }
                std::fprintf(out,"    handle=0x%llx (非等待物件)\n",static_cast<unsigned long long>(handle));continue;
            }
            const auto& state_object=runtime_.wait_state(object->second);
            std::fprintf(out,"    handle=0x%llx kind=%d signaled=%d manual=%d count=%u shared_fd=%d name=%s\n",
                static_cast<unsigned long long>(handle),static_cast<int>(object->second.kind),state_object.signaled()?1:0,
                state_object.manual_reset?1:0,state_object.count,runtime_.wait_lock_descriptor(object->second),
                utf16_to_utf8(object->second.name).c_str());
            if(object->second.kind==WaitObject::Kind::Mutex){
                const auto& mutex=runtime_.mutex_objects.at(object->second.mutex);
                std::fprintf(out,"    mutex owner=%llu recursion=%u\n",static_cast<unsigned long long>(mutex.owner),mutex.recursion);
            }
        }
        // 這條執行緒最近的同步操作（舊到新）：S／R＝Set／Reset（小寫為 worker 路徑），B＝進入等待，W／w＝立即／解析取得，
        // t＝逾時，M＝ReleaseMutex，b／v＝其他等待的開始／完成（handle 欄為等待種類，caller 欄為第一個等待位址），u＝被喚醒時的目前執行緒，
        // D／d＝單槽換手／重選取得 vCPU（handle 欄為 vCPU 編號），L／l＝ReleaseSemaphore（小寫為 worker 路徑），F＝Present，
        // C＝經協調權完成的服務（handle 欄為第一參數、caller 欄為服務位址）；其餘 caller 為返回位址（D／d 為續跑位址）。
        // 格式：操作 handle caller 距今微秒。game-tools/critpath.py 由 Present 倒推每幀關鍵路徑。
        {
            const std::lock_guard guard(event_operation_lock);
            const auto log=event_operation_logs.find(id);
            if(log!=event_operation_logs.end() && log->second.next){
                std::fputs("    ops:",out);
                const auto count=std::min<std::uint64_t>(log->second.next,log->second.records.size());
                for(auto at=log->second.next-count;at<log->second.next;++at){
                    const auto& record=log->second.records[at%log->second.records.size()];
                    std::fprintf(out," %c%llx/%llx/%llu",record.operation,static_cast<unsigned long long>(record.handle),static_cast<unsigned long long>(record.caller),static_cast<unsigned long long>((ticks-record.ticks)/10));
                }
                std::fputc('\n',out);
            }
        }
    }
#else
    (void)out;(void)memory;
#endif
}
namespace detail {std::atomic<bool>& thread_busy_stop() noexcept {static std::atomic<bool> value{};return value;}}
std::uint64_t WindowsServices::resident_parallel_wakeup_ns(std::span<GuestState* const> contexts) const {
    // 診斷：每毫秒取樣各客體執行緒是否可執行，每 10 秒輸出前列，用來判斷哪條執行緒限制幀率。讀取不與協調者同步，只作統計。X64ARM_TRACE_THREAD_BUSY=1 開啟。
    static const bool thread_busy=std::getenv("X64ARM_TRACE_THREAD_BUSY")!=nullptr;
    if(thread_busy){
        static std::once_flag started;
        std::call_once(started,[this]{std::thread([this]{
            std::map<std::uint64_t,std::array<std::uint64_t,2>> counts;std::uint64_t samples=0,runnable_total=0;
            auto next=std::chrono::steady_clock::now()+std::chrono::seconds(10);
            for(;;){
                std::this_thread::sleep_for(std::chrono::milliseconds(1));++samples;
                if(detail::thread_busy_stop().load(std::memory_order_acquire))return; // 程序收尾：協調者要解構這些表。
                {std::unique_lock<std::mutex> lock;const auto& index=resident_thread_index(lock);
                    for(const auto& [id,thread]:index.live){
                        if(thread->status==ThreadStatus::Runnable && !thread->suspended){++counts[id][0];++runnable_total;}
                        else if(thread->status==ThreadStatus::Waiting)++counts[id][1];
                    }}
                if(std::chrono::steady_clock::now()<next)continue;
                std::vector<std::pair<std::uint64_t,std::uint64_t>> order;for(const auto& [id,count]:counts)order.emplace_back(count[0],id);
                std::sort(order.rbegin(),order.rend());
                std::fprintf(stderr,"[thread_busy] samples=%llu avg_runnable=%.2f loader_owner=%llu loader_depth=%u",static_cast<unsigned long long>(samples),samples?double(runnable_total)/double(samples):0.0,
                    static_cast<unsigned long long>(runtime_.loader_owner),static_cast<unsigned>(runtime_.loader_depth));
                for(std::size_t i=0;i<order.size() && i<12;++i){
                    const auto found=threads_.items.find(order[i].second);
                    std::fprintf(stderr," %llu:%s=%.0f%%",static_cast<unsigned long long>(order[i].second),found==threads_.items.end()?"":utf16_to_utf8(found->second.description).c_str(),samples?100.0*double(order[i].first)/double(samples):0.0);
                }
                std::fprintf(stderr,"\n");
                {
                    // 列出這段期間幾乎沒有執行的具名執行緒在等什麼，用來查客體層面的卡死。讀取不與協調者同步，只作統計。
                    std::unique_lock<std::mutex> lock;const auto& index=resident_thread_index(lock);
                    for(const auto& [id,thread]:index.live){
                        const auto found=counts.find(id);
                        if(thread->status!=ThreadStatus::Waiting || (found!=counts.end() && found->second[0]*10>samples))continue;
                        std::string objects;
                        for(const auto handle:thread->wait.handles){
                            const auto object=runtime_.wait_objects.find(handle);
                            char text[96];
                            if(object==runtime_.wait_objects.end())std::snprintf(text,sizeof text," 0x%llx(非物件)",static_cast<unsigned long long>(handle));
                            else{const auto& state=runtime_.wait_state(object->second);std::snprintf(text,sizeof text," 0x%llx(kind=%d count=%llu)",static_cast<unsigned long long>(handle),static_cast<int>(state.kind),static_cast<unsigned long long>(state.count));}
                            objects+=text;
                        }
                        std::fprintf(stderr,"[thread_wait] %llu:%s kind=%d all=%d alertable=%d signaled=%d deadline=%llu clock=%llu rip=0x%llx callbacks=%zu objects:%s\n",static_cast<unsigned long long>(id),utf16_to_utf8(thread->description).c_str(),
                            static_cast<int>(thread->wait.kind),thread->wait.all?1:0,thread->wait.alertable?1:0,thread->wait.signaled?1:0,static_cast<unsigned long long>(thread->wait.deadline),static_cast<unsigned long long>(runtime_.clock_ticks),
                            static_cast<unsigned long long>(thread->context.rip.value),thread->callbacks.size(),objects.c_str());
                    }
                }
                counts.clear();samples=runnable_total=0;next=std::chrono::steady_clock::now()+std::chrono::seconds(10);
            }}).detach();});
    }
    // 單 worker 時核心在每次冷出口呼叫本函式（三國志 XI 每幀數千次）：同一次計算的各期限共用一次時鐘讀取（mach_continuous_time）。
    std::uint64_t now_cache=0;const auto now_ticks=[&now_cache]{if(!now_cache)now_cache=detail::monotonic_ticks();return now_cache;};
    std::size_t runnable=0,exited=0;bool waiting_for_slot=false;
    std::uint64_t deadline=UINT64_MAX;bool socket_select=false,gui_wait=false,loader_retry=false,transfer_wait=false;
    {
        std::unique_lock<std::mutex> lock;
        auto& index=resident_thread_index(lock);
        for(const auto& [id,thread]:index.live){
            if(thread->status==ThreadStatus::Runnable && !thread->suspended){
                ++runnable;
                // 停駐者仍佔一個位置，不能用 runnable 總數和陣列大小推論每一條都在執行。
                // 協調者的活體位址與執行緒表副本不同，用目前執行緒的鍵排除。
                if(contexts.size()>1 && !waiting_for_slot && id!=threads_.current)
                    waiting_for_slot=std::find(contexts.begin(),contexts.end(),&thread->context)==contexts.end();
            }
            else if(thread->status==ThreadStatus::Waiting){
                deadline=std::min(deadline,thread->wait.deadline);
                // 事件或號誌的等待者可能已讓出位置，沒有自己的計時器。只補一次被限頻的檢查，
                // 不依賴下一個 API、外部喚醒或另一條執行緒的時間片。
                if(resident_object_wake_deferred_ && thread->wait.kind==ThreadWaitKind::Objects)
                    deadline=std::min(deadline,resident_object_wake_after_);
                if(lock_retry_recheck_ticks_ && (thread->wait.kind==ThreadWaitKind::Slim || thread->wait.kind==ThreadWaitKind::CriticalRetry))
                    deadline=std::min(deadline,lock_retry_recheck_ticks_);
                socket_select=socket_select || thread->wait.kind==ThreadWaitKind::SocketSelect;
                gui_wait=gui_wait || thread->wait.kind==ThreadWaitKind::GuiInput;
                loader_retry=loader_retry || thread->wait.kind==ThreadWaitKind::LoaderRetry;
                transfer_wait=transfer_wait || thread->wait.kind==ThreadWaitKind::HandleTransfer || thread->wait.kind==ThreadWaitKind::RemoteSnapshot;
            }
            else if(thread->status==ThreadStatus::Exited)++exited;
        }
        if(exited*2>index.live.size())index.stale=true;
    }
    // 全部客體執行緒都在等待、但仍有網路就緒狀態要輪詢（WSAEventSelect／WSAAsyncSelect 監看、重疊 socket 收發、
    // accept、名稱解析、select）時，比照一般排程迴圈的外部等待，以輪詢上限（預設 1 ms）喚醒協調者。
    // 否則資料抵達後沒有任何事件喚醒，要等到下一個客體計時器才被發現：Steam 熱啟動的 webhelper 網路程序
    // 等 Steam.exe 的 loopback websocket 回覆，曾因此整個程序樹閒置 3～10 秒。只在完全閒置時縮短，
    // 有客體運算時不增加協調者中斷。
    // X64ARM_RESIDENT_NETWORK_POLL=0 關閉，供同引擎對照。
    static const bool network_poll=[] {const auto* value=std::getenv("X64ARM_RESIDENT_NETWORK_POLL");return !value || std::string_view(value)!="0";}();
    const auto& network=runtime_.network;
    const bool network_wait=network_poll && !runnable && (socket_select || !gui_.socket_watches.empty() || !network.pending_socket_io.empty() ||
        !network.pending_icmp.empty() || !network.pending_accepts.empty() || !network.resolvers.empty() || !network.pending_lookups.empty());
    // 尚未取得 worker 的 runnable 必須獲得排程；全部正在運算時不啟用時間片。單一常駐框架依目前
    // 執行緒時間片的絕對期限（排程時設定），不可每次進入本體都重新起算：頻繁冷出口會讓相對期限
    // 不斷順延而永不觸發。多 worker 仍以 5 ms 讓尚未取得 worker 的 runnable 獲得排程。
    std::uint64_t wake=0;
    if(waiting_for_slot || runnable>contexts.size()){
        if(contexts.size()==1 && threads_.slice_deadline!=UINT64_MAX && resident_preempt_enabled()){
            const auto now=now_ticks();
            const auto due=std::max(threads_.slice_deadline,threads_.preempt_not_before);
            wake=due>now?std::min<std::uint64_t>(due-now,UINT64_MAX/100)*100:1;
        }else{
            // 多 worker：等不到 slot 的 runnable 最遲 5 ms 輪替。逾時本地處理開啟（X64ARM_RESIDENT_PREEMPT_SLOT=1）時
            // 改在 worker 最早到期的平行時間片判斷；未到期的逾時不停止
            // worker。已到期卻沒換手的 slot（沒有親和性允許的候選）不計，避免期限落在過去讓協調者持續逾時空轉。
            wake=5000000;
            static const bool slice_wake=[] {const auto* value=std::getenv("X64ARM_RESIDENT_PREEMPT_SLOT");return value && std::string_view(value)=="1";}();
            const auto now=now_ticks();
            auto earliest=UINT64_MAX;
            // slot 0 的活體時間片保存在排程器，漏算時每次換手都會等滿 5 ms 的保底間隔。
            if(slice_wake && contexts.size()>1 && preempt_current_enabled() && !resident_current_parked_){
                const auto due=std::max(threads_.slice_deadline,threads_.preempt_not_before);
                if(due>now)earliest=due;
            }
            for(std::size_t k=1;k<contexts.size();++k){
                const auto found=threads_.items.find(resident_context_key(*contexts[k]));
                if(found!=threads_.items.end() && found->second.parallel_slice_deadline>now)earliest=std::min(earliest,found->second.parallel_slice_deadline);
            }
            if(slice_wake && earliest!=UINT64_MAX)wake=std::min(wake,std::min<std::uint64_t>(earliest-now,UINT64_MAX/100)*100);
        }
    }
    resident_wait_deadline_=deadline;
    // 可等待計時器只在 wake_threads 推進。服務本地化後全停變少，不能再靠全停順帶輪詢：以最早到期的計時器喚醒協調者（等待者被換下時不在 contexts 內，下面的保險涵蓋不到）。
    {
        std::uint64_t timer_due=UINT64_MAX;
        for(const auto handle:runtime_.wait_objects.timers()){
            const auto found=runtime_.wait_objects.find(handle);if(found==runtime_.wait_objects.end())continue;
            const auto& object=runtime_.wait_state(found->second);
            if(object.active)timer_due=std::min(timer_due,object.due);
        }
        if(timer_due!=UINT64_MAX){
            const auto now=now_ticks();const auto until=timer_due>now?std::min<std::uint64_t>(timer_due-now,UINT64_MAX/100)*100:1;
            wake=wake?std::min(wake,until):until;
        }
    }
    if(!queue_timers_.empty() || threadpool_ || !pending_work_items_.empty()){
        const auto now=now_ticks();
        if(const auto due=resident_callback_wake_ticks(now,runnable!=0);due!=UINT64_MAX){
            const auto until=due>now?std::min<std::uint64_t>(due-now,UINT64_MAX/100)*100:1;
            wake=wake?std::min(wake,until):until;
        }
    }
    // 物件等待停駐的保險（見 resident_runnable_waiting）：有停駐中的物件等待時，協調者至少每個保險間隔醒來核對一次。
    // 依 slot 上客體的執行緒鍵比對，不比對執行緒表的 context 位址：slot 0 的活體狀態在協調者持有的 GuestState，
    // 停駐時存回的是執行緒表副本，位址比對永遠找不到它，保險不啟動、期限無限，其他等待（例如 LoaderRetry）就永遠不再解析
    //（死亡擱淺 2 vCPU 開窗前卡死）。
    if(const auto mode=resident_park_mode();mode==1 || mode==3){
        std::unique_lock<std::mutex> lock;const auto& index=resident_thread_index(lock);
        for(const auto* context:contexts){
            // 此處已持有索引鎖；協調者的活體 context 以目前客體執行緒識別。
            const auto key=index.contexts.find(context);
            const auto found=threads_.items.find(key==index.contexts.end()?threads_.current:key->second);
            if(found!=threads_.items.end() && found->second.status==ThreadStatus::Waiting && (found->second.wait.kind==ThreadWaitKind::Objects ||
               (found->second.wait.kind==ThreadWaitKind::Completion && runnable && (!pending_file_io_.empty() || !runtime_.network.pending_socket_io.empty())))){
                const auto poll=resident_park_poll_ticks()*100;wake=wake?std::min(wake,poll):poll;break;
            }
        }
    }
    // 等載入器鎖的執行緒（LoaderRetry）沒有期限、也沒有事件喚醒，只能靠等待解析把它轉回 runnable：鎖已釋放時立即解析，
    // 仍有持有者時以停駐保險間隔輪詢。原本只在全停後的完整排程順帶解析，平行批次一直不全停時新執行緒的 DllMain 永遠等不到。
    if(loader_retry){
        const auto poll=runtime_.loader_owner?resident_park_poll_ticks()*100:UINT64_C(1000);
        wake=wake?std::min(wake,poll):poll;
    }
    // 有執行緒等 GUI 輸入時，協調者至少每毫秒解析一次（見 resident_resolve_waits），與單控制器的 GUI 輪詢間隔相同。
    if(native_gui_ && gui_wait)wake=wake?std::min<std::uint64_t>(wake,1000000):1000000;
    if(deadline!=UINT64_MAX){
        const auto now=now_ticks();
        const auto remaining=deadline>now?std::min<std::uint64_t>(deadline-now,UINT64_MAX/100)*100:1;
        wake=wake?std::min(wake,remaining):remaining;
    }
    // 音訊已有實際播放進度與下一個事件期限；沿同一獨立中斷計時器喚醒，
    // 不等待其他客體計時器，也不在正常產碼加入配額、時鐘讀取或裝置輪詢。
    if(const auto audio=wasapi_wakeup_ns())wake=wake?std::min(wake,audio):audio;
    // XAudio 混音原本只在完整排程推進（poll_xaudio＋派送 Work 回呼）；平行批次一直不全停時混音停下，等音訊回呼的客體跟著卡住
    //（FINAL FANTASY XIII 2 vCPU 讀檔：唯一的 worker 上有執行緒純運算輪詢，音訊在約 50 秒前停止）。以緩衝餘量喚醒協調者，
    // 由 resident_resolve_waits 推進。X64ARM_AUDIO_XAUDIO_RESIDENT_WAKE=0 關閉。
    if(xaudio_resident_wake())if(const auto mix=xaudio_wakeup_ns())wake=wake?std::min(wake,mix):mix;
    // 已排入但還沒派送的回呼：有閒置工作執行緒時由等待解析立即派送；沒有時等保險間隔要求全停，由完整排程建立執行緒。
    // 引擎有未完成的 Work 時上面不回報期限，少了這項協調者會一直睡下去。
    if(xaudio_resident_wake() && runtime_.host_clock && wave_dispatch_pending()){
        const auto now=now_ticks(),floor=resident_full_poll_ticks_+resident_callback_grace_ticks;
        const auto until=idle_wait_worker_available(std::max(UINT64_C(65536),runtime_.image.stack_size))?UINT64_C(1):floor>now?(floor-now)*100:UINT64_C(500000);
        wake=wake?std::min(wake,until):until;
    }
    if(const auto gpu=gpu_signal_wakeup_ns())wake=wake?std::min(wake,gpu):gpu;
    if(const auto card=smart_card_wakeup_ns())wake=wake?std::min(wake,card):card;
    // 等顯示緩衝的 Present（PresentRetry）：緩衝在垂直同步時釋出，沒有事件喚醒協調者；以 X64ARM_PRESENT_WAIT_POLL_US
    // （預設 250，與 GPU 完成通知相同）輪詢，等待者的期限只是保底，不在輪詢時改動。雙人成行交錯對照：500 µs 時 35.47 對關閉 35.81 fps，
    // 250 µs 時 35.80（喚醒延遲落在渲染執行緒的關鍵路徑上）。
    if(!present_waits_.empty()){
        static const std::uint64_t poll=[] {const auto* value=std::getenv("X64ARM_PRESENT_WAIT_POLL_US");
            return std::max<std::uint64_t>(50,value?std::strtoull(value,nullptr,10):250)*1000;}();
        wake=wake?std::min(wake,poll):poll;
    }
    // 背景編譯經共用喚醒世代通知；未加入共用工作階段或未啟用事件喚醒時，仍以 1 ms 輪詢票號。
    if(!shader_waits_.empty() || !host_task_waits_.empty())wake=wake?std::min<std::uint64_t>(wake,1000000):1000000;
    if(network_wait){
        const auto poll=external_wait_poll_limit()*100;
        wake=wake?std::min(wake,poll):poll;
    }
    // 診斷：X64ARM_TRACE_PARALLEL_WAKE=1 統計短期限（<1 ms）由哪個來源決定，每 2 秒輸出一次。
    // 跨程序 handle 轉移（DuplicateHandle 到其他程序、對方向本程序匯入／匯出）：有執行緒在等對方回覆，或最近收過其他程序的請求時，
    // 以短期限喚醒協調者，在不全停的等待解析中輕量排空轉移通道。原本客體運算期間不監看外部通知，轉移要等忙碌的 worker
    // 在時間片到期（5 ms）交回狀態才處理：程序內有一條運算執行緒時，跨程序 DuplicateHandle 一來一回約 8 ms（閒置時 0.12 ms），
    // Chromium 的 Mojo 每次傳遞共享記憶體都經過它。X64ARM_RESIDENT_TRANSFER_POLL_US 設定期限（見 resident_transfer_poll_ns）。
    const auto transfer_poll=resident_transfer_poll_ns();
    // 管道重疊 I/O 同理：對端寫入只推進 session 喚醒世代，客體運算期間原本要等該等待自己的輪詢期限或全停才完成
    //（有一條運算執行緒時管道往返 1.3～2.4 ms，閒置 0.03 ms）。有待完成的管道 I/O 且有客體在運算時縮短期限，
    // 由等待解析在世代改變時輪詢。
    // 這裡只看有沒有待完成的 I/O（單 worker 時本函式在冷出口呼叫，不取映射鎖）；是否為管道由等待解析的預檢在讀鎖下確認。
    // 只在最近真的有管道重疊 I/O 完成時縮短（通訊頻繁的通道）；長時間待命的讀取不讓協調者持續短期限醒來。
    if(resident_pipe_poll_ns() && runnable && runtime_.host_clock && handle_transfers_ && !pending_file_io_.empty() &&
       detail::transfer_pipe_recent(*handle_transfers_))
        wake=wake?std::min(wake,resident_pipe_poll_ns()):resident_pipe_poll_ns();
    // 全部閒置時不縮短：核心的閒置等待會直接看到外部通知並完整重排（醒來者立即取得 slot）。
    if(transfer_poll && runnable && runtime_.host_clock && handle_transfers_ && (transfer_wait || detail::transfer_recent(*handle_transfers_)))
        wake=wake?std::min(wake,transfer_poll):transfer_poll;
    static const bool trace_wake=std::getenv("X64ARM_TRACE_PARALLEL_WAKE")!=nullptr;
    if(trace_wake){
        static std::atomic<std::uint64_t> calls{},slice{},waits{},overdue{},audio_short{},network_short{},last_report{};
        ++calls;
        if(wake && wake<1000000){
            if(deadline!=UINT64_MAX && detail::monotonic_ticks()>=deadline)++overdue;
            else if(deadline!=UINT64_MAX && wake==std::min<std::uint64_t>(wake,(deadline-detail::monotonic_ticks())*100+1))++waits;
            else if(network_wait)++network_short;
            else if(runnable>contexts.size())++slice;
            else ++audio_short;
        }
        const auto now=detail::monotonic_ticks();auto previous=last_report.load();
        if(now-previous>=20000000 && last_report.compare_exchange_strong(previous,now))
            std::fprintf(stderr,"[parallel_wake] calls=%llu short_overdue=%llu short_wait=%llu short_slice=%llu short_audio=%llu short_network=%llu runnable=%zu contexts=%zu\n",
                static_cast<unsigned long long>(calls.load()),static_cast<unsigned long long>(overdue.load()),static_cast<unsigned long long>(waits.load()),
                static_cast<unsigned long long>(slice.load()),static_cast<unsigned long long>(audio_short.load()),static_cast<unsigned long long>(network_short.load()),runnable,contexts.size());
    }
#if !defined(_WIN32)
    if (idle_timeline_file()) {
        ++(wake ? run_trace.wake_set : run_trace.wake_zero);
        run_trace.last_wake = wake;
    }
    // 診斷：X64ARM_TRACE_IDLE_DUMP=<目錄> 時，常駐平行模式沒有 runnable 且下一次喚醒超過 20 ms（或無期限）
    // 就傾印各客體執行緒的等待（每程序最多每 3 秒一次）。協調者此時直接休眠，不經排程迴圈的閒置傾印。
    // 有 socket 監看的程序喚醒期限會被網路輪詢夾短，永遠達不到 20 ms；X64ARM_TRACE_IDLE_DUMP_MIN_WAKE_US 可改門檻（0 表示任何閒置）。
    static const char* const idle_dump_directory=std::getenv("X64ARM_TRACE_IDLE_DUMP");
    static const std::uint64_t idle_dump_min_wake=[] {
        const auto* value=std::getenv("X64ARM_TRACE_IDLE_DUMP_MIN_WAKE_US");
        return value && *value?std::strtoull(value,nullptr,10)*1000:UINT64_C(20000000);
    }();
    if(idle_dump_directory && !runnable && (!wake || wake>=idle_dump_min_wake)){
        static std::atomic<long long> last_dump{};
        const auto now_ms=static_cast<long long>(std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count());
        auto previous=last_dump.load();
        if(now_ms-previous>=3000 && last_dump.compare_exchange_strong(previous,now_ms)){
            const auto path=std::string(idle_dump_directory)+"/resident-idle-"+std::to_string(::getpid())+".log";
            if(auto* out=std::fopen(path.c_str(),"a")){
                std::fprintf(out,"resident_idle unix_ms=%lld wake_ns=%llu threads=%zu\n",now_ms,static_cast<unsigned long long>(wake),threads_.items.size());
                trace_guest_thread_waits(out);
                std::fclose(out);
            }
        }
    }
#endif
    static const bool debug_park=std::getenv("X64ARM_DEBUG_PARK")!=nullptr; // 暫時診斷
    if(debug_park && !runnable)std::fprintf(stderr,"[debug_park] 期限 wake_ns=%llu deadline=%llu monotonic=%llu\n",static_cast<unsigned long long>(wake),
        static_cast<unsigned long long>(deadline),static_cast<unsigned long long>(detail::monotonic_ticks()));
    return wake;
}
#endif
std::uint64_t WindowsServices::native_chain_limit() const noexcept {
    if(resident_execution_depth_)return UINT64_MAX;
    if(threads_.yield)return 0;
    if(runtime_.host_clock && adaptive_scheduler_budget())return threads_.host_instruction_budget.limit;
    return 8U * (runtime_.host_clock ? scheduler_quantum() : 512U);
}
#ifdef X64ARM_HOST_SERVICES_NATIVE_TIME_SLICE
std::uint64_t WindowsServices::native_chain_time_slice_ns() const noexcept {
    if(resident_execution_depth_)return 0;
    if(threads_.yield || !runtime_.host_clock || !clock_scheduled_slices())return 0;
    // 100 us 在原有 50..250 us 觀察間隔內；仍於每次 API／故障返回立即更新服務。
    // 有排程中的執行緒時，不把續行時限延到該執行緒的時間片之外。
    if(threads_.items.empty())return 100000;
    const auto now=detail::monotonic_ticks();
    return now<threads_.slice_deadline?std::min<std::uint64_t>(1000,threads_.slice_deadline-now)*100:0;
}
#endif
bool WindowsServices::allows_multiblock() const noexcept { return !threads_.yield; }
std::uint64_t WindowsServices::instruction_slice() const noexcept {
    if(resident_execution_depth_)return UINT64_MAX;
    return threads_.items.empty() || (runtime_.host_clock && clock_scheduled_slices()) ? UINT64_MAX : threads_.remaining;
}
void WindowsServices::after_instructions(GuestState &state, GuestMemory &memory, std::uint64_t count) {
    retired(memory, count);
#if !defined(_WIN32)
    if (idle_timeline_file())
        ++run_trace.boundaries;
#endif
    // 跨程序 handle 請求（DuplicateHandle、IsProcessInJob 等）由請求方同步等待回覆。常駐模式改以時間片排程後，
    // 忙碌中的目標要等下一次 wake_threads 才處理，請求方每次約等 1.5 ms。監看執行緒在轉移通道可讀時設旗標；
    // 這裡只多一次原子讀取，有請求才立即排空，不做完整排程或其他來源的輪詢。
    if (handle_transfer_requested())
        poll_handle_transfers(memory);
    // 主控台 Ctrl+C 待處理（SIGINT 或虛擬主控台的轉送）：單一執行緒常駐時 resident_due 不會成立，處理常式又只推進喚醒世代；
    // 在服務邊界要求一次完整排程，由 wake_threads→service_console_interrupt 處理（它會清除計數，不會每個邊界都排程）。
    if (detail::console_interrupt_pending() && !threads_.items.empty()) {
        threads_.yield = true;
        threads_.interrupt_poll = true;
    }
    if(!resident_execution_depth_ && runtime_.host_clock && adaptive_scheduler_budget())
        threads_.host_instruction_budget.observe(count,runtime_.clock_ticks);
    if (threads_.items.empty())
        return;
    threads_.items.at(threads_.current).cycles += count;
#if !defined(_WIN32)
    // 診斷：X64ARM_TRACE_THREAD_CYCLES=<目錄> 時，約每 100M 條客體指令記錄各執行緒的累計指令。
    // 只讀取排程狀態，不改變執行；未設定時只多一次靜態旗標檢查。
    static const char *const trace_directory = std::getenv("X64ARM_TRACE_THREAD_CYCLES");
    if (trace_directory) {
        static std::uint64_t traced = 0, next_report = 100'000'000;
        static std::FILE *trace_file = nullptr;
        static const auto trace_started = std::chrono::steady_clock::now();
        traced += count;
        if (traced >= next_report) {
            next_report = traced + 100'000'000;
            if (!trace_file) {
                const auto path = std::string(trace_directory) + "/threads-" + std::to_string(::getpid()) + ".log";
                trace_file = std::fopen(path.c_str(), "a");
            }
            if (trace_file) {
                const auto seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - trace_started).count();
                static const bool trace_stacks = std::getenv("X64ARM_TRACE_THREAD_STACKS") != nullptr;
                static double next_stack_report = 0;
                const bool capture_stacks = trace_stacks && seconds >= next_stack_report;
                if (capture_stacks) next_stack_report = seconds + 10;
                std::fprintf(trace_file, "t=%.3f total=%llu current=%llu\n", seconds, static_cast<unsigned long long>(traced),
                             static_cast<unsigned long long>(threads_.current));
                std::fprintf(trace_file,
                             "  idle periods=%llu total_ms=%.1f signalled=%llu (%.1f ms) timer=%llu (%.1f ms) longest_ms=%.2f "
                             "hist(<0.1ms,<0.5,<1,<5,<20,>=20ms)=%llu,%llu,%llu,%llu,%llu,%llu\n",
                             static_cast<unsigned long long>(idle_trace.periods), static_cast<double>(idle_trace.nanoseconds) / 1e6,
                             static_cast<unsigned long long>(idle_trace.signalled), static_cast<double>(idle_trace.signalled_ns) / 1e6,
                             static_cast<unsigned long long>(idle_trace.timer), static_cast<double>(idle_trace.timer_ns) / 1e6,
                             static_cast<double>(idle_trace.longest_ns) / 1e6, static_cast<unsigned long long>(idle_trace.buckets[0]),
                             static_cast<unsigned long long>(idle_trace.buckets[1]),
                             static_cast<unsigned long long>(idle_trace.buckets[2]),
                             static_cast<unsigned long long>(idle_trace.buckets[3]),
                             static_cast<unsigned long long>(idle_trace.buckets[4]),
                             static_cast<unsigned long long>(idle_trace.buckets[5]));
                static std::map<std::uint64_t, std::uint64_t> last_cycles;
                for (const auto &[id, thread] : threads_.items)
                    if (thread.cycles) {
                        const auto delta = thread.cycles - last_cycles[id];
                        last_cycles[id] = thread.cycles;
                        std::fprintf(trace_file, "  id=%llu cycles=%llu delta=%llu status=%d entry=0x%llx name=%s\n",
                                     static_cast<unsigned long long>(id), static_cast<unsigned long long>(thread.cycles),
                                     static_cast<unsigned long long>(delta), static_cast<int>(thread.status),
                                     static_cast<unsigned long long>(thread.entry),
                                     utf16_to_utf8(thread.description).c_str());
                        // 有界、唯讀的等待診斷；x64 使用原始 PE unwind 資料，不要求保留 RBP。
                        if (capture_stacks && thread.status != ThreadStatus::Exited) {
                            auto walk = id == threads_.current ? state : thread.context;
                            std::fprintf(trace_file, "    wait kind=%d deadline=%llu clock=%llu handles=",
                                         static_cast<int>(thread.wait.kind),
                                         static_cast<unsigned long long>(thread.wait.deadline),
                                         static_cast<unsigned long long>(runtime_.clock_ticks));
                            for (const auto handle : thread.wait.handles)
                                std::fprintf(trace_file, "0x%llx,", static_cast<unsigned long long>(handle));
                            std::fputc('\n', trace_file);
                            for (unsigned depth = 0; depth < 24 && walk.rip.value; ++depth) {
                                const auto pc = walk.rip.value, sp = walk.reg(Gpr::Rsp);
                                const auto api = handles(walk.rip) ? name(walk.rip) : std::string_view{};
                                std::fprintf(trace_file, "    frame=%u pc=0x%llx sp=0x%llx api=%.*s\n", depth,
                                             static_cast<unsigned long long>(pc), static_cast<unsigned long long>(sp),
                                             static_cast<int>(api.size()), api.empty() ? "" : api.data());
                                try {
                                    const RuntimeImage leaf{};
                                    const auto* image = module_image(pc, true);
                                    if (x86_ || handles(walk.rip)) {
                                        walk.rip = GuestAddress{memory.load(GuestAddress{sp}, x86_ ? 32 : 64)};
                                        walk.reg(Gpr::Rsp) += x86_ ? 4 : 8;
                                        if (x86_) break; // 不把 x86 任意堆疊資料誤認為返回位址。
                                    } else walk = virtual_unwind(memory, image ? *image : leaf, pc, walk, 0).caller;
                                    if (walk.reg(Gpr::Rsp) <= sp) break;
                                } catch (const std::exception&) { break; }
                            }
                        }
                        // 本段有明顯進度的執行緒：記錄目前 RIP 與 frame pointer 鏈上的返回位址（供事後依模組匯出歸類）。
                        if (delta >= 2'000'000) {
                            GuestState context = id == threads_.current ? state : thread.context;
                            std::fprintf(trace_file, "    rip=0x%llx", static_cast<unsigned long long>(context.rip.value));
                            auto frame = context.reg(Gpr::Rbp);
                            const unsigned width = x86_ ? 4U : 8U;
                            for (unsigned depth = 0; depth < 12 && frame; ++depth) {
                                try {
                                    const auto next = memory.load(GuestAddress{frame}, static_cast<std::uint8_t>(width * 8));
                                    const auto caller = memory.load(GuestAddress{frame + width}, static_cast<std::uint8_t>(width * 8));
                                    std::fprintf(trace_file, " 0x%llx", static_cast<unsigned long long>(caller));
                                    if (next <= frame)
                                        break;
                                    frame = next;
                                } catch (const MemoryFault &) {
                                    break;
                                }
                            }
                            std::fputc('\n', trace_file);
                        }
                    }
                std::fflush(trace_file);
            }
        }
    }
#endif
    const bool resident=resident_execution_depth_!=0;
    const bool clock_slice=!resident && runtime_.host_clock && clock_scheduled_slices();
    if(!resident && !clock_slice)threads_.remaining = count >= threads_.remaining ? 0 : threads_.remaining - count;
    // 正常 AOT 的排程只在已存在的服務／語義邊界輪替；純原生迴圈不呼叫這裡，熱迴圈不檢查配額或時間。
    // 多執行緒時不在每個邊界都做完整排程與外部事件輪詢，改在宿主時鐘時間片（與計量模式相同的
    // 2 ms×優先序）到期或明確 yield 時輪替。retired() 對小批次延後同步時鐘，這裡直接讀單調時鐘；
    // 尚未設定截止點（UINT64_MAX）視為到期，由 schedule 建立。精確觀察與舊 JIT 保留原計量排程。
    // X64ARM_RESIDENT_SCHEDULE_EVERY_BOUNDARY=1 恢復舊行為（每個邊界都排程），只供同成品對照。
    static const bool every_boundary=[] {const auto* setting=std::getenv("X64ARM_RESIDENT_SCHEDULE_EVERY_BOUNDARY");
        return setting && std::string_view(setting)=="1";}();
    // 需要時才讀單調時鐘（100 ns），同一邊界共用；retired 剛以宿主時鐘刷新（沒有累積未同步的指令）時直接沿用。
    std::uint64_t now=initialized_ && runtime_.host_clock && !runtime_.host_clock_pending?runtime_.clock_ticks:0;
    // 等待期限已過的客體也要完整排程解析逾時：否則平行批次的喚醒期限持續為「立即」，協調者每次逾時後
    // 重新排程卻不解析，形成連續靜止（DQ3 強制平行時約占短期限的 45%）。
    const bool resident_due=resident && threads_.items.size()>1 && (every_boundary || threads_.slice_deadline==UINT64_MAX ||
        ((now?now:(now=detail::monotonic_ticks()))>=threads_.preempt_not_before && (now>=threads_.slice_deadline || now>=resident_wait_deadline_)));
    if (threads_.yield || (resident?resident_due:
        ((!clock_slice && !threads_.remaining) ||
         (runtime_.host_clock && runtime_.clock_ticks >= threads_.slice_deadline)))) {
        // 指令退休後 TEB 才是客體的最新值；直接寫入不能被 schedule 的
        // provider 快取覆蓋。API 內主動排程仍保留尚未發布的服務結果。
        if (state.gs_base || state.fs_base)
            last_error_ = static_cast<std::uint32_t>(memory.load(
                GuestAddress{x86_ ? state.fs_base + 0x34 : state.gs_base + 0x68}, 32));
        schedule(state, memory);
    } else if(resident && parallel_workers()>1 && !debugger_stopped()) {
        // 服務／語義邊界已交回完整狀態；沒有完整排程時，先將已滿足的
        // 物件等待轉為 Runnable，讓保留中的 worker 可立即接手。共用解析
        // 保留 WaitAll、訊號消耗與返回值，不輪詢外部裝置或強迫客體切換。
        // 遊戲每幀有數千次 API 邊界，每次都走訪全部等待者會吃掉協調執行緒大半時間；同一時間片內最多每
        // X64ARM_RESIDENT_OBJECT_WAKE_US（預設 100 µs，0＝每個邊界）解析一次。限頻期間可能已發訊，
        // 把原期限交給信箱，不能假設接下來一定還有服務邊界。
        static const std::uint64_t object_wake_interval=[] {const auto* value=std::getenv("X64ARM_RESIDENT_OBJECT_WAKE_US");
            return value && *value?std::strtoull(value,nullptr,10)*10U:UINT64_C(1000);}();
        bool changed=false;
        if(object_wake_interval){if(!now)now=detail::monotonic_ticks();}
        if(!object_wake_interval || now>=resident_object_wake_after_){
            resident_object_wake_after_=now+object_wake_interval;
            changed=resolve_thread_waits(memory,ThreadWakeScope::Objects);
        }else resident_object_wake_deferred_=true;
        // 精確通知候選只在等待／排程狀態改變時撤銷續行資格；仍待效能驗收，
        // 預設沿用舊通知政策，明確設定 X64ARM_RESIDENT_PRECISE_WAKE 非 0 才啟用。
        // 時間片、外部通知及完整 API 前置保持原契約。
        // 2026-10-24 起預設開啟：DQ3 讀檔載入約 50→30 秒、Steam 啟動交錯量測在變動範圍內；=0 恢復每邊界通知。
        static const bool precise_wake=[] {const auto* value=std::getenv("X64ARM_RESIDENT_PRECISE_WAKE");
            return !value || !*value || std::string_view(value)!="0";}();
        const bool notify=changed || !precise_wake;
        if(!changed && !precise_wake)notify_concurrency_changed(); // 有變化者已由局部等待解析通知。
        static const bool trace_wake=std::getenv("X64ARM_TRACE_RESIDENT_WAKE")!=nullptr;
        if(trace_wake){
            struct Counts {std::uint64_t calls{},changed{},notifications{};};
            static thread_local Counts counts;
            ++counts.calls;counts.changed+=changed;counts.notifications+=notify;
            // 只在診斷時累計，沒有逐 API 讀時鐘；低頻輸出不改變等待／喚醒語義。
            if((counts.calls&16383U)==0)std::fprintf(stderr,
                "resident_wake calls=%llu changed=%llu notifications=%llu precise=%d\n",
                static_cast<unsigned long long>(counts.calls),static_cast<unsigned long long>(counts.changed),
                static_cast<unsigned long long>(counts.notifications),precise_wake?1:0);
        }
    }
    if(AdmissionTrace::enabled())trace_provider_admission(*this,threads_,resident_service_requests_,runtime_.processor_count,
        runtime_.process_priority_class,runtime_.process_background,parallel_cursor_,debugger_stopped(),2);
    // 跨程序記憶體操作或排程期間套用的映射變更也在此邊界讓 CFG 快速路徑失效。
    refresh_guard_table(memory);
}
WindowsServices::CompletionResult WindowsServices::poll_completion(GuestState& state, GuestMemory& memory,
                                                                 std::uint64_t handle, bool extended, bool expired) {
    const auto port = runtime_.completion_ports.find(handle);
    if (port == runtime_.completion_ports.end())
        return {0,735,true,false};
    const unsigned unit = x86_ ? 4 : 8;
    const std::uint8_t bits = x86_ ? 32 : 64;
    const WindowsCall arg(state,memory,extended ? 6 : 5);
    const auto lane = [&](unsigned index, unsigned offset, std::uint64_t value, unsigned bytes) {
        std::memcpy(state.xmm[index].data()+offset,&value,bytes);
    };
    auto& packets = port->second.packets;
    if (!packets.empty()) {
        if (extended) {
            const auto count = std::min<std::size_t>(static_cast<std::uint32_t>(arg(2)),packets.size());
            memory.check(GuestAddress{arg(1)},count*4*unit,Access::Write);
            memory.check(GuestAddress{arg(3)},4,Access::Write);
            for (std::size_t i=0;i<count;++i) {
                const auto& packet = packets[i];
                const auto at = arg(1)+i*4*unit;
                memory.store(GuestAddress{at},bits,packet.key);
                memory.store(GuestAddress{at+unit},bits,packet.overlapped);
                memory.store(GuestAddress{at+2*unit},bits,packet.status);
                memory.store(GuestAddress{at+3*unit},32,packet.bytes);
            }
            memory.store(GuestAddress{arg(3)},32,count);
            for (std::size_t i=0;i<count;++i){complete_wait_packet(packets.front().wait_packet);packets.pop_front();}
            return {1,0,true,false};
        }
        const auto packet = packets.front();
        const auto bytes = arg(1), key = arg(2), overlapped = arg(3);
        memory.check(GuestAddress{bytes},4,Access::Write);
        memory.check(GuestAddress{key},unit,Access::Write);
        memory.check(GuestAddress{overlapped},unit,Access::Write);
        const bool guest_return = guest_io_completion_.value != 0;
        if (guest_return) {
            // 所有指標先經原 memory provider 驗證；續跑仍用正常客體 store，保留 COW／別名與撤銷檢查。
            for (unsigned n=0;n<(x86_?2U:4U);++n)state.xmm[n].fill(0);
            if (x86_) {
                lane(0,0,bytes,4);lane(0,4,key,4);lane(0,8,overlapped,4);
                lane(1,0,packet.bytes,4);lane(1,4,packet.key,4);lane(1,8,packet.overlapped,4);
            } else {
                lane(0,0,bytes,8);lane(0,8,key,8);lane(1,0,overlapped,8);
                lane(2,0,packet.bytes,4);lane(2,8,packet.key,8);lane(3,0,packet.overlapped,8);
            }
            state.reg(Gpr::Rax)=packet.status==0;
            state.rip=GuestAddress{guest_io_completion_.value+(x86_?detail::guest_io_packet_x86:detail::guest_io_packet_x64)};
            ++io_wait_stats_.packets;
        } else {
            memory.store(GuestAddress{bytes},32,packet.bytes);
            memory.store(GuestAddress{key},bits,packet.key);
            memory.store(GuestAddress{overlapped},bits,packet.overlapped);
        }
        complete_wait_packet(packet.wait_packet);packets.pop_front();
        const std::uint32_t error = completion_packet_error(packet.status);
        return {static_cast<std::uint32_t>(packet.status==0),error,true,guest_return};
    }
    if (!expired)return {};
    const auto output = arg(3);
    memory.check(GuestAddress{output},extended?4:unit,Access::Write);
    const bool guest_return = !extended && guest_io_completion_.value != 0;
    if (guest_return) {
        state.xmm[0].fill(0);lane(0,0,output,unit);
        state.reg(Gpr::Rax)=0;
        state.rip=GuestAddress{guest_io_completion_.value+(x86_?detail::guest_io_timeout_x86:detail::guest_io_timeout_x64)};
        ++io_wait_stats_.timeouts;
    } else memory.store(GuestAddress{output},extended?32:bits,0);
    return {0,258,true,guest_return};
}
// 到期的可等待計時器轉為訊號狀態。完整排程與常駐協調者的等待解析共用，都在獨占映射鎖下呼叫。
void WindowsServices::advance_waitable_timers() {
    // 只走訪計時器索引；先複製 handle 清單，迴圈內的變動不影響走訪。
    const std::vector<std::uint64_t> timer_handles(runtime_.wait_objects.timers().begin(), runtime_.wait_objects.timers().end());
    for (const auto handle : timer_handles) {
        const auto found_timer = runtime_.wait_objects.find(handle);
        if (found_timer == runtime_.wait_objects.end())
            continue;
        auto &entry = found_timer->second;
        auto &object = runtime_.wait_state(entry);
        if(object.kind==WaitObject::Kind::Timer && object.timer_routine){const auto owner=threads_.items.find(object.timer_owner);if(owner==threads_.items.end() || owner->second.status==ThreadStatus::Exited){object.active=false;cancel_waitable_timer_apcs(entry.identity);}}
        if(object.kind==WaitObject::Kind::Timer && object.active && object.absolute_due){object.timer_nominal_due=runtime_.system_deadline(object.absolute_due);object.due=coalesce_waitable_timer(object);}
        if (!object.active || object.due > runtime_.clock_ticks)
            continue;
        object.count = 1;
        object.absolute_due=0;
        if(object.timer_routine){auto& callbacks=threads_.items.at(object.timer_owner).apcs;
            if(callbacks.size()<1024 && std::none_of(callbacks.begin(),callbacks.end(),[&](const auto& callback){return callback.waitable_timer==entry.identity;})){
                const auto time=runtime_.system_filetime();GuestCallback callback{object.timer_routine,{object.timer_argument,static_cast<std::uint32_t>(time),static_cast<std::uint32_t>(time>>32)}};
                callback.waitable_timer=entry.identity;callbacks.push_back(std::move(callback));}
        }
        if (object.period){const auto periods=1+(runtime_.clock_ticks-object.timer_nominal_due)/object.period;
            object.timer_nominal_due=periods>(UINT64_MAX-object.timer_nominal_due)/object.period?UINT64_MAX:object.timer_nominal_due+periods*object.period;object.due=coalesce_waitable_timer(object);}
        else
            object.active = false;
    }
}
// 診斷：卡住的程序無法再設環境變數，也無法附加除錯器。收到 SIGUSR2 時把各客體執行緒的等待寫到 $TMPDIR/x64arm-threads-<pid>.log。
// 完整排程（wake_threads）與常駐批次的本地等待解析都會檢查：協調者一直留在常駐批次時，只有後者會執行。
void WindowsServices::dump_threads_on_signal(GuestMemory& memory) {
    static std::atomic<bool> dump_requested{false};
    static const bool installed=[] {std::signal(SIGUSR2,[](int){dump_requested.store(true,std::memory_order_relaxed);});return true;}();(void)installed;
    if(!dump_requested.exchange(false,std::memory_order_relaxed))return;
    const auto* directory=std::getenv("TMPDIR");
    if(auto* out=std::fopen((std::string(directory?directory:"/tmp")+"/x64arm-threads-"+std::to_string(::getpid())+".log").c_str(),"a")){
        std::fprintf(out,"thread_dump signal current=%llu threads=%zu\n",static_cast<unsigned long long>(threads_.current),threads_.items.size());
        {
            // 等載入器鎖（kind=17）的執行緒只看得到自己在等；持有者可能正在執行 DllMain，也可能已經結束，一併列出才能判斷死結。
            const auto owner=threads_.items.find(runtime_.loader_owner);
            std::fprintf(out,"  loader_lock owner=%llu tid=0x%llx depth=%u owner_status=%d exiting=%d module_operations=%zu callbacks=%zu\n",
                static_cast<unsigned long long>(runtime_.loader_owner),
                static_cast<unsigned long long>(runtime_.loader_owner?thread_identifier(runtime_.loader_owner):0),
                static_cast<unsigned>(runtime_.loader_depth),owner==threads_.items.end()?-1:static_cast<int>(owner->second.status),
                runtime_.exiting?1:0,runtime_.module_operations.size(),runtime_.callbacks.size());
            for(const auto& [id,operation]:runtime_.module_operations)
                std::fprintf(out,"    module_operation=%llu step=%zu/%zu unloading=%d startup=%d exit_thread=%d\n",static_cast<unsigned long long>(id),
                    static_cast<std::size_t>(operation.index),operation.steps.size(),operation.unloading?1:0,operation.startup?1:0,operation.exit_thread?1:0);
        }
        trace_guest_thread_waits(out,&memory);trace_d3d12_fences(out);
        // 同目錄有 x64arm-peek-<pid>.txt 時，逐行讀「十六進位位址 位元組數」並列出該段客體記憶體；只讀取，每次傾印重讀檔案。
        if(auto* list=std::fopen((std::string(directory?directory:"/tmp")+"/x64arm-peek-"+std::to_string(::getpid())+".txt").c_str(),"r")){
            unsigned long long address=0;unsigned size=0;
            for(unsigned lines=0;lines<256 && std::fscanf(list,"%llx %u",&address,&size)==2;++lines){
                std::vector<std::uint8_t> bytes(std::min(size,65536U)&~7U);
                try{memory.read(GuestAddress{address},bytes);}catch(const std::exception&){std::fprintf(out,"  peek %llx unreadable\n",address);continue;}
                for(std::size_t at=0;at<bytes.size();at+=8){
                    std::uint64_t word;std::memcpy(&word,bytes.data()+at,8);
if(!(at%32))std::fprintf(out,"%s  peek %llx:",at?"\n":"",address+at);
                    std::fprintf(out," %016llx",static_cast<unsigned long long>(word));
                }
                std::fputc('\n',out);
            }
            std::fclose(list);
        }
        if(detail::api_ring_enabled()){
            // 含已結束的執行緒：只看存活者找不到「結束時沒有釋放」的一方。stack 為 rsp>>20，對照各執行緒的 rsp。
            const auto rows=detail::api_ring_all();const auto last=rows.empty()?0:rows.back().second[3];
            for(const auto& [key,item]:rows){const GuestAddress entry{item[0]&~(3ULL<<62)};
                std::fprintf(out,"  api_ring_all before_ms=%llu stack=%llx %s%s a0=%llx a1=%llx\n",static_cast<unsigned long long>(last-item[3]),
                    static_cast<unsigned long long>(key),(item[0]>>63)?"w:":((item[0]>>62)&1U)?"c:":"",handles(entry)?std::string(name(entry)).c_str():"?",
                    static_cast<unsigned long long>(item[1]),static_cast<unsigned long long>(item[2]));}
        }
        {
            // 只在完整排程（wake_threads）才輪詢的佇列：平行批次長時間不全停時，這些到期／完成的工作不會被派送。
            const auto now=runtime_.clock_ticks;std::size_t timers_due=0,timers_active=0,io_open=0,registered_ready=0;
            for(const auto& [handle,timer]:queue_timers_){(void)handle;if(timer.closing || timer.expired)continue;++timers_active;if(timer.deadline<=now)++timers_due;}
            for(const auto& io:pending_file_io_)if(!io.done)++io_open;
            for(const auto& [handle,wait]:registered_waits_){(void)handle;if(!wait.armed || wait.active || wait.ready || wait.closing)continue;
                const auto object=runtime_.wait_objects.find(wait.target);if((object!=runtime_.wait_objects.end() && runtime_.wait_state(object->second).signaled()) || wait.deadline<=now)++registered_ready;}
            {const auto bridge=GuiWakeBridge::counters();
                std::fprintf(out,"  gui_wake_bridge fired=%llu skipped=%llu\n",static_cast<unsigned long long>(bridge.fired),static_cast<unsigned long long>(bridge.skipped));}
#if defined(__APPLE__)
            {const auto sockets=SocketIdleWatch::counters();
                std::fprintf(out,"  socket_idle_watch prepared=%llu skipped=%llu changes=%llu fired=%llu notified=%llu deferred=%llu\n",
                    static_cast<unsigned long long>(sockets.prepared),static_cast<unsigned long long>(sockets.skipped),static_cast<unsigned long long>(sockets.changes),
                    static_cast<unsigned long long>(sockets.fired),static_cast<unsigned long long>(sockets.notified),static_cast<unsigned long long>(sockets.deferred));}
#endif
            idle_cost::dump(out);
            std::fprintf(out,"  full_schedule_queues timers_active=%zu timers_due=%zu work_items=%zu file_io=%zu/%zu registered=%zu ready=%zu wait_packets=%zu\n",
                timers_active,timers_due,pending_work_items_.size(),io_open,pending_file_io_.size(),registered_waits_.size(),registered_ready,wait_completion_packets_.size());
        }
        const auto holes=memory.backing_holes();
        std::fprintf(out,"  backing_holes backings=%llu storage=%llu",static_cast<unsigned long long>(holes.backings),static_cast<unsigned long long>(holes.storage));
        for(std::size_t n=0;n<holes.count.size();++n)
            std::fprintf(out," %llu/%llu",static_cast<unsigned long long>(holes.count[n]),static_cast<unsigned long long>(holes.resident[n]));
        std::fprintf(out,"\n");
        // 客體記憶體占用：每個區域的髒頁與乾淨頁，連同模組範圍供離線歸類。
        for(const auto& [base,module]:runtime_.loaded_modules)
            std::fprintf(out,"  module_range base=%llx size=%llx name=%s\n",static_cast<unsigned long long>(base),static_cast<unsigned long long>(module.image.size),module.name.c_str());
        for(const auto& region:memory.region_residency())
            std::fprintf(out,"  region_residency base=%llx size=%llx dirty=%llx clean=%llx permissions=%x external=%d copy_on_write=%d\n",
                static_cast<unsigned long long>(region.base),static_cast<unsigned long long>(region.size),static_cast<unsigned long long>(region.dirty),
                static_cast<unsigned long long>(region.clean),static_cast<unsigned>(region.permissions),region.external?1:0,region.copy_on_write?1:0);
        // 客體記憶體查詢：$TMPDIR/x64arm-dump-request.txt 每行「<十六進位位址> [*｜+<十六進位位移>]… [n=<qword 數>]」，
        // * 取該位址的 64 位元值當新位址，+ 加位移；最後印出 n 個 qword（預設 8）。用來追卡住執行緒手上的物件與虛擬表。
        if(std::ifstream request{std::string(directory?directory:"/tmp")+"/x64arm-dump-request.txt"}){
            for(std::string line;std::getline(request,line);){
                std::istringstream words{line};std::string word;std::uint64_t address=0;unsigned count=8;bool first=true;
                try{
                    while(words>>word){
                        if(first){address=std::stoull(word,nullptr,16);first=false;}
                        else if(word=="*")address=memory.load(GuestAddress{address},64);
                        else if(word[0]=='+')address+=std::stoull(word.substr(1),nullptr,16);
                        else if(word.rfind("n=",0)==0)count=static_cast<unsigned>(std::stoul(word.substr(2)));
                    }
                    if(first)continue;
                    std::fprintf(out,"  memory %s => %llx:",line.c_str(),static_cast<unsigned long long>(address));
                    for(unsigned i=0;i<count && i<512;++i)std::fprintf(out," %llx",static_cast<unsigned long long>(memory.load(GuestAddress{address+i*8ULL},64)));
                    std::fprintf(out,"\n");
                }catch(...){std::fprintf(out,"  memory %s => 讀取失敗\n",line.c_str());}
            }
        }
        std::fclose(out);
    }
    // 執行中的主映像（X64ARM_TRAP_DUMP_DIR 有設定時）：沒有崩潰也能離線看執行期才解開的程式碼。
    detail::dump_main_image(memory,runtime_.image.base,runtime_.image.size);
}
void WindowsServices::wake_threads(GuestMemory &memory) {
    // 快照發布頁有未發布的變更或定期間隔已到時重寫（process_snapshot_page.hpp）；平常只多一次時鐘比較。
    if (processes_ && detail::process_snapshot_due(*processes_))
        publish_process_information();
    startup_profile::Scope measurement("scheduler", "wake_threads");
    poll_foreground_share();
    resident_full_poll_ticks_=detail::monotonic_ticks();
#if !defined(_WIN32)
    // 診斷：X64ARM_TRACE_THREAD_DUMP=<目錄> 時，完整排程每 10 秒傾印一次各客體執行緒的等待（不論是否閒置），
    // 用來追查仍在繪製但某條工作執行緒不再前進的停滯（resident 不再逐指令計數，THREAD_CYCLES 追蹤不會觸發）。
    static const char* const thread_dump_directory=std::getenv("X64ARM_TRACE_THREAD_DUMP");
    if(thread_dump_directory){
        static long long last_thread_dump=0;
        const auto now_ms=static_cast<long long>(std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count());
        // X64ARM_TRACE_THREAD_DUMP_FRAME_MS=<毫秒>：改在呈現間隔超過門檻的當下傾印（每 2 秒至多一次），操作環涵蓋剛結束的長幀。
        static const bool by_frame=std::getenv("X64ARM_TRACE_THREAD_DUMP_FRAME_MS")!=nullptr;
#if defined(__APPLE__)
        const unsigned long_frame=by_frame?take_long_present():0;
#else
        const unsigned long_frame=0;
#endif
        if(by_frame?long_frame && now_ms-last_thread_dump>=2000:now_ms-last_thread_dump>=10000){
            last_thread_dump=now_ms;
            if(auto* out=std::fopen((std::string(thread_dump_directory)+"/threads-"+std::to_string(::getpid())+".log").c_str(),"a")){
                std::fprintf(out,"thread_dump unix_ms=%lld current=%llu threads=%zu frame_ms=%u\n",now_ms,static_cast<unsigned long long>(threads_.current),threads_.items.size(),long_frame);
                trace_guest_thread_waits(out,&memory);trace_d3d12_fences(out);std::fclose(out);
            }
        }
    }
#endif
    // 診斷：卡住的程序無法再設環境變數，也無法附加除錯器。收到 SIGUSR2 時把各客體執行緒的等待寫到 $TMPDIR/x64arm-threads-<pid>.log。
    dump_threads_on_signal(memory);
    service_console_interrupt(memory);
#if defined(__APPLE__)
    // socket 閒置監看的安靜狀態（見排程閒置分支）：登記之後沒有 socket 事件、客體也沒有新的 Winsock 呼叫時，這一輪略過網路
    // 輪詢與 select 的就緒檢查（期限照常判定）。有 socket 事件時取消節流、立即完整輪詢。名稱解析與 ICMP 沒有登記，進行中不略過。
    struct SocketPollScope {
        ~SocketPollScope() { socket_poll_skipped = false; }
    } socket_poll_scope;
    if (auto *watch = SocketIdleWatch::current()) {
        const auto &network = runtime_.network;
        if (!network.resolvers.empty() || !network.pending_lookups.empty() || !network.pending_icmp.empty())
            watch->end_quiet();
        else
            switch (watch->poll_state(gui_.network_activity)) {
            case SocketIdleWatch::Poll::Skip:
                socket_poll_skipped = true;
                break;
            case SocketIdleWatch::Poll::Changed:
                gui_.network_pump_ticks = 0;
                socket_poll_due_.clear();
                break;
            case SocketIdleWatch::Poll::Normal:
                break;
            }
    }
#endif
    WakePollScope wake_measurement("wake_threads");
    process_io::Scope io_scope(runtime_.io_counters, io_publisher_.get());
    {
        WakePollScope poll_measurement("poll_http_io");
        poll_http_io();
    }
    {
        WakePollScope poll_measurement("poll_autoproxy");
        poll_autoproxy(memory);
    }
    {
        WakePollScope poll_measurement("poll_handle_transfers");
        poll_handle_transfers(memory);
    }
    poll_remote_thread_creations(memory);
    poll_remote_gui_messages(memory);
    {
        WakePollScope poll_measurement("poll_job_termination");
        poll_job_termination(memory);
    }
    poll_machine_shutdown();
    if (runtime_.forced_exit_code() || debugger_stopped())
        return;
    {
        WakePollScope poll_measurement("poll_directory_notifications");
        poll_directory_notifications();
    }
    poll_smart_card_events();
    {
        WakePollScope poll_measurement("poll_shell_notifications");
        poll_shell_notifications(memory);
    }
    {
        WakePollScope poll_measurement("poll_file_io");
        poll_file_io(memory, true);
    }
    {
        WakePollScope poll_measurement("poll_network_io");
#if defined(__APPLE__)
        if (!socket_poll_skipped)
            poll_network_io(memory);
#else
        poll_network_io(memory);
#endif
    }
    {
        WakePollScope poll_measurement("poll_midi_input");
        poll_midi_input(memory);
        poll_midi_output(memory);
    }
    {
        WakePollScope poll_measurement("poll_media_foundation");
        poll_media_foundation(memory);
        if(!service_notifications_.empty())poll_service_notifications(memory);
    }
    {
        WakePollScope poll_measurement("poll_wave_input");
        poll_wave_input(memory);
    }
    {
        WakePollScope poll_measurement("poll_wave_output");
        poll_xaudio();
        poll_wave_output(memory);
    }
    {
        WakePollScope poll_measurement("poll_winusb");
        poll_winusb(memory);
    }
    {
        WakePollScope poll_measurement("poll_wlan");
        poll_wlan(memory);
    }
    {
        WakePollScope poll_measurement("poll_winsnmp");
        poll_winsnmp(memory);
    }
    {
        WakePollScope poll_measurement("poll_dplay");
        poll_dplay(memory);
    }
    {
        WakePollScope poll_measurement("poll_dpnet");
        poll_dpnet(memory);
    }
    {
        WakePollScope poll_measurement("poll_dsound");
        poll_dsound();
    }
    {
        WakePollScope poll_measurement("poll_wasapi");
        poll_wasapi();
    }
    {
        WakePollScope poll_measurement("poll_gpu_signals");
        poll_gpu_signals(memory,true); // 週期輪詢：D3D12 提交執行緒持鎖重播時略過，下次再套用。
    }
    {
        WakePollScope poll_measurement("poll_directmusic");
        poll_directmusic();
    }
    {
        WakePollScope poll_measurement("poll_dinput");
        poll_dinput(true);
        if(const auto current=threads_.items.find(threads_.current);current!=threads_.items.end())poll_winrt_gamepads(current->second.context,memory);
    }
    {
        WakePollScope poll_measurement("poll_address_notifications");
        poll_address_notifications(memory);
    }
    {
        WakePollScope poll_measurement("poll_desktop_notifications");
        poll_desktop_notifications();
    }
    {
        WakePollScope poll_measurement("poll_device_notifications");
        poll_device_notifications(memory);
    }
    {
        WakePollScope poll_measurement("poll_bluetooth");
        poll_bluetooth(memory);
    }
    {
        WakePollScope poll_measurement("poll_registry_notifications");
        poll_registry_notifications(true,{},0,&memory);
    }
    {
        WakePollScope poll_measurement("poll_guest_services");
        poll_guest_services(memory);
    }
    {
        WakePollScope poll_measurement("poll_power_notifications");
        poll_power_notifications(memory);
    }
    {
        WakePollScope poll_measurement("poll_timer_queues");
        poll_timer_queues(memory);
    }
    {
        {WakePollScope poll_measurement("refresh_memory_resource_notifications");(void)refresh_memory_resource_notifications();}
        WakePollScope poll_measurement("poll_registered_waits");
        poll_wait_completion_packets(memory);
        poll_registered_waits(memory);
    }
    {
        WakePollScope poll_measurement("poll_threadpool");
        poll_threadpool(memory);
    }
    {
        WakePollScope poll_measurement("poll_etw");
        poll_etw(memory);
    }
    {WakePollScope poll_measurement("poll_perflib");poll_perflib(memory);}
    // 執行中的客體每個指令時間片仍檢查等待物件；AppKit 外部事件最多每毫秒輪詢一次。
    // 明確的訊息 API 與所有執行緒等待時仍立即 pump；已到期的 GUI 計時器也不延後。
    const bool gui_due = !native_gui_ || gui_poll_due(gui_, runtime_.clock_ticks, runtime_.host_clock);
    if (gui_due && any_live_thread([](const auto &entry) {
            return entry.second.status == ThreadStatus::Waiting && entry.second.wait.kind == ThreadWaitKind::GuiInput;
        })) {
        gui_.scheduler_poll_deadline = runtime_.clock_ticks + 10000;
        WakePollScope poll_measurement("pump_gui");
        pump_gui(memory, false);
    }
    // 等待完成、取消或執行緒結束後，釋放不再使用的內部物件參照。
    for(auto it=threads_.retained_wait_handles.begin();it!=threads_.retained_wait_handles.end();){
        const auto handle=*it;
        const bool pending=any_live_thread([&](const auto& entry){
            const auto& thread=entry.second;
            return thread.status==ThreadStatus::Waiting &&
                (thread.wait.kind==ThreadWaitKind::Objects || thread.wait.kind==ThreadWaitKind::GuiInput) &&
                std::find(thread.wait.handles.begin(),thread.wait.handles.end(),handle)!=thread.wait.handles.end();
        });
        if(pending){++it;continue;}
        it=threads_.retained_wait_handles.erase(it);
        (void)close_wait_object(handle);
    }
    advance_waitable_timers();
    {WakePollScope poll_measurement("resolve_thread_waits");resolve_thread_waits(memory);}
    // 脈衝只屬於這次完整事件輪詢；局部鎖通知不消耗其他事件。
    for (const auto handle : multimedia_pulses_) {
        if (const auto event = runtime_.wait_objects.find(handle); event != runtime_.wait_objects.end())
            event->second.set_signal(false);
    }
    multimedia_pulses_.clear();
}
void WindowsServices::wake_address_waiters(GuestMemory& memory,std::uint64_t address,bool single){
    bool notified=false;
    ThreadWait* first{};
    for(auto& [id,thread]:live_items()){
        (void)id;
        auto& wait=thread.wait;
        if(thread.status!=ThreadStatus::Waiting || wait.kind!=ThreadWaitKind::Address ||
           wait.handles[0]!=address || wait.signaled)continue;
        // 單一喚醒交給最先等待者（WakeByAddressSingle 的文件契約）。
        if(single && lock_wait_fifo()){if(!first || wait.order<first->order)first=&wait;continue;}
        wait.signaled=true;
        wait.deadline=UINT64_MAX;
        notified=true;
        if(single)break;
    }
    if(first){first->signaled=true;first->deadline=UINT64_MAX;notified=true;}
    if(notified)resolve_thread_waits(memory,ThreadWakeScope::Address,address);
}

bool WindowsServices::resolve_thread_waits(GuestMemory& memory,ThreadWakeScope scope,std::uint64_t wake_address,
                                           std::optional<std::uint64_t> sole_condition_waiter) {
    if(scope==ThreadWakeScope::All || scope==ThreadWakeScope::Objects)resident_object_wake_deferred_=false;
    // 完整排程與同步通知共用取鎖、逾時、返回值及優先序處理。局部通知
    // 只更新相符等待者，不輪詢外部事件、不切換目前客體；worker 重綁時
    // 就能看到新的 Runnable 集合，無須等下一個時間片。
    bool changed=false;
    // 鎖交付、釋放或等待者離開後重算優先權繼承：新持有者承接其餘等待者的優先權，原持有者收回。
    struct Inheritance {
        WindowsServices& services;GuestMemory& memory;const bool& changed;bool locks;
        ~Inheritance(){if(locks && (changed || services.lock_inheritance_active_))services.refresh_lock_inheritance(memory);}
    } inheritance{*this,memory,changed,scope!=ThreadWakeScope::Objects && scope!=ThreadWakeScope::Address};
    // 不取共用命名空間鎖，先判斷這組 handle 是否「可能」就緒；可能就緒時才在鎖下重查／消耗，保留 auto-reset 與
    // WaitAll 的原子性。共用 event 讀原子訊號；本地物件、執行緒、子程序與檔案 I/O 的狀態不需共用鎖；共用 mutex 的
    // 擁有權（含 abandoned 探查）只能在鎖下判斷，視為可能就緒。schedule 在 wake_threads 之前保存喚醒 epoch，
    // 檢查後才發生的 SetEvent 不會遺失。
    const auto may_be_ready=[&](const std::vector<std::uint64_t>& handles,bool all,std::uint64_t thread_id){return wait_may_be_ready(handles,all,thread_id);};
    const auto selected_by=[&](const auto& wait){
        const bool condition=wait.kind==ThreadWaitKind::Condition && wait.handles.size()>1;
        if(scope==ThreadWakeScope::Condition)
            return condition && wait.handles[0]==wake_address;
        if(scope==ThreadWakeScope::Address)
            return wait.kind==ThreadWaitKind::Address && !wait.handles.empty() && wait.handles[0]==wake_address;
        // 完成埠等待：位址為埠 handle，0 表示任何埠（管道 I/O 完成時可能投遞到數個埠）。
        if(scope==ThreadWakeScope::Completion)
            return wait.kind==ThreadWaitKind::Completion && !wait.handles.empty() && (!wake_address || wait.handles[0]==wake_address);
        if(scope==ThreadWakeScope::Slim)
            return (wait.kind==ThreadWaitKind::Slim && !wait.handles.empty() && wait.handles[0]==wake_address) ||
                (condition && !wait.critical && wait.handles[1]==wake_address);
        if(scope==ThreadWakeScope::Critical)
            return ((wait.kind==ThreadWaitKind::Critical || wait.kind==ThreadWaitKind::CriticalRetry ||
                     (wait.kind==ThreadWaitKind::CrtLockRetry && wait.critical)) &&
                    !wait.handles.empty() && wait.handles[0]==wake_address) ||
                (condition && wait.critical && wait.handles[1]==wake_address);
        // 別名 handle 仍由鎖內的實際物件與 WaitAll 契約決定資格。
        return scope==ThreadWakeScope::Objects && wait.kind==ThreadWaitKind::Objects;
    };
    // 局部通知先在索引鎖內只讀確認有無相符等待者；沒有就直接返回（迴圈外沒有其他副作用），不複製執行緒快照。
    // 最後一次 LeaveCriticalSection 每次都會走到這裡（DQ3 遊戲內每秒約 5.6 萬次，平均 514 ns，多半在配置與複製快照）。
    // X64ARM_WAKE_PRESCAN=0 每次都取完整快照。
    static const bool prescan=[] {const auto* value=std::getenv("X64ARM_WAKE_PRESCAN");return !value || std::string_view(value)!="0";}();
    static const bool object_wait_fifo=[] {const auto* value=std::getenv("X64ARM_OBJECT_WAIT_FIFO");return !value || std::string_view(value)!="0";}();
    // 物件局部喚醒在同一趟索引走訪中取候選，不再預掃、複製全體後逐一排除。完整排程仍須依序處理其他種類的等待。
    static const bool compact_objects=[] {const auto* value=std::getenv("X64ARM_COMPACT_OBJECT_WAKES");return !value || *value!='0';}();
    const bool compact=compact_objects && scope==ThreadWakeScope::Objects;
    // 單槽交接已在同一把寫鎖內確認唯一等待者，直接沿用，免去重掃及配置整份快照。
    const bool single=scope==ThreadWakeScope::Condition && sole_condition_waiter.has_value();
    if(prescan && !single && !compact && scope!=ThreadWakeScope::All){
        bool any=false;
        {
            std::unique_lock<std::mutex> lock;
            const auto& index=resident_thread_index(lock);
            for(const auto& [id,thread]:index.live){
                (void)id;
                if(thread->status==ThreadStatus::Waiting && selected_by(thread->wait)){any=true;break;}
            }
        }
        if(!any)return false;
    }
    std::pair<std::uint64_t,GuestThread*> candidate;
    std::vector<std::pair<std::uint64_t,GuestThread*>> ordered_threads;
    if(single){
        candidate={*sole_condition_waiter,&threads_.items.at(*sole_condition_waiter)};
    }else if(compact){
        std::unique_lock<std::mutex> lock;
        const auto& index=resident_thread_index(lock);
        for(const auto& [id,entry]:index.live){
            if(entry->status!=ThreadStatus::Waiting || entry->wait.kind!=ThreadWaitKind::Objects)continue;
            auto* thread=const_cast<GuestThread*>(entry);
            auto& wait=thread->wait;
            // 先排隊再篩選。未滿足或暫停的等待者仍保有原本的位置。
            if(object_wait_fifo && !wait.order)wait.order=++object_wait_order_;
            if(thread->suspended)continue;
            // 同步寫鎖內，物件等待的解析只會消耗本地 event／semaphore。未設訊號的單一物件在本次掃描不會轉為就緒。
            // 跨程序物件可能隨時由對端改變，保留原有的鎖下核對；多物件、APC、警示及到期也沿用完整處理。
            if(wait.handles.size()==1 && !wait.alertable && !wait.native_alert && wait.deadline>runtime_.clock_ticks){
                const auto it=runtime_.wait_objects.find(wait.handles.front());
                if(it!=runtime_.wait_objects.end() && (it->second.kind==WaitObject::Kind::Event || it->second.kind==WaitObject::Kind::Semaphore)){
                    const auto& signal=runtime_.wait_state(it->second);
                    if(!signal.shared_event && !signal.signaled())continue;
                }
            }
            ordered_threads.emplace_back(id,thread);
        }
        if(ordered_threads.empty())return false;
    }else if(scope!=ThreadWakeScope::All && lock_wait_fifo()){
        // 局部通知只取相符的等待者，不複製全體執行緒。
        std::unique_lock<std::mutex> lock;
        for(const auto& [id,entry]:resident_thread_index(lock).live)
            if(entry->status==ThreadStatus::Waiting && selected_by(entry->wait))ordered_threads.emplace_back(id,const_cast<GuestThread*>(entry));
        if(ordered_threads.empty())return false;
    }else ordered_threads=live_threads();
    if(scope==ThreadWakeScope::All && !thread_ordering_contexts_.empty()){
        const auto waiting_order=[](const auto& entry){
            return entry.second->status==ThreadStatus::Waiting && entry.second->wait.kind==ThreadWaitKind::ThreadOrdering;
        };
        if(std::count_if(ordered_threads.begin(),ordered_threads.end(),waiting_order)>1){
            // Ex 的 MMCSS 工作套用到排序服務本身。先處理較高優先權的群組，群組內仍依成員進入順序。
            const auto first=std::stable_partition(ordered_threads.begin(),ordered_threads.end(),waiting_order);
            std::stable_sort(ordered_threads.begin(),first,[](const auto& a,const auto& b){return a.second->wait.order>b.second->wait.order;});
        }
    }
    // Windows 依等待清單先進先出交付互斥鎖、自動重設 event 與 semaphore；只照執行緒編號掃描時，編號小的等待者永遠先拿到，
    // 持鎖等事件的客體（咲稻姬工作佇列）會因此插隊而死結。其他種類的等待維持原順序。X64ARM_OBJECT_WAIT_FIFO=0 關閉。
    // 鎖類等待（lock_wait_kind）同樣依進入序交付，見 lock_wait_fifo。
    if(!single && ((object_wait_fifo && (scope==ThreadWakeScope::All || scope==ThreadWakeScope::Objects)) || (lock_wait_fifo() && scope!=ThreadWakeScope::Objects))){
        const bool objects=object_wait_fifo,locks=lock_wait_fifo();
        const auto waiting_objects=[&](const GuestThread& thread){return thread.status==ThreadStatus::Waiting &&
            ((objects && thread.wait.kind==ThreadWaitKind::Objects) || (locks && lock_wait_kind(thread.wait.kind)));};
        std::size_t waiters=0;
        for(const auto& [id,entry]:ordered_threads){
            (void)id;if(!waiting_objects(*entry))continue;
            if(!entry->wait.order)entry->wait.order=++object_wait_order_; // 其他入口登記的等待，首次掃描時排到隊尾。
            ++waiters;
        }
        // 快照已依執行緒編號排列：非物件等待者以穩定分割留在前面（保持編號順序），只對物件等待者依進入序排序，結果與整體排序相同。
        if(waiters>1){
            const auto middle=compact?ordered_threads.begin():std::stable_partition(ordered_threads.begin(),ordered_threads.end(),[&](const auto& entry){return !waiting_objects(*entry.second);});
            std::sort(middle,ordered_threads.end(),[](const auto& left,const auto& right){
                return left.second->wait.order!=right.second->wait.order?left.second->wait.order<right.second->wait.order:left.first<right.first;});
        }
    }
    // 不交接的喚醒已選出、尚未上 vCPU 重新取得的鎖：同一把鎖不再喚醒下一位。被喚醒者還沒執行到 Acquire／Enter 時鎖字組仍顯示可取得，
    // 原本之後每次解析都再喚醒下一位，數個被喚醒者互相競爭（進入順序失效、多做無用的喚醒與重新等待）；Windows 的釋放也只喚醒一位。
    // 只看 wake_pending（上 vCPU 時清除），被喚醒者一旦執行或改變狀態就不再擋住；執行中的執行緒照常可插隊取得。
    // 快照在本次喚醒之前取得，同一次解析內共用等待者一併喚醒的規則不變。X64ARM_LOCK_RETRY_SINGLE_WAKE=0 關閉（對照用）。
    static const bool retry_single_wake=[] {const auto* value=std::getenv("X64ARM_LOCK_RETRY_SINGLE_WAKE");return !value || std::string_view(value)!="0";}();
    if(lock_retry_recheck_ticks_ && detail::monotonic_ticks()>=lock_retry_recheck_ticks_)lock_retry_recheck_ticks_=0; // 本次解析即為補做的檢查
    std::vector<std::uint64_t> retry_pending;bool retry_pending_ready=false;
    const auto retry_pending_lock=[&](std::uint64_t address){
        if(!retry_single_wake)return false;
        if(!retry_pending_ready){
            retry_pending_ready=true;
            for(const auto& [other_id,other]:live_items()){
                (void)other_id;
                if(other.status!=ThreadStatus::Runnable || other.suspended || !other.retry_lock)continue;
                // 尚未上 vCPU（wake_pending），或已上 vCPU 但還沒對這把鎖呼叫服務（標記仍在）。標記只在上 vCPU 後 2 ms 內有效：
                // 被喚醒者若由客體快速路徑取得並釋放（期間等待者都已離開），標記不會被服務清除，逾時後不再擋住其他等待者。
                const bool pending=(other.wake_kind==ThreadWaitKind::Slim || other.wake_kind==ThreadWaitKind::CriticalRetry) &&
                    (other.wake_pending || (detail::srw_retry_mark(x86_?other.context.fs_base:other.context.gs_base).load(std::memory_order_acquire)==other.retry_lock &&
                     detail::monotonic_ticks()-other.last_dispatch_ticks<20000));
                if(pending)retry_pending.push_back(other.retry_lock);
            }
        }
        if(std::find(retry_pending.begin(),retry_pending.end(),address)==retry_pending.end())return false;
        // 暫緩喚醒：2 ms 內必定再解析一次（resident_parallel_wakeup_ns 回報此期限）。標記失效（被喚醒者沒經服務就取得並釋放）時
        // 不會因為之後沒有其他事件而讓等待者永遠留在佇列。
        const auto recheck=detail::monotonic_ticks()+20000;
        if(!lock_retry_recheck_ticks_ || lock_retry_recheck_ticks_>recheck)lock_retry_recheck_ticks_=recheck;
        return true;
    };
    // 不交接模式：每把鎖只喚醒進入順序最早的 CriticalRetry 等待者（D3D11 裝置鎖等既有 CriticalRetry 沒有序號，維持全部喚醒）。
    std::vector<std::pair<std::uint64_t,std::uint64_t>> retry_first; // （鎖位址，被選中的執行緒）
    std::vector<std::uint64_t> retry_multi; // 有兩位以上 CriticalRetry 等待者的鎖：被喚醒者之外仍有人等，釋放必經服務（等待者位元保留）。
    if(critical_retry_waits() && (scope==ThreadWakeScope::All || scope==ThreadWakeScope::Critical)){
        std::vector<std::pair<std::uint64_t,std::uint64_t>> best_order;
        for(const auto& [id,entry]:ordered_threads){
            const auto& wait=entry->wait;
            if(entry->status!=ThreadStatus::Waiting || entry->suspended || wait.kind!=ThreadWaitKind::CriticalRetry || wait.handles.empty() || !wait.order)continue;
            const auto address=wait.handles[0];
            const auto found=std::find_if(best_order.begin(),best_order.end(),[&](const auto& item){return item.first==address;});
            // 已有被喚醒、尚未重新取得者：登記不存在的執行緒為選中者，這把鎖本次不喚醒任何人（序號 0，之後不會被取代）。
            if(found==best_order.end() && retry_pending_lock(address)){best_order.emplace_back(address,0);retry_first.emplace_back(address,UINT64_MAX);continue;}
            if(found==best_order.end()){best_order.emplace_back(address,wait.order);retry_first.emplace_back(address,id);continue;}
            retry_multi.push_back(address);
            if(wait.order<found->second){
                found->second=wait.order;
                std::find_if(retry_first.begin(),retry_first.end(),[&](const auto& item){return item.first==address;})->second=id;
            }
        }
    }
    // SRW 不交接（srw_retry_waits）：每把鎖選出進入順序最早的無限期 Slim 等待者；它是共用等待時，同一把鎖的其他共用等待者一併喚醒。
    struct SlimFirst {std::uint64_t address{},order{},thread{};bool shared{};};
    std::vector<SlimFirst> slim_first;
    if(srw_retry_waits() && (scope==ThreadWakeScope::All || scope==ThreadWakeScope::Slim)){
        for(const auto& [id,entry]:ordered_threads){
            const auto& wait=entry->wait;
            if(entry->status!=ThreadStatus::Waiting || entry->suspended || wait.kind!=ThreadWaitKind::Slim || wait.slim_timed || wait.handles.empty())continue;
            const auto address=wait.handles[0];const auto order=wait.order?wait.order:UINT64_MAX;
            if(retry_pending_lock(address))continue; // 已喚醒一位、尚未重新取得：本次不選人，下方喚醒段因此略過這把鎖。
            const auto found=std::find_if(slim_first.begin(),slim_first.end(),[&](const auto& item){return item.address==address;});
            if(found==slim_first.end())slim_first.push_back({address,order,id,wait.shared});
            else if(order<found->order){found->order=order;found->thread=id;found->shared=wait.shared;}
        }
    }
    // 本次掃描中仍在等獨占的 SRW：排在後面的共用等待者不可越過它。
    std::vector<std::uint64_t> slim_queued;
    const auto slim_blocked=[&](std::uint64_t address){return lock_wait_fifo() && std::find(slim_queued.begin(),slim_queued.end(),address)!=slim_queued.end();};
    const auto candidates=single?std::span{&candidate,1U}:std::span{ordered_threads};
    for (const auto &[id, entry] : candidates) {
        auto &thread = *entry;
        // suspend APC 的停駐規則適用所有等待：不消耗物件、不重新取得鎖，
        // 也不讀寫可能已取消提交的使用者返回框架；Resume 後保留原期限重新解析。
        if (thread.status != ThreadStatus::Waiting || thread.suspended)
            continue;
        auto &wait = thread.wait;
        if(scope!=ThreadWakeScope::All && !selected_by(wait))continue;
        if(wait.kind==ThreadWaitKind::Critical || wait.kind==ThreadWaitKind::CriticalRetry)trace_critical_wait_sample(id,memory);
        if(wait.kind==ThreadWaitKind::Slim && !wait.slim_timed && srw_retry_waits() && !wait.handles.empty()){
            // 只喚醒、不取得：鎖目前可取得（獨占位元清除；獨占等待另須沒有共用持有者）才改回可執行，保留 API 入口重新執行。
            // 被喚醒者是這把鎖最後一位等待者時清除 bit1，之後由客體快速路徑取得；仍有等待者時保留，下一次釋放照常進宿主喚醒。
            const auto address=wait.handles[0];
            const auto chosen=std::find_if(slim_first.begin(),slim_first.end(),[&](const auto& item){return item.address==address;});
            if(scope!=ThreadWakeScope::All && scope!=ThreadWakeScope::Slim)continue;
            if(chosen==slim_first.end() || (chosen->thread!=id && !(chosen->shared && wait.shared)))continue;
            const std::uint8_t width = x86_ ? 32 : 64;
            const auto word=memory.load(GuestAddress{address},width);
            if((word&1) || (!wait.shared && (word>>2)))continue;
            const bool others=any_live_thread([&](const auto& item){
                const auto& other=item.second;const auto& w=other.wait;
                return item.first!=id && other.status==ThreadStatus::Waiting &&
                    ((w.kind==ThreadWaitKind::Slim && !w.handles.empty() && w.handles[0]==address) ||
                     (w.kind==ThreadWaitKind::Condition && !w.critical && w.handles.size()>1 && w.handles[1]==address));
            });
            // 仍有其他等待者：bit1 保留，被喚醒者重新取得必走慢路徑並清除標記；標記期間這把鎖不再喚醒下一位。
            if(others && retry_single_wake)detail::srw_retry_mark(x86_?thread.context.fs_base:thread.context.gs_base).store(address,std::memory_order_release);
            if(!others && (word&2)){
                // 只清 bit1；字組在核對後被改（例如別的執行緒剛以快速路徑以外的方式取得）就保留 bit1，多一次宿主釋放無害。
                (void)memory.atomic_rmw(GuestAddress{address},width,GuestMemory::AtomicRmw::CompareExchange,word&~UINT64_C(2),word);
            }
            detail::record_srw(detail::SrwEvent::HostReleaseWake);
            thread.status=ThreadStatus::Runnable;thread.wait={};thread.wake_pending=true;thread.wake_kind=ThreadWaitKind::Slim;thread.retry_lock=address;changed=true;
            continue; // 保留 API RIP：上 vCPU 後重新執行 AcquireSRWLock*。
        }
        // 部分等待直接重新執行原 API，會在下方提早 continue；統一在
        // 離開這個等待者時回報狀態變化，不只涵蓋尾端 complete_call。
        struct WaitChange {
            GuestThread& thread;
            bool& changed;
            ThreadStatus status;
            ThreadWaitKind kind;
            std::uint64_t deadline;
            bool signaled;
            ~WaitChange(){
                if(status==ThreadStatus::Waiting && thread.status==ThreadStatus::Runnable){
                    thread.wake_pending=true;thread.wake_kind=kind;
                    thread.sleep_zero_ticks=0;thread.sleep_zero_streak=0;
                }
                changed=changed || thread.status!=status || thread.wait.kind!=kind ||
                    thread.wait.deadline!=deadline || thread.wait.signaled!=signaled;
            }
        } change{thread,changed,thread.status,wait.kind,wait.deadline,wait.signaled};
        bool ready = false;
        bool guest_return = false;
        std::uint64_t result = 258;
        if(wait.kind==ThreadWaitKind::OpenGlSync){
            const auto task=host_task_waits_.find(id);
            auto status=OpenGlSyncResult::TimeoutExpired;
            if(task==host_task_waits_.end())status=OpenGlSyncResult::WaitFailed;
            else if(task->second->load(std::memory_order_acquire)){
                const auto& completion=static_cast<const OpenGlSyncCompletion&>(*task->second);
                if(completion.completed_ns<=wait.handles.front())status=completion.result;
            }else if(gl_sync_now_ns()<wait.handles.front())continue;
            if(task!=host_task_waits_.end())host_task_waits_.erase(task);
            if(status==OpenGlSyncResult::WaitFailed){
                const auto current=opengl_.current.find(id);
                if(current!=opengl_.current.end()){
                    auto& context=opengl_.contexts.at(current->second);
                    if(!context.error)context.error=0x502;
                }
            }
            // 入口已完成 stdcall 返回框架，排程器只需發布等待結果。
            thread.context.reg(Gpr::Rax)=static_cast<std::uint32_t>(status);
            thread.status=ThreadStatus::Runnable;
            thread.wait={};
            continue;
        }
        // 診斷（X64ARM_DEBUG_WAIT_TIMEOUT=1，預設關閉）：有限期的物件／條件變數／位址等待到期時列出執行緒、種類與遲到時間，
        // 用來對照客體「等工作逾時就略過」的行為與畫面缺漏。
        if(static const bool debug_timeout=std::getenv("X64ARM_DEBUG_WAIT_TIMEOUT")!=nullptr;debug_timeout && wait.deadline!=UINT64_MAX &&
           wait.deadline<=runtime_.clock_ticks && !wait.signaled &&
           (wait.kind==ThreadWaitKind::Objects || wait.kind==ThreadWaitKind::Condition || wait.kind==ThreadWaitKind::Address))
            std::fprintf(stderr,"[debug_timeout] t=%.3f thread=%llu:%s kind=%d late_us=%llu handle=0x%llx\n",
                std::chrono::duration<double>(std::chrono::system_clock::now().time_since_epoch()).count(),static_cast<unsigned long long>(id),
                utf16_to_utf8(thread.description).c_str(),static_cast<int>(wait.kind),static_cast<unsigned long long>((runtime_.clock_ticks-wait.deadline)/10),
                static_cast<unsigned long long>(wait.handles.empty()?0:wait.handles[0]));
        if(resolve_state_only_ && !wait_resolves_state_only(wait))continue;
        if(wait.kind==ThreadWaitKind::RegistryIo){
            // owner 的原生呼叫框架仍在外層；其他依賴登錄的 API 尚未執行任何副作用。
            if(id==registry_io_owner_ ? registry_io_ready() : !registry_io_busy_){
                if(thread.registry_deferred_wait){
                    thread.wait=std::move(*thread.registry_deferred_wait);
                    thread.registry_deferred_wait.reset();
                }
                thread.status=ThreadStatus::Runnable;
            }
            continue;
        }
        if(wait.kind==ThreadWaitKind::HandleTransfer){
            if(finish_duplicate_remote_handle(thread.context,memory,id)){
                thread.status=ThreadStatus::Runnable;thread.wait={};
            }
            continue;
        }
        if(wait.kind==ThreadWaitKind::ProcessCreation){
            if(finish_guest_process_creation(thread.context,memory,id)){
                thread.status=ThreadStatus::Runnable;thread.wait={};
            }
            continue;
        }
        if(wait.kind==ThreadWaitKind::RemoteThreadCreation){
            if(finish_remote_thread_creation(thread.context,memory,id)){
                thread.status=ThreadStatus::Runnable;thread.wait={};
            }
            continue;
        }
        if(wait.kind==ThreadWaitKind::Sleep && !thread.callbacks.empty() && thread.callbacks.back().continuation==Continuation::PolicyRetry){
            const auto pending=policy_sections_.find(thread.callbacks.back().value);
            const auto wake=mapping_wake();
            if(pending==policy_sections_.end() || (wake && wake->snapshot()!=pending->second.wake_epoch)){
                ready=true;result=0;
                if(pending!=policy_sections_.end())startup_profile::mark("policy_notified");
            }
        }
        if (wait.kind == ThreadWaitKind::DebugEvent) {
            // NtWaitForDebugEvent／DbgUiWaitStateChange（handles＝{debug object, DbgUi 版}）：可警示時有 APC 就重新進入服務，
            // 由服務派送 APC 並回 STATUS_USER_APC。
            const bool native = !wait.handles.empty();
            if (native && wait.alertable && !thread.apcs.empty()) {
                thread.status = ThreadStatus::Runnable;
                continue;
            }
            if (finish_debug_wait(thread.context, memory, id, wait.deadline, native ? wait.handles[0] : 0,
                                  native && wait.handles.size() > 1 && wait.handles[1]))
                thread.status = ThreadStatus::Runnable;
            continue;
        }
        if (wait.kind == ThreadWaitKind::CrtProcess) {
            const auto signaled=process_signaled(wait.handles.at(0));
            if(!signaled || *signaled)thread.status=ThreadStatus::Runnable;
            continue; // 保留 CRT 呼叫框架，醒來後取得 DWORD 狀態並關閉 handle。
        }
        // NtAlertThread：NT 原生可警示等待（wait.native_alert）在物件未滿足時以 STATUS_ALERTED 結束（下方逾時判斷之前），警示同時清除、
        // 不消耗任何物件信號；物件已滿足時照常回物件狀態，與 Windows 先判斷物件、再判斷警示的順序相同。警示優先於使用者 APC
        //（TestForAlertPending 先查 Alerted[UserMode]），此時 APC 留到下一次可警示等待。
        // Win32 自己的可警示等待在物件未滿足時消耗警示但繼續等待（Windows 的 kernel32 收到 STATUS_ALERTED 會以相同逾時重新等待）。
        const bool native_alert = wait.native_alert && !alerted_threads_.empty() && alerted_threads_.contains(id);
        if (wait.alertable && !thread.apcs.empty() &&
            !(native_alert && (wait.kind == ThreadWaitKind::Objects || wait.kind == ThreadWaitKind::Sleep))) {
            // 這裡直接派送 APC、不判斷物件（等同物件未滿足）：Win32 可警示等待先消耗警示（kernel32 收到 STATUS_ALERTED 會重新等待），
            // 不留給之後的 NT 原生等待誤回 STATUS_ALERTED。
            if (!wait.native_alert && !alerted_threads_.empty() &&
                (wait.kind == ThreadWaitKind::Objects || wait.kind == ThreadWaitKind::Sleep))
                alerted_threads_.erase(id);
            thread.status = ThreadStatus::Runnable;
            continue;
        }
        if (wait.kind == ThreadWaitKind::RegistryNotify) {
            if (!registry_notifications_.contains(wait.handles.at(0))) {
                wait.signaled = true;
                thread.status = ThreadStatus::Runnable;
            }
            continue;
        }
        if (wait.kind == ThreadWaitKind::EtwTrace) {
            if (std::any_of(wait.handles.begin(), wait.handles.end(),
                            [&](auto handle) { return runtime_.traces.ready(handle); }))
                thread.status = ThreadStatus::Runnable;
            continue;
        }
        if (wait.kind == ThreadWaitKind::EtwEnable) {
            const auto found = etw_enable_waits_.find(id);
            bool pending = false;
            if (found != etw_enable_waits_.end())
                for (auto notification : found->second)
                    pending |= runtime_.traces.notification_pending(notification);
            if (!pending || wait.deadline <= runtime_.clock_ticks)
                thread.status = ThreadStatus::Runnable;
            continue;
        }
        if (wait.kind == ThreadWaitKind::RegisteredWait || wait.kind == ThreadWaitKind::ServiceControl)
            continue;
        if (wait.kind == ThreadWaitKind::MediaFoundation) {
            if (media_foundation_ready(wait.handles.at(0), id))
                thread.status = ThreadStatus::Runnable;
            continue;
        }
        if (wait.kind == ThreadWaitKind::PowerNotificationCompletion) {
            if (!power_notification_pending(wait.handles.at(0)))
                thread.status = ThreadStatus::Runnable;
            continue;
        }
        if (wait.kind == ThreadWaitKind::ThreadpoolCompletion) {
            // cleanup group 一次等待多個成員；全部沒有待處理回呼才喚醒。
            if (std::none_of(wait.handles.begin(), wait.handles.end(),
                             [&](std::uint64_t handle) { return threadpool_callbacks_pending(handle); }))
                thread.status = ThreadStatus::Runnable;
            continue;
        }
        if (wait.kind == ThreadWaitKind::RegisteredWaitCompletion) {
            if (!registered_waits_.contains(wait.handles.at(0)))
                thread.status = ThreadStatus::Runnable;
            continue;
        }
        if (wait.kind == ThreadWaitKind::TimerQueueCompletion) {
            const bool pending = wait.handles.at(1) ? timer_queues_.contains(wait.handles.at(0))
                                                    : queue_timers_.contains(wait.handles.at(0));
            if (!pending)
                thread.status = ThreadStatus::Runnable;
            continue;
        }
        if (wait.kind == ThreadWaitKind::Http) {
            if (http_ready(wait.handles)) {
                thread.status = ThreadStatus::Runnable;
                thread.wait = {};
            }
            continue;
        }
        if (wait.kind == ThreadWaitKind::NativeDevice) {
            if (bluetooth_ready(wait.handles.at(0))) {
                thread.status = ThreadStatus::Runnable;
                thread.wait = {};
            }
            continue;
        }
        if (wait.kind == ThreadWaitKind::Perflib) {
            if (perflib_consumer_ready(wait.handles.at(0))) {
                thread.status = ThreadStatus::Runnable;
                thread.wait = {};
            }
            continue;
        }
        if (wait.kind == ThreadWaitKind::ThreadOrdering) {
            const auto found=thread_ordering_contexts_.find(wait.handles.at(0));
            ThreadOrderingContext::Turn turn{6};
            if(found!=thread_ordering_contexts_.end()){
                try{turn=found->second->turn(false);}
                catch(const ThreadOrderingContext::Error& error){turn={error.code};}
                catch(const HostCallFault&){turn={5};}
            }
            if(turn.waiting){
                wait.deadline=runtime_.host_clock?turn.deadline:UINT64_MAX;
                continue;
            }
            if(turn.error)memory.store(GuestAddress{thread.teb+(x86_?0x34U:0x68U)},32,turn.error);
            complete_call(thread.context,memory,turn.error?0:1);
            thread.status=ThreadStatus::Runnable;
            thread.wait={};
            continue;
        }
        if (wait.kind == ThreadWaitKind::Resolver) {
            const auto job=runtime_.network.resolvers.find(id);
            if(job==runtime_.network.resolvers.end() || job->second->ready.load(std::memory_order_acquire)){
                thread.status=ThreadStatus::Runnable;thread.wait={};
            }
            continue;
        }
        if (wait.kind == ThreadWaitKind::SocketSelect) {
            // 就緒檢查每次要數個系統呼叫（Darwin 的 TCP 例外狀態每次另建 kqueue）；每輪排程都查時，戴夫 4 vCPU 協調者約六成
            // 時間耗在這裡。期限照常每輪判定，就緒檢查依宿主時間節流（socket_poll_due）。
#if defined(__APPLE__)
            // socket 閒置監看的安靜狀態下 socket 沒有變化：只判定期限。
            if (socket_poll_skipped && wait.deadline > runtime_.clock_ticks)
                continue;
#endif
            if (wait.deadline <= runtime_.clock_ticks || socket_poll_due(id)) {
                if (socket_select_ready(wait)) {
                    thread.status = ThreadStatus::Runnable;
                    socket_poll_due_.erase(id);
                } else if (const auto interval = socket_select_poll_ticks(); interval && runtime_.host_clock) {
                    // 送出後立即讀取，首輪可能剛好早於核心遞送。單一普通收發
                    // 允許下一次排程再查一次，不另起輪詢。已有紀錄代表已用過
                    // 此次機會，後續仍節流。多描述元與帶外狀態的成本較高。
                    static const bool early=[]{
                        const auto* value=std::getenv("X64ARM_SOCKET_EARLY_RECHECK");
                        return !value || std::string_view(value)!="0";
                    }();
                    const auto [it,first]=socket_poll_due_.try_emplace(id,runtime_.clock_ticks);
                    if(!first || !early || wait.handles.size()!=1 || wait.socket_events.size()!=1 ||
                       (wait.socket_events[0]!=POLLIN && wait.socket_events[0]!=POLLOUT))
                        it->second=runtime_.clock_ticks+interval;
                }
            }
            continue;
        }
        if (wait.kind == ThreadWaitKind::FileIo) {
            if(wait.handles.size()==3) {
                const auto handle=wait.handles[2];bool signaled=false;
                if(!handle)signaled=memory.load(GuestAddress{wait.handles[1]},x86_?32:64)!=0x103;
                else if(const auto event=runtime_.wait_objects.find(handle);event!=runtime_.wait_objects.end()){
                    // 共用 event 尚未有訊號時不取命名空間鎖（仍照常判定逾時）；有訊號時以原子操作取用（不取鎖，見 lock_free_wait_object），
                    // 已被其他等待者取走則繼續等待。
                    if(const auto& signal_state=runtime_.wait_state(event->second);!signal_state.shared_event || signal_state.signaled()){
                        SharedEventLock event_lock(runtime_.lock_free_wait_object(event->second)?-1:runtime_.wait_lock_descriptor(event->second));
                        auto& signal=runtime_.wait_state(event->second);signaled=signal.signaled() && signal.consume_signal();
                    }
                }else if(const auto file=file_io_signaled(handle))signaled=*file;
                else if(const auto key=registry_key_signaled(handle))signaled=*key;
                else signaled=true; // handle 在等待期間被關閉，由共用查詢流程回報錯誤。
                wait.signaled=signaled;
                if(signaled || wait.deadline<=runtime_.clock_ticks){wait.timed_out=!signaled;thread.status=ThreadStatus::Runnable;}
                continue;
            }
            bool pending = false;
            if (wait.handles.size() == 2)
                pending = memory.load(GuestAddress{wait.handles[1]}, x86_ ? 32 : 64) == 0x103;
            else if (!wait.handles.empty() && !wait.handles[0]) {
                const WindowsCall args(thread.context, memory, 2);
                std::uint32_t timeout = 0;
                const auto pipe_name = name(thread.context.rip).ends_with('W')
                                           ? read_utf16(memory, GuestAddress{args(0)}, 256)
                                           : ansi_to_utf16(read_ansi(memory, args(0), 256));
                pending = NamedPipe::available(mapping_session(), pipe_name, timeout) == 231;
                if (wait.deadline <= runtime_.clock_ticks) {
                    wait.timed_out = true;
                    pending = false;
                }
            } else
                pending =
                    std::any_of(pending_file_io_.begin(), pending_file_io_.end(),
                                [&](const auto &io) {
                                    return (!io.overlapped || io.blocking) && io.thread == id && !io.done;
                                }) ||
                    std::any_of(runtime_.network.pending_socket_io.begin(), runtime_.network.pending_socket_io.end(),
                                [&](const auto &io) { return !io.overlapped && io.thread == id && !io.done; });
            if (!pending)
                thread.status = ThreadStatus::Runnable;
            continue;
        }
        if (wait.kind == ThreadWaitKind::GuiSend) {
            const auto request =
                wait.handles.empty() ? gui_.sent_messages.end() : gui_.sent_messages.find(wait.handles[0]);
            if (request != gui_.sent_messages.end())
                wait.deadline = gui_send_deadline(request->second);
            if (request == gui_.sent_messages.end() || request->second.done || wait.deadline <= runtime_.clock_ticks ||
                (!(request->second.timeout_flags & 1U) && pending_gui_send(id, false)))
                thread.status = ThreadStatus::Runnable;
            continue;
        }
        if (wait.kind == ThreadWaitKind::GuiInput) {
            const bool invalid_window =
                wait.gui_window && wait.gui_window != UINT64_MAX && !gui_.windows.contains(wait.gui_window);
            bool ended_modal = false;
            if (!thread.callbacks.empty() && thread.callbacks.back().continuation == Continuation::GuiModalDispatch) {
                const auto modal = gui_.windows.find(thread.callbacks.back().value);
                ended_modal = modal == gui_.windows.end() || modal->second.ended;
            }
            ready = std::any_of(gui_.queue.begin(), gui_.queue.end(), [&](const auto &message) {
                return gui_message_matches(message, id, wait.gui_window, wait.gui_min, wait.gui_max) &&
                       (gui_queue_category(message) & wait.gui_mask) && (!wait.gui_new_only || !message.queue_seen);
            });
            int lock = -1;
            const bool possible = wait.handles.empty() || may_be_ready(wait.handles, wait.all, id);
            for (const auto handle : possible ? wait.handles : std::vector<std::uint64_t>{}) {
                const auto object = runtime_.wait_objects.find(handle);
                if (object != runtime_.wait_objects.end() && runtime_.wait_lock_descriptor(object->second) >= 0) {
                    lock = runtime_.wait_lock_descriptor(object->second);
                    break;
                }
            }
            if(lock>=0){static const bool trace_locks=std::getenv("X64ARM_TRACE_SHARED_WAIT_LOCKS")!=nullptr;static std::uint64_t locks=0;
                if(trace_locks && !(++locks&4095))std::fprintf(stderr,"[shared-wait-lock] gui n=%llu handles=%zu\n",static_cast<unsigned long long>(locks),wait.handles.size());}
            SharedEventLock event_lock(lock);
            if (!possible && wait.all)
                ready = false;
            for (const auto handle : possible ? wait.handles : std::vector<std::uint64_t>{}) {
                const auto object = runtime_.wait_objects.find(handle);
                const auto target = thread_id(handle);
                const auto process = process_signaled(handle);
                const bool signal = object != runtime_.wait_objects.end()
                                        ? runtime_.wait_ready(object->second, wait.handles, wait.all, id)
                                    : target ? threads_.items.at(target).status == ThreadStatus::Exited
                                             : process.value_or(true);
                ready = wait.all ? ready && signal : ready || signal;
            }
            ready |= invalid_window || ended_modal || pending_gui_send(id, wait.gui_callbacks) ||
                     (wait.gui_drag_detection && gui_drag_interrupted(wait.gui_drag_detection)) ||
                     (wait.gui_move_size && gui_move_size_interrupted(wait.gui_move_size));
            if (ready || wait.deadline <= runtime_.clock_ticks)
                thread.status = ThreadStatus::Runnable;
            continue;
        }
        if (wait.kind == ThreadWaitKind::ConsoleInput) {
            if (wait.handles.empty() || console_input_ready(wait.handles[0]))
                thread.status = ThreadStatus::Runnable;
            continue;
        }
        if (wait.kind == ThreadWaitKind::StandardInput) {
            if (standard_input_ready(wait.handles[0], wait.handles[1] != 0, wait.handles[2] != 0)) {
                // 保留 API 的 RIP 與參數，重新呼叫後才提交實際讀取結果。
                thread.status = ThreadStatus::Runnable;
                thread.wait = {};
            }
            continue;
        }
        if (wait.kind == ThreadWaitKind::Objects) {
            // 只有共用 event、且尚未到期時，先用原子訊號排除不可能成功的等待。
            // 正面結果仍在原命名空間鎖下重查／消耗，保留 auto-reset 與 WaitAll 的原子性。
            // schedule 在 wake_threads 之前保存喚醒 epoch；檢查後的 SetEvent 不會遺失。
            // 期限已到（含逾時 0 的輪詢）而提示顯示不可能成功時，同樣不取命名空間鎖，交給下方以逾時完成。
            const bool impossible = !wait.handles.empty() && !may_be_ready(wait.handles, wait.all, id);
            if (impossible && wait.deadline > runtime_.clock_ticks && !native_alert) {
                // 物件確定未滿足：Win32 可警示等待在此消耗警示並繼續等待。
                if (wait.alertable && !wait.native_alert && !alerted_threads_.empty())
                    alerted_threads_.erase(id);
                continue;
            }
            if (!impossible) {
            int shared_lock = -1;
            for (const auto handle : wait.handles) {
                const auto object = runtime_.wait_objects.find(handle);
                if (object != runtime_.wait_objects.end() && runtime_.wait_lock_descriptor(object->second) >= 0) {
                    // 單一共用 event／號誌以原子操作取用，不取 session 共用的命名空間鎖（acquire_wait_objects）。
                    if (wait.handles.size() == 1 && runtime_.lock_free_wait_object(object->second))
                        break;
                    shared_lock = runtime_.wait_lock_descriptor(object->second);
                    break;
                }
            }
            // 診斷：X64ARM_TRACE_SHARED_WAIT_LOCKS=1 每 4096 次取鎖列出等待物件種類（e＝共用 event、m＝共用 mutex、l＝本程序、t＝執行緒、o＝其他）與原子訊號。
            if(shared_lock>=0){static const bool trace_locks=std::getenv("X64ARM_TRACE_SHARED_WAIT_LOCKS")!=nullptr;static std::uint64_t locks=0;
                if(trace_locks && !(++locks&4095)){std::string kinds;for(const auto handle:wait.handles){const auto object=runtime_.wait_objects.find(handle);
                    kinds+=object==runtime_.wait_objects.end()?(thread_id(handle)?'t':'o'):object->second.shared_event?(object->second.signaled()?'E':'e'):runtime_.wait_lock_descriptor(object->second)>=0?'m':'l';}
                    std::fprintf(stderr,"[shared-wait-lock] objects n=%llu all=%d kinds=%s deadline_ticks=%lld\n",static_cast<unsigned long long>(locks),wait.all?1:0,kinds.c_str(),static_cast<long long>(wait.deadline-runtime_.clock_ticks));}}
            SharedEventLock event_lock(shared_lock);
            std::size_t first = wait.handles.size(), available = 0;
            bool valid = true;
            for (std::size_t i = 0; i < wait.handles.size(); ++i) {
                const auto object = runtime_.wait_objects.find(wait.handles[i]);
                const auto target = thread_id(wait.handles[i]);
                bool signaled = false;
                if (object != runtime_.wait_objects.end()) {
                    signaled = runtime_.wait_ready(object->second, wait.handles, wait.all, id);
                } else if (target)
                    signaled = threads_.items.at(target).status == ThreadStatus::Exited;
                else if (const auto child = process_signaled(wait.handles[i]))
                    signaled = *child;
                else if (const auto file = file_io_signaled(wait.handles[i]))
                    signaled = *file;
                else if (const auto key = registry_key_signaled(wait.handles[i]))
                    signaled = *key;
                else
                    valid = false;
                if (signaled) {
                    ++available;
                    if (first == wait.handles.size())
                        first = i;
                }
            }
            if(shared_lock>=0){static const bool trace_locks=std::getenv("X64ARM_TRACE_SHARED_WAIT_LOCKS")!=nullptr;static std::uint64_t evaluations=0,acquired=0,hinted=0;
                if(trace_locks){++evaluations;if(wait.all ? available == wait.handles.size() : available != 0)++acquired;
                    if(may_be_ready(wait.handles,wait.all,id))++hinted;
                    if(!(evaluations&4095))std::fprintf(stderr,"[shared-wait-lock] outcome evaluations=%llu ready=%llu hint_after=%llu deadline_passed=%d\n",static_cast<unsigned long long>(evaluations),static_cast<unsigned long long>(acquired),static_cast<unsigned long long>(hinted),wait.deadline<=runtime_.clock_ticks?1:0);}}
            if (!valid) {
                ready = true;
                result = UINT32_MAX;
                memory.store(GuestAddress{thread.teb + (x86_ ? 0x34 : 0x68)}, 32, 6);
            } else if (wait.all ? available == wait.handles.size() : available != 0) {
                // 共用 event／號誌的訊號可能在判斷後被其他等待者取走：取不到時繼續等待（取用者會再次觸發喚醒世代）。
                if (const auto acquired = runtime_.acquire_wait_objects(wait.handles, wait.all, first, id)) {
                    ready = true;
                    result = wait.all ? 0 : first;
                    if (*acquired != SIZE_MAX)
                        result = 0x80U + (wait.all ? 0 : *acquired);
                    for (std::size_t i = 0; i < wait.handles.size(); ++i)
                        if (wait.all || i == first) {
                            const auto object = runtime_.wait_objects.find(wait.handles[i]);
                            if (object != runtime_.wait_objects.end() && object->second.kind == WaitObject::Kind::Semaphore)
                                detail::debug_semaphore(resident_current_parked_ ? "resolve-parked0" : "resolve", wait.handles[i],
                                    runtime_.wait_state(object->second).count + 1, runtime_.wait_state(object->second).count, id);
                        }
                }
            }
            }
        }
        if (wait.kind == ThreadWaitKind::ProcessInputIdle) {
            const auto idle = process_signaled(wait.handles.front(), true);
            if (!idle) {
                ready = true;
                result = UINT32_MAX;
                memory.store(GuestAddress{thread.teb + (x86_ ? 0x34 : 0x68)}, 32, 6);
            } else if (*idle) {
                ready = true;
                result = 0;
            }
        }
        if (wait.kind == ThreadWaitKind::Completion) {
            const bool native=wait.handles.size()>1;
            const auto completion = native?poll_native_completion(thread.context,memory,wait.handles[0],wait.all,wait.deadline<=runtime_.clock_ticks):
                poll_completion(thread.context,memory,wait.handles[0],wait.all,wait.deadline<=runtime_.clock_ticks);
            if(native && completion.ready)thread.last_native_status=static_cast<std::uint32_t>(completion.value);
            ready=completion.ready;result=completion.value;guest_return=completion.guest_return;
            if (completion.error)
                memory.store(GuestAddress{thread.teb+(x86_?0x34:0x68)},32,completion.error);
        }
        if(wait.kind==ThreadWaitKind::CrtFileRetry){
            if(wait.deadline<=runtime_.clock_ticks)thread.status=ThreadStatus::Runnable;
            continue; // 重新執行原始 _locking 呼叫，保留每秒一次的嘗試次數與起始位置。
        }
        if(wait.kind==ThreadWaitKind::RemoteSnapshot){
            // 其他程序的回覆到齊（或逾時）：重新執行原始呼叫，由它取用結果（park_system_handle_snapshot）。
            const auto target=remote_snapshot_waits_.find(id);
            if(target==remote_snapshot_waits_.end() || advance_remote_snapshot(*target->second)){thread.status=ThreadStatus::Runnable;thread.wait={};}
            else if(wait.deadline<=runtime_.clock_ticks)wait.deadline=runtime_.clock_ticks+remote_snapshot_recheck_ticks;
            continue;
        }
        if(wait.kind==ThreadWaitKind::PresentRetry){
            // 顯示緩衝釋出或保底期限到：重新執行原始 Present（見 d3d11_graphics_present.inc）。只改期限以外的狀態，
            // 未就緒時不回報變化，避免輪詢期間每次都觸發全體輪替。
            const auto target=present_waits_.find(id);
            if(target==present_waits_.end() || wait.deadline<=runtime_.clock_ticks || target->second->graphics_present_ready()){
                if(target!=present_waits_.end())present_waits_.erase(target);
                thread.status=ThreadStatus::Runnable;thread.wait={};
            }
            continue;
        }
        if(wait.kind==ThreadWaitKind::ShaderRetry){
            // 等宿主背景工作（host_task_waits_）：完成才重新執行原呼叫，不套用保底期限（呼叫端重入時未完成會再等）。
            if(const auto task=host_task_waits_.find(id);task!=host_task_waits_.end()){
                if(task->second->load(std::memory_order_acquire)){host_task_waits_.erase(task);thread.status=ThreadStatus::Runnable;thread.wait={};}
                continue;
            }
            // 背景著色器編譯完成或保底期限到：重新執行原始建立呼叫（見 d3d11_graphics_handlers.inc）。
            const auto target=shader_waits_.find(id);
            if(target==shader_waits_.end() || wait.deadline<=runtime_.clock_ticks || target->second.first->graphics_shader_ticket_ready(target->second.second)){
                static const bool trace_waits=std::getenv("X64ARM_TRACE_SHADER_WAITS")!=nullptr;
                if(trace_waits)std::fprintf(stderr,"shader_wait_end pid=%llu thread=%llu ticket=0x%llx reason=%s unix_us=%llu\n",
                    static_cast<unsigned long long>(process_id()),static_cast<unsigned long long>(id),
                    static_cast<unsigned long long>(target==shader_waits_.end()?0:target->second.second),
                    target==shader_waits_.end()?"missing":wait.deadline<=runtime_.clock_ticks?"deadline":"ready",
                    static_cast<unsigned long long>(startup_profile::unix_us()));
                static const bool trace_async=std::getenv("X64ARM_TRACE_SHADER_ASYNC")!=nullptr;
                if(trace_async)std::fprintf(stderr,"[shader_async] resume thread=%llu reason=%s waited_ms=%.1f\n",static_cast<unsigned long long>(id),
                    target==shader_waits_.end()?"missing":wait.deadline<=runtime_.clock_ticks?"deadline":"ready",
                    static_cast<double>(runtime_.clock_ticks+UINT64_C(300000000)-wait.deadline)/10000.0);
                if(target!=shader_waits_.end())shader_waits_.erase(target);
                thread.status=ThreadStatus::Runnable;thread.wait={};
            }
            continue;
        }
        if (wait.kind == ThreadWaitKind::HeapRetry) {
            // 等待解析可與原生 worker 並行，不能讀其活體 RIP。到期後重試完整 API，
            // 由全停服務邊界重新確認配置器已完成發布。
            if(wait.handles.size()>1 && wait.deadline>runtime_.clock_ticks)continue;
            const auto lock = runtime_.heap_locks.find(wait.handles[0]);
            if (lock == runtime_.heap_locks.end() || !lock->second.owner || lock->second.owner == id) {
                thread.status = ThreadStatus::Runnable;
                thread.wait = {};
            } else if(wait.handles.size()>1) {
                wait.handles.resize(1);wait.deadline=UINT64_MAX;
            }
            continue; // 重試原始 Heap／配置 API，保留其 ABI 參數與返回框架。
        }
        if (wait.kind == ThreadWaitKind::CriticalRetry) {
            const auto &section = runtime_.critical_sections.at(wait.handles[0]);
            if (wait.order && !retry_first.empty()) {
                const auto chosen = std::find_if(retry_first.begin(), retry_first.end(), [&](const auto &item) { return item.first == wait.handles[0]; });
                if (chosen != retry_first.end() && chosen->second != id) continue;
            }
            if (!critical_held(memory, wait.handles[0], section) || critical_owned_by(memory, wait.handles[0], section, id)) {
                trace_critical_wait_end(id);
                thread.status = ThreadStatus::Runnable;
                thread.retry_lock = wait.handles[0];
                // 仍有其他等待者：等待者位元保留，被喚醒者的 Leave 必經服務並清除標記；標記期間這把鎖不再喚醒下一位。
                if (retry_single_wake && wait.order && std::find(retry_multi.begin(), retry_multi.end(), wait.handles[0]) != retry_multi.end())
                    detail::srw_retry_mark(x86_ ? thread.context.fs_base : thread.context.gs_base).store(wait.handles[0], std::memory_order_release);
                thread.wait = {};
            }
            continue; // 保留 API RIP，取得鎖後重新執行原呼叫。
        }
        if(wait.kind==ThreadWaitKind::CrtLockRetry){
            const auto& locks=wait.critical?runtime_.critical_sections:runtime_.file_locks;
            const auto section=locks.find(wait.handles[0]);
            if(section==locks.end() || (wait.critical?!critical_held(memory,wait.handles[0],section->second) || critical_owned_by(memory,wait.handles[0],section->second,id):
                                        !section->second.owner || section->second.owner==id)){thread.status=ThreadStatus::Runnable;thread.wait={};}
            continue; // 重試完整 CRT 呼叫，不能當成 _lock_file 已成功返回。
        }
        if (wait.kind == ThreadWaitKind::LoaderRetry) {
            if(runtime_.loader_owner && runtime_.loader_owner!=id)continue;
            // 程序卸載除了等待載入鎖，還須等排程器完成先前交付的強制停止。
            if(runtime_.exiting && thread.context.rip==process_exit_retry_ &&
               any_live_thread([](const auto& item){
                   return item.second.forced_stop && item.second.status!=ThreadStatus::Exited;
               }))continue;
            thread.status = ThreadStatus::Runnable;
            continue;
        }
        if (wait.kind == ThreadWaitKind::Critical) {
            // 等待者依共用協定取得；取不到時保持（或補設）等待者位元，下一次釋放再解析。
            auto &section = runtime_.critical_sections.at(wait.handles[0]);
            if (critical_acquire(memory, wait.handles[0], section, id, true)) {
                ready = true;
                result = 0;
            }
        }
        if (wait.kind == ThreadWaitKind::CrtLock && wait.handles[0] == UINT64_MAX && guest_locale_lock_state_.value) {
            // locale 鎖的事實在客體狀態格：無主時由等待者取得並扣除等待數。
            const GuestAddress owner_cell = guest_locale_lock_state_, waiter_cell{owner_cell.value + 8};
            // 以 CAS 取得：worker 的無競爭取得同樣用 CAS，兩邊不會同時成為擁有者。
            if (!memory.load(owner_cell, 32) &&
                memory.atomic_rmw(owner_cell, 32, GuestMemory::AtomicRmw::CompareExchange, thread_identifier(id), 0) == 0) {
                memory.store(GuestAddress{owner_cell.value + 4}, 32, 1);
                const auto waiters = memory.load(waiter_cell, 32);
                if (waiters) memory.store(waiter_cell, 32, waiters - 1);
                ready = true;
                result = 0;
            }
        } else if (wait.kind == ThreadWaitKind::CrtLock) {
            auto &lock = runtime_.file_locks.at(wait.handles[0]);
            if (!lock.owner) {
                lock.owner = id;
                lock.recursion = 1;
                ready = true;
                result = 0;
            }
        }
        if (wait.kind == ThreadWaitKind::Once) {
            const auto &once = runtime_.once_initializations.at(wait.handles[0]);
            // 初始化失敗可由另一個等待者重試；保留原 API 參數重新進入。
            if (once.complete || !once.owner)
                thread.status = ThreadStatus::Runnable;
            continue;
        }
        if (wait.kind == ThreadWaitKind::Address) {
            // WaitOnAddress：只等通知或逾時，不重新取得任何鎖；喚醒後由呼叫端重新比對值（允許虛假喚醒）。
            if (!wait.signaled && wait.deadline <= runtime_.clock_ticks) {
                wait.signaled = true;
                wait.timed_out = true;
                wait.deadline = UINT64_MAX;
            }
            if (!wait.signaled)
                continue;
            ready = true;
            result = wait.timed_out ? 0 : 1;
            if (wait.timed_out)
                memory.store(GuestAddress{thread.teb + (x86_ ? 0x34 : 0x68)}, 32, 1460);
        }
        if (wait.kind == ThreadWaitKind::Condition) {
            if (!wait.signaled && wait.deadline <= runtime_.clock_ticks) {
                wait.signaled = true;
                wait.timed_out = true;
                wait.deadline = UINT64_MAX;
                if (lock_wait_fifo()) wait.order = ++object_wait_order_; // 逾時者同樣重新排隊取得鎖。
            }
            if (!wait.signaled)
                continue;
            const auto address = wait.handles[1];
            if (wait.critical) {
                auto &section = runtime_.critical_sections.at(address);
                if (!critical_acquire(memory, address, section, id, true))
                    continue;
            } else {
                // 依字組重新取得；取不到時已設等待位，持有者釋放會進宿主再解析。
                if ((wait.shared && slim_blocked(address)) || !acquire_slim_word(memory, address, id, wait.shared)) {
                    if (!wait.shared) slim_queued.push_back(address);
                    continue;
                }
            }
            ready = true;
            result = wait.timed_out ? 0 : 1;
            if (wait.timed_out)
                memory.store(GuestAddress{thread.teb + (x86_ ? 0x34 : 0x68)}, 32, 1460);
        }
        if (wait.kind == ThreadWaitKind::Slim) {
            if (!(wait.shared && slim_blocked(wait.handles[0])) && acquire_slim_word(memory, wait.handles[0], id, wait.shared)) {
                ready = true;
                result = wait.slim_timed ? 1 : 0;
            } else if (!wait.shared && wait.deadline > runtime_.clock_ticks) // 本次即將逾時者不擋後面的共用等待者。
                slim_queued.push_back(wait.handles[0]);
        }
        // NULL handle 自旋停駐：ReleaseSemaphore(NULL, n) 累積的額度每位消耗一個提早喚醒；完成一律回 WAIT_FAILED。
        if (!ready && wait.null_wait) {
            auto tokens = null_park_.tokens.load(std::memory_order_acquire);
            while (tokens && !null_park_.tokens.compare_exchange_weak(tokens, tokens - 1, std::memory_order_acq_rel)) {}
            if (tokens) ready = true;
        }
        if (!ready && native_alert && (wait.kind == ThreadWaitKind::Objects || wait.kind == ThreadWaitKind::Sleep)) {
            alerted_threads_.erase(id);
            ready = true;
            result = 0x101U; // STATUS_ALERTED（resume_nt_native／NtDelayExecution 原樣轉成 NTSTATUS）
        }
        if (!ready && wait.alertable && !wait.native_alert && !alerted_threads_.empty() &&
            (wait.kind == ThreadWaitKind::Objects || wait.kind == ThreadWaitKind::Sleep))
            alerted_threads_.erase(id);
        if (!ready && wait.deadline <= runtime_.clock_ticks) {
            ready = true;
            result = wait.kind == ThreadWaitKind::Sleep || wait.slim_timed ? 0 : 258;
        }
        if (ready && wait.null_wait) {
            result = 0xffffffffU;
            auto parked = null_park_.parked.load(std::memory_order_acquire);
            while (parked && !null_park_.parked.compare_exchange_weak(parked, parked - 1, std::memory_order_acq_rel)) {}
        }
        if (ready) {
            if(wait.kind==ThreadWaitKind::Critical)trace_critical_wait_end(id);
            if (wait.kind != ThreadWaitKind::Sleep && result != 258 && !(wait.slim_timed && !result))
                thread.dynamic_priority_boost = thread.boost_after_wake(runtime_.priority_boost_disabled);
            if(wait.kind==ThreadWaitKind::Objects)for(const auto handle:wait.handles)trace_event_operation(result==258?'t':'w',handle,id,thread.context.rip.value);
            else trace_event_operation('v',static_cast<std::uint64_t>(wait.kind),id,wait.handles.empty()?0:wait.handles.front());
            trace_event_operation('u',threads_.current,id,0);
            // 診斷 X64ARM_TRACE_WAIT_WAKES=<檔案>：物件等待被滿足（非逾時）的時間（steady_clock 秒，與 X64ARM_TRACE_D3D12_FENCE_WAITS 同一時基）、
            // 第一個 handle、結果與執行緒，用來還原「fence 完成→喚醒→送出命令」的執行緒交接鏈。
            if(static std::FILE* const wake_trace=[]()->std::FILE* {const auto* path=std::getenv("X64ARM_TRACE_WAIT_WAKES");return path && *path?std::fopen(path,"w"):nullptr;}();
               wake_trace && wait.kind!=ThreadWaitKind::Sleep && result!=258){
                static std::mutex wake_mutex;const std::lock_guard wake_lock(wake_mutex);
                std::fprintf(wake_trace,"W %.6f %llx %u %llu %u\n",std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count(),
                    static_cast<unsigned long long>(wait.handles.empty()?0:wait.handles.front()),static_cast<unsigned>(result),static_cast<unsigned long long>(id),static_cast<unsigned>(wait.kind));
            }
            if (!guest_return)complete_call(thread.context, memory, result);
            thread.status = ThreadStatus::Runnable;
            thread.wait = {};
        }
    }
    // 停駐者若在等待中被終止，計數不會遞減：全範圍解析時以實際停駐數校正，沒有停駐者就清掉剩餘額度。
    if (scope == ThreadWakeScope::All && (null_park_.parked.load(std::memory_order_relaxed) || null_park_.tokens.load(std::memory_order_relaxed))) {
        std::uint32_t parked = 0;
        for (const auto &[id, thread] : live_items())
            if (thread.status == ThreadStatus::Waiting && thread.wait.null_wait) ++parked;
        null_park_.parked.store(parked, std::memory_order_release);
        if (!parked) null_park_.tokens.store(0, std::memory_order_release);
    }
    // 局部通知可能直接讓一個沒有 slot 的執行緒就緒。完整排程與全範圍解析會自行重算期限。
    if(changed && scope!=ThreadWakeScope::All)notify_concurrency_changed();
    return changed;
}
// FLS 鏡像：TEB+0x1840 放 128 個值，+0x400 放程序共用的使用中位元圖，TEB FlsData 指向它。
// 每個執行緒的鏡像永遠等於該執行緒目前（或其目前 fiber）的 FLS 值，所以執行緒切換不必同步；
// 只在值或使用中狀態改變時寫入。寫入失敗（TEB 已回收）時略過，客體常式不會再讀到它。
// 鏡像關閉（預設）時 TEB FlsData 仍發布一個每執行緒唯一的非 NULL 標記（指向欄位本身），讓客體讀出後交給 RtlProcessFlsData
// 辨認本執行緒；FLS 值仍只由引擎保存。建立執行緒與切換 fiber 時寫一次，FlsSetValue 不經過這裡。
void WindowsServices::sync_fls_mirror(GuestMemory &memory, std::uint64_t teb, const std::array<std::uint64_t, 128> &values) noexcept {
    if (!teb)
        return;
    if (!fls_mirror_) {
        const auto field = teb + (x86_ ? 0xfb4U : 0x17c8U);
        try {
            memory.store(GuestAddress{field}, x86_ ? 32 : 64, field);
        } catch (const std::exception &) {
        }
        return;
    }
    std::array<std::uint8_t, 128 * 8 + 16> bytes{};
    for (std::size_t i = 0; i < values.size(); ++i) {
        const auto value = runtime_.fls_used[i] ? values[i] : 0;
        for (unsigned n = 0; n < 8; ++n)
            bytes[i * 8 + n] = static_cast<std::uint8_t>(value >> (8 * n));
        if (runtime_.fls_used[i])
            bytes[128 * 8 + i / 8] |= static_cast<std::uint8_t>(1U << (i % 8));
    }
    try {
        memory.write(GuestAddress{teb + 0x1840}, bytes);
        memory.store(GuestAddress{teb + 0x17c8}, 64, teb + 0x1840);
    } catch (const std::exception &) {
    }
}
void WindowsServices::sync_current_fls_mirror(GuestMemory &memory) noexcept {
    if (!fls_mirror_)
        return;
    const auto current = threads_.items.find(threads_.current);
    if (current != threads_.items.end())
        sync_fls_mirror(memory, current->second.teb, runtime_.fls_values);
}
void WindowsServices::sync_fls_mirrors(GuestMemory &memory) noexcept {
    if (!fls_mirror_)
        return;
    for (const auto &[id, thread] : live_items())
        if (thread.status != ThreadStatus::Exited && thread.teb)
            sync_fls_mirror(memory, thread.teb, id == threads_.current ? runtime_.fls_values : thread.fls_values);
}
void WindowsServices::schedule(GuestState &state, GuestMemory &memory, bool control_requests_only) {
    startup_profile::Scope measurement("scheduler", "schedule");
    resident_wait_deadline_=UINT64_MAX; // 排程會解析逾時；下次計算喚醒期限時重新記錄。
    notify_concurrency_changed(); // 等待完成與 runnable 集合只在協調執行緒更新。
    if (threads_.items.empty())
        return;
    struct SavedContextScope {
        bool &flag;
        bool previous;
        ~SavedContextScope() { flag = previous; }
    } scope{threads_.context_saved, threads_.context_saved};
    threads_.context_saved = true;
    auto &source = threads_.items.at(threads_.current);
    if (source.status == ThreadStatus::Waiting)
        mark_critical_waiters(runtime_.critical_sections, source.wait);
    const auto tsc = state.tsc;
    source.context = state;
    source.callbacks = std::move(runtime_.callbacks);
    source.sorts = std::move(runtime_.sorts);
    source.exceptions = std::move(exceptions_.stack);
    if (state.gs_base || state.fs_base)
        memory.store(GuestAddress{x86_ ? state.fs_base + 0x34 : state.gs_base + 0x68}, 32, last_error_);
    // IPC／裝置完成沒有共同的宿主 wait handle；先縮短一次交接的延遲，
    // 持續閒置則退至 1 ms，避免長等待保持高頻輪詢。固定時鐘沿用原步長。
    std::uint64_t external_poll_ticks = runtime_.host_clock ? 500 : 10000;
    std::uint64_t spin_deadline = 0;
    bool socket_idle_prepared = false; // 見下方 socket 閒置監看：上一輪已登記並重跑過不節流的就緒檢查。
    unsigned socket_idle_attempts = 0; // 連續登記（沒有實際等待）的次數；超過上限時這次排程沿用短輪詢。
    const auto wake = runtime_.host_clock ? mapping_wake() : nullptr;
    auto handled_wake = wake ? wake->snapshot() : 0;
#if !defined(_WIN32)
    static const bool idle_tracing = std::getenv("X64ARM_TRACE_THREAD_CYCLES") != nullptr || idle_timeline_file() != nullptr;
    bool idle_active = false;
    std::chrono::steady_clock::time_point idle_start{};
    // 閒置傾印以本次 schedule 呼叫內的連續閒置計時；有 runnable 即返回，下次呼叫重新起算。
    std::chrono::steady_clock::time_point idle_dump_since{};
    bool idle_dumped = false;
    std::uint64_t idle_epoch = 0;
#endif
    for (;;) {
        const auto wake_epoch = wake ? wake->snapshot() : 0;
        resident_external_polled_ = wake_epoch; // 常駐中斷以此為基準；之後的外部通知一定會被看見。
        gpu_signal_wake_->polled();
        idle_cost::Lap round_cost("schedule", "wake"); // 診斷：每輪排程分成輪詢、選擇與期限計算、等待三段
        if (runtime_.host_clock){
            WakePollScope poll_measurement("retired");retired(memory, 0);
        }
        wait_debugger(memory);
        if (wake_epoch != handled_wake) {
            poll_handle_transfers(memory, true); // 含具名 mutex 的發布要求
            handled_wake = wake_epoch;
        }
        wake_threads(memory);
        wait_debugger(memory);
        round_cost.next("select_plan");
        // 時間關鍵（優先序 15 以上：TIME_CRITICAL、MMCSS 多媒體／音訊）的 runnable 依 Windows 語義優先搶占，
        // 同優先序從目前執行緒之後輪流；一般優先序之間維持全體輪流——單核模擬下對一般優先序嚴格排序會讓
        // 低優先序的載入執行緒長期得不到 CPU（DQ3 首次可聽 90→200 秒），真實多核上它們本是並行。
        // 目前執行緒仍可執行而主動讓出時沿用全體輪流；可執行卻超過 50 ms 未被排到者暫視為優先序 15。
        // X64ARM_SCHED_STRICT_PRIORITY=0 恢復全體輪流。
        static const bool strict_priority=[] {const auto* value=std::getenv("X64ARM_SCHED_STRICT_PRIORITY");return !value || std::string_view(value)!="0";}();
        const auto current_thread = threads_.items.find(threads_.current);
        const bool voluntary_yield = threads_.yield && current_thread != threads_.items.end() &&
            current_thread->second.status == ThreadStatus::Runnable && !current_thread->second.suspended;
        // 目前執行緒之後的下一條起，依識別碼繞一圈；只看未結束的執行緒。
        const auto rotation = live_items();
        const auto& nodes = rotation.nodes();
        const auto first_node = static_cast<std::size_t>(std::upper_bound(nodes.begin(), nodes.end(), threads_.current,
            [](std::uint64_t id, const auto& node) { return id < node->first; }) - nodes.begin());
        const auto rotated = [&](std::size_t n) { return nodes[first_node + n < nodes.size() ? first_node + n : first_node + n - nodes.size()]; };
        auto chosen = threads_.items.end();
        if (strict_priority && !voluntary_yield) {
            const auto now_ticks = detail::monotonic_ticks();
            // MMCSS 用完整個加權時間片仍在運算時，不能永遠壓過負責解除等待的普通執行緒。
            // 在這次重選讓等候最久者先跑。剛喚醒的多媒體工作、期限提升與鎖繼承仍可搶占。
            // 服務中途返回或只排空控制請求不算時間片到期，客體可見優先序及下次片長不變。
            const bool media_expired = !control_requests_only && current_thread != threads_.items.end() &&
                current_thread->second.multimedia.handle && !current_thread->second.wake_pending &&
                current_thread->second.status == ThreadStatus::Runnable && !current_thread->second.suspended &&
                (runtime_.host_clock ? now_ticks >= threads_.slice_deadline : !threads_.remaining);
            int best = -1;
            auto first_runnable = threads_.items.end();
            for (std::size_t n = 0; n < nodes.size(); ++n) {
                const auto candidate = rotated(n);
                const auto &thread = candidate->second;
                if (thread.status != ThreadStatus::Runnable || thread.suspended)
                    continue;
                if (first_runnable == threads_.items.end() ||
                    (media_expired && thread.last_dispatch_ticks < first_runnable->second.last_dispatch_ticks))
                    first_runnable = candidate;
                if (media_expired && thread.multimedia.handle && !thread.wake_pending &&
                    !thread.work_deadline_boost && !thread.inherited_priority)
                    continue;
                const auto priority = dispatch_priority(thread,runtime_.process_priority_class,runtime_.process_background,now_ticks);
                if (priority >= 15 && priority > best) {
                    best = priority;
                    chosen = candidate;
                }
            }
            if (chosen == threads_.items.end())
                chosen = first_runnable;
        } else
            for (std::size_t n = 0; n < nodes.size(); ++n)
                if (const auto candidate = rotated(n); candidate->second.status == ThreadStatus::Runnable && !candidate->second.suspended) {
                    chosen = candidate;
                    break;
                }

#ifdef X64ARM_HOST_SERVICES_RESIDENT_PARALLEL
        if (control_requests_only && resident_execution_depth_ && parallel_workers() > 1) {
            // 明確排空控制待辦（API／語義／故障）時由協調者先承接；不能先啟動
            // 少數可運算客體，再讓其餘客體空等下一個排程期限。
            // 待辦之間依有效優先序選取，同優先序保留輪替，沿下方唯一的 TLS／回呼／例外切換流程；
            // worker 可完成的服務保持平行，不在這裡搶回協調者。一般時間片
            // 排程仍按防飢餓規則選取，不能讓持續呼叫 API 的競爭者壓過持鎖工作。
            int request_priority=0;
            for (std::size_t n = 0; n < nodes.size(); ++n) {
                const auto request = rotated(n);
                const auto& thread = request->second;
                const auto pending=resident_service_requests_.find(request->first);
                if (thread.status == ThreadStatus::Runnable && !thread.suspended &&
                    ((pending!=resident_service_requests_.end() && pending->second==thread.context.rip) ||
                     (handles(thread.context.rip) && !parallel_service(thread.context.rip) &&
                      !resident_recipe_eligible(*this,thread.context.rip)))) {
                    const auto priority=thread.effective_priority(runtime_.process_priority_class,runtime_.process_background);
                    if(priority>request_priority){chosen=request;request_priority=priority;}
                }
            }
        }
#endif
        // 物件／I/O 剛喚醒的高優先序工作須先取得一次執行機會；不能讓
        // MMCSS 音訊通知排在所有普通 runnable 後面。等優先序仍沿原輪替順序，
        // dispatch 後消耗 wake_pending；不能借用可被關閉、且不適用即時工作的 boost。
        auto awakened = threads_.items.end();
        int awakened_priority = 0;
        for(std::size_t n=0;n<nodes.size();++n){
            const auto candidate=rotated(n);
            const auto& thread=candidate->second;
            if(thread.status==ThreadStatus::Runnable && !thread.suspended && thread.wake_pending){
                const auto priority=thread.effective_priority(runtime_.process_priority_class,runtime_.process_background);
                if(priority>awakened_priority){awakened=candidate;awakened_priority=priority;}
            }
        }
        const bool prefer_awakened=std::exchange(threads_.prefer_awakened,false);
        if(!control_requests_only && awakened!=threads_.items.end() && (chosen==threads_.items.end() || prefer_awakened ||
           awakened_priority>dispatch_priority(chosen->second,runtime_.process_priority_class,runtime_.process_background,detail::monotonic_ticks())))
            chosen=awakened;
        // 上面與輪替選出的對象比較時要含防飢餓提升（可執行卻超過 50 ms 未被排到者視為優先序 15）：等待完成的優先序提升每次等待都重新給，
        // 在緊密迴圈中反覆取放共用互斥鎖、等其他執行緒完成工作的執行緒（FINAL FANTASY XIII 讀寫存檔時每秒約 28,000 次）
        // 每次都以「剛喚醒且優先序較高」重新當選，其他可執行的執行緒永遠輪不到，它等的工作也就永遠不會完成。
#ifdef X64ARM_HOST_SERVICES_RESIDENT_PARALLEL
        // 多 vCPU：就緒的執行緒先派到空閒的處理器，有空閒處理器時不搶占執行中的執行緒（Windows 的派送順序）。可執行的執行緒
        // 全部放得下 vCPU 時，被選中者（剛喚醒或輪替的下一條）由 parallel_contexts 放進 worker slot，仍可執行的目前執行緒留在
        // slot 0、繼續由協調者直接執行服務。原本依單處理器的輪替把 slot 0 換給被選中者，目前執行緒改到 worker 上續跑：
        // 三國志 XI 主執行緒以外的兩條執行緒每秒醒來數十次、只跑幾微秒，主執行緒約四成轉譯碼因此落在 worker，
        // 需要協調者的服務都要叫醒正在等待的協調者。只用於單純輪替與 Sleep 計時醒來（彼此獨立的週期工作）：被物件、鎖或
        // 條件變數交接喚醒者多半是接手工作的一方，喚醒它的目前執行緒接著就等待，照原本讓它取得 slot 0（FINAL FANTASY XIII
        // 戰鬥 4 vCPU 全部套用時 14.4／14.2 → 13.9／13.7 FPS）。被選中者停在需要協調者的服務入口、有待處理 CPU 陷阱或
        // 待辦服務，或親和性只允許目前執行緒的處理器時，也照原本換人。主動讓出（Sleep(0)、SwitchToThread 等）維持輪替。
        // X64ARM_RESIDENT_KEEP_CURRENT=0 恢復原本的換人。
        static const bool keep_current=[] {const auto* value=std::getenv("X64ARM_RESIDENT_KEEP_CURRENT");return !value || std::string_view(value)!="0";}();
        if(keep_current && !control_requests_only && resident_execution_depth_ && parallel_workers()>1 &&
           (!threads_.yield || threads_.interrupt_poll) && chosen!=threads_.items.end() && current_thread!=threads_.items.end() &&
           chosen!=current_thread && current_thread->second.status==ThreadStatus::Runnable && !current_thread->second.suspended){
            const auto& target=chosen->second;
            const bool handoff=target.wake_pending && target.wake_kind!=ThreadWaitKind::Sleep;
            const auto processors=runtime_.processor_count==64?UINT64_MAX:(UINT64_C(1)<<runtime_.processor_count)-1;
            const auto pending=resident_service_requests_.find(chosen->first);
            const bool needs_coordinator=target.context.pending_cpu_trap ||
                (pending!=resident_service_requests_.end() && pending->second==target.context.rip) ||
                (handles(target.context.rip) && !parallel_service(target.context.rip) && !resident_recipe_eligible(*this,target.context.rip)
#ifdef X64ARM_HOST_SERVICES_COORDINATED_SERVICE
                 && detail::resident_mapping_service(name(target.context.rip))==detail::ResidentMappingService::None
#endif
                );
            const auto current_processor=state.processor_id<64?UINT64_C(1)<<state.processor_id:UINT64_C(0);
            if(!handoff && !needs_coordinator && (target.affinity&processors&~current_processor)){
                std::size_t runnable=0;
                {
                    std::unique_lock<std::mutex> index_lock;
                    for(const auto& [id,thread]:resident_thread_index(index_lock).live){
                        (void)id;if(thread->status==ThreadStatus::Runnable && !thread->suspended)++runnable;
                    }
                }
                if(runnable<=runtime_.processor_count)chosen=current_thread;
            }
        }
#endif
        // 只投遞事件而未喚醒更高優先序工作時，沿用目前執行緒尚未到期的時間片。
        std::uint64_t kept_slice = UINT64_MAX;
        if (std::exchange(threads_.interrupt_poll, false)) {
            const auto current = threads_.items.find(threads_.current);
            if (!control_requests_only && current != threads_.items.end() && current->second.status == ThreadStatus::Runnable &&
                !current->second.suspended && threads_.slice_deadline != UINT64_MAX &&
                detail::monotonic_ticks() < std::max(threads_.slice_deadline,threads_.preempt_not_before) &&
                (awakened==threads_.items.end() || awakened_priority<=
                 current->second.effective_priority(runtime_.process_priority_class,runtime_.process_background))) {
                chosen = current;
                kept_slice = threads_.slice_deadline;
            }
        }
        // 已完成的私有 I/O 必須先退出保留的原生交易框架，才能解除其他
        // Registry consumer 的門閂並恢復多 worker。這不是一般客體優先權提升；
        // await_registry_io 的 stop／服務入口會立即返回外層，不在此啟動新 API。
        if(registry_io_busy_ && registry_io_ready()){
            const auto owner=threads_.items.find(registry_io_owner_);
            if(owner!=threads_.items.end() && owner->second.status==ThreadStatus::Runnable && !owner->second.suspended){
                chosen=owner;kept_slice=UINT64_MAX;
            }
        }
        if (chosen != threads_.items.end() && chosen->second.status == ThreadStatus::Runnable &&
            !chosen->second.suspended) {
            // 同一執行緒續跑時，runtime 仍是有效的 TLS／FLS；只在真正換人前保存。
            // wake_threads 與時間／I/O 輪詢照常執行，不能以單一 runnable 提早略過。
#if !defined(_WIN32)
            if (idle_tracing && idle_active) {
                const auto elapsed = static_cast<std::uint64_t>(
                    std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - idle_start).count());
                ++idle_trace.periods;
                idle_trace.nanoseconds += elapsed;
                idle_trace.longest_ns = std::max(idle_trace.longest_ns, elapsed);
                if (wake_epoch != idle_epoch) {
                    ++idle_trace.signalled;
                    idle_trace.signalled_ns += elapsed;
                } else {
                    ++idle_trace.timer;
                    idle_trace.timer_ns += elapsed;
                }
                ++idle_trace.buckets[elapsed < 100'000 ? 0 : elapsed < 500'000 ? 1 : elapsed < 1'000'000 ? 2 : elapsed < 5'000'000 ? 3 : elapsed < 20'000'000 ? 4 : 5];
                if (auto* timeline = idle_timeline_file(); timeline && elapsed >= 50'000) {
                    const auto begin = idle_timeline_unix_us(idle_start);
                    const auto prefix=timeline==stderr?"timeline pid="+std::to_string(::getpid())+" ":std::string{};
                    std::fprintf(timeline, "%s%lld %lld\n", prefix.c_str(),begin, begin + static_cast<long long>(elapsed / 1000));
                }
                idle_active = false;
            }
#endif
#if !defined(_WIN32)
            trace_run_switch(threads_.items, chosen->first);
#endif
            const bool switching = chosen->first != threads_.current;
            if (switching) {
                source.fls_values = runtime_.fls_values;
                source.tls_values = runtime_.tls_values;
                // 診斷：X64ARM_TRACE_SWITCH=1 依舊目前執行緒停下的服務入口與狀態統計完整排程的換人次數（平行批次離開的主要來源），每秒輸出。
                static const bool trace_switch=std::getenv("X64ARM_TRACE_SWITCH")!=nullptr;
                if(trace_switch){
                    static std::map<std::string,std::uint64_t> switches;static std::uint64_t next_report=0;
                    const auto* descriptor=detail::runtime_stub_descriptor(stub_base_,source.context.rip);
                    std::string key=descriptor?std::string(descriptor->symbol):"guest";
                    key+=source.status==ThreadStatus::Waiting?"(wait"+std::to_string(static_cast<int>(source.wait.kind))+")":source.status==ThreadStatus::Runnable?"(run)":"(other)";
                    ++switches[key];
                    const auto now_ticks=detail::monotonic_ticks();
                    if(now_ticks>=next_report){
                        if(next_report){
                            std::vector<std::pair<std::uint64_t,std::string>> rows;std::uint64_t total=0;for(const auto& [k,v]:switches){rows.emplace_back(v,k);total+=v;}
                            std::sort(rows.rbegin(),rows.rend());std::string line;
                            for(std::size_t i=0;i<std::min<std::size_t>(rows.size(),8);++i)line+=" "+rows[i].second+"="+std::to_string(rows[i].first);
                            std::fprintf(stderr,"[switch] total=%llu%s\n",static_cast<unsigned long long>(total),line.c_str());
                        }
                        switches.clear();next_report=now_ticks+UINT64_C(10000000);
                    }
                }
            }
            threads_.current = chosen->first;
            auto &target = chosen->second;
            state = target.context;
            state.tsc = tsc;
            const auto mask =
                target.affinity &
                (runtime_.processor_count == 64 ? UINT64_MAX : (UINT64_C(1) << runtime_.processor_count) - 1);
            if (!(mask & (UINT64_C(1) << state.processor_id)))
                state.processor_id = static_cast<std::uint32_t>(std::countr_zero(mask));
            runtime_.callbacks = std::move(target.callbacks);
            runtime_.sorts = std::move(target.sorts);
            exceptions_.stack = std::move(target.exceptions);sync_msvc_uncaught(memory);
            if (switching) {
                runtime_.fls_values = target.fls_values;
                runtime_.tls_values = target.tls_values;
            }
            runtime_.errno_cell = target.errno_cell;
            last_error_ = static_cast<std::uint32_t>(memory.load(GuestAddress{target.teb + (x86_ ? 0x34 : 0x68)}, 32));
            // 客體執行緒以基底優先序分配時間片；保留輪替，避免原生 callback 被忙碌客體餓死。
            const auto priority=target.effective_priority(runtime_.process_priority_class,runtime_.process_background);
            threads_.remaining =
                resident_execution_depth_?0:
                runtime_.host_clock && clock_scheduled_slices()?UINT64_MAX:
                (runtime_.host_clock && adaptive_scheduler_budget()?threads_.host_instruction_budget.limit/8:
                    std::uint64_t{runtime_.host_clock ? scheduler_quantum() : 512U}) * static_cast<unsigned>(priority);
            // 一般優先序以 2 ms 作為到期門檻；仍按優先序加權。retired 及 API 入口共用單調時鐘，
            // 大原生批次返回後即讓出到期切片，慢直譯也不能只等長指令預算耗盡。
            const auto span = UINT64_C(2500) * static_cast<unsigned>(priority);
            // 常駐執行也使用同一時間片：只在服務／語義邊界比較，不進入生成碼。常駐模式的
            // clock_ticks 可能尚未同步，直接以單調時鐘起算；溢位時保留 UINT64_MAX（下次邊界即到期）。
            const auto slice_start = resident_execution_depth_ ? detail::monotonic_ticks() : runtime_.clock_ticks;
            threads_.slice_deadline = runtime_.host_clock && slice_start <= UINT64_MAX - span - 1
                                          ? slice_start + span
                                          : UINT64_MAX;
            if (kept_slice != UINT64_MAX)
                threads_.slice_deadline = kept_slice;
            target.wake_pending=false;
            target.dynamic_priority_boost = 0;
            target.last_dispatch_ticks = detail::monotonic_ticks();
            threads_.yield = false;
            prepare_debug_execution(state, memory);
            if(AdmissionTrace::enabled())trace_provider_admission(*this,threads_,resident_service_requests_,runtime_.processor_count,
                runtime_.process_priority_class,runtime_.process_background,parallel_cursor_,debugger_stopped(),3);
            return;
        }
#if !defined(_WIN32)
        if (idle_tracing && !idle_active) {
            trace_run_switch(threads_.items, 0);
            idle_active = true;
            idle_start = std::chrono::steady_clock::now();
            idle_epoch = wake_epoch;
        }
#endif
#if !defined(_WIN32)
        // 診斷：X64ARM_TRACE_IDLE_DUMP=<目錄> 時，程序內所有客體執行緒連續閒置超過 2 秒就傾印一次
        // 各執行緒的等待種類、handle 物件狀態、期限與客體返回位址；只讀排程狀態，未設定時只多一次旗標檢查。
        // X64ARM_TRACE_IDLE_DUMP_INTERVAL_MS=<N> 時改為每次進入閒置、距上次傾印至少 N ms 就傾印，不要求連續閒置
        // （有短週期計時器的程序永遠不會連續閒置 2 秒，卻仍可能在等待中錯過通知）。
        static const char* const idle_dump_directory=std::getenv("X64ARM_TRACE_IDLE_DUMP");
        if(idle_dump_directory){
            static const long long idle_dump_interval=[] {
                const auto* value=std::getenv("X64ARM_TRACE_IDLE_DUMP_INTERVAL_MS");return value && *value?std::atoll(value):0LL;}();
            static std::chrono::steady_clock::time_point idle_dump_last{};
            const auto now=std::chrono::steady_clock::now();
            if(idle_dump_since==std::chrono::steady_clock::time_point{})idle_dump_since=now;
            const bool periodic=idle_dump_interval>0 && now-idle_dump_last>=std::chrono::milliseconds(idle_dump_interval);
            if(periodic || (!idle_dumped && now-idle_dump_since>std::chrono::seconds(2))){
                idle_dumped=true;idle_dump_last=now;
                const auto path=std::string(idle_dump_directory)+"/idle-"+std::to_string(::getpid())+".log";
                if(auto* out=std::fopen(path.c_str(),"a")){
                    std::fprintf(out,"idle_dump unix_ms=%lld clock=%llu current=%llu threads=%zu wake_epoch=%llu\n",
                        static_cast<long long>(std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count()),
                        static_cast<unsigned long long>(runtime_.clock_ticks),static_cast<unsigned long long>(threads_.current),
                        threads_.items.size(),static_cast<unsigned long long>(wake_epoch));
                    for(const auto& [id,thread]:threads_.items){
                        std::fprintf(out,"  id=%llu status=%d suspended=%d kind=%d deadline=%llu entry=0x%llx name=%s\n",
                            static_cast<unsigned long long>(id),static_cast<int>(thread.status),thread.suspended?1:0,
                            static_cast<int>(thread.wait.kind),static_cast<unsigned long long>(thread.wait.deadline),
                            static_cast<unsigned long long>(thread.entry),utf16_to_utf8(thread.description).c_str());
                        if(thread.status==ThreadStatus::Waiting && thread.wait.kind==ThreadWaitKind::GuiInput){
                            // 訊息等待的篩選條件與此執行緒佇列中的訊息（是否符合、是否已被 Peek 看過）。
                            const auto& w=thread.wait;std::size_t queued=0,matching=0,seen=0;
                            for(const auto& message:gui_.queue){
                                if(message.thread!=id && !(message.window && gui_.windows.contains(message.window) && gui_.windows.at(message.window).thread==id))continue;
                                ++queued;if(message.queue_seen)++seen;
                                if(gui_message_matches(message,id,w.gui_window,w.gui_min,w.gui_max) && (gui_queue_category(message)&w.gui_mask))++matching;
                            }
                            std::fprintf(out,"    gui window=0x%llx min=0x%x max=0x%x mask=0x%x new_only=%d queued=%zu matching=%zu seen=%zu total=%zu\n",
                                static_cast<unsigned long long>(w.gui_window),w.gui_min,w.gui_max,w.gui_mask,w.gui_new_only?1:0,queued,matching,seen,gui_.queue.size());
                        }
                        for(const auto handle:thread.wait.handles){
                            const auto object=runtime_.wait_objects.find(handle);
                            if(object==runtime_.wait_objects.end()){
                                if(const auto target=thread_id(handle)){std::fprintf(out,"    handle=0x%llx thread=%llu status=%d\n",static_cast<unsigned long long>(handle),
                                    static_cast<unsigned long long>(target),static_cast<int>(threads_.items.at(target).status));continue;}
                                std::fprintf(out,"    handle=0x%llx (非等待物件)\n",static_cast<unsigned long long>(handle));continue;}
                            const auto& state_object=runtime_.wait_state(object->second);
                            std::fprintf(out,"    handle=0x%llx kind=%d signaled=%d manual=%d count=%u shared_fd=%d name=%s\n",
                                static_cast<unsigned long long>(handle),static_cast<int>(object->second.kind),state_object.signaled()?1:0,
                                state_object.manual_reset?1:0,state_object.count,runtime_.wait_lock_descriptor(object->second),
                                utf16_to_utf8(object->second.name).c_str());
                        }
                        if(thread.status!=ThreadStatus::Exited){
                            const auto& walk=id==threads_.current?state:thread.context;
                            std::fprintf(out,"    rip=0x%llx api=%s",static_cast<unsigned long long>(walk.rip.value),
                                handles(walk.rip)?std::string(name(walk.rip)).c_str():"");
                            const auto sp=walk.reg(Gpr::Rsp);const unsigned width=x86_?4U:8U;
                            for(unsigned n=0;n<6;++n)try{std::fprintf(out," [sp+%u]=0x%llx",n*width,
                                static_cast<unsigned long long>(memory.load(GuestAddress{sp+n*width},static_cast<std::uint8_t>(width*8))));}catch(const MemoryFault&){break;}
                            std::fputc('\n',out);
                        }
                    }
                    std::fclose(out);
                }
            }
        }
#endif
        auto next = UINT64_MAX;
        next = std::min(next, threadpool_next_deadline());
        next = std::min(next, memory_resource_poll_deadline_);
        next = std::min(next, etw_next_deadline());
        next = std::min(next, winsnmp_next_deadline());
        next = std::min(next, machine_shutdown_deadline());
        next = std::min(next, gui_caret_deadline());
        for (const auto &[id, track] : gui_.mouse_tracking) {
            const auto thread = threads_.items.find(id);
            if ((track.flags & 1) && thread != threads_.items.end() && thread->second.status == ThreadStatus::Waiting &&
                thread->second.wait.kind == ThreadWaitKind::GuiInput)
                next = std::min(next, track.deadline);
        }
        for (const auto &[handle, timer] : queue_timers_) {
            (void)handle;
            if (!timer_workers_exhausted_ && !timer.closing && !timer.expired)
                next = std::min(next, timer.deadline);
        }
        for (const auto &[id, thread] : live_items())
            if (thread.status == ThreadStatus::Waiting && !thread.suspended) {
                (void)id;
                next = std::min(next, thread.wait.deadline);
                for (const auto handle : thread.wait.handles) {
                    const auto timer = runtime_.wait_objects.find(handle);
                    if (timer != runtime_.wait_objects.end() && (timer->second.kind == WaitObject::Kind::Timer || timer->second.kind == WaitObject::Kind::MemoryResource) &&
                        runtime_.wait_state(timer->second).active)
                        next = std::min(next, runtime_.wait_state(timer->second).due);
                }
            }
        const bool console_wait = any_live_thread([](const auto &entry) {
            return entry.second.status == ThreadStatus::Waiting && !entry.second.suspended &&
                   entry.second.wait.kind == ThreadWaitKind::ConsoleInput;
        });
        if (console_wait || any_live_thread([](const auto &entry) {
                return entry.second.status == ThreadStatus::Waiting && !entry.second.suspended &&
                       entry.second.wait.kind == ThreadWaitKind::StandardInput;
            })) {
            const auto timeout =
                next == UINT64_MAX ? 50
                : next <= runtime_.clock_ticks
                    ? 0
                    : static_cast<int>(std::min<std::uint64_t>(50, (next - runtime_.clock_ticks + 9999) / 10000));
            const auto began = std::chrono::steady_clock::now();
            if (console_wait)
                (void)console_input_ready(0x100, static_cast<unsigned>(timeout));
            else
                (void)standard_input_ready(UINT64_MAX, false, false, timeout);
            const auto elapsed =
                std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - began).count();
            // host clock 在下一輪開頭同步；中間沒有客體執行，不重複發布相同時間頁。
            if (!runtime_.host_clock) {
                runtime_.clock_ticks += static_cast<std::uint64_t>(std::max<std::int64_t>(0, elapsed)) / 100;
                retired(memory, 0);
            }
            continue;
        }
        const bool gui_wait = any_live_thread([](const auto &entry) {
            return entry.second.status == ThreadStatus::Waiting && !entry.second.suspended &&
                   entry.second.wait.kind == ThreadWaitKind::GuiInput;
        });
        const bool shared_wait = any_live_thread([&](const auto &entry) {
            return entry.second.status == ThreadStatus::Waiting && !entry.second.suspended &&
                   std::any_of(entry.second.wait.handles.begin(), entry.second.wait.handles.end(), [&](auto handle) {
                       const auto object = runtime_.wait_objects.find(handle);
                       return object != runtime_.wait_objects.end() &&
                              runtime_.wait_lock_descriptor(object->second) >= 0;
                   });
        });
        const bool policy_wait=any_live_thread([](const auto& entry){
            return entry.second.status==ThreadStatus::Waiting && !entry.second.suspended &&
                entry.second.wait.kind==ThreadWaitKind::Sleep && !entry.second.callbacks.empty() &&
                entry.second.callbacks.back().continuation==Continuation::PolicyRetry;
        });
        // 全部客體執行緒暫停時仍須輪詢 IPC，讓另一程序可以恢復它們。
        // 僅在無 runnable 執行緒的慢路徑檢查，正常執行的排程路徑不增加成本。
        const bool suspended_wait=runtime_.network.external_io && handle_transfers_ &&
            any_live_thread([](const auto& entry){
                return entry.second.status!=ThreadStatus::Exited && !entry.second.terminating && entry.second.suspended;
            });
        const bool gui_polling =
            (gui_wait || !gui_.status_icons.values().empty() || !gui_.attention.values().empty()) && native_gui_;
        // 管道的 read/write/connect/close 已通知同一 SharedWake；等待到既有 50 ms 存活複查。
        // 原生 GUI 事件等待須由喚醒橋接（SharedWake 世代改變時投遞 GUI 喚醒事件）接入；沒有橋接時保留短輪詢。
        auto* const gui_wake_bridge = gui_polling && runtime_.host_clock ? GuiWakeBridge::get(wake, native_gui_) : nullptr;
        const auto file_deadline=file_io_poll_deadline(gui_polling && !gui_wake_bridge ? nullptr : wake.get());
        if(file_deadline)next=std::min(next,*file_deadline);
        // 已接入 SharedWake 的來源（共用 event／semaphore／mutex、handle 轉移、暫停中等待恢復）與低急迫性的通知
        // （目錄變更、網路位址變更、登錄與印表機表單通知）不需要每 1 ms 短輪詢：等待到期限（上限 50 ms），共用喚醒或
        // GUI 事件會提前叫醒；低急迫性來源因此至少每 50 ms 輪詢一次。其餘沒有通知的來源（socket、音訊、裝置、偵錯等）
        // 仍沿用短輪詢。X64ARM_LAZY_EXTERNAL_WAIT=0 恢復全部短輪詢。
        const bool registry_external=!registry_file_.empty() && std::any_of(registry_notifications_.begin(),registry_notifications_.end(),[&](const auto& item){
            const auto& watch=item.second;
            if(watch.filter!=cng_notify::persistent)return true;
            const auto event=runtime_.wait_objects.find(watch.event);
            if(event==runtime_.wait_objects.end() || runtime_.wait_state(event->second).signaled())return false;
            const auto waiting_on_event=[&](std::uint64_t handle){
                const auto other=runtime_.wait_objects.find(handle);
                return other!=runtime_.wait_objects.end() && cng_notify::same_event(runtime_,event->second,other->second);
            };
            if(std::any_of(registered_waits_.begin(),registered_waits_.end(),[&](const auto& wait){return waiting_on_event(wait.second.target);}))return true;
            return any_live_thread([&](const auto& thread){
                const auto& t=thread.second;
                return t.status==ThreadStatus::Waiting && (t.wait.kind==ThreadWaitKind::Objects || t.wait.kind==ThreadWaitKind::GuiInput) &&
                    std::any_of(t.wait.handles.begin(),t.wait.handles.end(),waiting_on_event);
            });
        });
        const auto smart_card_wake=smart_card_wakeup_ns();
        if(smart_card_wake)next=std::min(next,runtime_.clock_ticks+(smart_card_wake+99)/100);
        // 全部客體都在等待、而 GPU 還有未完成的通知（fence 事件、讀回）：GPU 完成時只設旗標，不推進共用喚醒，以同一輪詢間隔為期限。
        // 沒有這個期限時，等 fence 事件的客體要到下一個計時器或 50 ms 上限才醒來。
        if(runtime_.host_clock && gpu_signal_idle_poll())if(const auto gpu=gpu_signal_wakeup_ns())next=std::min(next,runtime_.clock_ticks+(gpu+99)/100);
        // 客體服務的控制等待（StartServiceCtrlDispatcher、ControlService 等）以登錄值交換，poll_guest_services 每 10 ms 才查一次：
        // 宿主時鐘下以這個期限承接，不必每 1 ms 短輪詢（服務程序閒置時協調者原本每秒空轉約一千輪）。期限對齊「下一次可查的
        // 時刻」（上次查詢後 10 ms；與 guest_service::now() 同為 steady_clock 毫秒）：從進入閒置起算固定 10 ms 會錯過節流、
        // 多等一輪，服務啟動握手的每一步最長要 20 ms。X64ARM_GUEST_SERVICE_POLL_ALIGN=0 恢復固定 10 ms。
        const bool guest_service_poll=!guest_service_waits_.empty();
        if(guest_service_poll && runtime_.host_clock){
            static const bool aligned=[] {const auto* value=std::getenv("X64ARM_GUEST_SERVICE_POLL_ALIGN");return !value || std::string_view(value)!="0";}();
            std::uint64_t delay=100000;
            if(aligned){
                const auto now=static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count());
                const auto due=guest_service_poll_time_+10;delay=due>now?std::min<std::uint64_t>(due-now,10)*10000:10000;
            }
            next=std::min(next,runtime_.clock_ticks+delay);
        }
        const bool host_work=!host_task_waits_.empty();
        const bool lazy_external =
            shared_wait || suspended_wait || (host_work && wake) ||
            any_live_thread([](const auto &item) {
                return item.second.status == ThreadStatus::Waiting &&
                    (item.second.wait.kind == ThreadWaitKind::HandleTransfer || item.second.wait.kind == ThreadWaitKind::RemoteSnapshot ||
                     item.second.wait.kind == ThreadWaitKind::ThreadOrdering);
            }) ||
            !change_notifications_.empty() || address_notification_waiting() || smart_card_wake ||
            registry_external || (!registry_file_.empty() && printer_form_notifications_waiting());
        const bool socket_select_wait = any_live_thread([](const auto &item) {
            return item.second.status == ThreadStatus::Waiting && item.second.wait.kind == ThreadWaitKind::SocketSelect;
        });
        const bool socket_wait = socket_select_wait || !runtime_.network.pending_accepts.empty() ||
                                 !runtime_.network.pending_socket_io.empty() || !gui_.socket_watches.empty();
        const bool urgent_other =
            debugger_attached() || policy_wait || (host_work && !wake) || media_foundation_waiting() || midi_input_waiting() || midi_output_waiting() || wave_output_waiting() || dsound_waiting() || xaudio_waiting() ||
            wasapi_waiting() || directmusic_waiting() || dinput_waiting() || processes_waiting() || http_waiting() || bluetooth_waiting() || winusb_waiting() || wlan_waiting() || winsnmp_waiting() || dplay_waiting() || dpnet_waiting() ||
            remote_family_waiting() || remote_gui_messages_waiting() || perflib_remote_waiting() || remote_thread_creations_waiting() ||
            any_live_thread([](const auto &item) {
                            return item.second.status == ThreadStatus::Waiting &&
                                   (item.second.wait.kind == ThreadWaitKind::ProcessCreation ||
                                    item.second.wait.kind == ThreadWaitKind::RegistryIo ||
                                    item.second.wait.kind == ThreadWaitKind::DebugEvent ||
                                    item.second.wait.kind == ThreadWaitKind::CrtProcess ||
                                    item.second.wait.kind == ThreadWaitKind::PresentRetry ||
                                    item.second.wait.kind == ThreadWaitKind::ShaderRetry);
                        }) ||
            !runtime_.network.resolvers.empty() || !runtime_.network.pending_lookups.empty() ||
            !runtime_.network.pending_icmp.empty() || !file_deadline ||
            (guest_service_poll && !runtime_.host_clock) || (lazy_external && !lazy_external_wait_enabled());
        // ETW 即時取用端的等待（ProcessTrace）不列入：追蹤狀態只在本程序內，紀錄由本程序的寫入、停止，或 session 清空期限
        //（etw_next_deadline，已計入 next）產生，沒有需要輪詢的外部來源。
        // socket 就緒（WSAEventSelect／WSAAsyncSelect 監看、重疊收送與連線、AcceptEx、select／WSAPoll）沒有共用喚醒通知，原本
        // 一律每 1 ms 短輪詢，每輪都要查全部待命的接收與監看。這類等待交給 socket 閒置監看（見 socket_idle_watch.hpp）：
        // 這一輪登記描述元、取消就緒檢查的節流並重跑排程；下一輪要等的描述元沒變就進入安靜狀態。安靜狀態下每輪排程略過
        // 網路輪詢（見 wake_threads），外部來源只剩 socket 時武裝後延後等待（上限 50 ms），事件到達時由監看執行緒叫醒：
        // GUI 事件等待以程序內的 interrupt_wait，其餘推進共用喚醒。客體沒有新的 Winsock 呼叫、socket 也沒有事件時安靜狀態
        // 跨排程保留，被其他來源叫醒不必重新登記。帶外資料、篩選控制、尚未開始或下一輪就會完成的作業沒有邊緣通知，維持
        // 短輪詢。推進共用喚醒、或武裝後不到 4 ms 就有 socket 事件之後的 X64ARM_SOCKET_IDLE_QUIET_MS（預設 20）內不登記：
        // 流量密集時沿用短輪詢，也不會頻繁推進整個 session 的喚醒世代；安靜狀態很快失效時登記的間隔逐次加倍。
        // X64ARM_SOCKET_IDLE_WATCH=0 關閉。
        bool socket_watched = false;
#if defined(__APPLE__)
        SocketIdleWatch *socket_watch = nullptr;
        if (socket_wait && wake && runtime_.host_clock && lazy_external_wait_enabled()) {
            static const bool enabled = [] {const auto *value = std::getenv("X64ARM_SOCKET_IDLE_WATCH");return !value || std::string_view(value) != "0";}();
            static const std::int64_t quiet_ns = [] {const auto *value = std::getenv("X64ARM_SOCKET_IDLE_QUIET_MS");
                return static_cast<std::int64_t>(value ? std::strtoull(value, nullptr, 10) : 20) * 1000000;}();
            // 宿主不支援位址等待時延後等待無法被通知打斷，不使用監看。
            static const bool wait_supported = wake->wait_for(0, 0);
            socket_watch = enabled && wait_supported ? SocketIdleWatch::get(wake) : nullptr;
            if (socket_watch) {
                std::vector<SocketIdleWatch::Interest> interests;
                const auto &network = runtime_.network;
                bool covered = network.resolvers.empty() && network.pending_lookups.empty() && network.pending_icmp.empty();
                // 可讀一律監看：對端關閉、重設與連線錯誤都由它回報（輪詢時不論查詢哪個方向都會看到 POLLHUP／POLLERR）。
                // 資料報另監看共享佇列狀態檔：其他程序放入資料報時改寫它。
                const auto add = [&](std::uint64_t handle, bool write) {
                    const auto found = network.sockets.find(handle);
                    if (found == network.sockets.end() || found->second->descriptor < 0)
                        return false;
                    const auto &socket = *found->second;
                    interests.push_back({socket.descriptor, write, socket.type == SOCK_DGRAM && socket.shared ? socket.shared->descriptor() : -1});
                    return true;
                };
                for (auto item = gui_.socket_watches.begin(); covered && item != gui_.socket_watches.end(); ++item) {
                    // 與 pump_gui_network 的查詢相同：連線中或 FD_WRITE 待重新通知時另監看可寫。帶外資料（FD_OOB）沒有邊緣通知。
                    const auto &watch = item->second;
                    if (watch.events & watch.armed & 4)
                        covered = false;
                    else if (network.sockets.contains(item->first))
                        covered = add(item->first, watch.connecting || (watch.armed & 2));
                }
                for (auto io = network.pending_accepts.begin(); covered && io != network.pending_accepts.end(); ++io) {
                    if (io->done)
                        continue;
                    // 已有錯誤、或連線已接受且不需等第一筆資料：下一輪輪詢就完成。
                    if (io->error || (io->connected && !io->receive_size))
                        covered = false;
                    else
                        covered = add(io->connected ? io->accepted : io->listener, false);
                }
                for (auto io = network.pending_socket_io.begin(); covered && io != network.pending_socket_io.end(); ++io) {
                    if (io->done)
                        continue;
                    using Kind = PendingSocketIo::Kind;
                    if (io->error || io->kind == Kind::Control || io->kind == Kind::Disconnect || io->transmit_file || (io->flags & 1) ||
                        (io->kind == Kind::Connect && !io->started) || (io->kind == Kind::Send && io->data.empty()))
                        covered = false;
                    else
                        covered = add(io->socket, io->kind != Kind::Receive);
                }
                for (const auto &item : live_items()) {
                    if (!covered)
                        break;
                    const auto &wait = item.second.wait;
                    if (item.second.status != ThreadStatus::Waiting || wait.kind != ThreadWaitKind::SocketSelect)
                        continue;
                    for (std::size_t n = 0; covered && n < wait.handles.size(); ++n) {
                        const auto events = n < wait.socket_events.size() ? wait.socket_events[n] : 0U;
                        covered = !(events & POLLPRI) && add(wait.handles[n], (events & POLLOUT) != 0);
                    }
                }
                if (covered && socket_watch->quiet(gui_.network_activity) && socket_watch->registered(interests))
                    socket_watched = true;
                else if (covered && socket_idle_prepared && socket_watch->registered(interests)) {
                    // 登記之後剛完整輪詢過一輪，要等的描述元也沒變：進入安靜狀態。
                    socket_watch->begin_quiet(gui_.network_activity);
                    socket_watched = true;
                } else {
                    socket_watch->end_quiet();
                    if (covered && !urgent_other && socket_idle_attempts < 4 && socket_watch->may_prepare(quiet_ns)) {
                        // 要等的描述元每輪都在變、或登記失敗（描述元不支援監看、監看執行緒尚未離開上次等待）：計入上限，不反覆重試。
                        ++socket_idle_attempts;
                        if (socket_watch->prepare(interests)) {
                            // 登記之前已到達的資料只有就緒檢查看得到：取消監看抽取與 select 檢查的節流，重跑一輪完整輪詢。
                            gui_.network_pump_ticks = 0;
                            socket_poll_due_.clear();
                            socket_idle_prepared = true;
                            continue;
                        }
                    }
                }
            }
        }
        socket_idle_prepared = false;
        if (!socket_watched)
            socket_watch = nullptr;
#endif
        const bool urgent_external = urgent_other || (socket_wait && !socket_watched);
        const bool external_wait = urgent_external || lazy_external || socket_watched;
        // 只剩可由共用喚醒叫醒或低急迫性的來源時，等待到期限（上限 50 ms），不逐次加倍短輪詢。
        const bool lazy_wait = runtime_.host_clock && wake && external_wait && !urgent_external;
#if !defined(_WIN32)
        // 診斷：X64ARM_TRACE_EXTERNAL_WAIT=1 時每秒最多一次列出成立的外部等待來源與 GUI 輪詢狀態，
        // 用來找出閒置時被迫短輪詢的原因；一般執行不求值。
        static const bool trace_external_wait=[] {const auto* value=std::getenv("X64ARM_TRACE_EXTERNAL_WAIT");return value && *value && std::string_view(value)!="0";}();
        if(trace_external_wait && external_wait){
            static auto last_trace=std::chrono::steady_clock::time_point{};
            if(const auto now_trace=std::chrono::steady_clock::now();now_trace-last_trace>=std::chrono::seconds(1)){
                last_trace=now_trace;std::string sources;
                const auto add=[&](bool active,const char* name){if(active){sources+=' ';sources+=name;}};
                const auto waiting_kind=[&](ThreadWaitKind kind){return any_live_thread([&](const auto& item){return item.second.status==ThreadStatus::Waiting && item.second.wait.kind==kind;});};
                add(debugger_attached(),"debugger");add(suspended_wait,"suspended");add(policy_wait,"policy");add(media_foundation_waiting(),"media_foundation");
                add(midi_input_waiting() || midi_output_waiting(),"midi");add(wave_output_waiting(),"wave_out");add(dsound_waiting(),"dsound");add(xaudio_waiting(),"xaudio");
                add(wasapi_waiting(),"wasapi");add(directmusic_waiting(),"directmusic");add(dinput_waiting(),"dinput");add(processes_waiting(),"processes");add(http_waiting(),"http");
                add(bluetooth_waiting(),"bluetooth");add(winusb_waiting(),"winusb");add(wlan_waiting(),"wlan");add(winsnmp_waiting(),"winsnmp");add(dplay_waiting(),"dplay");add(dpnet_waiting(),"dpnet");add(shared_wait,"shared_objects");add(remote_family_waiting(),"remote_family");
                add(remote_gui_messages_waiting(),"remote_gui");add(perflib_remote_waiting(),"perflib");add(remote_thread_creations_waiting(),"remote_threads");
                add(waiting_kind(ThreadWaitKind::SocketSelect),"socket_select");add(waiting_kind(ThreadWaitKind::HandleTransfer),"handle_transfer");
                add(waiting_kind(ThreadWaitKind::ProcessCreation),"process_creation");add(waiting_kind(ThreadWaitKind::RegistryIo),"registry_io");
                add(waiting_kind(ThreadWaitKind::EtwTrace),"etw");add(waiting_kind(ThreadWaitKind::DebugEvent),"debug_event");add(waiting_kind(ThreadWaitKind::CrtProcess),"crt_process");
                add(waiting_kind(ThreadWaitKind::PresentRetry),"present_retry");add(waiting_kind(ThreadWaitKind::ShaderRetry),"shader_retry");
                add(waiting_kind(ThreadWaitKind::OpenGlSync),"opengl_sync");add(waiting_kind(ThreadWaitKind::RemoteSnapshot),"remote_snapshot");
                add(!runtime_.network.resolvers.empty(),"resolvers");add(!runtime_.network.pending_lookups.empty(),"lookups");add(!runtime_.network.pending_accepts.empty(),"accepts");
                add(!runtime_.network.pending_icmp.empty(),"icmp");add(!runtime_.network.pending_socket_io.empty(),"socket_io");add(!gui_.socket_watches.empty(),"socket_watches");add(!file_deadline,"file_io");
                add(!change_notifications_.empty(),"change_notifications");add(address_notification_waiting(),"address_notifications");
                add(registry_external,"registry_notifications");add(!registry_file_.empty() && printer_form_notifications_waiting(),"printer_forms");
                add(!guest_service_waits_.empty(),"guest_service");add(socket_watched,"socket_watched");
                // file_io 不能延後時列出各筆待處理 I/O：種類、是否管道、已嘗試、仍待命、錯誤、管道期限、是否接入同一共用喚醒。
                if(!file_deadline)for(const auto& io:pending_file_io_){
                    if(io.done)continue;const auto file=files_.find(io.handle);const bool pipe=file!=files_.end() && file->second.pipe;
                    sources+=" io(kind="+std::to_string(static_cast<int>(io.kind))+",pipe="+(pipe?"1":"0")+",attempted="+(io.attempted?"1":"0")+
                        ",pending="+(io.result.pending?"1":"0")+",error="+std::to_string(io.result.error)+",deadline="+(io.pipe_poll_deadline?"1":"0")+
                        ",wake="+(pipe && wake && file->second.pipe->uses_wake(wake.get())?"1":"0")+",flush="+(io.flush?"1":"0")+",hid="+(io.hid?"1":"0")+")";
                }
                std::fprintf(stderr,"external_wait pid=%d gui_wait=%d gui_polling=%d shared_wake=%d bridge=%d lazy=%d urgent=%d sources:%s\n",::getpid(),gui_wait?1:0,gui_polling?1:0,wake?1:0,
                             gui_wake_bridge?1:0,lazy_wait?1:0,urgent_external?1:0,sources.c_str());
            }
        }
#endif
        if (runtime_.host_clock && external_wait && external_wait_spin_ticks()) {
            if (!spin_deadline)
                spin_deadline = runtime_.clock_ticks + external_wait_spin_ticks();
            if (runtime_.clock_ticks < spin_deadline) {
                // 只縮短一次交接的休眠延遲；wake_threads／期限檢查仍每輪執行。
                // 長等待耗盡有界輪詢後仍沿用原本的退讓，不改固定時鐘。
                if (gui_wait && native_gui_)
                    pump_gui(memory, false, 0);
                host_yield();
                continue;
            }
        }
        round_cost.next("wait");
        if (gui_polling) {
            next = std::min(next, gui_.attention.deadline());
            const auto until_deadline = next > runtime_.clock_ticks ? next - runtime_.clock_ticks : 0;
            // 已接入共用喚醒的管道重疊 I/O（file_deadline 有期限）不列入 external_wait：非 GUI 的閒置路徑本來就在共用喚醒上
            // 等待，對端一寫入就醒。GUI 事件等待只能靠橋接在世代改變時叫醒，所以只剩這類 I/O 待完成時同樣要武裝橋接；
            // 否則對端寫入的資料要等 GUI 等待逾時（下一個客體期限，上限 50 ms）才輪詢得到。有執行緒停在訊息等待的
            // Chromium 程序（GPU 程序、瀏覽器主程序）閒置時，每則 Mojo 訊息因此最多晚一個垂直同步週期才處理。
            const bool pipe_wake = file_deadline && *file_deadline != UINT64_MAX;
            const bool bridged = gui_wake_bridge && (lazy_wait || (runtime_.host_clock && wake && !urgent_external && pipe_wake));
            const auto ticks = std::min(until_deadline, external_wait && !bridged ? external_poll_ticks : UINT64_C(500000));
            if (bridged) {
                // 共用喚醒世代改變時由橋接叫醒 GUI 等待；GUI 事件照常叫醒。等待結束（含例外）即解除。
                WakePollScope poll_measurement("pump_gui_bridged");
                // 只為管道武裝（沒有其他外部來源）時交給橋接待命讀取的管道，讓它略過無關的世代改變。有無鎖提示涵蓋不到的
                // 待完成 I/O（連線、寫入等待對端消耗等）就不限定；目錄變更依期限核對，不靠世代。
                std::vector<std::shared_ptr<NamedPipe>> reads;
                if (!lazy_external) {
                    for (const auto &io : pending_file_io_) {
                        if (io.done || io.kind == PendingFileIo::Kind::Directory || io.kind == PendingFileIo::Kind::ProviderChange)
                            continue;
                        const auto file = files_.find(io.handle);
                        if (!io.attempted || !io.result.pending || io.result.error || file == files_.end() || !file->second.pipe ||
                            (io.kind != PendingFileIo::Kind::Read && !(io.kind == PendingFileIo::Kind::Transact && io.written))) {
                            reads.clear();
                            break;
                        }
                        reads.push_back(file->second.pipe);
                    }
                }
#if defined(__APPLE__)
                {
                    // 只剩 socket（已交給閒置監看）時沒有來源依賴共用喚醒世代，不武裝橋接：其他程序之間的通訊不叫醒這個等待。
                    // socket 事件由監看執行緒以 interrupt_wait 叫醒，不推進共用喚醒。
                    std::optional<GuiWakeBridge::Armed> armed;
                    if (lazy_external || pipe_wake)
                        armed.emplace(*gui_wake_bridge, wake_epoch, std::move(reads), handle_transfer_request_flag());
                    std::function<void()> interrupt;
                    if (socket_watched)
                        interrupt = [gui = std::weak_ptr<NativeGui>(native_gui_)] {
                            if (const auto target = gui.lock())
                                target->interrupt_wait();
                        };
                    const SocketIdleArmed socket_armed(socket_watched ? socket_watch : nullptr, std::move(interrupt));
                    if (socket_armed.armed())
                        pump_gui(memory, true, ticks);
                    else
                        pump_gui(memory, false);
                }
                if (socket_watched)
                    socket_idle_attempts = 0;
#else
                const GuiWakeBridge::Armed armed(*gui_wake_bridge, wake_epoch, std::move(reads), handle_transfer_request_flag());
                pump_gui(memory, true, ticks);
#endif
            } else if (wake && external_wait) {
                WakePollScope poll_measurement("pump_gui");
        pump_gui(memory, false);
                if (ticks && !wake->wait_for(wake_epoch, ticks * 100))
                    std::this_thread::sleep_for(std::chrono::nanoseconds(ticks * 100));
            } else
                pump_gui(memory, true, ticks);
            external_poll_ticks =
                std::min(runtime_.host_clock ? external_wait_poll_limit() : UINT64_C(10000), external_poll_ticks * 2);
            continue;
        }
        const bool console_object_wait =
            console_handle(0x100) && any_live_thread([](const auto &entry) {
                return entry.second.status == ThreadStatus::Waiting &&
                       entry.second.wait.kind == ThreadWaitKind::Objects &&
                       std::find(entry.second.wait.handles.begin(), entry.second.wait.handles.end(), 0x100) !=
                           entry.second.wait.handles.end();
            });
        if (console_object_wait)
            (void)console_input_ready(0x100, 1);
        if (external_wait || console_object_wait || !power_notifications_.empty()) {
            const auto until_deadline = next > runtime_.clock_ticks ? next - runtime_.clock_ticks : 0;
            const bool lazy = lazy_wait && !console_object_wait && power_notifications_.empty();
            const auto ticks = runtime_.host_clock ? std::min(until_deadline, lazy ? UINT64_C(500000) : external_poll_ticks) : UINT64_C(10000);
#if defined(__APPLE__)
            const bool socket_arm = lazy && socket_watched && ticks;
            {
                const SocketIdleArmed socket_armed(socket_arm ? socket_watch : nullptr);
                if (socket_armed.armed() && ticks && (!wake || !wake->wait_for(wake_epoch, ticks * 100)))
                    std::this_thread::sleep_for(std::chrono::nanoseconds(ticks * 100));
            }
            if (socket_arm)
                socket_idle_attempts = 0;
#else
            if (ticks && (!wake || !wake->wait_for(wake_epoch, ticks * 100)))
                std::this_thread::sleep_for(std::chrono::nanoseconds(ticks * 100));
#endif
            external_poll_ticks =
                std::min(runtime_.host_clock ? external_wait_poll_limit() : UINT64_C(10000), external_poll_ticks * 2);
            if (!runtime_.host_clock) {
                runtime_.clock_ticks += 10000;
                retired(memory, 0);
            }
            continue;
        }
        if (next == UINT64_MAX) {
            // 通道有監看執行緒時，其他程序仍可經 handle 傳輸喚醒、恢復或結束本程序：
            // 沒有本地期限就在共用喚醒上等待，不輪詢也不視為死結。
            if (!wake || !handle_transfers_ || handle_transfer_polling())
                throw HostCallFault("客體執行緒全部等待，且沒有可觸發的計時器：排程死結");
            if (!wake->wait_for(wake_epoch, UINT64_C(50'000'000)))
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
            continue;
        }
        if (runtime_.host_clock) {
            // 真實時間不能跳至 deadline；在共用喚醒上等待到期限（上限 50 ms），
            // 通道或映射事件會提前喚醒，沒有共用喚醒時才純休眠。
            if (next > runtime_.clock_ticks) {
                const auto ticks = std::min<std::uint64_t>(next - runtime_.clock_ticks, 500000);
                if (!wake || !wake->wait_for(wake_epoch, ticks * 100))
                    std::this_thread::sleep_for(std::chrono::nanoseconds(ticks * 100));
            }
        } else {
            runtime_.clock_ticks = std::max(runtime_.clock_ticks, next);
            retired(memory, 0);
        }
    }
}
std::optional<std::uint32_t> WindowsServices::force_finish_thread(GuestState &state, GuestMemory &memory) {
    auto &thread = threads_.items.at(threads_.current);
    if (!thread.forced_stop)
        throw HostCallFault("強制結束入口缺少終止要求");
    const auto id = threads_.current;
    // 協調執行緒已停止所有 worker；取消此客體執行緒的 I/O 並交付 OVERLAPPED／IOCP 完成。
    for (auto &io : pending_file_io_)
        if (io.thread == id && !io.done)
            io.result = {0, 995};
    poll_file_io(memory);
    std::erase_if(pending_file_io_, [&](const auto &io) { return io.thread == id; });
    cancel_thread_device_requests(memory, id);
    runtime_.fls_values.fill(0);
    sync_current_fls_mirror(memory);
    runtime_.tls_values.fill(0);
    thread.apcs.clear();
    thread.wait = {};
    exceptions_.stack.clear();sync_msvc_uncaught(memory);
    (void)revoke_com_classes(memory, id, false);
    (void)retire_com_context(state, memory, id, false);
    (void)retire_com_error(state, memory, id, false);
    (void)retire_ole_clipboard(state, memory, id, false);
    gui_.ole_initializations.erase(id);
    gui_.com_initializations.erase(id);
    if(gui_.com_main_sta==id)gui_.com_main_sta=0;
    state.pending_cpu_trap = 0;
    return finish_thread(state, memory, thread.exit_code);
}
std::optional<std::uint32_t> WindowsServices::finish_thread(GuestState &state, GuestMemory &memory,
                                                            std::uint32_t code) {
    host_task_waits_.erase(threads_.current);
    // 正常 ThreadExit continuation 已執行並移除 FLS/TLS callback；此時才清除
    // 被 ExitThread 跨越的外層 callback，歸還混合 A/W hook 等暫存與 loader ownership。
    cancel_network_io(memory, 0, threads_.current);
    cancel_duplicate_remote_handle(memory,threads_.current);
    cancel_guest_process_creation(threads_.current);
    cancel_remote_thread_creation(threads_.current);
    discard_file_transfers(state,memory,threads_.current);
    if(const auto job=runtime_.network.resolvers.find(threads_.current);job!=runtime_.network.resolvers.end()){
        job->second->cancelled.store(true);runtime_.network.resolvers.erase(job);
    }
    autoproxy_.erase(UINT64_MAX - threads_.current);
    // 舊式 Winsock 查詢結果由同一客體執行緒持有，結束時一起回收。
    for (const auto slot :
         {threads_.current, threads_.current + UINT64_C(0x200000000), threads_.current + UINT64_C(0x300000000)})
        if (const auto found = runtime_.network.service_buffers.find(slot);
            found != runtime_.network.service_buffers.end()) {
            if (found->second)
                (void)free_heap(memory, found->second, state);
            runtime_.network.service_buffers.erase(found);
        }
    for (auto &io : pending_file_io_)
        if (io.thread == threads_.current && !io.done)
            io.result = {0, 995};
    poll_file_io(memory);
    std::erase_if(pending_file_io_, [&](const auto &io) { return io.thread == threads_.current; });
    cancel_thread_device_requests(memory, threads_.current);
    discard_callbacks(0, state, memory);
    discard_crt_io_locks(memory,threads_.current);
    discard_crt_locale_thread(state,memory);
    cleanup_etw_thread(state, memory, threads_.current);
    alerted_threads_.erase(threads_.current);native_alertable_waits_.erase(threads_.current);
    cleanup_perflib_thread(state,memory,threads_.current);
    cancel_http_connection_probe(threads_.current);
    cryptnet_cancel::clear(this,threads_.current);
    cancel_bluetooth_thread(state,memory,threads_.current);
    discard_policy_thread(threads_.current);
    thread_power_requests_.erase(threads_.current);
    if(mpr_)mpr_->errors.erase(threads_.current);
    (void)retire_com_error(state, memory, threads_.current, false);
    (void)retire_ole_drag_thread(state, memory, threads_.current, false);
    (void)retire_com_proxy_thread(state, memory, threads_.current, false);
    (void)retire_com_marshal(memory, threads_.current, false);
    auto &thread = threads_.items.at(threads_.current);
    release_activation_stack(memory,state);
    thread.status = ThreadStatus::Exited;
    if (processes_)
        detail::bump_process_snapshot(*processes_);
    if(const auto handle=std::exchange(thread.crt_detached_handle,0);handle && runtime_.process_thread_handles.erase(handle)){
        runtime_.thread_handle_access.erase(handle);runtime_.handle_flags.erase(handle);
    }
    if(thread.msvc_exception_cells){(void)free_heap(memory,thread.msvc_exception_cells,state);thread.msvc_exception_cells=0;}
    if(thread.msvc_exception_area){(void)free_heap(memory,thread.msvc_exception_area,state);thread.msvc_exception_area=0;}
    thread.exit_code = code;
    publish_thread_lifetime(threads_.current,code);
    retire_kernel_thread(memory,threads_.current);
    thread.impersonation_token = 0;
    collect_tokens();
    for (auto &[identity, mutex] : runtime_.mutex_objects) {
        (void)identity;
        if (mutex.shared)
            mutex.shared->abandon(threads_.current);
        else if (mutex.owner == threads_.current) {
            mutex.owner = 0;
            mutex.recursion = 0;
            mutex.abandoned = true;
        }
    }
    std::erase_if(runtime_.mutex_objects, [&](const auto &entry) {
        return !runtime_.wait_objects.mutex_references(entry.first);
    });
    if (const auto worker = wait_workers_.find(threads_.current); worker != wait_workers_.end()) {
        if (worker->second)
            release_registered_wait(worker->second);
        wait_workers_.erase(threads_.current);
    }
    cancel_gui_thread(threads_.current, memory, state);
    if (const auto tm = runtime_.tm_buffers.find(threads_.current); tm != runtime_.tm_buffers.end()) {
        (void)free_heap(memory, tm->second, state);
        runtime_.tm_buffers.erase(tm);
    }
    if (const auto cvt = runtime_.cvt_buffers.find(threads_.current); cvt != runtime_.cvt_buffers.end()) {
        (void)free_heap(memory, cvt->second, state);
        runtime_.cvt_buffers.erase(cvt);
    }
    const bool last = !any_live_thread([](const auto &entry) { return entry.second.status != ThreadStatus::Exited; });
    if (last) {
        // 最後一條執行緒結束而以非 0 結束碼結束程序：與 ExitProcess／TerminateProcess 相同，一次性記錄呼叫者位置（不改變行為）。
        if (code && code != 0xc0000409U)
            report_crt_fast_fail(state, memory, "LastThreadExit");
        record_job_exit(code);
        (void)emit_debug_event(state, memory, debugger::ExitProcess{code});
        return code;
    }
    (void)emit_debug_event(state, memory, debugger::ExitThread{code});
    if(static const bool life=std::getenv("X64ARM_TRACE_THREAD_LIFE")!=nullptr;life)
        std::fprintf(stderr,"[thread_life] t=%.3f 結束 id=%llu tid=%u code=%#x entry=%#llx rip=%#llx %s\n",std::chrono::duration<double>(std::chrono::system_clock::now().time_since_epoch()).count(),
            static_cast<unsigned long long>(threads_.current),thread.public_id,code,static_cast<unsigned long long>(thread.entry),static_cast<unsigned long long>(state.rip.value),utf16_to_utf8(thread.description).c_str());
    const auto retired_id=threads_.current,retired_stack=thread.stack_base,retired_size=thread.stack_size;
    const auto retired_teb=thread.teb,retired_exceptions=thread.exception_area;
    const bool owned_stack=thread.owns_stack;const auto retired_guard=thread.stack_guard;
    const auto fiber = thread.fiber, stack = thread.fiber_stack_allocation;
    thread.fiber = 0;
    thread.fiber_stack_allocation = 0;
    if (fiber)
        threads_.fibers.at(fiber).active_thread = 0;
    schedule(state, memory);
    if (fiber)
        destroy_fiber(state, memory, fiber);
    release_fiber_stack(state, memory, stack, retired_stack, retired_size, retired_guard);
    // thread object／退出碼仍由 handle 保留；執行用記憶體在切離原堆疊後回收。
    // 正常返回、ExitThread 與 TerminateThread 共用此流程，避免累積短命 worker。
    if(retired_id!=1){
        if(owned_stack){
            release_thread_stack_memory(memory,retired_stack,retired_size);
        }
        if(retired_teb)guest_heap_flush_thread_cache(memory,retired_teb);
        if(retired_teb && memory.mapped(GuestAddress{retired_teb}))memory.unmap(GuestAddress{retired_teb},x86_?0x4000:GUEST_CRT_TEB_SIZE);
        if(retired_exceptions && memory.mapped(GuestAddress{retired_exceptions}))memory.unmap(GuestAddress{retired_exceptions},0x20000);
        // Windows 的靜態 TLS 由載入器在 LdrShutdownThread 釋放。強制結束（TerminateThread／NtTerminateThread）不送分離通知，也不釋放它；
        // 模組可能仍以串列指向該區（例如每執行緒物件的鏈結），解除映射會讓下一條執行緒附加時存取違規。
        const bool abandoned_tls=thread.forced_stop && thread.loader_attached && !thread.skip_thread_attach;
        if(thread.static_tls_size && !abandoned_tls)memory.unmap(GuestAddress{thread.static_tls_base},static_cast<std::size_t>(thread.static_tls_size));
        thread.static_tls_base=thread.static_tls_size=0;
        thread.stack_size=0;thread.teb=0;thread.exception_area=0;thread.errno_cell=0;
    }
    return std::nullopt;
}
std::optional<std::uint32_t> WindowsServices::exit_thread(GuestState &state, GuestMemory &memory, std::uint32_t code, bool crt_exit) {
    // 保留原服務／thread_return_ 狀態，等持有者完成後才能建立 detach 清單。
    auto &exiting = threads_.items.at(threads_.current);
    exiting.terminating = true;
    exiting.apcs.clear();
    if (await_loader(state, memory))
        return std::nullopt;
    if(crt_exit && exiting.crt_entry_module){
        const auto module=exiting.crt_entry_module;
        start_callbacks(state,memory,{{resolve("kernel32.dll","FreeLibraryAndExitThread").value,{module,code}}},Continuation::ThreadExit,code);
        exiting.crt_entry_module=0;
        return std::nullopt;
    }
    std::vector<GuestCallback> callbacks;
    for (const auto &[handle, window] : gui_.windows)
        if (window.thread == threads_.current) {
            auto releases = revoke_gui_drop_targets(memory, handle);
            callbacks.insert(callbacks.end(), releases.begin(), releases.end());
        }
    auto message_filter = revoke_com_message_filter(memory, threads_.current);
    callbacks.insert(callbacks.end(), message_filter.begin(), message_filter.end());
    auto clipboard = retire_ole_clipboard(state, memory, threads_.current);
    callbacks.insert(callbacks.end(), clipboard.begin(), clipboard.end());
    auto classes = revoke_com_classes(memory, threads_.current);
    callbacks.insert(callbacks.end(), classes.begin(), classes.end());
    auto context = retire_com_context(state, memory, threads_.current);
    callbacks.insert(callbacks.end(), context.begin(), context.end());
    auto drag_releases = retire_ole_drag_thread(state, memory, threads_.current, true);
    callbacks.insert(callbacks.end(), drag_releases.begin(), drag_releases.end());
    auto proxies = retire_com_proxy_thread(state, memory, threads_.current, true);
    callbacks.insert(callbacks.end(), proxies.begin(), proxies.end());
    auto marshaling = retire_com_marshal(memory, threads_.current, true);
    callbacks.insert(callbacks.end(), marshaling.begin(), marshaling.end());
    gui_.ole_initializations.erase(threads_.current);
    gui_.com_initializations.erase(threads_.current);
    if(gui_.com_main_sta==threads_.current)gui_.com_main_sta=0;
    msvcp_tss::append_destructors(x86_,runtime_,memory,callbacks);
    for (std::size_t i = 0; i < runtime_.fls_used.size(); ++i) {
        if (trace_fls_values() && runtime_.fls_used[i] && runtime_.fls_callbacks[i] && runtime_.fls_values[i] == UINT64_MAX)
            std::fprintf(stderr, "[fls_sentinel] exit thread=%llu slot=%zu callback=0x%llx last_set=%s\n", static_cast<unsigned long long>(threads_.current), i,
                         static_cast<unsigned long long>(runtime_.fls_callbacks[i]), detail::fls_trace_lookup(threads_.current, i) ? "recorded" : "none");
        if (trace_fls_values() && runtime_.fls_used[i])
            if (const auto last = detail::fls_trace_lookup(threads_.current, i); last && *last != runtime_.fls_values[i])
                std::fprintf(stderr, "[fls_mismatch] exit thread=%llu slot=%zu runtime=0x%llx last_set=0x%llx saved=0x%llx parked=%d\n",
                             static_cast<unsigned long long>(threads_.current), i, static_cast<unsigned long long>(runtime_.fls_values[i]),
                             static_cast<unsigned long long>(*last), static_cast<unsigned long long>(exiting.fls_values[i]), resident_current_parked_ ? 1 : 0);
        if (runtime_.fls_used[i] && runtime_.fls_callbacks[i] && runtime_.fls_values[i])
            callbacks.push_back({runtime_.fls_callbacks[i], {runtime_.fls_values[i]}});
        runtime_.fls_values[i] = 0;
    }
    sync_current_fls_mirror(memory);
    if (!exiting.skip_thread_attach) {
        for (const auto callback : runtime_.image.tls_callbacks)
            callbacks.push_back({callback, {runtime_.image.base, 3, 0}, true});
        auto module_callbacks = module_thread_callbacks(3);
        callbacks.insert(callbacks.end(), module_callbacks.begin(), module_callbacks.end());
    }
    callbacks.push_back({resolve("internal-com-error", "CleanupThread").value, {}});
    if (!callbacks.empty()) {
        start_loader_callbacks(state, memory, std::move(callbacks), Continuation::ThreadExit, code);
        return std::nullopt;
    }
    return finish_thread(state, memory, code);
}
void WindowsServices::discard_unstarted_thread(GuestMemory& memory,std::uint64_t id,std::uint32_t code){
    auto& thread=threads_.items.at(id);
    // 只用於尚未提交、從未執行的遠端建立；不派送使用者 callback 或終止整個程序。
    if(thread.cycles || !thread.suspended || callback_return_sites::internal(x86_,thread.context.rip.value)!=thread_start_.value)
        throw HostCallFault("不能以建立回滾回收已執行的執行緒");
    thread.status=ThreadStatus::Exited;thread.exit_code=code;
    if(processes_)detail::bump_process_snapshot(*processes_);
    publish_thread_lifetime(id,code);
    if(thread.owns_stack){
        release_thread_stack_memory(memory,thread.stack_base,thread.stack_size);
    }
    if(thread.teb)memory.unmap(GuestAddress{thread.teb},x86_?0x4000:GUEST_CRT_TEB_SIZE);
    if(thread.exception_area)memory.unmap(GuestAddress{thread.exception_area},0x20000);
    if(thread.static_tls_size)memory.unmap(GuestAddress{thread.static_tls_base},static_cast<std::size_t>(thread.static_tls_size));
    thread.static_tls_base=thread.static_tls_size=thread.stack_size=thread.teb=thread.exception_area=thread.errno_cell=0;
    notify_concurrency_changed();
}
std::optional<std::uint32_t> WindowsServices::wait_for_initial_thread(GuestState& state,GuestMemory& memory){
    if(!awaiting_initial_thread_)return {};
    const auto wake=mapping_wake();
    for(;;){
        const auto epoch=wake?wake->snapshot():0;
        retired(memory,0);
        poll_handle_transfers(memory,true);
        poll_remote_thread_creations(memory);
        poll_job_termination(memory);
        poll_machine_shutdown();
        if(const auto code=runtime_.forced_exit_code()){record_job_exit(*code);return code;}
        const auto ready=std::find_if(threads_.items.begin(),threads_.items.end(),[](const auto& item){
            return item.second.status==ThreadStatus::Runnable && !item.second.suspended;
        });
        if(ready!=threads_.items.end()){
            const auto& thread=ready->second;threads_.current=ready->first;
            state=thread.context;runtime_.errno_cell=thread.errno_cell;
            runtime_.fls_values=thread.fls_values;runtime_.tls_values=thread.tls_values;
            last_error_=static_cast<std::uint32_t>(memory.load(GuestAddress{thread.teb+(x86_?0x34U:0x68U)},32));
            if(const auto error=adopt_initial_process_parameters(state,memory)){
                publish_thread_lifetime(ready->first,error);record_job_exit(error);return error;
            }
            initial_thread_entry_=thread.entry;awaiting_initial_thread_=false;threads_.yield=false;
            return {};
        }
        // 描述元與共享物件通知負責喚醒；50 ms 只補查建立者死亡／交易期限與 Job。
        if(!wake || !wake->wait_for(epoch,50'000'000))std::this_thread::sleep_for(std::chrono::milliseconds(50));
    }
}
std::uint64_t WindowsServices::thread_stack_reservation(std::uint64_t parameter, bool reservation) const noexcept {
    // 回傳 0 代表使用執行檔標頭的預設保留大小。
    if (!parameter || reservation)
        return parameter;
    const auto standard = std::max(UINT64_C(65536), runtime_.image.stack_size);
    if (parameter <= standard)
        return 0;
    constexpr std::uint64_t megabyte = UINT64_C(1) << 20;
    return parameter > UINT64_MAX - (megabyte - 1) ? parameter : (parameter + megabyte - 1) & ~(megabyte - 1);
}
std::uint64_t WindowsServices::create_guest_thread(const GuestState &state, GuestMemory &memory, std::uint64_t entry,
                                                   std::uint64_t parameter, std::uint64_t requested,
                                                   std::uint32_t flags_value,const GuestThreadBootstrap* bootstrap) {
    // 建立數量由可用記憶體限制，不能把仍有 handle 的已退出物件當成執行名額。
    if (threads_.next_id>UINT32_MAX) {
        last_error_ = 8;
        return 0;
    }
    const bool external_stack=bootstrap && bootstrap->context.has_value();
    const auto unaligned_size=std::max(UINT64_C(65536), requested ? requested : runtime_.image.stack_size);
    if(unaligned_size>UINT64_MAX-65535){last_error_=8;return 0;}
    const auto stack_size = external_stack?bootstrap->stack_high-bootstrap->stack_low:(unaligned_size + 65535) & ~UINT64_C(65535);
    const auto allocated_stack=external_stack?0:stack_size;
    // 建立時的靜態 TLS 使用執行緒自有區塊，失敗或退出可完整回收；不污染共用單調 arena。
    struct TlsBlock {const RuntimeImage* image;std::uint32_t slot;std::uint64_t offset;};
    std::vector<TlsBlock> tls_blocks;
    std::uint64_t tls_size=64*(x86_?4U:8U);
    const auto add_tls=[&](const RuntimeImage& image,std::uint32_t slot){
        const auto alignment=std::max<std::uint64_t>(16,image.tls_alignment);
        if(!std::has_single_bit(alignment) || alignment>65536)throw std::invalid_argument("靜態 TLS 對齊無效");
        const auto size=std::max<std::uint64_t>(1,image.tls_data.size()+image.tls_zero);
        if(size>memory.limit() || tls_size>memory.limit()-size || tls_size+size>UINT64_MAX-alignment)throw std::bad_alloc();
        tls_size=(tls_size+alignment-1)&~(alignment-1);tls_blocks.push_back({&image,slot,tls_size});tls_size+=size;
    };
    if(runtime_.image.tls_index)add_tls(runtime_.image,0);
    for(const auto& [module_base,module]:runtime_.loaded_modules){(void)module_base;if(module.tls_slot!=UINT32_MAX)add_tls(module.image,module.tls_slot);}
    tls_size=(tls_size+4095)&~UINT64_C(4095);
    const auto metadata_size=0x30000+tls_size;
    const auto stack_offset=(std::max(UINT64_C(0x100000),metadata_size)+65535)&~UINT64_C(65535);
    const auto metadata_allocated=(x86_?0x24000U:0x20000U+GUEST_CRT_TEB_SIZE)+tls_size;
    if (allocated_stack > memory.remaining_capacity() || metadata_allocated > memory.remaining_capacity()-allocated_stack) {
        last_error_ = 8;
        return 0;
    } else {
        const auto id = threads_.next_id;
        const auto span=external_stack?metadata_size:stack_offset+stack_size;
        auto base = UINT64_C(0x3010000000) + id * 0x1000000; // x64 TEB／堆疊區塊位於 MMU 視窗內。
        const auto reserved_end=[&](std::uint64_t first,std::uint64_t end){
            const auto& reservations=runtime_.virtual_regions;
            const auto next=reservations.lower_bound(first);auto high=first;
            if(next!=reservations.begin()){
                const auto previous=std::prev(next);
                high=std::max(high,previous->first+previous->second.size);
            }
            if(next!=reservations.end() && next->first<end)high=std::max(high,next->first+next->second.size);
            return high;
        };
        if (x86_) {
            const auto gap=find_guest_address_gap(memory,UINT64_C(0x60000000),span,UINT64_C(0x70000000),reserved_end);
            if(!gap){last_error_=8;return 0;}
            base=gap->value;
        }else{
            if(prefer_low_guest_stack()){
                if(const auto low=find_guest_address_gap(memory,UINT64_C(0x60000000),span,UINT64_C(0x100000000),reserved_end))base=low->value;
            }
            // 固定槽位已被映射或 VirtualAlloc 保留（例如程式先以 MEM_RESERVE 保留數 GiB 而落在 0x30xxxxxxxx）時，
            // 以同一空洞搜尋在 MMU 視窗內另選位置，不覆寫既有保留。
            if(!memory.range_available(GuestAddress{base},span) || reserved_end(base,base+span)!=base){
                const auto gap=find_guest_address_gap(memory,UINT64_C(0x3010000000),span,user_address_limit(),reserved_end);
                if(!gap){last_error_=8;return 0;}
                base=gap->value;
            }
        }
        GuestThread thread;
        if(const auto parent=threads_.items.find(threads_.current);parent!=threads_.items.end())
            thread.desktop_handle = parent->second.desktop_handle;
        thread.affinity = runtime_.process_affinity;
        thread.context.segments = state.segments;
        // Windows 使用者執行緒的初始浮點狀態：x87 控制字 0x27F（53 位精度、例外全遮罩）、MXCSR 0x1F80；
        // 不繼承建立者，也不是 FNINIT 的 0x37F。帶 CONTEXT 的外部堆疊路徑在下方改用呼叫者提供的狀態。
        thread.context.x87_control = 0x027f;
        thread.context.mxcsr = 0x1f80;
        thread.teb = base;
        thread.errno_cell = base + (x86_?0x3ff0:GUEST_CRT_ERRNO_OFFSET);
        thread.exception_area = base + 0x10000;
        thread.security_descriptor = bootstrap?bootstrap->security_descriptor:synchronization_descriptor(GuestMemory{}, 0).bytes;
        thread.pseudo_access = created_thread_pseudo_access(thread.security_descriptor);
        thread.public_id=allocate_thread_identifier(id);
        thread.stack_base = external_stack?bootstrap->stack_low:base + stack_offset;
        thread.stack_size = stack_size;
        thread.owns_stack = !external_stack;
        thread.skip_thread_attach = bootstrap && bootstrap->skip_thread_attach;
        thread.static_tls_base=base+0x30000;
        thread.static_tls_size=tls_size;
        thread.hidden_from_debugger = bootstrap && bootstrap->hidden_from_debugger;
        thread.bypass_process_freeze = bootstrap && bootstrap->bypass_process_freeze;
        thread.entry = entry;
        thread.suspended = (flags_value & 4) ? 1 : 0;
        std::array<std::pair<std::uint64_t,std::uint64_t>,4> allocations{};std::size_t allocated=0;
        std::uint64_t result=0;
        const auto map=[&](std::uint64_t address,std::uint64_t size){memory.map(GuestAddress{address},static_cast<std::size_t>(size),read_write);allocations[allocated++]={address,size};};
        const auto stack_base=thread.stack_base;
        bool stack_reserved=false;
        try {
        map(base,x86_?0x4000:GUEST_CRT_TEB_SIZE);
        initialize_activation_stack(memory,base);
        map(thread.exception_area,0x20000);
        map(thread.static_tls_base,tls_size);
        if (!external_stack) {
            map(thread.stack_base,stack_size);
            register_thread_stack_memory(memory,thread.stack_base,stack_size);stack_reserved=true;
            initialize_stack_guard(memory,thread.stack_base,stack_size,thread.stack_guard);
        }
        const auto stack_top = thread.stack_base + stack_size;
        // 初始 RIP 位於 ntdll 跳板（Windows 的 RtlUserThreadStart 角色），跳板再進入引擎執行緒啟動入口。
        const GuestAddress initial_rip{callback_return_sites::site(x86_,callback_return_sites::Kind::ThreadStart,thread_start_.value)};
        thread.context.rip = initial_rip;
        const std::uint8_t width = x86_ ? 32 : 64;
        const unsigned unit = x86_ ? 4 : 8;
        if (external_stack)
            thread.context = *bootstrap->context;
        thread.context.rip=initial_rip;
        if (x86_) {
            thread.context.fs_base = base;
            if (!external_stack) {
                thread.context.reg(Gpr::Rsp) = stack_top - 8;
                memory.store(GuestAddress{stack_top - 8}, 32, callback_return_sites::site(true,callback_return_sites::Kind::Thread,thread_return_.value));
                memory.store(GuestAddress{stack_top - 4}, 32, parameter);
            }
            memory.store(GuestAddress{base}, 32, UINT32_MAX);
        } else {
            thread.context.gs_base = base;
            if (!external_stack) {
                thread.context.reg(Gpr::Rsp) = stack_top - 40;
                thread.context.reg(Gpr::Rcx) = parameter;
                memory.store(GuestAddress{stack_top - 40}, 64, callback_return_sites::site(false,callback_return_sites::Kind::Thread,thread_return_.value));
            }
        }
        memory.store(GuestAddress{base + unit}, width, stack_top);
        memory.store(GuestAddress{base + 2 * unit}, width, thread.stack_guard.limit(thread.stack_base));
        memory.store(GuestAddress{base + (x86_ ? 0x18 : 0x30)}, width, base);
        memory.store(GuestAddress{base + (x86_ ? 0x20 : 0x40)}, width, process_id());
        memory.store(GuestAddress{base + (x86_ ? 0x24 : 0x48)}, width, thread.public_id);
        memory.store(GuestAddress{base + (x86_ ? 0x30 : 0x60)}, width, peb_base_.value);
        memory.store(GuestAddress{base + (x86_ ? 0xf94 : 0x1780)}, width, base + 0x2000);
        memory.store(GuestAddress{base + (x86_?0xe0cU:0x1478U)}, width, external_stack?bootstrap->stack_allocation:thread.stack_base);
        const auto tls_vector=thread.static_tls_base;
        memory.store(GuestAddress{base + (x86_ ? 0x2c : 0x58)}, width, tls_vector);
        for(const auto& block:tls_blocks){
            const auto address=tls_vector+block.offset;
            memory.write(GuestAddress{address},block.image->tls_data);
            memory.store(GuestAddress{tls_vector+block.slot*unit},width,address);
        }
        thread.keyboard_queue.cursor=0;
        threads_.items.emplace(id, std::move(thread));
        if (processes_)
            detail::bump_process_snapshot(*processes_);
        // 診斷（X64ARM_TRACE_THREAD_LIFE=1）：建立者、新執行緒、進入點與建立呼叫的返回位址。
        if(static const bool life=std::getenv("X64ARM_TRACE_THREAD_LIFE")!=nullptr;life){
            std::uint64_t return_address=0;try{return_address=memory.load(GuestAddress{state.reg(Gpr::Rsp)},x86_?32:64);}catch(const MemoryFault&){}
            std::fprintf(stderr,"[thread_life] t=%.3f 建立 id=%llu creator=%llu entry=%#llx ret=%#llx\n",std::chrono::duration<double>(std::chrono::system_clock::now().time_since_epoch()).count(),
                static_cast<unsigned long long>(id),static_cast<unsigned long long>(threads_.current),static_cast<unsigned long long>(entry),static_cast<unsigned long long>(return_address));
        }
        sync_crt_thread_state(memory,id);
        sync_fls_mirror(memory, base, threads_.items.at(id).fls_values); // 新 TEB：全零值與目前的使用中位元圖。
        configure_thread_record(id);
        result = runtime_.allocate_wait_handle();
        runtime_.process_thread_handles.emplace(result, std::pair{id, bootstrap && bootstrap->inherit});
        if (bootstrap) {
            runtime_.thread_handle_access[result] = bootstrap->access;
            runtime_.handle_flags[result] = bootstrap->inherit?1U:0U;
        }
        if(!threads_.items.at(id).hidden_from_debugger)queue_debug_thread(id);
        ++threads_.next_id;
        // 新增可執行執行緒後建立排程邊界，讓它有機會在下一個耗時宿主呼叫前啟動。
        // CREATE_SUSPENDED 仍維持暫停，不要求切換。
        if (!(flags_value & 4))
            threads_.yield = true;
        return result;
        } catch (...) {
            runtime_.process_thread_handles.erase(result);runtime_.thread_handle_access.erase(result);runtime_.handle_flags.erase(result);
            discard_thread_record(id);threads_.items.erase(id);
            {
                std::lock_guard lock(resident_threads_.mutex);
                resident_threads_.stale=true;
                resident_threads_.retire_identities();
            }
            if(!external_stack)runtime_.virtual_page_protections.erase(runtime_.virtual_page_protections.lower_bound(stack_base),runtime_.virtual_page_protections.lower_bound(stack_base+stack_size));
            while(allocated){const auto [address,size]=allocations[--allocated];memory.unmap(GuestAddress{address},static_cast<std::size_t>(size));}
            if(stack_reserved){memory.release_virtual_range(GuestAddress{stack_base},stack_size);runtime_.virtual_regions.erase(stack_base);}
            throw;
        }
    }
}
bool WindowsServices::dispatch_user_apc(GuestState &state, GuestMemory &memory, std::uint64_t completion,bool completion_error) {
    auto &queue = threads_.items.at(threads_.current).apcs;
    if (queue.empty())
        return false;
    // 一次取一個，讓回呼內的可警示等待也能依序派送尚在佇列中的 APC。
    auto callback = std::move(queue.front());
    queue.erase(queue.begin());
    if(!x86_)return enter_user_apc(state,memory,std::move(callback),completion,completion_error);
    start_callbacks(state, memory, {std::move(callback)}, Continuation::UserApc, completion);
    return true;
}
void WindowsServices::publish_once_cache(GuestMemory& memory,std::uint64_t address,const OnceInitialization& once) {
    static const bool enabled=[] {const auto* value=std::getenv("X64ARM_AOT_ONCE_LOWERING");return !value || std::string_view(value)!="0";}();
    static_assert(X64ARM_ONCE_CACHE_POINTER_OFFSET>=(X64ARM_TLS_SLOTS+7)/8);
    static_assert((X64ARM_ONCE_CACHE_COUNT&(X64ARM_ONCE_CACHE_COUNT-1))==0);
    static_assert(X64ARM_ONCE_CACHE_POINTER_OFFSET+8<=GuestMemory::guest_page_size);
    static_assert(X64ARM_ONCE_CACHE_BYTES<=65536);
    if(!enabled || x86_ || !guest_tls_bitmap_.value)return;
    const auto pointer=GuestAddress{guest_tls_bitmap_.value+X64ARM_ONCE_CACHE_POINTER_OFFSET};
    auto table=memory.load(pointer,64);
    if(table==1)return;
    if(!table){
        if(!once.complete || once.owner)return;
        // 沿用既有 heap 的清零、容量、映射與程序生命週期，不另建資源管理。
        // 配置失敗停用鏡像，API 的成功／失敗及 LastError 不受加速表影響。
        table=allocate_heap(memory,X64ARM_ONCE_CACHE_BYTES);
        memory.atomic_rmw(pointer,64,GuestMemory::AtomicRmw::Exchange,table?table:1);
        if(!table)return;
    }
    const auto word=address>>3;
    const auto index=(word^(word>>X64ARM_ONCE_CACHE_BITS))&(X64ARM_ONCE_CACHE_COUNT-1);
    const auto slot=table+index*X64ARM_ONCE_CACHE_STRIDE;
    const auto tag=memory.load(GuestAddress{slot},64);
    if(!once.complete || once.owner){
        if(tag==address)memory.atomic_rmw(GuestAddress{slot},64,GuestMemory::AtomicRmw::Exchange,0);
        return;
    }
    const auto value=once.context|UINT64_C(2);
    if(tag==address && memory.load(GuestAddress{slot+8},64)==value)return;
    static const bool trace=[] {const auto* value=std::getenv("X64ARM_AOT_ONCE_CACHE_TRACE");return value && std::string_view(value)=="1";}();
    if(trace)std::fprintf(stderr,"[once-cache-miss] object=%llx previous=%llx\n",
                         static_cast<unsigned long long>(address),static_cast<unsigned long long>(tag));
    // 協調者是唯一寫入者。先撤銷 tag，發布完整 context，最後再發布物件身分。
    // 快路徑還須比較物件字組，碰撞、重設與不同世代不能拿到舊 context。
    memory.atomic_rmw(GuestAddress{slot},64,GuestMemory::AtomicRmw::Exchange,0);
    memory.atomic_rmw(GuestAddress{slot+8},64,GuestMemory::AtomicRmw::Exchange,value);
    memory.atomic_rmw(GuestAddress{slot},64,GuestMemory::AtomicRmw::Exchange,address);
}

// MMCSS 工作設定：HKLM\...\Multimedia\SystemProfile\Tasks\<名稱> 的 Priority（1～8）與 Scheduling Category；SystemResponsiveness 為 100 時停用 MMCSS。
// 名稱比對不分大小寫（呼叫端先轉小寫）；avrt 與 Media Foundation 的 MMCSS 工作佇列共用，呼叫端須持有登錄交易。
namespace {
const std::u16string& multimedia_system_key(){static const auto key=std::u16string(1,2)+u"\\software\\microsoft\\windows nt\\currentversion\\multimedia\\systemprofile";return key;}
std::optional<std::uint32_t> multimedia_number(const RegistryValue& value){
    if(value.type!=4 || value.bytes.size()!=4)return {};
    std::uint32_t out=0;for(unsigned i=0;i<4;++i)out|=static_cast<std::uint32_t>(value.bytes[i])<<(i*8);return out;
}
}
std::optional<std::uint32_t> WindowsServices::multimedia_responsiveness() const {
    if(const auto settings=runtime_.registry.keys.find(multimedia_system_key());settings!=runtime_.registry.keys.end())
        if(const auto value=settings->second.find(u"systemresponsiveness");value!=settings->second.end())return multimedia_number(value->second);
    return std::nullopt;
}
WindowsServices::MultimediaProfile WindowsServices::multimedia_profile(std::u16string name) const {
    MultimediaProfile result;result.name=name;
    if(name.empty() || name.find(u'\\')!=name.npos || name.find(u'/')!=name.npos){result.error=1550;return result;}
    std::u16string category=name==u"pro audio"?u"high":name==u"distribution"?u"low":u"medium";
    bool supported=false;
    for(auto standard:{u"audio",u"capture",u"distribution",u"games",u"playback",u"pro audio",u"window manager"})if(name==standard)supported=true;
    if(multimedia_responsiveness()==100U){result.error=1058;return result;}
    int priority=2;
    if(const auto settings=runtime_.registry.keys.find(multimedia_system_key()+u"\\tasks\\"+name);settings!=runtime_.registry.keys.end()){
        supported=true;
        if(const auto value=settings->second.find(u"priority");value!=settings->second.end()){
            const auto amount=multimedia_number(value->second);if(!amount || *amount<1 || *amount>8){result.error=87;return result;}priority=static_cast<int>(*amount);
        }
        if(const auto value=settings->second.find(u"scheduling category");value!=settings->second.end()){
            const auto& data=value->second;if(data.type!=1 || data.bytes.size()%2){result.error=87;return result;}category.clear();
            for(std::size_t i=0;i<data.bytes.size();i+=2){const auto c=static_cast<char16_t>(data.bytes[i]|(static_cast<unsigned>(data.bytes[i+1])<<8));if(!c)break;category+=unicode_case_unit(c,false);}
        }
    }
    if(!supported){result.error=1550;return result;}
    result.minimum=category==u"high"?23:category==u"medium"?16:category==u"low"?8:0;
    if(!result.minimum){result.error=87;return result;}
    result.maximum=category==u"high"?26:category==u"medium"?22:15;
    if(category==u"high")priority=2;
    result.priority=std::clamp(result.minimum+priority-1,result.minimum,result.maximum);return result;
}
std::uint32_t WindowsServices::multimedia_task_index(const std::u16string& name,std::uint32_t requested,std::uint32_t& index){
    const auto known=threads_.multimedia_task_indices.find(name);
    if(known!=threads_.multimedia_task_indices.end()){if(requested && requested!=known->second)return 1551;index=known->second;return 0;}
    if(requested)return 1551;
    if(threads_.multimedia_task_indices.size()>=4096)return 8;
    index=static_cast<std::uint32_t>(threads_.multimedia_task_indices.size()+1);threads_.multimedia_task_indices.emplace(name,index);return 0;
}
std::uint32_t WindowsServices::multimedia_task(std::u16string_view name,std::uint32_t requested,MultimediaThreadTask& task,std::uint32_t& index){
    std::u16string folded(name);for(auto& c:folded)c=unicode_case_unit(c,false);
    RegistryTransaction transaction(runtime_.registry,registry_file_,&registry_store_cache_,true);if(transaction.error)return transaction.error;
    const auto profile=multimedia_profile(folded);if(profile.error)return profile.error;
    if(const auto error=multimedia_task_index(profile.name,requested,index))return error;
    task={runtime_.allocate_wait_handle(),profile.priority,profile.minimum,profile.maximum,0};return 0;
}

#include "windows_thread_ordering.inc"

std::optional<std::uint32_t> WindowsServices::invoke_thread(GuestState &state, GuestMemory &memory,
                                                            const WindowsServiceDescriptor &service) {
    if(service.symbol=="Beep")return invoke_wave_output(state,memory,service);
    if (service.symbol == "FreeLibraryAndExitThread")
        return invoke_module(state, memory, service);
    const WindowsCall arg(state, memory, service);
    // Windows 的 critical section 狀態全在結構本身；UE4 TArray 等容器會以 memmove 搬移已初始化的物件，
    // 搬移後仍可直接使用。依客體記憶體辨識有效狀態後在新位址接手：未持有（LockCount=-1、遞迴 0、擁有者 0），
    // 或由現存執行緒持有且 LockCount＝遞迴次數−1。DebugInfo 指回原位址的登錄時一併轉移，避免重複釋放。
    // 客體字組協定（guest）下擁有權與等待者位元全在客體欄位，宿主紀錄只有自旋次數與 DebugInfo：DebugInfo 為全 1
    //（已初始化、沒有 DebugInfo）的物件不論鎖字為何都直接接手。worker 本地的 InitializeCriticalSection*／DeleteCriticalSection
    //（windows_parallel_services.cpp）只處理未登錄的物件且不改登錄表，第一次需要宿主介入（競爭、條件變數）時才由這裡登錄。
    // 無效時回傳 end()。
    const auto adopt_critical=[&](std::uint64_t address){
        const std::uint8_t width = x86_ ? 32 : 64;
        const auto lock_count = static_cast<std::int32_t>(memory.load(GuestAddress{address + (x86_ ? 4 : 8)}, 32));
        const auto recursion = static_cast<std::uint32_t>(memory.load(GuestAddress{address + (x86_ ? 8 : 12)}, 32));
        const auto owner_tid = memory.load(GuestAddress{address + (x86_ ? 12 : 16)}, width);
        const auto debug = memory.load(GuestAddress{address}, width);
        std::uint64_t owner = 0;bool valid = false;
        if (lock_count == -1 && !recursion && !owner_tid) valid = true;
        else if (guest_critical_enabled() && debug == (x86_ ? UINT32_MAX : UINT64_MAX)) valid = true;
        else if (recursion && lock_count == static_cast<std::int32_t>(recursion - 1U))
            for (const auto& [id, thread] : live_items())
                if (thread.status != ThreadStatus::Exited && thread_identifier(id) == owner_tid) {owner = id;valid = true;break;}
        if (!valid) return runtime_.critical_sections.end();
        // 擁有權仍以客體欄位為準（客體字組協定）；未登錄的物件不會有宿主等待者，字組即遞迴次數−1。
        CriticalSection section;section.guest = guest_critical_enabled();section.owner = section.guest ? 0 : owner;section.recursion = section.guest ? 0 : recursion;
        section.spin = static_cast<std::uint32_t>(memory.load(GuestAddress{address + (x86_ ? 20 : 32)}, width));
        if (debug && debug != (x86_ ? UINT32_MAX : UINT64_MAX)) {
            try {
                const auto original = memory.load(GuestAddress{debug + (x86_ ? 4U : 8U)}, width);
                const auto previous = runtime_.critical_sections.find(original);
                if (original != address && previous != runtime_.critical_sections.end() && previous->second.debug == debug && !previous->second.owner) {
                    section.debug = debug;memory.store(GuestAddress{debug + (x86_ ? 4U : 8U)}, width, address);
                    runtime_.critical_sections.erase(previous);
                }
            } catch (const MemoryFault&) {}
        }
        return runtime_.critical_sections.emplace(address, section).first;
    };
    // 直接到達原服務槽的呼叫也沿用同一份客體程式及 ABI。
    if(service.family=="vcomp140.dll" && !service.symbol.ends_with("_lock")){
        const auto target=resolve(service.family,service.symbol);
        if(target==state.rip)throw HostCallFault("VCOMP 平行區域入口尚未映射");
        state.rip=target;return std::nullopt;
    }
#include "windows_vcomp_lock.inc"
#include "windows_native_thread.inc"
    if(service.family=="avrt.dll"){
        if(service.symbol.starts_with("AvRt"))return invoke_thread_ordering(state,memory,service);
        const auto done=[&](std::uint64_t value,std::uint32_t error=0){if(error)last_error_=error;arg.return_to(state,value);return std::optional<std::uint32_t>{};};
        auto& task=threads_.items.at(threads_.current).multimedia;
        try{
            if(service.symbol=="AvRevertMmThreadCharacteristics" || service.symbol=="AvSetMmThreadPriority"){
                if(!arg(0) || task.handle!=arg(0))return done(0,6);
                if(service.symbol=="AvRevertMmThreadCharacteristics")task={};
                else {const auto value=static_cast<std::int32_t>(arg(1));if(value < -2 || value > 2)return done(0,87);task.relative=value;}
                threads_.yield=true;return done(1);
            }
            using Profile=MultimediaProfile;
            const auto read_name=[&](std::uint64_t address){auto text=service.symbol.ends_with('W')?read_utf16(memory,GuestAddress{address},256):ansi_to_utf16_lossy(read_ansi(memory,address,256));for(auto& c:text)c=unicode_case_unit(c,false);return text;};
            const auto profile=[&](std::u16string name){return multimedia_profile(std::move(name));};
            RegistryTransaction transaction(runtime_.registry,registry_file_,&registry_store_cache_,true);
            if(transaction.error)return done(0,transaction.error);
            if(service.symbol=="AvQuerySystemResponsiveness"){
                // (AvrtHandle, PULONG)：值以 10 為單位向上取整，0 視為 10，未設定時為 20。
                if(!arg(0) || task.handle!=arg(0))return done(0,6);if(!arg(1))return done(0,87);
                auto value=multimedia_responsiveness().value_or(20U);value=value?std::min(100U,(value+9)/10*10):10U;
                memory.store(GuestAddress{arg(1)},32,value);return done(1);
            }
            const bool pair=service.symbol.starts_with("AvSetMmMaxThreadCharacteristics");const unsigned index_argument=pair?2:1;
            if(!arg(0) || !arg(index_argument) || (pair && !arg(1)))return done(0,87);
            memory.check(GuestAddress{arg(index_argument)},4,Access::Write);
            // 單一工作沿用原本的檢查順序：名稱格式、已關聯、工作索引，再讀工作設定。
            // AvSetMmMaxThreadCharacteristics：兩個工作取優先順序較高者（相同時取第一個）。
            const auto requested=static_cast<std::uint32_t>(memory.load(GuestAddress{arg(index_argument)},32));
            const auto index_matches=[&](const std::u16string& name){const auto known=threads_.multimedia_task_indices.find(name);return !requested || (known!=threads_.multimedia_task_indices.end() && known->second==requested);};
            Profile chosen;
            if(!pair){
                const auto name=read_name(arg(0));
                if(name.empty() || name.find(u'\\')!=name.npos || name.find(u'/')!=name.npos)return done(0,1550);
                if(task.handle)return done(0,1552);
                if(!index_matches(name))return done(0,1551);
                chosen=profile(name);
            }else{
                if(task.handle)return done(0,1552);
                chosen=profile(read_name(arg(0)));const auto second=profile(read_name(arg(1)));
                if(chosen.error && second.error)return done(0,chosen.error);
                if(chosen.error || (!second.error && second.priority>chosen.priority))chosen=second;
                if(!index_matches(chosen.name))return done(0,1551);
            }
            if(chosen.error)return done(0,chosen.error);
            std::uint32_t index=0;if(const auto error=multimedia_task_index(chosen.name,0,index))return done(0,error);
            task={runtime_.allocate_wait_handle(),chosen.priority,chosen.minimum,chosen.maximum,0};
            memory.store(GuestAddress{arg(index_argument)},32,index);threads_.yield=true;return done(task.handle);
        }catch(const MemoryFault&){return done(0,998);}catch(const std::bad_alloc&){return done(0,8);}catch(const std::invalid_argument&){return done(0,87);}
    }
    if (service.symbol == "SetThreadDescription" || service.symbol == "GetThreadDescription") {
        const bool query = service.symbol == "GetThreadDescription";
        const auto id = thread_id(arg(0));
        const auto finish = [&](std::uint32_t status) {
            arg.return_to(state, status);
            return std::optional<std::uint32_t>{};
        };
        if (!id)
            return finish(0x80070006U);
        if (!(thread_access(arg(0)) & (query ? 0x840U : 0x420U)))
            return finish(0x80070005U);
        if (!arg(1))
            return finish(0x80070057U);
        if (!query) {
            try {
                threads_.items.at(id).description = read_utf16(memory, GuestAddress{arg(1)});
                // 診斷（X64ARM_TRACE_THREAD_LIFE=1）：執行緒命名與結束的時間，用來量測程式停掉再重建某條執行緒的空窗。
                if(static const bool life=std::getenv("X64ARM_TRACE_THREAD_LIFE")!=nullptr;life)
                    std::fprintf(stderr,"[thread_life] t=%.3f 命名 id=%llu %s\n",std::chrono::duration<double>(std::chrono::system_clock::now().time_since_epoch()).count(),
                        static_cast<unsigned long long>(id),utf16_to_utf8(threads_.items.at(id).description).c_str());
            } catch (const std::invalid_argument &) {
                return finish(0x80070057U);
            } catch (const std::bad_alloc &) {
                return finish(0x8007000eU);
            }
        } else {
            memory.check(GuestAddress{arg(1)}, x86_ ? 4 : 8, Access::Write);
            const auto bytes = utf16_bytes(threads_.items.at(id).description);
            const auto buffer = allocate_heap(memory, bytes.size());
            if (!buffer)
                return finish(0x8007000eU);
            try {
                memory.write(GuestAddress{buffer}, bytes);
                runtime_.local_allocations.insert(buffer);
                memory.store(GuestAddress{arg(1)}, x86_ ? 32 : 64, buffer);
            } catch (...) {
                runtime_.local_allocations.erase(buffer);
                (void)free_heap(memory, buffer, state);
                throw;
            }
        }
        return finish(0);
    }
    if (service.symbol == "GetThreadContext" || service.symbol == "Wow64GetThreadContext" ||
        service.symbol == "SetThreadContext" || service.symbol == "Wow64SetThreadContext" ||
        service.symbol == "SuspendThread" || service.symbol == "Wow64SuspendThread" || service.symbol == "ResumeThread")
        return invoke_thread_control(state, memory, service);
    if ((service.symbol == "GetExitCodeThread" || service.symbol == "GetThreadId" || service.symbol == "GetProcessIdOfThread") &&
        process_signaled(arg(0)).has_value())
        return invoke_process(state, memory, service);
    // CRT 包裝保留 cdecl 框架，初始化、錯誤與鎖狀態共用 Win32 流程。
    const auto symbol = service.symbol=="__vcrt_InitializeCriticalSectionEx"?std::string_view{"InitializeCriticalSectionEx"}:service.symbol;
    std::uint64_t result = 0;
    const auto u32 = [&](unsigned i) { return static_cast<std::uint32_t>(arg(i)); };
    const auto fail = [&](std::uint32_t error) {
        last_error_ = error;
        result = 0;
    };
    const NativeOperation* native_wait=nullptr;
    const auto native_deadline = [&](std::uint64_t fallback) {
        if (!runtime_.callbacks.empty()) {
            const auto &callback = runtime_.callbacks.back();
            if (callback.continuation == Continuation::NativeOperation) {
                const auto &operation = native_operations_.at(callback.value);
                if (operation.symbol == "NtWaitForSingleObject" || operation.symbol == "NtSignalAndWaitForSingleObject" || operation.symbol.starts_with("NtWaitForMultipleObjects")) {
                    native_wait=&operation;
                    return operation.information;
                }
            }
        }
        return fallback;
    };
    if (symbol == "SuspendThread" || symbol == "ResumeThread") {
        std::uint32_t value = 0;
        if (const auto error = process_thread_control(memory, arg(0), symbol == "SuspendThread" ? 2U : 3U, value)) {
            if (*error) {
                last_error_ = *error;
                result = UINT32_MAX;
            } else
                result = value;
            arg.return_to(state, result);
            return std::nullopt;
        }
    }
    if (symbol == "GetThreadContext" || symbol == "SetThreadContext") {
        if (const auto error = process_thread_context(memory, arg(0), arg(1), symbol == "SetThreadContext")) {
            if (*error)
                fail(*error);
            else
                result = 1;
            arg.return_to(state, result);
            return std::nullopt;
        }
    }
    const auto thread_required =
        symbol == "GetThreadId" || symbol == "GetProcessIdOfThread" || symbol == "GetExitCodeThread" || symbol == "QueryThreadCycleTime" ? 0x840U
        : symbol == "SetThreadAffinityMask" || symbol == "SetThreadIdealProcessor" || symbol == "SetThreadIdealProcessorEx" ? 0x20U
        : symbol == "GetThreadIdealProcessorEx"                                                      ? 0x840U
        : symbol == "SuspendThread" || symbol == "ResumeThread"                                      ? 2U
        : symbol == "GetThreadContext"                                                               ? 8U
        : symbol == "SetThreadContext"                                                               ? 16U
        : symbol == "TerminateThread"                                                                ? 1U
                                                                                                     : 0U;
    if (thread_required && thread_id(arg(0)) && !(thread_access(arg(0)) & thread_required)) {
        last_error_ = 5;
        arg.return_to(state,
                      symbol == "SuspendThread" || symbol == "ResumeThread" || symbol == "SetThreadIdealProcessor"
                          ? UINT32_MAX
                          : 0);
        return std::nullopt;
    }
    auto &current = threads_.items.at(threads_.current);
    if (current.wait.alertable && !current.apcs.empty()) {
        current.wait = {};
        if (dispatch_user_apc(state, memory, symbol == "GetQueuedCompletionStatusEx" ? 0 : 0xc0))
            return std::nullopt;
    }
    if (symbol == "SetThreadInformation" || symbol == "GetThreadInformation") {
        const auto id = thread_id(arg(0));
        const bool query = symbol == "GetThreadInformation";
        if (!id)
            fail(6);
        else if (!(thread_access(arg(0)) & (query ? 0x840U : 0x20U)))
            fail(5);
        else if (u32(1) > (query ? 2U : 3U) || !arg(2) || u32(3) != (u32(1) == 3 ? 12U : 4U))
            fail(87);
        else
            try {
                auto &target = threads_.items.at(id);
                memory.check(GuestAddress{arg(2)}, u32(3), query ? Access::Write : Access::Read);
                if (query) {
                    {
                        const auto priority=target.effective_priority(runtime_.process_priority_class,runtime_.process_background);
                        memory.store(GuestAddress{arg(2)}, 32,
                                     u32(1) == 0                   ? 5U
                                     : u32(1) == 1                 ? static_cast<unsigned>(priority)
                                     : target.dynamic_code_opt_out ? 1U
                                                                   : 0U);
                    }
                    result = 1;
                } else if (u32(1) == 3) {
                    const auto version = memory.load(GuestAddress{arg(2)}, 32);
                    const auto control = static_cast<std::uint32_t>(memory.load(GuestAddress{arg(2) + 4}, 32));
                    const auto enabled = static_cast<std::uint32_t>(memory.load(GuestAddress{arg(2) + 8}, 32));
                    if (version != 1 || (control & ~1U) || (enabled & ~control))
                        fail(87);
                    else {
                        HostExecutionScope probe;
                        // EcoQoS 沿用程序等級（見 execution_policy），不必試套用。
                        const auto policy = !control  ? ExecutionPolicy::Automatic
                                            : enabled ? (detail::background_execution_allowed() ? ExecutionPolicy::Efficient
                                                                                                : ExecutionPolicy::Automatic)
                                                      : ExecutionPolicy::Responsive;
                        if (!probe.apply(policy))
                            fail(50);
                        else {
                            target.power_control = control;
                            target.power_state = enabled;
                            notify_concurrency_changed();
                            result = 1;
                        }
                    }
                } else if (u32(1) == 2) {
                    const auto enabled = memory.load(GuestAddress{arg(2)}, 32);
                    if (enabled > 1 || id != threads_.current)
                        fail(87);
                    else if (!(runtime_.dynamic_code_policy & 2U))
                        fail(5);
                    else {
                        target.dynamic_code_opt_out = enabled != 0;
                        result = 1;
                    }
                } else if (u32(1) == 1)
                    fail(87); // 此 class 僅可查詢。
                else
                    fail(50); // working-set page aging 尚無正確後端，不能假裝已設定。
            } catch (const MemoryFault &) {
                fail(998);
            }
    } else if (symbol == "QueueUserAPC") {
        const auto id = thread_id(arg(1));
        if (!id)
            fail(6);
        else if (!(thread_access(arg(1)) & 0x10))
            fail(5);
        else if (!arg(0))
            fail(87);
        else {
            auto &target = threads_.items.at(id);
            if (target.status == ThreadStatus::Exited || target.terminating)
                fail(31);
            else if (target.apcs.size() >= 1024)
                fail(8);
            else {
                target.apcs.push_back({arg(0), {arg(2)}});
                result = 1;
                threads_.yield = true;
            }
        }
    } else if (symbol == "QueryThreadCycleTime") {
        const auto id = thread_id(arg(0));
        if (!id)
            fail(6);
        else if (!arg(1))
            fail(87);
        else {
            memory.store(GuestAddress{arg(1)}, 64, threads_.items.at(id).cycles);
            result = 1;
        }
    } else if (symbol == "OpenThread") {
        try {
            const auto found = threads_.items.find(thread_from_identifier(u32(2)));
            const auto rights = u32(0);
            if (rights & 0x1000000U)
                fail(1314);
            else if (rights & ~0xf21fffffU)
                fail(50);
            else if (found == threads_.items.end())
                result = open_process_thread(memory, u32(2), rights, arg(1) != 0);
            else if (runtime_.process_thread_handles.size() >= 1024)
                fail(8);
            else
                result = open_local_thread(found->first, rights, arg(1) != 0);
        } catch (const SecurityDescriptorError &error) {
            fail(error.code);
            result = 0;
        } catch (const std::bad_alloc &) {
            fail(8);
            result = 0;
        }
    } else if (symbol.find("SRWLock") != symbol.npos) {
        // 字組編碼（與客體快速路徑共用）：bit0 獨占持有、bit1 宿主有等待者、bit2 起為共用持有數。
        // Win64 客體常式只在 bit0／bit1 皆零時以 lock cmpxchg 取得或釋放，宿主不再保存持有者身分；
        // 此處依字組判定、以 CAS 更新，並在有等待者時設 bit1，讓之後的釋放一律進宿主喚醒。
        const auto address = arg(0);
        const std::uint8_t once_width = x86_ ? 32 : 64;
        memory.check(GuestAddress{address}, once_width / 8, Access::Write);
        auto value = memory.load(GuestAddress{address}, once_width);
        // 平行 worker 的客體快速路徑可能同時改寫字組；CAS 失敗就以新值重新判定，不丟錯誤。
        const auto exchange = [&](std::uint64_t next) {
            const auto seen = memory.atomic_rmw(GuestAddress{address}, once_width, GuestMemory::AtomicRmw::CompareExchange, next, value);
            if (seen == value) return true;
            value = seen;
            return false;
        };
        const auto waiting = [&] {
            return any_live_thread([&](const auto &entry) {
                const auto &thread = entry.second;
                const auto &wait = thread.wait;
                return thread.status == ThreadStatus::Waiting &&
                       ((wait.kind == ThreadWaitKind::Slim && wait.handles[0] == address) ||
                        (wait.kind == ThreadWaitKind::Condition && !wait.critical && wait.handles[1] == address));
            });
        };
        if (symbol == "InitializeSRWLock") {
            // 與 Windows 相同，初始化只把字組設為 SRWLOCK_INIT；新配置的記憶體可能殘留非零值，
            // 字組本身無法區分殘值與持有中，只保留宿主可靠追蹤的等待者檢查。
            if (waiting())
                throw HostCallFault("不可重新初始化等待中的 SRW lock");
            while (!exchange(0)) {}
            runtime_.slim_locks.erase(address);
        } else {
            const bool shared = symbol.ends_with("Shared");
            const bool timed = symbol == "TryAcquireSRWLockExclusiveFor";
            detail::srw_retry_attempted(x86_ ? state.fs_base : state.gs_base, address);
            // 釋放未持有的 SRW lock：與 Windows 的 RtlReleaseSRWLock* 相同，以 RtlRaiseStatus 語義派送
            // STATUS_RESOURCE_NOT_OWNED（不可續行），由客體的 SEH／VEH 決定是否處理；字組維持原值。
            const auto raise_not_owned = [&] {
                if (std::getenv("X64ARM_TRACE_UNHANDLED")) {
                    std::uint64_t return_address = 0;
                    try { return_address = memory.load(GuestAddress{state.reg(Gpr::Rsp)}, once_width); } catch (const MemoryFault&) {}
                    std::fprintf(stderr, "[srw_not_owned] pid=%u thread=%llu api=%.*s address=0x%llx value=0x%llx caller=0x%llx\n",
                        process_id(), static_cast<unsigned long long>(threads_.current), static_cast<int>(symbol.size()), symbol.data(),
                        static_cast<unsigned long long>(address), static_cast<unsigned long long>(value), static_cast<unsigned long long>(return_address));
                }
                auto caller = state;
                arg.return_to(caller, state.reg(Gpr::Rax));
                begin_exception(caller, memory, 0xc0000264U, 1, {});
                state = caller;
                return std::optional<std::uint32_t>{};
            };
            if (symbol.starts_with("Release")) {
                // 模式不符的釋放與 Windows 相同不擲例外：Windows 的鎖字組在共用持有時也設 Locked 位元，
                // RtlReleaseSRWLockShared 遇到獨占持有（共用數 0）時把鎖整個釋放；RtlReleaseSRWLockExclusive 只檢查 Locked，
                // 共用持有時清掉 Locked 後鎖即可再取得，這裡以減一個共用持有者表示。只有完全未持有才派送 STATUS_RESOURCE_NOT_OWNED。
                for (;;) {
                    if (value & 1) {
                        if (exchange(value & ~UINT64_C(1))) { detail::srw_word::drop_held(memory, x86_ ? state.fs_base : state.gs_base, address, x86_); break; }
                    } else if (value >> 2) {
                        if (exchange(value - 4)) break;
                    } else
                        return raise_not_owned();
                }
                // 等待者由排程器的等待解析依字組取得鎖；bit1 保留到最後一位等待者離開。
                detail::record_srw((value & 2) ? detail::SrwEvent::HostReleaseWake : detail::SrwEvent::HostRelease);
                if (value & 2)
                    resolve_thread_waits(memory,ThreadWakeScope::Slim,address);
            } else {
                bool acquired = false, queued = false;
                for (;;) {
                    // 鎖由共用持有且已有獨占等待者時，共用取得者排隊、Try 失敗（與 Windows 相同），寫者才不會餓死。
                    if (!(value & 1) && (shared ? !((value & 2) && (value >> 2) && slim_writer_waiting(address)) : !(value >> 2))) {
                        if (shared && (value >> 2) == (once_width == 32 ? 0x3fffffffU : UINT64_C(0x3fffffffffffffff)))
                            throw HostCallFault("SRW reader 次數溢位");
                        if (exchange(shared ? value + 4 : value | 1)) {
                            if (!shared) detail::srw_word::note_held(memory, x86_ ? state.fs_base : state.gs_base, address, x86_);
                            acquired = true; break;
                        }
                    } else if (symbol.starts_with("Try") && (!timed || !u32(1))) {
                        break;
                    } else if (exchange(value | 2)) { queued = true; break; }
                }
                if (acquired) result = 1;
                detail::record_srw(acquired ? detail::SrwEvent::HostAcquire : queued ? detail::SrwEvent::HostQueue : detail::SrwEvent::HostTryFail);
                if (queued) {
                auto &thread = threads_.items.at(threads_.current);
                thread.status = ThreadStatus::Waiting;
                thread.wait = {};
                thread.wait.kind = ThreadWaitKind::Slim;
                thread.wait.handles = {address};
                detail::sync_wait_epoch().fetch_add(1,std::memory_order_release);
                thread.wait.shared = shared;
                thread.wait.slim_timed = timed;
                thread.wait.order = object_wait_entry_order(thread, state);
                if (timed && u32(1) != UINT32_MAX)
                    thread.wait.deadline = runtime_.clock_ticks + std::uint64_t{u32(1)} * 10000;
                refresh_lock_inheritance(memory);
                schedule(state, memory);
                return std::nullopt;
                }
            }
        }
    } else if (symbol == "WaitOnAddress") {
        // 值不同立即成功；相同時登記位址等待，比對與登記之間沒有客體排程切點，不會漏掉之後的 WakeByAddress。
        const auto address = arg(0), compare = arg(1), size = arg(2);
        if (size != 1 && size != 2 && size != 4 && size != 8)
            fail(87);
        else {
            memory.check(GuestAddress{address}, size, Access::Read);
            memory.check(GuestAddress{compare}, size, Access::Read);
            const auto width = static_cast<std::uint8_t>(size * 8);
            if (memory.load(GuestAddress{address}, width) != memory.load(GuestAddress{compare}, width))
                result = 1;
            else if (!u32(3))
                fail(1460);
            else {
                auto &thread = threads_.items.at(threads_.current);
                thread.status = ThreadStatus::Waiting;
                thread.wait = {};
                thread.wait.kind = ThreadWaitKind::Address;
                thread.wait.handles = {address};
                detail::sync_wait_epoch().fetch_add(1,std::memory_order_release);
                thread.wait.order = object_wait_entry_order(thread, state);
                thread.wait.deadline =
                    u32(3) == UINT32_MAX ? UINT64_MAX : runtime_.clock_ticks + std::uint64_t{u32(3)} * 10000;
                schedule(state, memory);
                return std::nullopt;
            }
        }
    } else if (symbol == "WakeByAddressSingle" || symbol == "WakeByAddressAll") {
        wake_address_waiters(memory,arg(0),symbol=="WakeByAddressSingle");
    } else if (symbol.find("ConditionVariable") != symbol.npos) {
        const auto condition = arg(0);
        memory.check(GuestAddress{condition}, x86_ ? 4 : 8, Access::Write);
        if (symbol == "InitializeConditionVariable") {
            if (any_live_thread([&](const auto &entry) {
                    const auto &t = entry.second;
                    return t.status == ThreadStatus::Waiting && t.wait.kind == ThreadWaitKind::Condition &&
                           t.wait.handles[0] == condition;
                }))
                throw HostCallFault("不可重新初始化等待中的條件變數");
            memory.store(GuestAddress{condition}, x86_ ? 32 : 64, 0);
        } else if (symbol.starts_with("Wake")) {
            // 依睡眠順序喚醒；單一喚醒只取最先睡眠者。醒來後重新取得鎖時排到該鎖的隊尾（換新序號）。
            bool notified=false;
            std::vector<ThreadWait*> sleepers;
            for (auto &[id, thread] : live_items()) {
                (void)id;
                auto &wait = thread.wait;
                if (thread.status == ThreadStatus::Waiting && wait.kind == ThreadWaitKind::Condition &&
                    wait.handles[0] == condition && !wait.signaled)
                    sleepers.push_back(&wait);
            }
            if (lock_wait_fifo())
                std::stable_sort(sleepers.begin(), sleepers.end(), [](const auto *left, const auto *right) { return left->order < right->order; });
            for (auto *wait : sleepers) {
                signal_condition(*wait);
                if (lock_wait_fifo()) wait->order = ++object_wait_order_;
                notified = true;
                if (symbol == "WakeConditionVariable")
                    break;
            }
            if(notified)resolve_thread_waits(memory,ThreadWakeScope::Condition,condition);
        } else {
            const bool critical = symbol.ends_with("CS"), shared = !critical && (u32(3) & 1);
            const auto address = arg(1);
            if (!critical && (u32(3) & ~1U))
                fail(87);
            else {
                memory.check(GuestAddress{address}, critical ? (x86_ ? 24 : 40) : (x86_ ? 4 : 8), Access::Write);
                if (critical) {
                    auto found = runtime_.critical_sections.find(address);
                    // worker 本地初始化的物件在第一次需要宿主介入時才登錄（見 adopt_critical）。
                    if (found == runtime_.critical_sections.end()) found = adopt_critical(address);
                    // 沒有任何執行緒持有時（呼叫端未先 Enter）：Windows 的釋放對未持有的區段不改變鎖狀態，等待結束後照常取得；
                    // 這裡同樣略過釋放直接進入等待（Detroit: Become Human 啟動時如此呼叫）。
                    const bool unheld = found != runtime_.critical_sections.end() && !critical_held(memory, address, found->second);
                    if (unheld) {
                    } else if (found == runtime_.critical_sections.end() || !critical_owned_by(memory, address, found->second, threads_.current) ||
                        critical_recursion(memory, address, found->second) != 1)
                        throw HostCallFault("條件變數必須搭配只取得一次的 critical section（"+std::string(found==runtime_.critical_sections.end()?"未登記":
                            !critical_owned_by(memory,address,found->second,threads_.current)?"非本執行緒持有 guest="+std::to_string(found->second.guest)+" 鎖字="+std::to_string(static_cast<std::int32_t>(memory.load(GuestAddress{address+(x86_?4:8)},32)))+" 遞迴="+std::to_string(memory.load(GuestAddress{address+(x86_?8:12)},32))+" 擁有者="+std::to_string(memory.load(GuestAddress{address+(x86_?12:16)},x86_?32:64))+" 本執行緒="+std::to_string(thread_identifier(threads_.current))+" 宿主擁有者="+std::to_string(found->second.owner):"遞迴 "+std::to_string(critical_recursion(memory,address,found->second)))+"）");
                    // 釋放時若有其他執行緒在等此臨界區段，先交給它們（登記本執行緒的條件等待前沒有客體排程切點）。
                    if (!unheld && critical_release(memory, address, found->second)) {
                        resolve_thread_waits(memory, ThreadWakeScope::Critical, address);
                        critical_settle_waiters(memory, address, found->second);
                    }
                } else {
                    const std::uint8_t width = x86_ ? 32 : 64;
                    auto word = memory.load(GuestAddress{address}, width);
                    // 與 ReleaseSRWLock* 相同：模式與實際持有不符時依實際持有釋放（Windows 不擲例外，醒來仍依旗標的模式重新取得）；
                    // 平行 worker 的客體快速路徑可能同時改寫字組，CAS 失敗就以新值重試。
                    for (;;) {
                        if (!(word & 1) && !(word >> 2))
                            throw HostCallFault("條件變數的 SRW lock 尚未持有");
                        const auto next = word & 1 ? word & ~UINT64_C(1) : word - 4;
                        const auto seen = memory.atomic_rmw(GuestAddress{address}, width, GuestMemory::AtomicRmw::CompareExchange, next, word);
                        if (seen == word) {
                            if (word & 1) detail::srw_word::drop_held(memory, x86_ ? state.fs_base : state.gs_base, address, x86_);
                            break;
                        }
                        word = seen;
                    }
                }
                // 釋放與登記等待之間沒有客體排程切點，避免遺失 wake。
                auto &thread = threads_.items.at(threads_.current);
                thread.status = ThreadStatus::Waiting;
                thread.wait = {};
                auto &wait = thread.wait;
                wait.kind = ThreadWaitKind::Condition;
                wait.handles = {condition, address};
                wait.order = ++object_wait_order_;
                detail::sync_wait_epoch().fetch_add(1,std::memory_order_release);
                wait.shared = shared;
                wait.critical = critical;
                wait.deadline =
                    u32(2) == UINT32_MAX ? UINT64_MAX : runtime_.clock_ticks + std::uint64_t{u32(2)} * 10000;
                schedule(state, memory);
                return std::nullopt;
            }
        }
    } else if (symbol.starts_with("InitOnce")) {
        const auto address = arg(0);
        const std::uint8_t once_width = x86_ ? 32 : 64;
        memory.check(GuestAddress{address}, once_width / 8, Access::Write);
        const auto value = memory.load(GuestAddress{address}, once_width);
        auto found = runtime_.once_initializations.find(address);
        if (found == runtime_.once_initializations.end()) {
            if (value && symbol != "InitOnceInitialize")
                throw HostCallFault("未初始化的 INIT_ONCE");
            if (runtime_.once_initializations.size() >= 65536)
                throw HostCallFault("INIT_ONCE 記錄超過上限");
            found = runtime_.once_initializations.emplace(address, OnceInitialization{}).first;
        }
        auto &once = found->second;
        const auto has_waiters = [&] {
            return any_live_thread([&](const auto &entry) {
                const auto &thread = entry.second;
                const auto &wait = thread.wait;
                return thread.status != ThreadStatus::Exited && wait.kind == ThreadWaitKind::Once &&
                       !wait.handles.empty() && wait.handles[0] == address;
            });
        };
        // 新物件可在原位址以 INIT_ONCE_STATIC_INIT 建立；已完成的宿主快取
        // 不得把前一個物件的 context 帶入新生命週期。仍在使用中的物件不能歸零。
        if (!value && (once.owner || once.complete)) {
            if (once.owner || has_waiters())
                throw HostCallFault("不可直接重設使用中的 INIT_ONCE");
            once = {};
            publish_once_cache(memory,address,once);
        }
        if (symbol == "InitOnceInitialize") {
            if (once.owner || has_waiters())
                throw HostCallFault("不可重設使用中的 INIT_ONCE");
            once = {};
            publish_once_cache(memory,address,once);
            memory.store(GuestAddress{address}, once_width, 0);
        } else if (symbol == "InitOnceExecuteOnce") {
            if (arg(3))
                memory.check(GuestAddress{arg(3)}, once_width / 8, Access::Write);
            if (once.complete) {
                if (arg(3))
                    memory.store(GuestAddress{arg(3)}, once_width, once.context);
                result = 1;
            } else if (!once.owner) {
                memory.check(GuestAddress{arg(1)}, 1, Access::Execute);
                const auto context = allocate_heap(memory, 8);
                if (!context)
                    fail(8);
                else {
                    memory.store(GuestAddress{context}, 64, 0);
                    once.owner = threads_.current;
                    publish_once_cache(memory,address,once);
                    memory.store(GuestAddress{address}, once_width, 1);
                    threads_.items.at(threads_.current).wait = {};
                    start_callbacks(state, memory, {{arg(1), {address, arg(2), context}}}, Continuation::InitOnce,
                                    context);
                    return std::nullopt;
                }
            } else {
                auto &thread = threads_.items.at(threads_.current);
                thread.status = ThreadStatus::Waiting;
                thread.wait = {};
                thread.wait.kind = ThreadWaitKind::Once;
                thread.wait.handles = {address};
                schedule(state, memory);
                return std::nullopt;
            }
            threads_.items.at(threads_.current).wait = {};
        } else if (symbol == "InitOnceBeginInitialize") {
            if (u32(1) & ~1U)
                throw HostCallFault("INIT_ONCE 非同步初始化尚未支援");
            memory.check(GuestAddress{arg(2)}, 4, Access::Write);
            if (arg(3))
                memory.check(GuestAddress{arg(3)}, once_width / 8, Access::Write);
            if (once.complete) {
                memory.store(GuestAddress{arg(2)}, 32, 0);
                if (arg(3))
                    memory.store(GuestAddress{arg(3)}, once_width, once.context);
                result = 1;
            } else if (u32(1) & 1)
                fail(31);
            else if (!once.owner) {
                once.owner = threads_.current;
                publish_once_cache(memory,address,once);
                memory.store(GuestAddress{address}, once_width, 1);
                memory.store(GuestAddress{arg(2)}, 32, 1);
                if (arg(3))
                    memory.store(GuestAddress{arg(3)}, once_width, 0);
                result = 1;
            } else {
                auto &thread = threads_.items.at(threads_.current);
                thread.status = ThreadStatus::Waiting;
                thread.wait = {};
                thread.wait.kind = ThreadWaitKind::Once;
                thread.wait.handles = {address};
                schedule(state, memory);
                return std::nullopt;
            }
            // 同步 waiter 保留原呼叫重新進入；完成後不再持有此物件的等待紀錄。
            auto &wait = threads_.items.at(threads_.current).wait;
            if (wait.kind == ThreadWaitKind::Once && !wait.handles.empty() && wait.handles[0] == address)
                wait = {};
        } else {
            if ((u32(1) & ~4U) || (arg(2) & 3) || ((u32(1) & 4) && arg(2)))
                fail(87);
            else if (once.complete || once.owner != threads_.current)
                fail(31);
            else {
                once.owner = 0;
                once.complete = !(u32(1) & 4);
                once.context = arg(2);
                memory.store(GuestAddress{address}, once_width, once.complete ? once.context | 2 : 0);
                result = 1;
            }
        }
        publish_once_cache(memory,address,once);
    } else if (symbol == "SetFileCompletionNotificationModes") {
        if(const auto value=invoke_native_file_completion(state,memory,service)){arg.return_to(state,*value);return std::nullopt;}
        if(const auto error=set_file_completion_modes(arg(0),static_cast<std::uint8_t>(arg(1))))fail(error);
        else result=1;
    } else if (symbol == "CreateIoCompletionPort") {
        if(const auto value=invoke_native_file_completion(state,memory,service)){arg.return_to(state,*value);return std::nullopt;}
        const auto file = files_.find(arg(0));
        const auto socket = runtime_.network.sockets.find(arg(0));
        if (arg(1) && !runtime_.completion_ports.contains(arg(1)))
            fail(6);
        else if (arg(0) != (x86_ ? UINT32_MAX : UINT64_MAX) && file == files_.end() &&
                 socket == runtime_.network.sockets.end())
            fail(6);
        else if (socket != runtime_.network.sockets.end() && socket->second->completion_port &&
                 socket->second->completion_port != arg(1))
            fail(87);
        else if (file != files_.end() && file->second.completion_port && file->second.completion_port != arg(1))
            fail(87);
        else if (!arg(1) && runtime_.completion_ports.size() >= 1024)
            fail(8);
        else {
            result = arg(1);
            if (!result) {
                result = runtime_.allocate_wait_handle();
                runtime_.completion_ports.emplace(result, CompletionPort{});
            }
            if(arg(0)!=(x86_?UINT32_MAX:UINT64_MAX)){
                if(const auto error=bind_file_completion_port(arg(0),result,arg(2))){
                    if(!arg(1))runtime_.completion_ports.erase(result);
                    fail(error);
                }
            }
        }
    } else if (symbol == "PostQueuedCompletionStatus") {
        const auto found = runtime_.completion_ports.find(arg(0));
        if (found == runtime_.completion_ports.end())
            fail(6);
        else if (!(found->second.access&2U))fail(5);
        else if (found->second.packets.size() >= 65536)
            fail(8);
        else {
            found->second.packets.push_back({arg(2), arg(3), 0, u32(1)});
            result = 1;
        }
    } else if (symbol == "GetQueuedCompletionStatus" || symbol == "GetQueuedCompletionStatusEx") {
        const bool extended = symbol.ends_with("Ex");
        if (!runtime_.completion_ports.contains(arg(0)))
            fail(6);
        else if (!(runtime_.completion_ports.at(arg(0)).access&2U))fail(5);
        else if (!arg(1) || !arg(3) || (extended ? u32(2) == 0 : arg(2) == 0))
            fail(87);
        else if (extended && u32(2) > 65536)
            fail(87);
        else {
            memory.check(GuestAddress{arg(1)}, extended ? std::uint64_t{u32(2)} * (x86_ ? 16 : 32) : 4, Access::Write);
            memory.check(GuestAddress{arg(3)}, extended ? 4 : (x86_ ? 4 : 8), Access::Write);
            if (!extended)
                memory.check(GuestAddress{arg(2)}, x86_ ? 4 : 8, Access::Write);
            const auto handle = arg(0);
            // 已有 packet 或零逾時不必保存／搬移整個執行緒 context；alertable 與既有 waiter 仍走原排程。
            // 先確認快速路徑資格；無法使用時不必掃描同 port 的等待者。
            const bool immediate_eligible = detail::io_wait_fastpath_enabled() && !(extended && u32(5)) &&
                (!runtime_.completion_ports.at(handle).packets.empty() || u32(4)==0);
            const bool waiter = immediate_eligible && any_live_thread([&](const auto& item) {
                const auto& t=item.second;
                return t.status==ThreadStatus::Waiting && t.wait.kind==ThreadWaitKind::Completion &&
                       !t.wait.handles.empty() && t.wait.handles[0]==handle;
            });
            if (immediate_eligible && !waiter) {
                // 空佇列的零逾時仍先執行共用 I/O／工作／GUI 輪詢，避免漏掉已完成但尚未發布的 packet。
                if (runtime_.completion_ports.at(handle).packets.empty())wake_threads(memory);
                if (!runtime_.forced_exit_code() && !debugger_stopped()) {
                    const auto completion = poll_completion(state,memory,handle,extended,u32(4)==0);
                    if (completion.ready) {
                        if (completion.error)last_error_=completion.error;
                        ++io_wait_stats_.immediate;
                        if (!completion.guest_return)arg.return_to(state,completion.value);
                        return std::nullopt;
                    }
                }
            }
            auto &thread = threads_.items.at(threads_.current);
            thread.status = ThreadStatus::Waiting;
            thread.wait = {};
            thread.wait.kind = ThreadWaitKind::Completion;
            ++io_wait_stats_.waits;
            thread.wait.handles = {arg(0)};
            thread.wait.all = extended;
            thread.wait.alertable = extended && u32(5);
            thread.wait.deadline =
                u32(4) == UINT32_MAX ? UINT64_MAX : runtime_.clock_ticks + std::uint64_t{u32(4)} * 10000;
            schedule(state, memory);
            return std::nullopt;
        }
    } else if (symbol == "CreateToolhelp32Snapshot") {
        if (u32(0) & ~0x8000001fU) {
            last_error_ = 50;
            result = UINT64_MAX;
        } else if ((u32(0) & 0x19U) && u32(1) && u32(1) != process_id()) {
            last_error_ = 50;
            result = UINT64_MAX;
        } else if ((u32(0) & 0x18U) && await_loader(state, memory))
            return std::nullopt;
        else if (runtime_.process_snapshots.size() >= 128) {
            last_error_ = 8;
            result = UINT64_MAX;
        } else {
            ProcessSnapshot snapshot;
            snapshot.flags = u32(0);
            if (snapshot.flags & 1U) {
                snapshot.heaps.push_back(process_heap);
                for (const auto &[heap, limits] : runtime_.private_heaps) {
                    (void)limits;
                    snapshot.heaps.push_back(heap);
                }
            }
            if (snapshot.flags & 4U) {
                const auto error = capture_thread_snapshot(memory, snapshot.threads);
                if (error) {
                    last_error_ = error;
                    arg.return_to(state, UINT64_MAX);
                    return std::nullopt;
                }
            }
            const auto argv = memory.load(GuestAddress{runtime_.wargv_cell}, x86_ ? 32 : 64);
            const auto name = memory.load(GuestAddress{argv}, x86_ ? 32 : 64);
            if (name)
                snapshot.executable = read_utf16(memory, GuestAddress{name});
            const auto slash = snapshot.executable.find_last_of(u"\\/");
            if (slash != snapshot.executable.npos)
                snapshot.executable.erase(0, slash + 1);
            if (snapshot.flags & 2U) {
                const auto error = capture_process_snapshot(memory, snapshot.processes);
                if (error) {
                    last_error_ = error;
                    arg.return_to(state, UINT64_MAX);
                    return std::nullopt;
                }
            }
            // 快照持有建立當下的名稱、位址、大小；後續卸載／載入不改變列舉結果。
            if ((snapshot.flags & 8U) || (x86_ && (snapshot.flags & 16U))) {
                const auto append = [&](const RuntimeImage &image, std::uint32_t references) {
                    if (!image.base || image.private_code)
                        return;
                    auto path = image.path;
                    if (path.empty())
                        path = name ? read_utf16(memory, GuestAddress{name}) : std::u16string{};
                    if (path.find(u':') == path.npos)
                        path = u"C:\\" + path;
                    snapshot.modules.push_back(
                        {image.base, static_cast<std::uint32_t>(image.size), references, std::move(path)});
                };
                append(runtime_.image, UINT32_MAX);
                for (const auto base : runtime_.module_order) {
                    const auto found = runtime_.loaded_modules.find(base);
                    if (found != runtime_.loaded_modules.end())
                        append(found->second.image, found->second.pinned ? UINT32_MAX : found->second.references);
                }
                for (const auto &[base, image] : runtime_.builtin_images) {
                    (void)base;
                    append(image, UINT32_MAX);
                }
            }
            result = runtime_.allocate_wait_handle();
            runtime_.process_snapshots.emplace(result, std::move(snapshot));
        }
    } else if (symbol.starts_with("Heap32List")) {
        // HEAPLIST32：dwSize、th32ProcessID、th32HeapID、dwFlags（預設堆積為 HF32_DEFAULT）。
        const auto found = runtime_.process_snapshots.find(arg(0));
        const unsigned size = x86_ ? 16U : 32U, unit = x86_ ? 4U : 8U;
        if (found == runtime_.process_snapshots.end())
            fail(6);
        else if (!arg(1))
            fail(87);
        else if (memory.load(GuestAddress{arg(1)}, x86_ ? 32 : 64) < size)
            fail(24);
        else {
            auto &snapshot = found->second;
            if (symbol == "Heap32ListFirst")
                snapshot.heap_cursor = 0;
            if (snapshot.heap_cursor >= snapshot.heaps.size())
                fail(18);
            else {
                const auto heap = snapshot.heaps[snapshot.heap_cursor];
                memory.store(GuestAddress{arg(1) + unit}, 32, process_id());
                memory.store(GuestAddress{arg(1) + 2 * unit}, x86_ ? 32 : 64, heap);
                memory.store(GuestAddress{arg(1) + 3 * unit}, 32, heap == process_heap ? 1U : 0U);
                ++snapshot.heap_cursor;
                result = 1;
            }
        }
    } else if (symbol.starts_with("Module32")) {
        const auto found = runtime_.process_snapshots.find(arg(0));
        if (found == runtime_.process_snapshots.end())
            fail(6);
        else if (!arg(1))
            fail(87);
        else {
            const bool wide = symbol.back() == 'W';
            const auto required = wide ? (x86_ ? 1064U : 1080U) : (x86_ ? 548U : 568U);
            if (memory.load(GuestAddress{arg(1)}, 32) < required)
                fail(24);
            else {
                auto &snapshot = found->second;
                if (symbol.find("First") != symbol.npos)
                    snapshot.module_cursor = 0;
                if (snapshot.module_cursor >= snapshot.modules.size())
                    fail(18);
                else {
                    const auto &module = snapshot.modules[snapshot.module_cursor];
                    auto basename = module.path;
                    const auto slash = basename.find_last_of(u"\\/");
                    if (slash != basename.npos)
                        basename.erase(0, slash + 1);
                    std::vector<std::uint8_t> bytes(required);
                    const auto put = [&](unsigned at, std::uint64_t value, unsigned count) {
                        for (unsigned n = 0; n < count; ++n)
                            bytes[at + n] = static_cast<std::uint8_t>(value >> (8 * n));
                    };
                    const auto text = [&](unsigned at, std::u16string_view value, unsigned capacity) {
                        if (wide) {
                            const auto encoded = utf16_bytes(value.substr(0, capacity - 1));
                            std::copy(encoded.begin(), encoded.end(), bytes.begin() + at);
                        } else {
                            const auto encoded = utf16_to_utf8(value);
                            std::copy_n(encoded.begin(), std::min<std::size_t>(capacity - 1, encoded.size()),
                                        bytes.begin() + at);
                        }
                    };
                    put(0, required, 4);
                    put(4, 1, 4);
                    put(8, process_id(), 4);
                    put(12, module.references, 4);
                    put(16, module.references, 4);
                    put(x86_ ? 20 : 24, module.base, x86_ ? 4 : 8);
                    put(x86_ ? 24 : 32, module.size, 4);
                    put(x86_ ? 28 : 40, module.base, x86_ ? 4 : 8);
                    text(x86_ ? 32 : 48, basename, 256);
                    text(wide ? (x86_ ? 544 : 560) : (x86_ ? 288 : 304), module.path, 260);
                    memory.write(GuestAddress{arg(1)}, bytes);
                    ++snapshot.module_cursor;
                    result = 1;
                }
            }
        }
    } else if (symbol.starts_with("Process32") || symbol.starts_with("Thread32")) {
        const auto found = runtime_.process_snapshots.find(arg(0));
        if (found == runtime_.process_snapshots.end())
            fail(6);
        else if (!arg(1))
            fail(87);
        else {
            const bool thread = symbol.starts_with("Thread32"), first = symbol.find("First") != symbol.npos,
                       wide = symbol.back() == 'W';
            const auto required = thread ? 28U : wide ? (x86_ ? 556U : 568U) : (x86_ ? 296U : 304U);
            const auto capacity = memory.load(GuestAddress{arg(1)}, 32);
            auto &snapshot = found->second;
            auto &cursor = thread ? snapshot.thread_cursor : snapshot.process_cursor;
            if (capacity < required)
                fail(24);
            else {
                if (first)
                    cursor = 0;
                if (!(snapshot.flags & (thread ? 4U : 2U)) ||
                    cursor >= (thread ? snapshot.threads.size() : snapshot.processes.size()))
                    fail(18);
                else {
                    memory.write(GuestAddress{arg(1)}, std::vector<std::uint8_t>(required));
                    memory.store(GuestAddress{arg(1)}, 32, required);
                    if (thread) {
                        const auto &entry = snapshot.threads[cursor];
                        memory.store(GuestAddress{arg(1) + 8}, 32, entry.id);
                        memory.store(GuestAddress{arg(1) + 12}, 32, entry.owner);
                        memory.store(GuestAddress{arg(1) + 16}, 32, entry.priority);
                    } else {
                        const auto &process = snapshot.processes[cursor];
                        memory.store(GuestAddress{arg(1) + 8}, 32, process.id);
                        memory.store(GuestAddress{arg(1) + (x86_ ? 20U : 28U)}, 32, process.threads);
                        memory.store(GuestAddress{arg(1) + (x86_ ? 24U : 32U)}, 32, process.parent);
                        memory.store(GuestAddress{arg(1) + (x86_ ? 28U : 36U)}, 32, process.priority);
                        if (wide)
                            memory.write(GuestAddress{arg(1) + (x86_ ? 36U : 44U)},
                                         utf16_bytes(process.executable.substr(0, 259)));
                        else {
                            auto name = utf16_to_utf8(process.executable);
                            name.resize(std::min<std::size_t>(259, name.size()));
                            memory.write(GuestAddress{arg(1) + (x86_ ? 36U : 44U)},
                                         std::span(reinterpret_cast<const std::uint8_t *>(name.data()), name.size()));
                        }
                    }
                    ++cursor;
                    result = 1;
                }
            }
        }
    } else if (symbol.find("CriticalSection") != symbol.npos) {
        const auto address = arg(0);
        if(address==peb_base_.value+0x800){
            if(symbol=="EnterCriticalSection" || symbol=="TryEnterCriticalSection"){
                if(runtime_.loader_owner && runtime_.loader_owner!=threads_.current){
                    if(symbol=="TryEnterCriticalSection"){arg.return_to(state,0);return {};}
                    (void)await_loader(state,memory);return {};
                }
                if(runtime_.loader_depth==UINT32_MAX)throw HostCallFault("loader lock 遞迴深度溢位");
                runtime_.loader_owner=threads_.current;++runtime_.loader_depth;result=1;
            }else if(symbol=="LeaveCriticalSection")release_loader_notification();
            else if(symbol=="SetCriticalSectionSpinCount"){
                const auto at=GuestAddress{address+(x86_?20:32)};result=memory.load(at,x86_?32:64);memory.store(at,x86_?32:64,u32(1));
            }else throw HostCallFault("不可重建或刪除程序的 loader lock");
            publish_loader_lock(memory,peb_base_.value,x86_,thread_identifier(runtime_.loader_owner),runtime_.loader_depth);
            arg.return_to(state,result);return {};
        }
        memory.check(GuestAddress{address}, x86_ ? 24 : 40, Access::Write);
        if (symbol.starts_with("Initialize")) {
            // 與 RtlInitializeCriticalSectionEx 相同只拒絕保留旗標位元（RTL_CRITICAL_SECTION_FLAG_RESERVED）；
            // 低 24 位元不使用（curl 的 Curl_mutex_init 傳 1），NO_DEBUG_INFO／DYNAMIC_SPIN／STATIC_INIT／
            // RESOURCE_TYPE／FORCE_DEBUG_INFO 皆合法。
            if (symbol == "InitializeCriticalSectionEx" && (u32(2) & 0xe0000000U))
                fail(87);
            else {
                CriticalSection section;section.guest = guest_critical_enabled();
                section.spin = symbol == "InitializeCriticalSection" ? 0 : u32(1);
                memory.write(GuestAddress{address}, std::vector<std::uint8_t>(x86_ ? 24 : 40));
                // 現代 Windows 以指標寬度的 -1 表示已初始化但沒有 DebugInfo；
                // NULL 保留給未初始化／刪除狀態。客體可直接檢查此 ABI 欄位。
                memory.store(GuestAddress{address}, x86_ ? 32 : 64, UINT64_MAX);
                memory.store(GuestAddress{address + (x86_ ? 4 : 8)}, 32, UINT32_MAX);
                memory.store(GuestAddress{address + (x86_ ? 20 : 32)}, x86_ ? 32 : 64, section.spin);
                if (symbol == "InitializeCriticalSectionEx" && (u32(2) & 0x10000000U)) {
                    section.debug = allocate_heap(memory, x86_ ? 32 : 48);
                    if (!section.debug) {
                        fail(8);
                        arg.return_to(state, result);
                        return std::nullopt;
                    }
                    memory.store(GuestAddress{section.debug + (x86_ ? 4U : 8U)}, x86_ ? 32 : 64, address);
                    const auto list = section.debug + (x86_ ? 8U : 16U);
                    memory.store(GuestAddress{list}, x86_ ? 32 : 64, list);
                    memory.store(GuestAddress{list + (x86_ ? 4U : 8U)}, x86_ ? 32 : 64, list);
                    memory.store(GuestAddress{address}, x86_ ? 32 : 64, section.debug);
                }
                runtime_.critical_sections[address] = section;
                result = 1;
            }
        } else {
            const auto found = runtime_.critical_sections.find(address);
            auto adopted = found;
            if (found == runtime_.critical_sections.end()) adopted = adopt_critical(address);
            if (adopted == runtime_.critical_sections.end() && symbol == "DeleteCriticalSection") {
                // RtlDeleteCriticalSection 對全零（未初始化或已刪除）的物件沒有 DebugInfo／LockSemaphore 可釋放，
                // 只把結構清零；只有含有效狀態卻未登錄的物件才視為損毀。
                const std::uint8_t width = x86_ ? 32 : 64;
                const auto debug = memory.load(GuestAddress{address}, width);
                const auto semaphore = memory.load(GuestAddress{address + (x86_ ? 16 : 24)}, width);
                if ((debug && debug != (x86_ ? UINT32_MAX : UINT64_MAX)) || semaphore)
                    throw HostCallFault("未初始化的 critical section");
                memory.write(GuestAddress{address}, std::vector<std::uint8_t>(x86_ ? 24 : 40));
                arg.return_to(state, 0);
                return std::nullopt;
            }
            if (adopted == runtime_.critical_sections.end()) {
                // 附上物件位址與呼叫端返回位址，供對照模組映像定位。
                std::uint64_t caller = 0;
                try {caller = memory.load(GuestAddress{state.reg(Gpr::Rsp)}, x86_ ? 32 : 64);} catch (const MemoryFault &) {}
                char detail[96];
                std::snprintf(detail, sizeof(detail), "（%.*s object=0x%llx caller=0x%llx）", static_cast<int>(symbol.size()), symbol.data(),
                              static_cast<unsigned long long>(address), static_cast<unsigned long long>(caller));
                throw HostCallFault(std::string("未初始化的 critical section") + detail);
            }
            auto &section = adopted->second;
            if (symbol == "SetCriticalSectionSpinCount") {
                result = section.spin;
                section.spin = u32(1);
                memory.store(GuestAddress{address + (x86_ ? 20 : 32)}, x86_ ? 32 : 64, section.spin);
            } else if (symbol == "DeleteCriticalSection") {
                const bool waiting=any_live_thread([&](const auto& entry){
                    const auto& thread=entry.second;const auto& wait=thread.wait;
                    if(thread.status!=ThreadStatus::Waiting)return false;
                    if(wait.kind==ThreadWaitKind::Critical || wait.kind==ThreadWaitKind::CriticalRetry || (wait.kind==ThreadWaitKind::CrtLockRetry && wait.critical))
                        return !wait.handles.empty() && wait.handles[0]==address;
                    return wait.kind==ThreadWaitKind::Condition && wait.critical && wait.handles.size()>1 && wait.handles[1]==address;
                });
                // 舊 runtime 的物件解構可能仍持有自己的鎖。沒有其他參與者時實際
                // 回收資源；其他執行緒持有或仍在等待的未定義用法保留明確診斷。
                // 仍有等待者時 Windows 照樣刪除（RtlDeleteCriticalSection 只釋放除錯資訊並重設欄位，不檢查等待者）：條件變數的等待者醒來後
                // 對重設過的區段重新進入即可取得；收工時先刪鎖、工作執行緒仍停在 SleepConditionVariableCS 的程式（Detroit: Become Human
                // 著色器編譯結束時）不應被中止。其他執行緒「持有」中的刪除仍保留明確診斷。X64ARM_TRACE_CRITICAL_DELETE=1 記錄這類刪除。
                // 其他執行緒「持有」中的刪除同樣照做（Windows 不驗證擁有者；原擁有者之後的 Leave 走未持有的寬容路徑），
                // X64ARM_STRICT_CRITICAL_SECTION=1 恢復當成致命錯誤。
                const bool foreign=critical_held(memory,address,section) && !critical_owned_by(memory,address,section,threads_.current);
                if(foreign){static const bool strict=[] {const auto* value=std::getenv("X64ARM_STRICT_CRITICAL_SECTION");return value && std::string_view(value)=="1";}();
                    if(strict)throw HostCallFault("不可刪除其他執行緒持有中的 critical section");}
                if(waiting || foreign){static const bool trace_delete=std::getenv("X64ARM_TRACE_CRITICAL_DELETE")!=nullptr;
                    if(trace_delete)std::fprintf(stderr,"[critical_delete] address=0x%llx thread=%llu waiters=%d foreign_owner=%d\n",static_cast<unsigned long long>(address),static_cast<unsigned long long>(threads_.current),waiting?1:0,foreign?1:0);}
                if (section.debug)
                    (void)free_heap(memory, section.debug, state);
                memory.store(GuestAddress{address},x86_ ? 32 : 64,0);
                memory.store(GuestAddress{address+(x86_ ? 4 : 8)},32,UINT32_MAX);
                memory.store(GuestAddress{address+(x86_ ? 8 : 12)},32,0);
                memory.store(GuestAddress{address+(x86_ ? 12 : 16)},x86_ ? 32 : 64,0);
                memory.store(GuestAddress{address+(x86_ ? 16 : 24)},x86_ ? 32 : 64,0);
                // 有等待者時保留宿主端紀錄（等待解析以位址查表），客體欄位已重設；之後再初始化同一位址會沿用這筆紀錄。
                if(waiting || foreign){section.debug=0;section.owner=0;section.recursion=0;}else runtime_.critical_sections.erase(adopted);
            } else {
                detail::srw_retry_attempted(x86_ ? state.fs_base : state.gs_base, address); // 不交接喚醒的被喚醒者已重新嘗試或釋放
                if (symbol == "LeaveCriticalSection") {
                    if (!critical_owned_by(memory, address, section, threads_.current) || !critical_recursion(memory, address, section)) {
                        // 附上字組、擁有者、遞迴次數與目前執行緒，區分他人持有、未持有與擁有者欄位不一致。
                        char detail[160];
                        std::snprintf(detail, sizeof(detail), "（object=0x%llx word=0x%x owner=0x%llx recursion=%u current=0x%x）",
                                      static_cast<unsigned long long>(address),
                                      static_cast<unsigned>(memory.load(GuestAddress{address + (x86_ ? 4 : 8)}, 32)),
                                      static_cast<unsigned long long>(memory.load(GuestAddress{address + (x86_ ? 12 : 16)}, x86_ ? 32 : 64)),
                                      static_cast<unsigned>(memory.load(GuestAddress{address + (x86_ ? 8 : 12)}, 32)),
                                      static_cast<unsigned>(thread_identifier(threads_.current)));
                        // Windows 的 RtlLeaveCriticalSection 不驗證擁有者：未持有時只把 RecursionCount 減一後返回，不釋放鎖、不喚醒等待者，
                        // 程序照常執行（屬程式的未定義用法，但常見於錯誤處理路徑，例如 Steam 用戶端程式庫）。這裡比照處理：
                        // 不改動鎖字組與擁有者、不喚醒，只記錄一次診斷；X64ARM_STRICT_CRITICAL_SECTION=1 恢復當成致命錯誤。
                        static const bool strict=[] {const auto* value=std::getenv("X64ARM_STRICT_CRITICAL_SECTION");return value && std::string_view(value)=="1";}();
                        if(strict)throw HostCallFault(std::string("執行緒未持有 critical section") + detail);
                        static std::atomic<bool> noted{false};
                        if(!noted.exchange(true,std::memory_order_relaxed))runtime_.module_events.push_back(std::string("critical_section_note=離開未持有的 critical section")+detail);
                        arg.return_to(state, 0);
                        return std::nullopt;
                    }
                    if (critical_release(memory, address, section)) {
                        resolve_thread_waits(memory,ThreadWakeScope::Critical,address);
                        critical_settle_waiters(memory, address, section);
                    }
                } else if (critical_acquire(memory, address, section, threads_.current, symbol == "EnterCriticalSection"))
                    result = 1;
                else if (symbol == "TryEnterCriticalSection")
                    result = 0;
                else {
                    auto &thread = threads_.items.at(threads_.current);
                    thread.status = ThreadStatus::Waiting;
                    thread.wait = {};
                    thread.wait.kind = critical_retry_waits() ? ThreadWaitKind::CriticalRetry : ThreadWaitKind::Critical;
                    thread.wait.handles = {address};
                    thread.wait.order = critical_retry_waits() ? ++object_wait_order_ : object_wait_entry_order(thread, state);
                    trace_critical_wait_begin(threads_.current,state,memory,address);
                    refresh_lock_inheritance(memory);
                    schedule(state, memory);
                    return std::nullopt;
                }
            }
        }
    } else if (symbol == "CreateThread" || symbol == "_beginthreadex" || symbol == "_beginthread" || symbol == "CreateRemoteThread" ||
               symbol == "CreateRemoteThreadEx") {
        const bool remote = symbol.starts_with("CreateRemoteThread"), extended = symbol == "CreateRemoteThreadEx";
        const unsigned shift = remote ? 1 : 0, id_argument = extended ? 7 : 5 + shift;
        const bool basic=symbol=="_beginthread", crt=basic || symbol=="_beginthreadex";
        const auto flags_value=basic?0U:u32(4+shift);
        const auto entry=arg(basic?0:2+shift);
        const auto parameter=arg(basic?2:3+shift);
        const auto id_output=basic?0:arg(id_argument);
        const auto failure=basic?(x86_?std::uint64_t{UINT32_MAX}:UINT64_MAX):0;
        if(crt && !entry){
            memory.store(GuestAddress{runtime_.errno_cell},32,22);
            if(const auto handler=current_invalid_parameter_handler()){
                start_callbacks(state,memory,{{handler,{0,0,0,0,0}}},Continuation::Return,failure);
                return std::nullopt;
            }
            report_crt_fast_fail(state,memory,symbol);
            return 0xc0000409U;
        }
        // dwStackSize：帶 STACK_SIZE_PARAM_IS_A_RESERVATION（0x10000）時是保留大小；否則只是初始提交大小，
        // 保留大小取執行檔標頭的 SizeOfStackReserve，提交大小超過它時保留大小向上取整到 1 MiB（Windows 行為）。
        // 原本一律當成保留大小，程式以小的提交值建立執行緒後在函式序言的堆疊探測就溢位。
        const auto stack_parameter = crt?u32(1):arg(1+shift);
        const auto requested = thread_stack_reservation(stack_parameter, (flags_value & 0x10000U) != 0);
        if (remote && !process_handle_pid(arg(0), 0x43a))
            fail(process_object_type(arg(0)) == u"Process" ? 5U : 6U);
        else if (extended && arg(6))
            fail(50);
        // dwCreationFlags 只有 CREATE_SUSPENDED（0x4）與 STACK_SIZE_PARAM_IS_A_RESERVATION（0x10000）有作用，其他位元與 Windows 相同直接忽略、
        // 不回 ERROR_INVALID_PARAMETER：有遊戲經 CRT _beginthreadex 傳 0x40，原本建立失敗，主執行緒一直等這條執行緒（伊蘇 VIII 開窗後卡住）。
        else if (stack_parameter > 8U * 1024 * 1024)
            fail(87);
        else {
            try {
                const auto security = synchronization_descriptor(memory,basic?0:arg(shift));
                if (id_output)
                    memory.check(GuestAddress{id_output}, 4, Access::Write);
                GuestThreadBootstrap bootstrap;bootstrap.security_descriptor=security.bytes;bootstrap.inherit=security.inherit;
                if(remote && !current_process_handle(arg(0))){
                    RemoteThreadOutputs outputs;outputs.arguments=service.arguments;outputs.identifier=id_output;outputs.suspended=(flags_value&4U)!=0;
                    const auto error=begin_remote_thread_creation(memory,arg(0),0x43a,entry,parameter,requested,bootstrap,std::move(outputs));
                    if(error)fail(error);
                    else {schedule(state,memory);return std::nullopt;}
                }else{
                    // Win32 起始位址的執行權限留給實際啟動時檢查。
                    result=create_guest_thread(state,memory,entry,parameter,requested,flags_value,&bootstrap);
                    if(result){
                        const auto id=thread_id(result);
                        auto& child=threads_.items.at(id);
                        if(basic)child.crt_detached_handle=result;
                        if(service.family=="ucrtbase.dll"){
                            if(const auto* image=module_image(entry,true)){
                                if(auto mod=runtime_.loaded_modules.find(image->base);mod!=runtime_.loaded_modules.end()){
                                    ++mod->second.references;
                                    child.crt_entry_module=image->base;
                                }
                            }
                        }
                        if(id_output)memory.store(GuestAddress{id_output},32,thread_identifier(id));
                    }
                }
            } catch (const SecurityDescriptorError &error) {
                fail(error.code);
            } catch (const MemoryFault &) {
                fail(87);
            } catch (const std::bad_alloc &) {
                fail(8);
            }
        }
        if(crt && !result){
            crt_os_error::store(memory,runtime_.errno_cell,last_error_);
            result=failure;
        }
    } else if (symbol == "TerminateThread") {
        const auto id = thread_id(arg(0));
        if (!id)
            fail(6);
        else {
            auto &target = threads_.items.at(id);
            result = 1;
            trace_forced_thread_request(state, memory, threads_.current, id, u32(1), "TerminateThread");
            if (detail::prepare_forced_thread_stop(target, u32(1), GuestAddress{callback_return_.value + 0xa0})) {
                notify_concurrency_changed();
                threads_.yield = true;
                if (id == threads_.current) {
                    state.rip = target.context.rip;
                    return force_finish_thread(state, memory);
                }
            }
        }
    } else if (symbol == "_endthread")
        return exit_thread(state,memory,0,true);
    else if (symbol == "ExitThread" || symbol == "_endthreadex")
        return exit_thread(state,memory,u32(0),symbol=="_endthreadex");
    else if (symbol == "SetThreadIdealProcessor") {
        const auto id = thread_id(arg(0));
        // 參數與回傳值是客體可見處理器編號；理想處理器以 vCPU 槽位保存（見 visible_processors.hpp）。
        const auto processor = u32(1), query = x86_ ? 32U : 64U;
        const auto visible = visible_processors(runtime_.processor_count, x86_);
        if (!id) {
            fail(6);
            result = UINT32_MAX;
        } else if (processor != query && processor >= visible.count()) {
            fail(87);
            result = UINT32_MAX;
        } else {
            auto &thread = threads_.items.at(id);
            result = visible.number(thread.ideal_processor);
            if (processor != query) {
                const auto slot = visible.slot(processor);
                thread.ideal_processor = slot;
                if (id == threads_.current && (thread.affinity & (UINT64_C(1) << slot)))
                    state.processor_id = slot;
            }
        }
    } else if (symbol == "GetThreadIdealProcessorEx" || symbol == "SetThreadIdealProcessorEx") {
        // PROCESSOR_NUMBER{WORD Group;BYTE Number;BYTE Reserved}；引擎只有單一處理器群組。
        const bool setting = symbol == "SetThreadIdealProcessorEx";
        const auto id = thread_id(arg(0));
        const auto visible = visible_processors(runtime_.processor_count, x86_);
        const auto write_number = [&](std::uint64_t address, std::uint32_t slot) {
            memory.store(GuestAddress{address}, 32, (visible.number(slot) & 255U) << 16);
        };
        if (!id)
            fail(6);
        else if (!setting && !arg(1))
            fail(87);
        else {
            auto &thread = threads_.items.at(id);
            bool valid = true;
            if (setting && arg(1)) {
                const auto group = memory.load(GuestAddress{arg(1)}, 16);
                const auto number = static_cast<std::uint32_t>(memory.load(GuestAddress{arg(1) + 2}, 8));
                if (group || number >= visible.count())
                    valid = false;
                else if (arg(2))
                    write_number(arg(2), thread.ideal_processor);
                if (valid) {
                    const auto slot = visible.slot(number);
                    thread.ideal_processor = slot;
                    if (id == threads_.current && (thread.affinity & (UINT64_C(1) << slot)))
                        state.processor_id = slot;
                }
            } else
                write_number(setting ? arg(2) : arg(1), thread.ideal_processor);
            if (!valid)
                fail(87);
            else
                result = 1;
        }
    } else if (symbol == "SetThreadAffinityMask") {
        // 遮罩是客體可見處理器；執行緒親和性以 vCPU 槽位保存（可見處理器 b 摺疊到槽位 b／T）。
        const auto id = thread_id(arg(0));
        const auto visible = visible_processors(runtime_.processor_count, x86_);
        const auto mask = visible.expand(runtime_.process_affinity);
        if (!id)
            fail(6);
        else if (!arg(1) || (arg(1) & ~mask))
            fail(87);
        else {
            auto &thread = threads_.items.at(id);
            const auto slots = visible.fold(arg(1));
            result = visible.expand(thread.affinity & runtime_.process_affinity);
            thread.affinity = slots;
            if (id == threads_.current && !(slots & (UINT64_C(1) << state.processor_id)))
                state.processor_id = static_cast<std::uint32_t>(std::countr_zero(slots));
        }
    } else if (symbol == "SetThreadStackGuarantee" || symbol == "_resetstkoflw") {
        const bool reset=symbol=="_resetstkoflw";
        try{
            if(!reset){memory.check(GuestAddress{arg(0)},4,Access::Read);memory.check(GuestAddress{arg(0)},4,Access::Write);}
            const auto requested=reset?0U:static_cast<std::uint32_t>(memory.load(GuestAddress{arg(0)},32));std::uint32_t previous{};
            const auto error=configure_stack_guarantee(state,memory,requested,reset,previous);
            if(error){if(!reset)fail(error);}else{if(!reset)memory.store(GuestAddress{arg(0)},32,previous);result=1;}
        }catch(const MemoryFault&){if(!reset)fail(998);}catch(const std::bad_alloc&){if(!reset)fail(8);}
    } else if (symbol == "GetCurrentThreadStackLimits") {
        const auto teb = x86_ ? state.fs_base : state.gs_base;
        const std::uint8_t width = x86_ ? 32 : 64;
        const unsigned unit = width / 8;
        const auto low = memory.load(GuestAddress{teb + 2 * unit}, width),
                   high = memory.load(GuestAddress{teb + unit}, width);
        memory.check(GuestAddress{arg(0)}, unit, Access::Write);
        memory.check(GuestAddress{arg(1)}, unit, Access::Write);
        memory.store(GuestAddress{arg(0)}, width, low);
        memory.store(GuestAddress{arg(1)}, width, high);
    } else if (symbol == "GetCurrentThreadId")
        result = thread_identifier(threads_.current);
    else if (symbol == "SignalObjectAndWait") {
        const auto signal = runtime_.wait_objects.find(arg(0)), waited = runtime_.wait_objects.find(arg(1));
        const auto id = thread_id(arg(1));
        const bool valid_wait = waited != runtime_.wait_objects.end() || id || process_signaled(arg(1)).has_value() ||
                                file_io_signaled(arg(1)).has_value() || registry_key_signaled(arg(1)).has_value();
        if (signal == runtime_.wait_objects.end() || signal->second.kind == WaitObject::Kind::Timer || !valid_wait) {
            last_error_ = 6;
            result = UINT32_MAX;
        } else if (!(signal->second.access & (signal->second.kind == WaitObject::Kind::Mutex ? 1U : 2U)) ||
                   (waited != runtime_.wait_objects.end() && !(waited->second.access & 0x100000)) ||
                   ((id || process_object_type(arg(1))==u"Thread") && !(thread_access(arg(1)) & 0x100000))) {
            last_error_ = 5;
            result = UINT32_MAX;
        } else {
            auto &object = runtime_.wait_state(signal->second);
            std::uint32_t error = 0;
            if (object.kind == WaitObject::Kind::Mutex) {
                auto &mutex = runtime_.mutex_objects.at(object.mutex);
                if (mutex.shared) {
                    SharedEventLock lock(mutex.shared->lock_descriptor());
                    error = mutex.shared->release_locked(threads_.current);
                } else if (mutex.owner != threads_.current || !mutex.recursion)
                    error = 288;
                else if (!--mutex.recursion)
                    mutex.owner = 0;
            } else if (object.kind == WaitObject::Kind::Semaphore) {
                error = object.release_semaphore(1);
            } else
                object.set_signal(true);
            if (error) {
                last_error_ = error;
                result = UINT32_MAX;
            } else {
                current.status = ThreadStatus::Waiting;
                current.wait = {};
                current.wait.handles = {arg(1)};
                current.wait.order=++object_wait_order_;
                current.wait.alertable = u32(3) != 0;
                current.wait.deadline = native_deadline(
                    u32(2) == UINT32_MAX ? UINT64_MAX : runtime_.clock_ticks + std::uint64_t{u32(2)} * 10000);
                current.wait.native_alert = current.wait.alertable && native_wait != nullptr; // NtSignalAndWaitForSingleObject 承接
                schedule(state, memory);
                return std::nullopt;
            }
        }
    } else if (symbol == "SwitchToThread" || symbol == "Sleep" || symbol == "SleepEx") {
        const bool sleep = symbol != "SwitchToThread", alertable = symbol == "SleepEx" && u32(1);
        if (sleep && (u32(0) || alertable)) {
            trace_sleep_caller(state,memory,threads_.current,u32(0));
            auto &thread = threads_.items.at(threads_.current);
            thread.status = ThreadStatus::Waiting;
            thread.wait = {};
            thread.wait.kind = ThreadWaitKind::Sleep;
            thread.wait.alertable = alertable;
            // NtDelayExecution 的可警示延遲：協程標記執行緒後直接呼叫 SleepEx，頂層框架是它的 NestedResult（APC 常式疊上的框架不是）。
            const auto alert_mark = native_alertable_waits_.find(threads_.current);
            thread.wait.native_alert = alertable && alert_mark != native_alertable_waits_.end() && runtime_.callbacks.size() == alert_mark->second &&
                runtime_.callbacks.back().continuation == Continuation::NestedResult;
            auto delay=std::uint64_t{u32(0)}*10000;
            // 明確忽略高解析度要求時採用 15.625 ms 粗粒度；保留 timeBeginPeriod 的原請求，解除時恢復。
            if((runtime_.process_power_control&runtime_.process_power_state&4U) && delay)delay=(delay+156249)/156250*156250;
            thread.wait.deadline =u32(0)==UINT32_MAX?UINT64_MAX:runtime_.clock_ticks+delay;
            schedule(state, memory);
            return std::nullopt;
        }
        if (!sleep)
            result = any_live_thread([&](const auto &entry) {
                                     return entry.first != threads_.current &&
                                            entry.second.status == ThreadStatus::Runnable && !entry.second.suspended;
                                 })
                         ? 1U
                         : 0U;
        threads_.yield = true;
    } else if (symbol.starts_with("WaitFor")) {
        const bool multiple = symbol.find("Multiple") != std::string_view::npos;
        const auto count = multiple ? u32(0) : 1U, timeout = u32(multiple ? 3 : 1);
        ThreadWait wait;
        wait.all = multiple && u32(2);
        wait.alertable = symbol.ends_with("Ex") && u32(multiple ? 4 : 2);
        wait.deadline =
            native_deadline(timeout == UINT32_MAX ? UINT64_MAX : runtime_.clock_ticks + std::uint64_t{timeout} * 10000);
        wait.native_alert = wait.alertable && native_wait != nullptr; // NtWaitForSingleObject／NtWaitForMultipleObjects 承接
        if (!count || count > 64) {
            last_error_ = 87;
            result = UINT32_MAX;
        } else {
            for (unsigned i = 0; i < count; ++i)
                wait.handles.push_back(
                    multiple ? memory.load(GuestAddress{arg(1) + i * (x86_ ? 4U : 8U)}, x86_ ? 32 : 64) : arg(0));
            bool valid = true;
            for (std::size_t i = 0; i < wait.handles.size(); ++i)
                if ((!runtime_.wait_objects.contains(wait.handles[i]) && !thread_id(wait.handles[i]) &&
                     !process_signaled(wait.handles[i]).has_value() &&
                     !file_io_signaled(wait.handles[i]).has_value() && !registry_key_signaled(wait.handles[i]).has_value()) ||
                    ((!native_wait || wait.all) && std::find(wait.handles.begin(), wait.handles.begin() + static_cast<std::ptrdiff_t>(i),
                              wait.handles[i]) != wait.handles.begin() + static_cast<std::ptrdiff_t>(i)))
                    valid = false;
            if (!valid) {
                last_error_ = 6;
                result = UINT32_MAX;
            } else if (std::any_of(wait.handles.begin(), wait.handles.end(), [&](auto handle) {
                           const auto object = runtime_.wait_objects.find(handle);
                           return (object != runtime_.wait_objects.end() && !(object->second.access & 0x100000)) ||
                                  ((thread_id(handle) || process_object_type(handle)==u"Thread") && !(thread_access(handle) & 0x100000));
                       })) {
                last_error_ = 5;
                result = UINT32_MAX;
            } else {
                auto &thread = threads_.items.at(threads_.current);
                wait.order=object_wait_entry_order(thread,state);
                for(const auto handle:wait.handles)trace_event_operation('B',handle,threads_.current,memory.load(GuestAddress{state.reg(Gpr::Rsp)},x86_?32:64));
                thread.wait = std::move(wait);
                thread.status = ThreadStatus::Waiting;
                schedule(state, memory);
                return std::nullopt;
            }
        }
    } else if (symbol == "SetWaitableTimer" || symbol == "SetWaitableTimerEx" || symbol == "CancelWaitableTimer") {
        const auto found = runtime_.wait_objects.find(arg(0));
        if (found == runtime_.wait_objects.end() || found->second.kind != WaitObject::Kind::Timer)
            fail(6);
        else if (!(found->second.access & 2U))
            fail(5);
        else if (symbol == "CancelWaitableTimer") {
            runtime_.wait_state(found->second).active = false;
            runtime_.wait_state(found->second).absolute_due=0;
            cancel_waitable_timer_apcs(found->second.identity);
            result = 1;
        } else if (std::bit_cast<std::int32_t>(u32(2)) < 0)
            fail(87);
        else {
            std::u16string reason;const auto error=symbol=="SetWaitableTimerEx"?read_power_reason(memory,arg(5),reason):0U;
            if(error){fail(error);arg.return_to(state,0);return std::nullopt;}
            if(arg(3) && !handles(GuestAddress{arg(3)}))memory.check(GuestAddress{arg(3)},1,Access::Execute);
            const auto due = memory.load(GuestAddress{arg(1)}, 64);
            auto &timer = runtime_.wait_state(found->second);
            cancel_waitable_timer_apcs(found->second.identity);
            timer.absolute_due=due>>63?0:due;
            const auto interval=~due+1;
            timer.timer_nominal_due=due>>63?(interval>UINT64_MAX-runtime_.clock_ticks?UINT64_MAX:runtime_.clock_ticks+interval):runtime_.system_deadline(due);
            timer.timer_tolerance=symbol=="SetWaitableTimerEx"?u32(6):0;timer.due=coalesce_waitable_timer(timer);
            timer.timer_owner=arg(3)?threads_.current:0;timer.timer_routine=arg(3);timer.timer_argument=arg(4);timer.timer_reason=std::move(reason);
            timer.period = std::uint64_t{u32(2)} * 10000;
            timer.active = true;
            timer.count = 0;
            result = 1;
            if(symbol=="SetWaitableTimer" && arg(5))last_error_=50; // 仍設置 timer，但此後端不支援宿主睡眠喚醒。
        }
    } else {
        const auto id = thread_id(arg(0));
        if (!id) {
            fail(6);
            if (symbol == "SuspendThread" || symbol == "ResumeThread")
                result = UINT32_MAX;
        } else {
            auto &thread = threads_.items.at(id);
            if (symbol == "GetThreadId")
                result = thread_identifier(id);
            else if (symbol == "GetProcessIdOfThread")
                result = process_id(); // 執行緒 handle 只涵蓋本程序的執行緒。
            else if (symbol == "GetExitCodeThread") {
                memory.store(GuestAddress{arg(1)}, 32, thread.status == ThreadStatus::Exited ? thread.exit_code : 259);
                result = 1;
            } else
                throw HostCallFault("未知的執行緒服務");
        }
    }
    arg.return_to(state, result);
    return std::nullopt;
}
} // namespace x64arm
namespace x64arm::detail {
// I/O 完成、通知送出前對每條執行緒呼叫一次。I/O 常由專用執行緒代為執行，送出請求的執行緒此時多半還在走送出後的收尾
//（登記指標、計數）；多核 Windows 上它不會因為完成通知喚醒別人而停下。vCPU 較少時，被喚醒者會換下優先序最低的它，完成回呼
// 便看到還沒登記好的狀態。因此執行中的執行緒短暫保住 vCPU，已被擠下的在下一次派送優先返回。
void keep_request_thread(GuestThread& thread,std::uint64_t now) {
    if(thread.status!=ThreadStatus::Runnable || thread.suspended || !thread.last_dispatch_ticks)return;
    if(thread.interrupted())thread.io_return_ticks=now;
    else if(!thread.wake_pending)thread.slot_hold_until=std::max(thread.slot_hold_until,now+slot_hold_ticks());
}
}
