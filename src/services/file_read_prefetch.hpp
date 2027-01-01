#pragma once
// overlapped ReadFile（一般磁碟檔）的鎖外預讀：worker 持共用映射鎖時把宿主檔案內容直接讀進客體緩衝，記下結果後交回協調者；
// 協調者的完整路徑（invoke_file_readwrite）核對同一執行緒、handle、緩衝、長度、OVERLAPPED、位移與檔案物件都相同時，略過宿主讀取，
// 其餘完成語義（OVERLAPPED 狀態、事件、完成埠、handle 訊號、游標）照常在協調者處理。協調者原本持獨占映射鎖做宿主磁碟讀取
//（FH6 載入畫面每秒約 240 次、每次約 0.5 ms），期間其他 vCPU 的服務都要等。
// overlapped 讀取在完成前緩衝內容本來就未定，提前寫入不改變客體可觀察的結果；不吻合的紀錄直接捨棄，由完整路徑照常讀取。
#include <array>
#include <atomic>
#include <bit>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <span>
#include <utility>

namespace x64arm::file_read_prefetch {
// 同一 worker 的鎖外讀取與協調者代寫共用一份暫存。只可發布本次成功讀到的前綴。
// 交給協調者後，只要仍有紀錄或讀者持有參照，worker 就另取一塊，不覆寫舊資料。
class Staging {
    std::shared_ptr<std::uint8_t[]> data_;
    std::size_t capacity_{};
public:
    static constexpr std::size_t limit=std::size_t{8}<<20;
    std::span<std::uint8_t> prepare(std::size_t size) noexcept {
        if(!size || size>limit)return {};
        if(size>capacity_ || data_.use_count()!=1){
            constexpr std::size_t step=256U<<10;
            const auto next=size<step?std::bit_ceil(size):(size+step-1)/step*step;
            data_.reset();capacity_=0;
            try{data_=std::make_shared_for_overwrite<std::uint8_t[]>(next);}
            catch(const std::bad_alloc&){return {};}
            capacity_=next;
        }
        return {data_.get(),size};
    }
    std::shared_ptr<const std::uint8_t[]> share() const noexcept {return data_;}
    std::size_t capacity() const noexcept {return capacity_;}
};
inline Staging& staging() noexcept {thread_local Staging value;return value;}
struct Entry {
    std::uint64_t handle{},buffer{},overlapped{},offset{},object{};
    const void* file{};std::uint32_t count{},bytes{};
    // 目的範圍不可由 worker 直接寫入（寫入時複製、可執行、宿主更新頁、別名等）時的宿主暫存：協調者以一般客體寫入搬入。
    // 空值表示 worker 已直接寫入客體緩衝。
    std::shared_ptr<const std::uint8_t[]> data;
};
// 依（服務物件、客體 TEB）記錄；同一客體執行緒在服務返回前不會再發出其他呼叫，新的紀錄直接覆蓋舊的。
inline std::mutex& mutex() noexcept {static std::mutex value;return value;}
inline std::map<std::pair<const void*,std::uint64_t>,Entry>& entries() noexcept {static std::map<std::pair<const void*,std::uint64_t>,Entry> value;return value;}
inline void put(const void* owner,std::uint64_t teb,const Entry& entry){const std::lock_guard lock(mutex());entries()[{owner,teb}]=entry;}
// 診斷：X64ARM_TRACE_FILE_PREFETCH=1 每 5 秒印出 worker 預讀與協調者取用的結果次數（找出預讀沒有命中的原因）。
enum Outcome : unsigned {
    WorkerRejected,  // 特殊 handle、非一般檔案、診斷或 NtReadFile 被改寫
    WorkerEvent,     // 事件不是本程序的事件物件
    WorkerExtent,    // 檔尾之後或位元組範圍鎖衝突
    WorkerTarget,    // 目的範圍不可直接寫入且超過宿主暫存上限（或配置失敗）
    WorkerShared,    // 目的範圍改用共用區段視窗（零複製 GPU 上傳堆積等）
    WorkerError,     // 宿主讀取錯誤
    WorkerBounce,    // 目的範圍不可直接寫入，改讀進宿主暫存
    WorkerPut,       // 已預讀並登錄
    CoordinatorCandidate,  // 協調者完整路徑的 overlapped 一般檔案讀取
    CoordinatorHit,        // 取用預讀結果
    CoordinatorEmpty,      // 沒有預讀紀錄（未經 worker，例如 slot 0 的執行緒）
    CoordinatorMismatch,   // 紀錄與本次呼叫不符（捨棄後照常讀取）
    RingRead,              // IoRing 讀取已在鎖外完成
    RingBounce,            // 其中經宿主暫存者
    RingStopped,           // 佇列前段遇到不能預讀的作業，其後交由提交流程執行
    OutcomeCount
};
inline bool tracing() noexcept {static const bool enabled=std::getenv("X64ARM_TRACE_FILE_PREFETCH")!=nullptr;return enabled;}
// 累計次數：每 5 秒及程序結束時印出（短程序也看得到全部結果）。
struct Counts {
    std::array<std::atomic<std::uint64_t>,OutcomeCount> values{};
    void print() const {
        const auto u=[&](unsigned i){return static_cast<unsigned long long>(values[i].load(std::memory_order_relaxed));};
        std::fprintf(stderr,"[file_prefetch] worker rejected=%llu event=%llu extent=%llu target=%llu shared=%llu error=%llu bounce=%llu put=%llu"
            " coordinator candidate=%llu hit=%llu empty=%llu mismatch=%llu ring read=%llu bounce=%llu stopped=%llu\n",
            u(0),u(1),u(2),u(3),u(4),u(5),u(6),u(7),u(8),u(9),u(10),u(11),u(12),u(13),u(14));
    }
    ~Counts(){print();}
};
inline void note(Outcome outcome) noexcept {
    if(!tracing())return;
    static Counts counts;
    static std::atomic<std::int64_t> next{0};
    counts.values[outcome].fetch_add(1,std::memory_order_relaxed);
    const auto now=std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
    auto due=next.load(std::memory_order_relaxed);
    if(now<due || !next.compare_exchange_strong(due,now+5000,std::memory_order_relaxed))return;
    counts.print();
}
// SubmitIoRing 的鎖外預讀（見 WindowsServices::ioring_submit_prefetch）。X64ARM_IORING_PREFETCH=0 關閉（對照、診斷）。
inline bool ring_enabled() noexcept {
    static const bool enabled=[] {const auto* value=std::getenv("X64ARM_IORING_PREFETCH");return !value || *value!='0';}();
    return enabled;
}
// 環的其他存取都在協調者持寫鎖時進行；預讀在共用映射鎖下取走佇列前段的讀取，另以這把鎖與其他預讀及協調者的鎖外檢查互斥。
inline std::mutex& ring_mutex() noexcept {static std::mutex value;return value;}
inline std::optional<Entry> take(const void* owner,std::uint64_t teb){
    const std::lock_guard lock(mutex());auto& map=entries();
    if(map.empty())return std::nullopt;
    const auto found=map.find({owner,teb});if(found==map.end())return std::nullopt;
    auto entry=std::move(found->second);map.erase(found);return entry;
}
}
