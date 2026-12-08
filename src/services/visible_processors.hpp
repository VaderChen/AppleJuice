#pragma once
#include <cstdint>
#include <cstdlib>

namespace x64arm {
// 客體可見的邏輯處理器。有些程式要求的邏輯處理器數多於 vCPU 槽位，不足就拒絕執行
// （Forza Horizon 6 要求至少 5 個，否則顯示 FH101 並只能結束）。X64ARM_GUEST_LOGICAL_PROCESSORS=N 時，
// 可見處理器以「每個 vCPU 槽位一個核心、核心內有 SMT 執行緒」呈現，總數恰好是 N：q＝N／槽位數、r＝N％槽位數，
// 前 r 個核心各 q+1 個執行緒、其餘各 q 個（不能整除時類似混合架構，有的核心有 SMT、有的沒有），
// 槽位 s 的可見處理器從 s×q＋min(s,r) 起連續編號。依實體核心數決定工作執行緒的程式仍會配合槽位數；
// 實際同時執行的仍只有槽位數條執行緒。
// 親和性、理想處理器等排程狀態一律以槽位保存：設定 API 把可見遮罩摺疊成槽位遮罩，查詢 API 再展開回可見處理器。
// 親和性的粒度是核心：同一核心的 SMT 執行緒不可區分，只含其中一個執行緒的遮罩生效後回報為整個核心（查詢 API 展開槽位遮罩）。
// 目前處理器編號回報該槽位第一個 SMT 執行緒，必定落在執行緒（展開後）的親和性內。
// 已知差異：CPUID 由轉譯核心依可見處理器數產生，拓撲呈現為 N 個獨立核心（無 SMT），RDTSCP／RDPID 回報槽位編號；
// L3 容量依邏輯處理器數，與 CPUID 一致。未設定或不大於槽位數時每核心一個執行緒，所有數值與原本相同。
// 預設關閉，只在設定 X64ARM_GUEST_LOGICAL_PROCESSORS 時啟用；子程序繼承同一設定。
// 個別程式相容性（cli/program_compatibility.hpp）可為受影響的程式設定此值（目前只有 Forza Horizon 6）。
struct VisibleProcessors {
    unsigned slots{1},total{1}; // vCPU 槽位（核心）數、可見邏輯處理器數（total ≥ slots）
    unsigned count()const noexcept{return total;}
    std::uint64_t mask()const noexcept{return count()>=64?UINT64_MAX:(UINT64_C(1)<<count())-1;}
    unsigned threads(unsigned slot)const noexcept{return total/slots+(slot<total%slots?1U:0U);}
    unsigned max_threads()const noexcept{return total/slots+(total%slots?1U:0U);}
    unsigned number(unsigned slot)const noexcept{return slot*(total/slots)+(slot<total%slots?slot:total%slots);}
    unsigned slot(unsigned number)const noexcept{
        const unsigned q=total/slots,r=total%slots,wide=r*(q+1);
        return number<wide?number/(q+1):r+(number-wide)/q;
    }
    std::uint64_t core_mask(unsigned slot)const noexcept{
        const auto t=threads(slot);return (t>=64?UINT64_MAX:(UINT64_C(1)<<t)-1)<<number(slot);
    }
    std::uint64_t fold(std::uint64_t visible)const noexcept{
        if(total==slots)return visible;
        std::uint64_t result=0;
        for(unsigned b=0;b<count();++b)if((visible>>b)&1U)result|=UINT64_C(1)<<slot(b);
        return result;
    }
    std::uint64_t expand(std::uint64_t slot_mask)const noexcept{
        if(total==slots)return slot_mask;
        std::uint64_t result=0;
        for(unsigned s=0;s<slots;++s)if((slot_mask>>s)&1U)result|=core_mask(s);
        return result;
    }
};
inline unsigned requested_guest_logical_processors() noexcept {
    static const unsigned value=[]{
        const char* text=std::getenv("X64ARM_GUEST_LOGICAL_PROCESSORS");if(!text || !*text)return 0U;
        char* end=nullptr;const auto parsed=std::strtoul(text,&end,10);
        return end && !*end && parsed<=64?static_cast<unsigned>(parsed):0U;
    }();
    return value;
}
inline VisibleProcessors visible_processors(unsigned slots,bool x86) noexcept {
    VisibleProcessors result;result.slots=slots?slots:1U;result.total=result.slots;
    const auto requested=requested_guest_logical_processors();const unsigned limit=x86?32U:64U;
    if(requested>result.slots)result.total=requested<limit?requested:limit;
    if(result.total<result.slots)result.total=result.slots;
    return result;
}
}
