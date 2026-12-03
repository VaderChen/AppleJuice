#pragma once

#include <cstdint>
#include <deque>
#include <list>
#include <map>
#include <memory>
#include <optional>
#include <vector>

namespace x64arm {
struct DXCoreState;
class SharedEvent;
namespace kmt_present_data {
constexpr std::uint32_t maximum_size = 1U << 20;
using Bytes = std::vector<std::uint8_t>;
Bytes* get(const std::shared_ptr<DXCoreState>& state, std::uint64_t resource);
void ensure(std::shared_ptr<DXCoreState>& state, std::uint64_t resource);
void erase(const std::shared_ptr<DXCoreState>& state, std::uint64_t resource);

void set_refresh_target(std::shared_ptr<DXCoreState>&,std::uint32_t adapter,std::uint32_t device,std::uint32_t refresh);
std::optional<std::uint32_t> refresh_target(const std::shared_ptr<DXCoreState>&,std::uint32_t adapter,std::uint32_t device);
void erase_refresh_targets(const std::shared_ptr<DXCoreState>&,std::uint32_t adapter,std::optional<std::uint32_t> device={});

inline constexpr std::size_t history_limit=2048;
struct HistoryToken {
    Bytes bytes;
    std::shared_ptr<const void> pixels;
};
using HistoryTokens=std::list<HistoryToken>;
struct RedirectedPresent {
    HistoryTokens tokens;
    Bytes private_data;
    std::uint64_t fence{},target{},resource{};
};
struct PresentHistory {
    HistoryTokens ready;
    std::map<std::pair<std::uint32_t,std::uint64_t>,std::deque<RedirectedPresent>> pending;
    std::size_t pending_count{};
    std::shared_ptr<SharedEvent> event;

    void publish(HistoryTokens& completed);
};
PresentHistory* history(const std::shared_ptr<DXCoreState>&);
PresentHistory& ensure_history(std::shared_ptr<DXCoreState>&);
}
}
