#pragma once
#include "x64arm/shared_event.hpp"
#include "x64arm/windows_runtime.hpp"
#include <cstdint>
#include <cstdlib>
#include <string_view>

namespace x64arm::detail {
// SetEvent 找等待者時，判斷另一個 handle 是否指向同一個事件物件。
// 不具名事件在同一程序內複製（DuplicateHandle）或傳給子程序時，export_transfer_handle 會先把來源 handle 原地轉成跨程序共用，
// 複製品共用同一份 SharedEvent；所以非共用、沒有 identity 的本地事件只有一個 handle。共用事件以 SharedEvent::same_object
//（同一個共用檔）比對，有 identity 的物件比對 identity。
// 舊規則把「任何共用事件」都當成同一物件：FH6 有執行緒常駐等 Steam IPC 的共用事件（不在 vCPU 上），worker 的本地 SetEvent
// 因此幾乎都被判成「有離開 slot 的等待者」交回協調者（Continue 後 85%），協調者也每次多做一輪等待解析。
// X64ARM_PARALLEL_EVENT_EXACT=0 恢復舊規則（任何共用事件都算）。
inline bool event_exact_waiters() noexcept {
    static const bool enabled=[] {const auto* value=std::getenv("X64ARM_PARALLEL_EVENT_EXACT");return !value || std::string_view(value)!="0";}();
    return enabled;
}
// target 為 nullptr 表示該 handle 已不在 wait 物件表：只比對 handle 本身（舊規則另把任何共用事件算進來）。
inline bool same_event_object(const WaitObject* target,std::uint64_t target_handle,std::uint64_t handle,const WaitObject* other) noexcept {
    if(handle==target_handle)return true;
    if(!other)return false;
    if(target && target->identity && other->identity==target->identity)return true;
    if(!event_exact_waiters())return other->shared_event!=nullptr;
    return target && target->shared_event && other->shared_event && other->shared_event->same_object(*target->shared_event);
}
// 本地事件沒有另一個 handle 時，只比較數值。物件已匯出、共用狀態或診斷模式下仍查表判斷別名。
inline bool matches_event_handle(const auto& objects,const WaitObject& target,std::uint64_t target_handle,std::uint64_t handle) {
    if(handle==target_handle)return true;
    if(!target.identity && !target.shared_event && event_exact_waiters())return false;
    const auto other=objects.find(handle);
    return other!=objects.end() && same_event_object(&target,target_handle,handle,&other->second);
}
// 同一次等待者掃描期間，控制代碼表由協調者或映射讀鎖保護。每次通知重查參照數，
// 只有多個控制代碼共用同一狀態時才需逐一查表。不可跨越複製或關閉控制代碼沿用結果。
inline auto semaphore_waiter_matcher(const WaitObjectTable& objects,const WaitObject& target,std::uint64_t target_handle) {
    const auto identity=target.identity && objects.identity_references(target.identity)!=1 ? target.identity : 0;
    return [&objects,target_handle,identity](std::uint64_t handle){
        if(handle==target_handle)return true;
        if(!identity)return false;
        const auto other=objects.find(handle);
        return other!=objects.end() && other->second.identity==identity;
    };
}
}
