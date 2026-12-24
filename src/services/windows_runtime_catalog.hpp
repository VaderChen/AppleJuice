#pragma once
#include "x64arm/windows_services.hpp"
#include "service_descriptor_catalog.hpp"

namespace x64arm {
// 合併後唯讀。描述表、路由、稽核紀錄和所有名稱查詢都使用同一組入口序號。
struct WindowsServices::RuntimeCatalog {
    std::vector<WindowsServiceDescriptor> table;
    std::vector<RuntimeHandler> group_handlers;
    // 各服務的處理函式以 group_handlers 的編號保存：成員函式指標每筆 16 位元組，近六萬筆逐一展開要 0.9 MiB。
    std::vector<std::uint16_t> routes;
    std::vector<std::uint8_t> format;
    detail::ServiceDescriptorAudit audit;
    detail::ServiceDescriptorIndex names;

    RuntimeHandler route(std::size_t index) const {return group_handlers[routes[index]];}
    std::size_t find(std::string_view family,std::string_view symbol) const noexcept {
        return names.find(table,family,symbol);
    }
    std::size_t at(std::string_view family,std::string_view symbol) const {
        const auto position=find(family,symbol);
        if(position==table.size())throw std::out_of_range("內部服務別名缺少登錄入口");
        return position;
    }
};
}
