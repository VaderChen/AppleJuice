#pragma once
// overlapped ReadFile（一般磁碟檔）的鎖外預讀：worker 持共用映射鎖時把宿主檔案內容直接讀進客體緩衝，記下結果後交回協調者；
// 協調者的完整路徑（invoke_file_readwrite）核對同一執行緒、handle、緩衝、長度、OVERLAPPED、位移與檔案物件都相同時，略過宿主讀取，
// 其餘完成語義（OVERLAPPED 狀態、事件、完成埠、handle 訊號、游標）照常在協調者處理。協調者原本持獨占映射鎖做宿主磁碟讀取
//（FH6 載入畫面每秒約 240 次、每次約 0.5 ms），期間其他 vCPU 的服務都要等。
// overlapped 讀取在完成前緩衝內容本來就未定，提前寫入不改變客體可觀察的結果；不吻合的紀錄直接捨棄，由完整路徑照常讀取。
#include <array>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <utility>
#include <vector>

namespace x64arm::file_read_prefetch {
struct Entry {
    std::uint64_t handle{},buffer{},overlapped{},offset{},object{};
    const void* file{};std::uint32_t count{},bytes{};
    // 目的範圍不可由 worker 直接寫入（寫入時複製、可執行、宿主更新頁、別名等）時的宿主暫存：協調者以一般客體寫入搬入。
    // 空值表示 worker 已直接寫入客體緩衝。
    std::shared_ptr<std::vector<std::uint8_t>> data;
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
    OutcomeCount
};
inline bool tracing() noexcept {static const bool enabled=std::getenv("X64ARM_TRACE_FILE_PREFETCH")!=nullptr;return enabled;}
// 累計次數：每 5 秒及程序結束時印出（短程序也看得到全部結果）。
struct Counts {
    std::array<std::atomic<std::uint64_t>,OutcomeCount> values{};
    void print() const {
        const auto u=[&](unsigned i){return static_cast<unsigned long long>(values[i].load(std::memory_order_relaxed));};
        std::fprintf(stderr,"[file_prefetch] worker rejected=%llu event=%llu extent=%llu target=%llu shared=%llu error=%llu bounce=%llu put=%llu"
            " coordinator candidate=%llu hit=%llu empty=%llu mismatch=%llu\n",u(0),u(1),u(2),u(3),u(4),u(5),u(6),u(7),u(8),u(9),u(10),u(11));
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
inline std::optional<Entry> take(const void* owner,std::uint64_t teb){
    const std::lock_guard lock(mutex());auto& map=entries();
    if(map.empty())return std::nullopt;
    const auto found=map.find({owner,teb});if(found==map.end())return std::nullopt;
    auto entry=found->second;map.erase(found);return entry;
}
}
