#pragma once

#include <array>
#include <cassert>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <functional>
#include <mutex>
#include <set>
#include <utility>

namespace x64arm::vulkan_detail {

// 全部操作共用 PipelinePool 的鎖。每個銷毀要求只需等到排入當時的舊管線都已完成。
class PipelineRetirement {
    using Task = std::function<void()>;
    using Pending = std::set<std::uint64_t>;
    std::deque<std::pair<std::uint64_t, Task>> tasks_;
    std::condition_variable drained_;
    bool running_{};

    // 每批的暫存大小固定，宿主銷毀與捕獲物件的解構都在鎖外進行。
    void run_batch(std::unique_lock<std::mutex>& lock, std::uint64_t first) {
        {
            std::array<Task, 32> batch;
            std::size_t count = 0;
            do {
                batch[count++] = std::move(tasks_.front().second);
                tasks_.pop_front();
            } while (count < batch.size() && !tasks_.empty() && tasks_.front().first <= first);
            lock.unlock();
            for (std::size_t i = 0; i < count; ++i) batch[i]();
        }
        lock.lock();
    }

public:
    void enqueue(std::uint64_t next_sequence, Task task) {
        assert(tasks_.empty() || tasks_.back().first <= next_sequence);
        tasks_.emplace_back(next_sequence, std::move(task));
    }

    void complete(std::unique_lock<std::mutex>& lock, const Pending& pending) {
        // 只有一個執行緒執行銷毀。它每次重新取得鎖後都重讀最舊的未完成序號，
        // 因此其他執行緒在鎖外回呼期間完成管線時，不必另外啟動銷毀流程。
        if (running_) return;
        while (!tasks_.empty()) {
            const auto first = pending.empty() ? UINT64_MAX : *pending.begin();
            if (tasks_.front().first > first) break;
            running_ = true;
            run_batch(lock, first);
            running_ = false;
        }
        if (pending.empty()) drained_.notify_all();
    }

    bool idle() const { return !running_ && tasks_.empty(); }
    void drain(std::unique_lock<std::mutex>& lock, const Pending& pending) {
        drained_.wait(lock, [&] { return pending.empty() && idle(); });
    }
};

}
