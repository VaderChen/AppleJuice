#pragma once
#include <cstdint>
#include "x64arm/jit_recovery.hpp"
#include "x64arm/memory.hpp"
namespace x64arm {
class JitMemory;
class NativeMemoryScope {
public:
    // 停用恢復時編譯器可直接看見空路徑，毋須呼叫建構／解構函式或初始化故障槽。
    NativeMemoryScope(const JitMemory& arena,const GuestMemory& memory,bool active):active_(active) {
        if(active_)enter(arena,memory);
    }
    ~NativeMemoryScope(){if(active_)leave();}
    static std::uint64_t fault_count() noexcept;
    static std::uintptr_t take_fault_pc() noexcept;
    // 工作集監看下由故障處理器記錄並就地重試的首次觸頁數（診斷與測試用）；不計入 fault_count。
    static std::uint64_t watch_touch_count() noexcept;
    // 僅能在狀態已物化、原生返回配對已清空的穩定控制邊界呼叫。
    void rebind(const JitMemory*,const GuestMemory&) noexcept;
    NativeMemoryScope(const NativeMemoryScope&)=delete;
    NativeMemoryScope& operator=(const NativeMemoryScope&)=delete;
private:
    using Lookup=std::optional<JitRecoveryLocation>(*)(const void*,std::uintptr_t) noexcept;
    void enter(const JitMemory&,const GuestMemory&);
    void enter(const void*,Lookup,const GuestMemory&);
    void leave() noexcept;
    const void* previous_context_;
    Lookup previous_lookup_;
    const GuestMemory* previous_memory_;
    bool active_;
};
// 登記目前原生執行框架的客體執行緒識別來源；只在首次觸頁真正產生紀錄時查詢。未登記時首次觸頁走精確恢復與受檢路徑。
class NativeWatchIdentityScope {
public:
    NativeWatchIdentityScope(GuestMemory::WatchThreadIdentity identity,const void* context) noexcept;
    ~NativeWatchIdentityScope();
    NativeWatchIdentityScope(const NativeWatchIdentityScope&)=delete;
    NativeWatchIdentityScope& operator=(const NativeWatchIdentityScope&)=delete;
private:
    GuestMemory::WatchThreadIdentity previous_{};const void* previous_context_{};
};
}
