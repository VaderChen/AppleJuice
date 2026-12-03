#pragma once
#include "x64arm/gpu_virtual_mapping.hpp"
#include "x64arm/kmt_command_context.hpp"
#include "x64arm/shared_event.hpp"

namespace x64arm {
// 分頁佇列獨立於渲染佇列，等待尚未提交的 fence 時，渲染端仍能正常提交訊號。
struct KmtGpuVaUpdate final:KmtQueueGate {
    GpuVaUpdate batch;
    std::weak_ptr<KmtGpuVaUpdate> previous;
    std::uint64_t completion_value{};
    bool finished{};
    std::vector<std::shared_ptr<SharedEvent>> space_waiters;
    void open()noexcept override{
        finished=true;
        for(const auto& event:space_waiters)event->set(true);
        space_waiters.clear();
    }
};
}
