#pragma once
#include <atomic>
#include <cstddef>

namespace x64arm {
// Metal 會在不同執行緒回報各佇列的結果。首個失敗或最後一個成功都能喚醒客體。
class MetalKmtArrivals {
public:
    explicit MetalKmtArrivals(std::size_t queues) : remaining_(queues) {}

    void arrive(bool success) noexcept {
        if(!success){
            failed.store(true,std::memory_order_relaxed);
            reached.store(true,std::memory_order_release);
        }else if(remaining_.fetch_sub(1,std::memory_order_acq_rel)==1){
            reached.store(true,std::memory_order_release);
        }
    }

    std::atomic<bool> reached{false},failed{false};
private:
    std::atomic<std::size_t> remaining_;
};
}
