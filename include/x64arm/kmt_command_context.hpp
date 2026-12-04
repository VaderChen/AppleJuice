#pragma once
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>

namespace x64arm {
// 舊式內容由 CPU 與 GPU 共用同一段記憶體；GPU 位址屬於客體的虛擬位址空間。
struct KmtCommandContext {
    std::shared_ptr<void> owner;
    std::span<std::uint8_t> memory;
    std::uint64_t gpu_address{};
};
KmtCommandContext make_kmt_command_context(std::size_t bytes);
KmtCommandContext make_kmt_fence_storage(std::size_t bytes);
// nullopt 表示後端沒有此功能，false 表示目前裝置無法建立事件或佇列。
std::optional<bool> kmt_queue_event_support();
// 原生圖形介面只包裝釘住的宿主頁；儲存空間及其生命週期由配置持有。
struct KmtPageRange {
    std::span<std::uint8_t> storage;
    std::size_t offset{},length{};
};
std::shared_ptr<void> make_kmt_resident_buffers(std::span<const KmtPageRange> ranges,std::shared_ptr<const void> page_owner);
class KmtQueueGate {
public:
    virtual ~KmtQueueGate()=default;
    virtual void open() noexcept=0;
};
struct KmtQueuePacket {
    std::shared_ptr<const std::atomic<bool>> reached,failed;
    std::shared_ptr<KmtQueueGate> gate;
    bool operator==(const KmtQueuePacket&)const=default;
};
// 以 WDDM 的相對值或絕對值選擇提交等級。絕對值 2～15 及 31 為保留值。
inline constexpr std::int32_t kmt_absolute_priority=0x40000000;
inline constexpr bool valid_kmt_priority(std::int32_t value){
    return (value>=-7 && value<=7) || value==kmt_absolute_priority || value==kmt_absolute_priority+1 ||
           (value>=kmt_absolute_priority+16 && value<=kmt_absolute_priority+30);
}
inline constexpr int kmt_submission_rank(std::int32_t priority,bool boosted,unsigned process_class){
    // 這些次序只供宿主提交使用；查詢仍回傳應用程式指定的原值。
    constexpr int base[]{-24,-10,0,8,16,28};
    int rank;
    if(priority>=kmt_absolute_priority){
        const int level=priority-kmt_absolute_priority;
        rank=level==0?-32:level==1?0:32+level-16;
    }else{
        rank=priority==-7?-32:base[process_class<6?process_class:2]+2*priority;
    }
    return rank+static_cast<int>(boosted);
}
// 所有佇列抵達指定階段或任一佇列失敗時發布 reached；取得 reached 後即可讀取 failed。
// open 後才可執行各佇列後續的命令。
KmtQueuePacket enqueue_kmt_barrier(std::span<const std::shared_ptr<void>> queues,bool at_submission=false,
                                  std::span<const int> submission_ranks={});
struct KmtFenceLogPoint {
    std::uint32_t handle{};
    std::uint64_t value{};
};
struct KmtFenceLogDetails {
    std::uint32_t wait_count{},signal_count{};
    std::uint64_t wait_address{},signal_address{};
};
std::optional<KmtFenceLogDetails> kmt_fence_log_details(const std::shared_ptr<void>& queue);
bool kmt_fence_log_enabled(const std::shared_ptr<void>& queue);
KmtQueuePacket enqueue_kmt_fence_barrier(std::span<const std::shared_ptr<void>> queues,bool at_submission,
    std::span<const int> ranks,bool signal,std::span<const KmtFenceLogPoint> points);
void mark_kmt_fence_log(const KmtQueuePacket& packet,bool completed) noexcept;
}
