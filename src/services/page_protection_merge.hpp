#pragma once
// 頁保護覆寫表（RuntimeState::virtual_page_protections）的交易式更新：本次要寫入的頁先放在暫存表，
// 實際權限變更成功後才移入共用表。移入時既有頁只改值、新頁以節點移入，不再配置記憶體，
// 因此權限已套用後不會因配置失敗只更新一半；也不必為了失敗回復而整份複製全程序的表。
#include "x64arm/windows_runtime.hpp"

#include <iterator>

namespace x64arm::detail {
using PageProtectionMap = decltype(RuntimeState::virtual_page_protections);
inline void merge_page_protections(PageProtectionMap& target, PageProtectionMap& changed) noexcept {
    for (auto item = changed.begin(); item != changed.end();) {
        const auto next = std::next(item);
        const auto existing = target.lower_bound(item->first);
        if (existing != target.end() && existing->first == item->first)
            existing->second = item->second;
        else
            target.insert(existing, changed.extract(item));
        item = next;
    }
}
}
