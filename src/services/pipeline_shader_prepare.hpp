#pragma once
// D3D12 建立管線的著色器預先取回：著色器先前已轉譯過（跨程序快取）時，呼叫執行緒在 worker 上、放開映射鎖後自己取回，
// 記下結果再交回協調者；協調者核對同一執行緒、階段、位址與內容都相同時直接使用，只剩登記物件。
// 沒有這份紀錄時（第一次轉譯、內容不符）照原流程：交給背景佇列並停駐呼叫者。
#include "x64arm/windows_graphics.hpp"

#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <map>
#include <memory>
#include <mutex>
#include <span>
#include <string_view>
#include <utility>
#include <vector>

namespace x64arm::pipeline_shader_prepare {
struct Item {
    std::uint32_t stage{};std::uint64_t address{};
    std::vector<std::uint8_t> code;
    std::shared_ptr<GraphicsShader> shader;
};
using Items=std::vector<Item>;
// X64ARM_D3D12_PIPELINE_PREPARE=0 關閉（對照用）。
inline bool enabled() noexcept {
    static const bool value=[] {const auto* text=std::getenv("X64ARM_D3D12_PIPELINE_PREPARE");return !text || std::string_view(text)!="0";}();
    return value;
}
// 會在 worker 上預先取回著色器的方法；PipelineLibrary 的 StorePipeline 與找不到名稱的 Load* 可直接在 worker 完成。
inline bool service(std::string_view symbol) noexcept {
    return symbol=="Device.CreateGraphicsPipelineState" || symbol=="Device.CreateComputePipelineState" || symbol=="Device.CreatePipelineState" ||
        symbol=="PipelineLibrary.LoadGraphicsPipeline" || symbol=="PipelineLibrary.LoadComputePipeline" || symbol=="PipelineLibrary.LoadPipeline" ||
        symbol=="PipelineLibrary.StorePipeline";
}
// 依（服務物件、客體 TEB）記錄；同一客體執行緒在服務返回前不會再發出其他呼叫，新的紀錄直接覆蓋舊的。
inline std::mutex& mutex() noexcept {static std::mutex value;return value;}
inline std::map<std::pair<const void*,std::uint64_t>,Items>& entries() noexcept {static std::map<std::pair<const void*,std::uint64_t>,Items> value;return value;}
inline void put(const void* owner,std::uint64_t teb,Items items){
    Items previous; // 舊紀錄在鎖外釋放。
    const std::lock_guard lock(mutex());auto& slot=entries()[{owner,teb}];previous=std::exchange(slot,std::move(items));
}
inline Items take(const void* owner,std::uint64_t teb){
    const std::lock_guard lock(mutex());auto& map=entries();
    const auto found=map.find({owner,teb});if(found==map.end())return {};
    auto items=std::move(found->second);map.erase(found);return items;
}
inline bool covers(const Items& items,std::uint64_t stage,std::uint64_t address,std::uint64_t size) noexcept {
    return std::ranges::any_of(items,[&](const Item& item){return item.stage==stage && item.address==address && item.code.size()==size;});
}
inline std::shared_ptr<GraphicsShader> find(const Items& items,std::uint32_t stage,std::span<const std::uint8_t> code) noexcept {
    for(const auto& item:items)if(item.stage==stage && std::ranges::equal(item.code,code))return item.shader;
    return nullptr;
}
}  // namespace x64arm::pipeline_shader_prepare
