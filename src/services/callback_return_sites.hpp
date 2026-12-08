#pragma once
// 引擎回呼與執行緒入口在系統映像內的跳板位址。
// Windows 的回呼與執行緒常式由 ntdll／kernel32 內的程式呼叫，客體看到的返回位址、執行緒初始 RIP
// 與執行緒池工作者的起始位址都位於系統映像；內建 ntdll 與 kernel32 產生時在程式碼區尾端放入跳到
// 引擎回呼頁的間接跳躍（隨映像發布成 System32 檔案，記憶體與檔案內容一致）。推入客體堆疊或回報給
// 客體時改用跳板，堆疊走訪與排程判斷再對應回引擎入口。
#include <array>
#include <atomic>
#include <cstdint>
#include <cstdlib>
#include <string_view>

namespace x64arm::callback_return_sites {
// Callback：一般客體回呼的返回位址（ntdll）；Thread：執行緒常式的返回位址（kernel32）；
// ThreadStart：新執行緒的初始 RIP（ntdll，對應 RtlUserThreadStart）；
// WorkerStart：引擎內部工作執行緒回報的起始位址（ntdll，對應執行緒池工作者常式）。
enum class Kind : unsigned {Callback=0,Thread=1,ThreadStart=2,WorkerStart=3};
inline constexpr unsigned kinds=4;
struct Entry {std::atomic<std::uint64_t> site{0};std::atomic<std::uint64_t> target{0};};
// 依執行模式分開保存；內建模組的固定配置使同一模式的跳板位址固定。
inline std::array<Entry,2*kinds>& table() noexcept {
    static std::array<Entry,2*kinds> value{};
    return value;
}
inline unsigned index(bool x86,Kind kind) noexcept {return (x86?kinds:0U)+static_cast<unsigned>(kind);}
inline bool enabled() noexcept {
    static const bool value=[] {const auto* setting=std::getenv("X64ARM_IMAGE_RETURN_SITES");return setting && std::string_view(setting)=="1";}();
    return value;
}
inline void publish(bool x86,Kind kind,std::uint64_t site,std::uint64_t target) noexcept {
    auto& entry=table()[index(x86,kind)];
    entry.target.store(target,std::memory_order_relaxed);entry.site.store(site,std::memory_order_relaxed);
}
// 交給客體的位址：有跳板時用跳板，否則沿用引擎入口。
inline std::uint64_t site(bool x86,Kind kind,std::uint64_t internal) noexcept {
    if(!enabled())return internal;
    const auto value=table()[index(x86,kind)].site.load(std::memory_order_relaxed);
    return value?value:internal;
}
// 從客體讀回的位址：跳板對應回引擎入口，其他位址不變。
inline std::uint64_t internal(bool x86,std::uint64_t address) noexcept {
    if(!address)return address;
    for(unsigned kind=0;kind<kinds;++kind){
        const auto& entry=table()[index(x86,static_cast<Kind>(kind))];
        if(address==entry.site.load(std::memory_order_relaxed))return entry.target.load(std::memory_order_relaxed);
    }
    return address;
}
// 執行緒起始位址（ThreadQuerySetWin32StartAddress、程序清單）：引擎內部工作執行緒的入口位於引擎服務區，
// 回報 ntdll 內的工作者跳板，與 Windows 執行緒池工作者的起始位址同樣落在 ntdll；客體自己的入口不變。
inline std::uint64_t reported_entry(bool x86,bool engine_entry,std::uint64_t entry) noexcept {
    return engine_entry?site(x86,Kind::WorkerStart,entry):entry;
}
// 返回位址跳板（堆疊走訪的最外層框架）。
inline bool is_site(bool x86,std::uint64_t address) noexcept {
    return address && (address==table()[index(x86,Kind::Callback)].site.load(std::memory_order_relaxed) ||
                       address==table()[index(x86,Kind::Thread)].site.load(std::memory_order_relaxed));
}
}
