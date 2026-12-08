#pragma once
// 同一次開檔內重用父目錄解析。open_host 先以 follow_reparse 解析父目錄並確認葉節點不是
// reparse point，之後建立檔案時又以相同路徑再解析一次；兩次都逐層 openat／fstat／授權檢查，
// 深層路徑每次數十個系統呼叫。這裡在 open_host 期間保存第一次的結果（複製描述元），
// 第二次直接取用一次即失效。只在本執行緒、同一個 ReadOnlyFiles、同一路徑字串時生效。
#include <memory>
#include <string>
namespace x64arm::detail {
struct ParentResolveMemo {
    const void* owner{};
    std::string path,leaf;
    std::shared_ptr<void> resolved;  // ReadOnlyFiles::Resolved（私有型別），刪除器關閉複製的描述元。
};
inline thread_local ParentResolveMemo* parent_resolve_memo{};
struct ParentResolveScope {
    ParentResolveMemo memo;ParentResolveMemo* previous;
    explicit ParentResolveScope(const void* owner):previous(parent_resolve_memo){memo.owner=owner;parent_resolve_memo=&memo;}
    ~ParentResolveScope(){parent_resolve_memo=previous;}
    ParentResolveScope(const ParentResolveScope&)=delete;ParentResolveScope& operator=(const ParentResolveScope&)=delete;
};
inline ParentResolveMemo* active_parent_resolve_memo(const void* owner){
    auto* memo=parent_resolve_memo;return memo && memo->owner==owner?memo:nullptr;
}
}  // namespace x64arm::detail
