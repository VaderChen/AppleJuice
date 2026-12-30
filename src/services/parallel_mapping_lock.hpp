#pragma once
#include "x64arm/host_yield.hpp"
#include <array>
#include <atomic>
#include <bit>
#include <cstdlib>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <mutex>
#include <shared_mutex>
#include <utility>
#include <thread>
#if defined(__APPLE__)
#include <time.h>
#include <pthread.h>
#if defined(__APPLE__)
#include <mach/mach.h>
#include <mach/thread_switch.h>
#endif
#include <cstdio>
#endif

namespace x64arm::detail {
// worker 服務與協調者本地服務之間的映射鎖（讀多寫少）。讀端只改自己所在讀者槽的計數（獨立快取線），
// 寫端設定寫者旗標後等全部讀者槽歸零。取代 libc++ std::shared_mutex：它的讀鎖也要先取內部 std::mutex，
// 所有 worker 的服務因此排成一列（8 vCPU 的 QPC 熱迴圈取樣，93% 的互斥等待在 lock_shared／unlock_shared）。
// 語義與 std::shared_mutex 相同：同一執行緒可巢狀取讀鎖；寫鎖不可重入，持讀鎖時也不可再取寫鎖。
// 讀寫雙方都以 seq_cst 先公告自己、再檢查對方（Dekker），不可能同時進入。
class ParallelMappingLock {
public:
    // 統計（只在 X64ARM_SERVICE_COUNTS 設定時計時）：寫者取鎖次數、等讀者排空與持鎖時間；讀者遇到寫者的次數、等待時間與讓出次數。
    // 由 dump_service_counts 輸出，用來分辨 worker 服務的讀鎖等待是持鎖時間長還是取鎖次數多造成。
    struct Stats {std::atomic<std::uint64_t> writer_locks{},writer_drain_ns{},writer_hold_ns{},reader_waits{},reader_wait_ns{},reader_yields{},drain_handoffs{},reader_handoffs{};};
    // 依取得點（lock／unlock 的返回位址）分列獨占鎖的次數、排空與持有時間，找出哪個協調者路徑讓 worker 的讀鎖等待隨 vCPU 數上升。
    // 固定 32 格、線性探查；只由持鎖者寫入（寫者互斥），dump 時為非同步取樣。位址以 atos 對回函式。
    // 協調者本地服務以 SiteLabel 標上服務名稱時改依名稱分列（text 為真，address 指向名稱）。
    // blocked／blocked_graphics：一般／圖形範圍的讀者開始等待時，正由這個取得點擋住的次數與等待時間（找出誰擋住繪圖執行緒）。
    struct Site {std::atomic<const void*> address{};std::atomic<std::uint64_t> locks{},drain_ns{},hold_ns{};
        std::atomic<bool> text{};std::atomic<std::uint64_t> blocked{},blocked_ns{},blocked_graphics{},blocked_graphics_ns{};
        // 超過 50 µs 的排空與持有另計：讀者等待由少數特別久的占用主導（依大小加權），平均值看不出來。
        std::atomic<std::uint64_t> drain_long{},drain_long_ns{},hold_long{},hold_long_ns{};};
    static constexpr std::uint64_t long_ns=50000;
    // 讓寫者在排空時等待的讀者，依讀者上鎖前標記的用途（worker 服務的進入點；小數值為固定用途）分列次數、時間與超過 50 µs 者。
    struct Drained {std::atomic<std::uint64_t> what{},count{},ns{},long_count{},long_total{};};
    static std::array<Drained,128>& drained() noexcept {static std::array<Drained,128> value;return value;}
    // 等寫者的讀者依同一標記分列（count／ns＝一般讀者，long_count／long_total＝圖形範圍的讀者）：找出哪些服務值得移出狀態讀者。
    static std::array<Drained,256>& waited_readers() noexcept {static std::array<Drained,256> value;return value;}
    static void note_reader(std::uint64_t what) noexcept {note_=what;}
    // 持讀鎖超過 50 µs 者的牆鐘與 CPU 時間（每 4 次取鎖抽樣一次）：CPU 遠小於牆鐘表示在等系統呼叫或被宿主搶占，相近表示真的在做事。
    struct Held {std::atomic<std::uint64_t> what{},count{},wall_ns{},cpu_ns{};};
    static std::array<Held,128>& held() noexcept {static std::array<Held,128> value;return value;}
    static std::uint64_t thread_cpu_ns() noexcept {
#if defined(__APPLE__)
        return ::clock_gettime_nsec_np(CLOCK_THREAD_CPUTIME_ID);
#else
        return 0;
#endif
    }
    static std::array<Site,96>& sites() noexcept {static std::array<Site,96> value;return value;}
    struct SiteLabel {
        const char* previous;explicit SiteLabel(const char* name) noexcept:previous(label_){if(timing())label_=name;}
        ~SiteLabel(){label_=previous;}
        SiteLabel(const SiteLabel&)=delete;SiteLabel& operator=(const SiteLabel&)=delete;
    };
    static std::array<Site,32>& reader_sites() noexcept {static std::array<Site,32> value;return value;}
    static Stats& stats() noexcept {static Stats value;return value;}
    static bool timing() noexcept {static const bool value=[] {const auto* text=std::getenv("X64ARM_SERVICE_COUNTS");return text && *text;}();return value;}
    void lock_shared() noexcept {
        auto& reader=readers_[slot()];
        // 巢狀讀鎖：外層已讓寫者等待，直接累加，不可再讓步（否則與等待外層釋放的寫者互等）。
        if(depth_++){(graphics_held_?reader.graphics:reader.count).fetch_add(1,std::memory_order_relaxed);return;}
        // 圖形範圍的讀者（見 GraphicsScope）只與完整寫者互斥；一般讀者另外讓狀態寫者（lock_state）。
        graphics_held_=graphics_scope_;
        struct Sample {const bool on=timing();~Sample(){if(on){held_cpu_=++held_tick_&3U?0:thread_cpu_ns();if(held_cpu_)held_since_=std::chrono::steady_clock::now();}}} sample;
        if(sample.on){reader.what.store(note_,std::memory_order_relaxed);if(long_drain_ns())reader.owner.store(reinterpret_cast<std::uintptr_t>(::pthread_self()),std::memory_order_relaxed);}
        auto& count=graphics_held_?reader.graphics:reader.count;
        const auto blocked=[this]() noexcept {
            return writer_.load(std::memory_order_seq_cst) || (!graphics_held_ && state_writer_.load(std::memory_order_seq_cst));};
        enter(count,blocked);
    }
    // 僅在一般映射讀鎖內比對 active 指標時登記。第一次查詢才進入，整次服務看見同一次派送。
    // 此時已有外層讀鎖，不可再等完整／狀態寫者（它正在等外層釋放）。只等不排空外層的派送寫者。
    class DispatchRead {
    public:
        explicit DispatchRead(ParallelMappingLock& lock) noexcept:lock_(lock){}
        DispatchRead(const DispatchRead&)=delete;
        DispatchRead& operator=(const DispatchRead&)=delete;
        void acquire() noexcept {
            if(count_ || !split_dispatch())return;
            count_=&lock_.readers_[slot()].dispatch;
            lock_.enter(*count_,[this]{return lock_.dispatch_writer_.load(std::memory_order_seq_cst)!=0;});
        }
        ~DispatchRead(){release();}
        // 放開外層讀鎖前先放開派送讀鎖：狀態寫者持鎖期間可能再取派送寫鎖，留著會互等。之後需要時重新登記。
        void release() noexcept {if(count_)std::exchange(count_,nullptr)->fetch_sub(1,std::memory_order_release);}
    private:
        ParallelMappingLock& lock_;
        std::atomic<std::uint32_t>* count_{};
    };
    static bool split_dispatch() noexcept {
        static const bool enabled=[] {const auto* value=std::getenv("X64ARM_MAPPING_DISPATCH_SPLIT");return !value || *value!='0';}();
        return split() && enabled;
    }
    struct DispatchWriter {
        ParallelMappingLock& lock;
        __attribute__((noinline)) explicit DispatchWriter(ParallelMappingLock& target) noexcept:lock(target){lock.acquire(__builtin_return_address(0),Domain::Dispatch);}
        ~DispatchWriter(){lock.release(lock.dispatch_writer_);}
        DispatchWriter(const DispatchWriter&)=delete;
        DispatchWriter& operator=(const DispatchWriter&)=delete;
    };
private:
    enum class Domain {Full,State,Dispatch};
    template<class Blocked>
    __attribute__((always_inline)) void enter(std::atomic<std::uint32_t>& count,Blocked blocked) noexcept {
        for(;;){
            // 已關閉時不碰讀者槽，避免排空期間反覆搶回快取線。入場後的第二次檢查不可省略。
            if(!blocked()){
                count.fetch_add(1,std::memory_order_seq_cst);
                if(!blocked())return;
                count.fetch_sub(1,std::memory_order_release);
            }
            const auto started=timing()?std::chrono::steady_clock::now():std::chrono::steady_clock::time_point{};
            Site* const holder=timing()?holder_.load(std::memory_order_relaxed):nullptr;
            unsigned spins=0;std::uint64_t since=0;bool donated=false;
            for(;blocked();++spins)if(!spin(spins,since)){
                // 限時自旋後寫者還沒放：它可能在關門期間被宿主換下（可執行但不在核心上），所有讀者都在等它。睡眠前先把這顆核心
                // 指定讓給寫者一次（見 drain_backoff 的說明；寫者正在執行或在等待時核心不換手）。預設關閉，X64ARM_MAPPING_READER_HANDOFF=1 開啟。
                if(!donated){donated=true;if(donate_to_writer())continue;}
                if(sleep_readers())sleep_while(blocked);else host_yield();}
            if(timing()){auto& s=stats();s.reader_waits.fetch_add(1,std::memory_order_relaxed);
                const auto waited=static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now()-started).count());
                s.reader_wait_ns.fetch_add(waited,std::memory_order_relaxed);
                if(holder){(graphics_held_?holder->blocked_graphics:holder->blocked).fetch_add(1,std::memory_order_relaxed);
                    (graphics_held_?holder->blocked_graphics_ns:holder->blocked_ns).fetch_add(waited,std::memory_order_relaxed);}
                if(spins>=256)s.reader_yields.fetch_add(spins-255,std::memory_order_relaxed);
                // 讀者等待依呼叫者分列（lock_shared 內嵌後為其所在函式的返回位址）：分辨是哪一類讀者被寫者擋住。
                for(auto& item:waited_readers()){
                    auto what=item.what.load(std::memory_order_relaxed);
                    if(!what && item.what.compare_exchange_strong(what,note_,std::memory_order_relaxed))what=note_;
                    if(what==note_){(graphics_held_?item.long_count:item.count).fetch_add(1,std::memory_order_relaxed);
                        (graphics_held_?item.long_total:item.ns).fetch_add(waited,std::memory_order_relaxed);break;}
                }
                const void* caller=__builtin_return_address(0);
                for(auto& site:reader_sites()){
                    const void* address=site.address.load(std::memory_order_relaxed);
                    if(!address && site.address.compare_exchange_strong(address,caller,std::memory_order_relaxed))address=caller;
                    if(address==caller){site.locks.fetch_add(1,std::memory_order_relaxed);site.hold_ns.fetch_add(waited,std::memory_order_relaxed);break;}
                }}
        }
    }
public:
    void unlock_shared() noexcept {
        --depth_;auto& reader=readers_[slot()];
        if(!depth_ && held_cpu_)note_held(reader.what.load(std::memory_order_relaxed));
        (graphics_held_?reader.graphics:reader.count).fetch_sub(1,std::memory_order_release);
    }
    // 圖形範圍：存活期間本執行緒最外層的讀鎖記在圖形讀者計數，狀態寫者不等它排空。只用於不碰執行緒／等待狀態的讀者：
    // D3D11 內容錄製方法（拆鎖開啟時由 worker 服務入口設定），以及核心經 resident_mapping_read
    // 取得的區域表讀鎖（程式碼頁寫入、常駐浮點、REP 批次、rdtsc 解碼，只讀寫客體記憶體與自己的暫存器狀態）。
    struct GraphicsScope {
        bool previous;explicit GraphicsScope(bool enable) noexcept:previous(graphics_scope_){if(enable)graphics_scope_=true;}
        ~GraphicsScope(){graphics_scope_=previous;}
        GraphicsScope(const GraphicsScope&)=delete;GraphicsScope& operator=(const GraphicsScope&)=delete;
    };
    // 拆鎖（狀態寫者＋圖形範圍讀者）預設開啟：繪圖執行緒持有圖形範圍時，只改同步狀態的協調者路徑不必等它。
    // X64ARM_PARALLEL_MAPPING_SPLIT=0 恢復單一寫者（對照、診斷）。
    static bool split() noexcept {static const bool value=[] {const auto* text=std::getenv("X64ARM_PARALLEL_MAPPING_SPLIT");return !(text && *text=='0');}();return value;}
    // 狀態寫者：只改執行緒、等待與同步物件狀態的協調者路徑。與一般讀者、其他寫者互斥，但不排空圖形範圍的讀者，
    // 因此持有期間不可改映射：不配置／釋放／改保護，客體寫入只限 TEB、堆疊與已寫過的鎖字（不會遇到寫入時複製頁）；
    // 寫入客體提供的輸出指標前須先以 is_copy_on_write 預檢，命中時以 full=true 取完整寫鎖。也不可等候 D3D11 串流或
    // 阻塞取圖形鎖（圖形讀者可能正持映射共用鎖等圖形鎖；只允許 try_lock）。
    struct StateWriter {
        ParallelMappingLock& lock;const bool state;
        // full=true：這次可能私有化寫入時複製頁或改映射（呼叫端預檢），改取完整寫鎖。
        __attribute__((always_inline)) explicit StateWriter(ParallelMappingLock& target,bool full=false) noexcept:lock(target),state(split() && !full){if(state)lock.lock_state();else lock.lock();}
        ~StateWriter(){if(state)lock.unlock_state();else lock.unlock();}
        StateWriter(const StateWriter&)=delete;StateWriter& operator=(const StateWriter&)=delete;
    };
    __attribute__((noinline)) void lock_state() noexcept {acquire(__builtin_return_address(0),Domain::State);}
    void unlock_state() noexcept {release(state_writer_);}
    // 是否有寫者正在等讀者排空：長時間持讀鎖的一方（D3D11 串流重播的整批上鎖）據此提早放開。只是提示，不保證同步。
    bool writer_waiting() const noexcept {return (writer_.load(std::memory_order_relaxed)|state_writer_.load(std::memory_order_relaxed))!=0;}
    // 圖形範圍的讀者只擋完整寫者：只看它，狀態寫者等待時不必讓出。
    bool full_writer_waiting() const noexcept {return writer_.load(std::memory_order_relaxed)!=0;}
    // 這條執行緒是否持獨占鎖（等背景工作前核對，避免與被擋住的讀者互等）。
    bool held_exclusive() const noexcept {return exclusive_;}
    __attribute__((noinline)) void lock() noexcept {acquire(__builtin_return_address(0),Domain::Full);}
    void unlock() noexcept {release(writer_);}
private:
    static void note_held(std::uint64_t what) noexcept {
        const auto wall=static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now()-held_since_).count());
        const auto start=std::exchange(held_cpu_,0);if(wall<long_ns || !what)return;
        const auto cpu=thread_cpu_ns()-start;
        for(auto& item:held()){
            auto known=item.what.load(std::memory_order_relaxed);
            if(!known && item.what.compare_exchange_strong(known,what,std::memory_order_relaxed))known=what;
            if(known==what){item.count.fetch_add(1,std::memory_order_relaxed);item.wall_ns.fetch_add(wall,std::memory_order_relaxed);item.cpu_ns.fetch_add(cpu,std::memory_order_relaxed);break;}
        }
    }
    void acquire(const void* caller,Domain domain) noexcept {
        const auto started=timing()?std::chrono::steady_clock::now():std::chrono::steady_clock::time_point{};
        writers_.lock();exclusive_=true;
        if(timing()){
            const void* const key=label_?static_cast<const void*>(label_):caller;site_=nullptr;
            for(auto& site:sites()){
                const auto* address=site.address.load(std::memory_order_relaxed);
                if(!address){site.text.store(label_!=nullptr,std::memory_order_relaxed);site.address.store(key,std::memory_order_release);address=key;}
                if(address==key){site_=&site;break;}
            }
            holder_.store(site_,std::memory_order_relaxed);
        }
        auto& flag=domain==Domain::Full?writer_:domain==Domain::State?state_writer_:dispatch_writer_;
        writer_port_.store(self_port(),std::memory_order_relaxed);
        flag.store(1,std::memory_order_seq_cst);
        std::uint64_t since=0;
        // 先關門再讀登記表。此後才領到槽的讀者，公告後必定看見寫者或其釋放。共用的末槽永遠檢查。
        for(auto mask=registered_.load(std::memory_order_seq_cst)|overflow_bit;mask;mask&=mask-1){
            const auto index=static_cast<std::size_t>(std::countr_zero(mask));
            auto& reader=readers_[index];
            auto& count=domain==Domain::Dispatch?reader.dispatch:reader.count;
            const bool busy=timing() && (count.load(std::memory_order_seq_cst) || (domain==Domain::Full && reader.graphics.load(std::memory_order_seq_cst)));
            const auto what=busy?reader.what.load(std::memory_order_relaxed):0;
            const auto waiting=busy?std::chrono::steady_clock::now():std::chrono::steady_clock::time_point{};
            const auto occupied=[&]{return count.load(std::memory_order_seq_cst) || (domain==Domain::Full && reader.graphics.load(std::memory_order_seq_cst));};
            for(unsigned spins=0;occupied();++spins)drain_backoff(spins,since,index);
            if(busy){const auto waited=static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now()-waiting).count());
                // 診斷：X64ARM_TRACE_LONG_DRAIN_US=<微秒>（需 X64ARM_SERVICE_COUNTS）時，單一讀者讓寫者等超過門檻就列出讀者標記與持有它的宿主執行緒名稱，
                // 用來分辨讀者是真的在服務內做事、在等系統呼叫，還是持鎖時被宿主換下（標記只在取鎖時更新，可能是上一個服務）。
                if(const auto threshold=long_drain_ns();threshold && waited>=threshold){
                    char name[64]{};unsigned port=0;
                    if(const auto owner=reader.owner.load(std::memory_order_relaxed)){(void)::pthread_getname_np(reinterpret_cast<pthread_t>(owner),name,sizeof name);
                        port=::pthread_mach_thread_np(reinterpret_cast<pthread_t>(owner));}
                    std::fprintf(stderr,"[mapping_long_drain] wait_us=%llu what=%#llx thread=%s port=%u writer=%s domain=%d\n",static_cast<unsigned long long>(waited/1000),
                        static_cast<unsigned long long>(what),name,port,label_?label_:"-",static_cast<int>(domain));}
                // 只由寫者（互斥）寫入。
                for(auto& item:drained())if(const auto known=item.what.load(std::memory_order_relaxed);known==what || (!known && what)){
                    item.what.store(what,std::memory_order_relaxed);item.count.fetch_add(1,std::memory_order_relaxed);item.ns.fetch_add(waited,std::memory_order_relaxed);
                    if(waited>=long_ns){item.long_count.fetch_add(1,std::memory_order_relaxed);item.long_total.fetch_add(waited,std::memory_order_relaxed);}
                    break;}}
        }
        if(timing()){hold_started_=std::chrono::steady_clock::now();
            const auto drain=static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::nanoseconds>(hold_started_-started).count());
            stats().writer_drain_ns.fetch_add(drain,std::memory_order_relaxed);
            if(site_){site_->locks.fetch_add(1,std::memory_order_relaxed);site_->drain_ns.fetch_add(drain,std::memory_order_relaxed);
                if(drain>=long_ns){site_->drain_long.fetch_add(1,std::memory_order_relaxed);site_->drain_long_ns.fetch_add(drain,std::memory_order_relaxed);}}
        }
    }
    void release(std::atomic<std::uint32_t>& flag) noexcept {
        if(timing()){auto& s=stats();s.writer_locks.fetch_add(1,std::memory_order_relaxed);
            const auto hold=static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now()-hold_started_).count());
            s.writer_hold_ns.fetch_add(hold,std::memory_order_relaxed);if(site_){site_->hold_ns.fetch_add(hold,std::memory_order_relaxed);
                if(hold>=long_ns){site_->hold_long.fetch_add(1,std::memory_order_relaxed);site_->hold_long_ns.fetch_add(hold,std::memory_order_relaxed);}}}
        flag.store(0,std::memory_order_seq_cst);
        if(sleepers_.load(std::memory_order_seq_cst)){release_seq_.fetch_add(1,std::memory_order_seq_cst);release_seq_.notify_all();}
        exclusive_=false;writers_.unlock();
    }
    static constexpr std::size_t reader_slots=64;
    struct alignas(128) Reader {std::atomic<std::uint32_t> count{},graphics{},dispatch{};std::atomic<std::uint64_t> what{};std::atomic<std::uintptr_t> owner{};};
    static std::uint64_t long_drain_ns() noexcept {
        static const std::uint64_t value=[] {const auto* text=std::getenv("X64ARM_TRACE_LONG_DRAIN_US");return timing() && text && *text?static_cast<std::uint64_t>(std::strtoull(text,nullptr,10))*1000U:UINT64_C(0);}();
        return value;
    }
    // 每條宿主執行緒只在第一次取讀鎖及結束時更動登記表。槽位隨執行緒回收，重建 worker 池不累積掃描成本。
    static constexpr std::uint64_t overflow_bit=UINT64_C(1)<<(reader_slots-1);
    alignas(128) static inline std::atomic<std::uint64_t> registered_{};
    // 各槽擁有者的 Mach 執行緒埠（共用的末槽為 0）：寫者排空時指定讓出用（見 drain_backoff）。只在登記與執行緒結束時寫入。
    static inline std::array<std::atomic<std::uint32_t>,reader_slots> ports_{};
    static std::size_t slot() noexcept {
        struct Registration {
            std::size_t index=reader_slots-1;
            Registration() noexcept {
                auto used=registered_.load(std::memory_order_relaxed);
                for(;;){
                    const auto i=static_cast<std::size_t>(std::countr_one(used));
                    if(i==reader_slots-1)return;
                    if(registered_.compare_exchange_weak(used,used|(UINT64_C(1)<<i),std::memory_order_seq_cst)){index=i;
#if defined(__APPLE__)
                        ports_[i].store(::pthread_mach_thread_np(::pthread_self()),std::memory_order_relaxed);
#endif
                        return;}
                }
            }
            ~Registration(){if(index!=reader_slots-1){ports_[index].store(0,std::memory_order_relaxed);registered_.fetch_and(~(UINT64_C(1)<<index),std::memory_order_seq_cst);}}
        };
        thread_local const Registration registration;
        return registration.index;
    }
    // 等待對方時先自旋 256 次 yield 指令（約零點幾微秒），之後以 host_yield 讓出（sched_yield 會壓低優先序，見該處）。同核有其他
    // 可執行緒時可能被排出一整個時間片；寫者排空期間旗標已設，新讀者也進不來。因此 256 次之後改以 cntvct 計時、isb 間隔
    // 自旋到上限（預設 30 µs，X64ARM_MAPPING_LOCK_SPIN_US=<微秒>；0 恢復直接讓出）才讓出：雙人成行操作中讀者等待 9.5% → 7.8%
    //（每次 6.7 → 5.2 µs）。since 為本次等待進入限時自旋的計數器值。
    static std::uint64_t spin_limit() noexcept {
#if defined(__aarch64__)
        static const std::uint64_t value=[] {
            const auto* text=std::getenv("X64ARM_MAPPING_LOCK_SPIN_US");
            const std::uint64_t microseconds=text && *text?static_cast<std::uint64_t>(std::strtoull(text,nullptr,10)):30U;
            std::uint64_t frequency=0;asm volatile("mrs %0, cntfrq_el0":"=r"(frequency));
            return microseconds*frequency/1000000U;
        }();
        return value;
#else
        return 0;
#endif
    }
    // 回傳 true 表示仍在限時自旋；用盡後讀者改睡眠（sleep_while），寫者（排空讀者）與關閉睡眠時以 host_yield 讓出。
    static bool spin(unsigned spins,std::uint64_t& since) noexcept {
#if defined(__aarch64__)
        if(spins<256){__builtin_arm_yield();return true;}
        if(const auto limit=spin_limit()){
            std::uint64_t now=0;asm volatile("mrs %0, cntvct_el0":"=r"(now));
            if(spins==256)since=now;
            if(now-since<limit){__builtin_arm_isb(15);return true;}
        }
#else
        (void)since;if(spins<256)return true;
#endif
        return false;
    }
    static void backoff(unsigned spins,std::uint64_t& since) noexcept {if(!spin(spins,since))host_yield();}
    // 寫者等單一讀者排空：限時自旋用盡後，把 CPU 直接交給那個讀者（Mach thread_switch 帶執行緒埠＝指定讓出）。讀者持鎖時被宿主
    // 換下（可執行但不在核心上）是長排空的主因：sched_yield 只是把自己排到後面、還會壓低優先序，讀者仍要等別人的時間片；指定讓出
    // 讓它立刻在寫者這顆核心上跑完剩下幾微秒並放鎖。讀者正在別顆核心執行或在等待（不在執行佇列）時核心不換手，等同一般讓出。
    // 埠在執行緒結束時清為 0；過期的埠名稱查不到執行緒，核心同樣當作一般讓出。X64ARM_MAPPING_DRAIN_HANDOFF=0 關閉（對照、診斷）。
    // 讀者睡前指定讓給寫者（donate_to_writer）尚未確認效益，預設關閉；X64ARM_MAPPING_READER_HANDOFF=1 開啟供對照。
    static bool reader_handoff() noexcept {static const bool value=[] {const auto* text=std::getenv("X64ARM_MAPPING_READER_HANDOFF");return text && *text=='1';}();return value;}
    static std::uint32_t self_port() noexcept {
#if defined(__APPLE__)
        thread_local const std::uint32_t port=::pthread_mach_thread_np(::pthread_self());return port;
#else
        return 0;
#endif
    }
    bool donate_to_writer() noexcept {
#if defined(__APPLE__)
        const auto port=writer_port_.load(std::memory_order_relaxed);
        if(!port || !reader_handoff())return false;
        if(timing())stats().reader_handoffs.fetch_add(1,std::memory_order_relaxed);
        (void)::thread_switch(port,SWITCH_OPTION_NONE,0);return true;
#else
        return false;
#endif
    }
    static bool drain_handoff() noexcept {static const bool value=[] {const auto* text=std::getenv("X64ARM_MAPPING_DRAIN_HANDOFF");return !(text && *text=='0');}();return value;}
    static void drain_backoff(unsigned spins,std::uint64_t& since,std::size_t index) noexcept {
        if(spin(spins,since))return;
#if defined(__APPLE__)
        if(const auto port=ports_[index].load(std::memory_order_relaxed);port && drain_handoff()){
            if(timing())stats().drain_handoffs.fetch_add(1,std::memory_order_relaxed);
            (void)::thread_switch(port,SWITCH_OPTION_NONE,0);return;}
#else
        (void)index;
#endif
        host_yield();
    }
    // 讀者等寫者超過限時自旋後，改以位址等待（__ulock）睡眠，由寫者釋放時喚醒。原本 sched_yield：宿主負載高時 swtch_pri 會把
    // vCPU 執行緒的優先序壓到最低，寫者放開後仍可能數百微秒排不回核心——FH6 開車中超過 200 µs 才完成的全體靜止，九成停在
    // 讀者的 swtch_pri。X64ARM_MAPPING_LOCK_SLEEP=0 恢復讓出（對照、診斷）。
    static bool sleep_readers() noexcept {static const bool value=[] {const auto* text=std::getenv("X64ARM_MAPPING_LOCK_SLEEP");return !(text && *text=='0');}();return value;}
    // 不漏喚醒（Dekker）：讀者先公告 sleepers_、讀序號、再查旗標；寫者先清旗標、再查 sleepers_，有人睡才遞增序號並喚醒。
    // 兩邊都是 seq_cst，因此要嘛讀者看到旗標已清（不睡），要嘛寫者看到睡眠者（序號在讀者讀取之後改變，等待立即返回）。
    template<class Blocked> void sleep_while(Blocked blocked) noexcept {
        sleepers_.fetch_add(1,std::memory_order_seq_cst);
        const auto seq=release_seq_.load(std::memory_order_seq_cst);
        if(blocked())release_seq_.wait(seq,std::memory_order_acquire);
        sleepers_.fetch_sub(1,std::memory_order_relaxed);
    }
    std::array<Reader,reader_slots> readers_{};
    alignas(128) std::atomic<std::uint32_t> writer_{},state_writer_{},sleepers_{},writer_port_{}; // writer_port_：目前寫者的 Mach 執行緒埠（讀者指定讓出用，只是提示）
    alignas(128) std::atomic<std::uint32_t> dispatch_writer_{};
    alignas(128) std::atomic<std::uint64_t> release_seq_{};
    std::chrono::steady_clock::time_point hold_started_{}; // 只由持鎖者讀寫
    Site* site_{}; // 只由持鎖者讀寫
    std::atomic<Site*> holder_{}; // 統計：目前（或最近一次）寫者的取得點
    std::mutex writers_;
    // 只有單一實例（parallel_mapping_mutex），巢狀深度以執行緒區域變數記錄即可。
    static inline thread_local unsigned depth_{};
    static inline thread_local bool exclusive_{};
    static inline thread_local const char* label_{};
    static inline thread_local bool graphics_scope_{},graphics_held_{};
    static inline thread_local std::uint64_t note_{};
    // 診斷抽樣（只在計時開啟時寫入）：本次最外層讀鎖開始時的執行緒 CPU 時間與牆鐘。
    static inline thread_local std::uint64_t held_cpu_{},held_tick_{};
    static inline thread_local std::chrono::steady_clock::time_point held_since_{};
};
// Vulkan 錄製命令與描述元更新的讀鎖是否記為圖形範圍（X64ARM_VULKAN_GRAPHICS_SCOPE=0 關閉，對照用）。
inline bool vulkan_graphics_scope_enabled() noexcept {
    static const bool enabled=[] {const auto* value=std::getenv("X64ARM_VULKAN_GRAPHICS_SCOPE");return !value || *value!='0';}();
    return enabled;
}
// worker 服務入口持有的映射共用鎖（其他路徑為空）：D3D11 繪製前置路徑通過資格後可提早放開，之後不再碰客體記憶體。
// 放開後才失敗時拋 D3D11RelockMapping：完整路徑要讀客體記憶體，由 worker 入口依鎖序（映射 → 圖形）重新取鎖後再呼叫一次。
ParallelMappingLock& parallel_mapping_mutex() noexcept;
std::shared_lock<ParallelMappingLock>*& d3d11_worker_mapping_guard() noexcept;
// D3D9 worker 呼叫：繪製前放開映射共用鎖（Metal 編碼與命令緩衝節流不碰客體記憶體），收尾以預先讀好的返回位址返回。
struct D3D9WorkerRelease {std::shared_lock<ParallelMappingLock>* guard{};std::uint64_t return_target{};bool released{};std::uint32_t pop{8};};
D3D9WorkerRelease& d3d9_worker_release() noexcept;
// worker 分派已對這次 D3D9 呼叫做過「相同值／換綁定」前置檢查（d3d9_redundant_state，每執行緒）：invoke_d3d9 開頭讀取後清除、不重做。
bool& d3d9_front_checked() noexcept;
struct D3D11RelockMapping {};
// 目前 worker 服務持有的映射共用鎖：會做宿主磁碟讀取的服務（同步／overlapped ReadFile）在讀取期間放開、搬資料前重新取得。
// 放開期間不可碰客體記憶體、服務狀態表與客體執行緒狀態。
inline std::shared_lock<ParallelMappingLock>*& worker_mapping_guard() noexcept {thread_local std::shared_lock<ParallelMappingLock>* value{};return value;}
}
