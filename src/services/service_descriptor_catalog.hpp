#pragma once
#include "x64arm/windows_abi.hpp"
#include <bit>
#include <cstdint>
#include <functional>
#include <span>
#include <stdexcept>
#include <string_view>
#include <utility>
#include <vector>

namespace x64arm::detail {
struct ServiceDescriptorGroup {
    std::span<const WindowsServiceDescriptor> descriptors;
    bool unique{};
    std::string_view name{};
};
// 稽核用的合併紀錄：每筆保留項目的來源群組，以及因排重被捨棄的項目（連同它讓位給哪一群組的哪一筆）。
struct ServiceDescriptorDropped {WindowsServiceDescriptor descriptor;std::uint16_t group{};std::size_t kept{};};
struct ServiceDescriptorAudit {
    std::vector<std::string_view> groups;std::vector<bool> unique;
    std::vector<std::uint16_t> origin;std::vector<ServiceDescriptorDropped> dropped;
};

// 合併時就建立查詢索引。每槽只記第一筆描述項的序號加一，零代表空槽。
// 直接附加的重複項仍有獨立的 ABI 與路由。索引不持有描述表的位址，移動目錄後仍有效。
class ServiceDescriptorIndex {
    std::vector<std::uint32_t> slots_;
    std::size_t locate(std::span<const WindowsServiceDescriptor> table,
                       std::string_view family,std::string_view symbol) const noexcept {
        const auto first=std::hash<std::string_view>{}(family);
        const auto second=std::hash<std::string_view>{}(symbol);
        const auto mask=slots_.size()-1;
        auto pos=(first^(second+0x9e3779b9U+(first<<6)+(first>>2)))&mask;
        while(const auto code=slots_[pos]){
            const auto& item=table[code-1];
            if(item.family==family && item.symbol==symbol)break;
            pos=(pos+1)&mask;
        }
        return pos;
    }
    friend std::vector<WindowsServiceDescriptor> combine_service_descriptors(
        std::span<const ServiceDescriptorGroup>,ServiceDescriptorAudit*,ServiceDescriptorIndex*);
public:
    std::size_t find(std::span<const WindowsServiceDescriptor> table,
                     std::string_view family,std::string_view symbol) const noexcept {
        if(slots_.empty())return table.size();
        const auto code=slots_[locate(table,family,symbol)];
        return code?code-1:table.size();
    }
};

inline std::vector<WindowsServiceDescriptor> combine_service_descriptors(
    std::span<const ServiceDescriptorGroup> groups,ServiceDescriptorAudit* audit=nullptr,
    ServiceDescriptorIndex* names=nullptr) {
    std::size_t capacity=0;
    for(const auto& group:groups){
        if(group.descriptors.size()>UINT32_MAX-capacity)throw std::length_error("服務入口表過大");
        capacity+=group.descriptors.size();
    }
    std::vector<WindowsServiceDescriptor> result;
    result.reserve(capacity);
    ServiceDescriptorIndex seen;
    // 表格最多填滿三分之二，未命中的線性探測一定會遇到空槽。
    if(capacity)seen.slots_.resize(std::bit_ceil(capacity+(capacity+1)/2));
    std::uint16_t index=0;
    for(const auto& group:groups){
        if(audit){audit->groups.push_back(group.name);audit->unique.push_back(group.unique);}
        for(const auto& item:group.descriptors){
            auto& code=seen.slots_[seen.locate(result,item.family,item.symbol)];
            if(code && group.unique){
                if(audit)audit->dropped.push_back({item,index,code-1});
                continue;
            }
            result.push_back(item);
            if(!code)code=static_cast<std::uint32_t>(result.size());
            if(audit)audit->origin.push_back(index);
        }
        ++index;
    }
    if(names)*names=std::move(seen);
    return result;
}
}
