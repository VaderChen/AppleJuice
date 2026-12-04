#pragma once

#include "x64arm/kmt_command_context.hpp"
#include <algorithm>
#include <array>
#include <atomic>
#include <cstdint>

namespace x64arm::kmt_fence_log {
// 兩個 4 KiB 區段的 Windows GPU 可見格式。先填完整筆紀錄，再發布索引與繞回次數。
constexpr std::size_t buffer_bytes=4096;
struct Header {
    alignas(8) std::uint64_t cursor{};
    std::uint32_t type{},padding{};
    std::uint64_t count{},reserved[2]{};
};
struct Entry {
    std::uint64_t value{};
    std::uint32_t handle{},operation{};
    std::uint64_t reserved0{},observed{},reserved1{},end{};
};
constexpr unsigned entry_count=(buffer_bytes-sizeof(Header))/sizeof(Entry);
static_assert(sizeof(Header)==40 && sizeof(Entry)==48 && entry_count==84);

struct Buffer {
    Header header;
    std::array<Entry,entry_count> entries;
    std::array<std::uint8_t,buffer_bytes-sizeof(header)-sizeof(entries)> padding{};

    void initialize(bool signal) noexcept {header.type=signal?2U:1U;header.count=entry_count;}
    // 呼叫端序列化同一佇列的完成回呼。GPU 戳記無法取樣時保留零值。
    void append(std::span<const KmtFenceLogPoint> points,bool signal,std::uint64_t observed,std::uint64_t end) noexcept {
        auto cursor=std::atomic_ref(header.cursor);
        const auto before=cursor.load(std::memory_order_relaxed);
        auto index=static_cast<std::uint32_t>(before),wrap=static_cast<std::uint32_t>(before>>32);
        for(const auto& point:points){
            entries[index]={point.value,point.handle,signal?0U:1U,0,observed,0,end};
            if(++index==entry_count){index=0;++wrap;}
        }
        cursor.store((std::uint64_t{wrap}<<32)|index,std::memory_order_release);
    }
};
static_assert(sizeof(Buffer)==buffer_bytes);
}
