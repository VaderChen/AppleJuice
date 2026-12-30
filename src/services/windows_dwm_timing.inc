// 合成時序：DwmGetCompositionTimingInfo 與 DwmFlush。與 DXGI 的 GetFrameStatistics、WaitForVBlank 使用同一基準：依目前顯示模式的更新率，
// 把 QueryPerformanceCounter 的時鐘切成固定週期，因此程式以任一介面取得的垂直同步時刻一致。
// 沒有顯示模式（無視窗後端）時同樣以 60 Hz 推算；DwmIsCompositionEnabled 回報停用時才回 DWM_E_COMPOSITIONDISABLED。
// 預設關閉（X64ARM_DWM_TIMING=1 開啟）：週期是推算值，不是實際顯示器的垂直同步；依它以計時器對齊的程式只會多等，幀率低於更新率時每幀都損失一段時間。
struct DwmTiming {std::uint64_t numerator{},denominator{},refresh{},vblank{},next{};};
std::optional<DwmTiming> dwm_timing(bool enabled,NativeGui* native,std::uint64_t now) {
    static const bool supported=[] {const auto* value=std::getenv("X64ARM_DWM_TIMING");return value && std::string_view(value)=="1";}();
    if(!supported || !enabled)return {};
    DwmTiming result;result.numerator=60;result.denominator=1;
    if(native)if(const auto mode=native->current_display_mode();mode && mode->refresh_numerator && mode->refresh_denominator){
        result.numerator=mode->refresh_numerator;result.denominator=mode->refresh_denominator;
    }
    const auto period=static_cast<unsigned __int128>(result.denominator)*10000000U; // 100 ns 時鐘 × 更新率分子
    result.refresh=static_cast<std::uint64_t>(static_cast<unsigned __int128>(now)*result.numerator/period);
    result.vblank=static_cast<std::uint64_t>(static_cast<unsigned __int128>(result.refresh)*period/result.numerator);
    result.next=static_cast<std::uint64_t>((static_cast<unsigned __int128>(result.refresh)+1)*period/result.numerator);
    return result;
}
// DWM_TIMING_INFO（pack 1，292 位元組）。Windows 8.1 起只接受 NULL 視窗，內容是整個桌面的合成時序；逐視窗的影格統計欄位為零。
std::array<std::uint8_t,292> dwm_timing_info(const DwmTiming& timing) {
    std::array<std::uint8_t,292> info{};
    const auto put=[&](std::size_t offset,std::uint64_t value,unsigned bytes){for(unsigned i=0;i<bytes;++i)info[offset+i]=static_cast<std::uint8_t>(value>>(8*i));};
    put(0,info.size(),4);
    put(4,timing.numerator,4);put(8,timing.denominator,4);      // rateRefresh
    put(12,(timing.denominator*10000000U+timing.numerator/2)/timing.numerator,8); // qpcRefreshPeriod
    put(20,timing.numerator,4);put(24,timing.denominator,4);    // rateCompose
    put(28,timing.vblank,8);put(36,timing.refresh,8);           // qpcVBlank、cRefresh
    put(44,timing.refresh,4);put(48,timing.vblank,8);           // cDXRefresh、qpcCompose
    put(56,timing.refresh,8);put(68,timing.refresh,8);          // cFrame、cRefreshFrame
    return info;
}
