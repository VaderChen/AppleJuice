#pragma once
#include <array>
#include <cstdint>
namespace x64arm::detail {
// DXGI_FRAME_STATISTICS（32 位元組）：依顯示更新率把最後一次 Present 對齊到其後的第一個垂直同步。
// 垂直同步以 QueryPerformanceCounter 的 100 ns 時鐘切成固定週期，與 WaitForVBlank 使用同一基準；D3D11 與 D3D12 交換鏈共用。
inline std::array<std::uint8_t,32> dxgi_frame_statistics(std::uint64_t frames,std::uint64_t present_ticks,std::uint64_t numerator,std::uint64_t denominator) noexcept {
    std::array<std::uint8_t,32> stats{};
    if(!numerator || !denominator){numerator=60;denominator=1;}
    const auto period=static_cast<unsigned __int128>(denominator)*10000000U;
    const auto refresh=static_cast<std::uint64_t>((static_cast<unsigned __int128>(present_ticks)*numerator+period-1)/period);
    const auto sync=static_cast<std::uint64_t>(static_cast<unsigned __int128>(refresh)*period/numerator);
    const auto put=[&](std::size_t at,std::uint64_t value,unsigned bytes){for(unsigned i=0;i<bytes;++i)stats[at+i]=static_cast<std::uint8_t>(value>>(8*i));};
    put(0,frames,4);put(4,refresh,4);put(8,refresh,4);put(16,sync,8); // PresentCount、PresentRefreshCount、SyncRefreshCount、SyncQPCTime
    return stats;
}
}
