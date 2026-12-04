#pragma once

#include "x64arm/kmt_command_context.hpp"
#include <cstdint>
#include <memory>
#include <vector>

namespace x64arm {
struct DXCoreState;

struct KmtRenderLayout {
    static constexpr unsigned allocation_stride=8, patch_stride=24;
    std::uint32_t command_bytes{65536}, allocations{256}, patches{256};

    std::uint64_t allocation_offset() const {return (std::uint64_t{command_bytes}+7)&~UINT64_C(7);}
    std::uint64_t patch_offset() const {return allocation_offset()+std::uint64_t{allocations}*allocation_stride;}
    std::uint64_t bytes() const {return (patch_offset()+std::uint64_t{patches}*patch_stride+65535)&~UINT64_C(65535);}
    bool operator==(const KmtRenderLayout&) const=default;
};

struct KmtRenderBuffers {
    KmtRenderLayout layout;
    std::uint64_t gpu_address{};
    // 封包自共用 WDDM 等待表移除時，釋放完成或取消的佇列紀錄。
    std::vector<std::weak_ptr<KmtQueueGate>> queued;
};

KmtRenderBuffers* find_kmt_render_buffers(const std::shared_ptr<DXCoreState>&,std::uint32_t context);
void remember_kmt_render_buffers(std::shared_ptr<DXCoreState>&,std::uint32_t context,std::uint64_t gpu_address);
void forget_kmt_render_buffers(const std::shared_ptr<DXCoreState>&,std::uint32_t context);
}
