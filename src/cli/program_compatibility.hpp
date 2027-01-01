#pragma once
#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <filesystem>
#include <string>
#include <string_view>

namespace x64arm::cli {
// 個別程式相容性：只收錄實測確認「不調整就無法正常執行」（含慢到程式自身逾時）的程式，以 EXE 檔名（不分大小寫）辨識，一般程式完全不受影響。
// 在 run-pe 解析參數後套用；由 Steam 等父程序建立的子程序同樣經 run-pe 套用，其子程序沿用調整後的設定。
// X64ARM_PROGRAM_COMPATIBILITY=0 全部關閉（只供對照與診斷）。
struct ProgramCompatibility {
    std::string_view image;      // 小寫 EXE 檔名
    unsigned processors;         // 使用的 vCPU 數（取代 --cpu；不超過宿主實體核心數；0＝不改）
    unsigned visible_processors; // 客體可見的邏輯處理器數（大於 vCPU 數時以 SMT 呈現，見 services/visible_processors.hpp；0＝與 vCPU 數相同）
    unsigned smc_rate{};         // 熱自修改頁門檻（X64ARM_AOT_SMC_RATE，每秒影響轉譯的寫入次數；0＝核心預設 64；明確設定環境變數時以設定為準）
    unsigned gpu_vendor{};       // 回報的顯示卡廠商編號（X64ARM_GPU_VENDOR_ID；0＝不改，回報 Apple 0x106B；明確設定環境變數時以設定為準）
    std::string_view gpu_driver_version{}; // 與 gpu_vendor 一起回報的驅動版本 "a.b.c.d"（X64ARM_GPU_DRIVER_VERSION；空＝本引擎的版本）
    std::string_view guest_environment{};  // 加入程序初始環境的變數 "NAME=VALUE"（多筆以 \n 分隔；經 X64ARM_GUEST_ENVIRONMENT 傳入，見 services/guest_environment_request.hpp；明確設定的同名變數優先）
    unsigned d3d12_feature_level{}; // D3D12CreateDevice 接受的最高特性等級（X64ARM_D3D12_FEATURE_LEVEL；0＝不改，實際支援的 12_1；明確設定環境變數時以設定為準）
    bool visible_inherited{true};   // visible_processors 是否由子程序沿用；false＝只影響這個程序本身
    bool typed_uav_load{};          // 回報支援額外格式的型別化 UAV 讀取（X64ARM_METAL_TYPED_UAV_LOAD；功能一律可用，預設不回報；明確設定環境變數時以設定為準）
};
inline constexpr ProgramCompatibility program_compatibility[]{
    // Forza Horizon 6：邏輯處理器少於 5 個即顯示 FH101 並只能結束。預設使用六個實際 vCPU。
    // 宿主實體核心不足或縮減 vCPU 進行對照時，仍保留六個可見邏輯處理器。
    // 保護層逐頁、每秒只改寫數次已轉譯的遊戲函式入口（分散數千頁），預設門檻 64 永遠達不到熱頁，每次寫入都全體靜止撤銷；
    // 門檻 2 時開機期間的全體靜止次數約降為十分之一以下。
    // 遊戲要求已安裝的 Microsoft Gaming Services（版本取自登錄 HKLM\Software\Microsoft\GamingServices），沒有時在標題顯示
    //「Invalid Gaming Services Detected」無法繼續；遊戲本身支援的另一條路徑是 Steam Deck：ISteamUtils::IsSteamRunningOnSteamDeck()
    //（steamclient64.dll 讀程序環境變數 SteamDeck）為真時略過該檢查、存檔改用行程內上傳。因此只對 FH6 加上這個環境變數。
    {"forzahorizon6.exe", 6, 6, 2, 0, {}, "SteamDeck=1"},
    // Steam 用戶端以「邏輯處理器數 − 2，至少 1」決定下載內容的解密與解壓縮執行緒數。兩個 vCPU 時只有一條執行緒，單核滿載成為
    // 下載速度的上限，另一個 vCPU 卻大半閒置。回報四個邏輯處理器（vCPU 數不變）使其開出兩條；只影響用戶端本身，
    // 網頁程序與遊戲仍依各自的 vCPU 數配置執行緒。
    {"steam.exe", 0, 4, 0, 0, {}, {}, 0, false},
    // Steam 的 Chromium（CEF）在 Windows 上只對名單內的顯示卡廠商開啟 GPU 柵格化；回報 Apple（0x106B）時整個介面
    // 改在 CPU 柵格化後逐塊上傳，影片也走不到可用的上傳路徑（商店預告片顯示成全白），已影響正常使用。
    // 因此只對這支程式改報 AMD 的廠商編號，其子程序（GPU／renderer 程序）沿用；其他程式看到的顯示卡不變。
    // 驅動版本要一併回報：Chromium 對版本 8.17.12.6973 以下的同廠商驅動停用 D3D11（ANGLE 只剩 D3D9，GPU 程序無法啟動）。
    // 不選 NVIDIA：Chromium 會對 NVIDIA 使用可取樣的 NV12 貼圖與廠商私有的影片處理器擴充。
    {"steamwebhelper.exe", 0, 0, 0, 0x1002, "31.0.24033.1003"},
    // FINAL FANTASY VII REBIRTH：以最低特性等級 12_2 建立裝置，失敗就顯示「DX12 is not supported on your system」並結束。實際用到的只有
    // 網格著色器（已支援）；12_2 另外包含的光線追蹤、VRS 與 sampler feedback 照常由 CheckFeatureSupport 回報未支援，遊戲依此不使用。
    {"ff7rebirth_.exe", 0, 0, 0, 0, {}, {}, 0xc200},
    // FINAL FANTASY XVI DEMO：啟動時要求 R16G16_FLOAT、R11G11B10_FLOAT、R10G10B10A2_UNORM 的型別化 UAV 讀取，沒有就顯示
    //「Graphics card is not supported」並結束。
    {"ffxvi_demo.exe", 0, 0, 0, 0, {}, {}, 0, true, true},
};
inline std::string program_compatibility_image_name(std::string_view image) {
    auto name = std::filesystem::path(std::string(image)).filename().string();
    std::ranges::transform(name, name.begin(), [](unsigned char value) { return static_cast<char>(std::tolower(value)); });
    return name;
}
inline const ProgramCompatibility *find_program_compatibility(std::string_view image) {
    if (image.empty()) return nullptr;
    if (const auto *value = std::getenv("X64ARM_PROGRAM_COMPATIBILITY"); value && std::string_view(value) == "0") return nullptr;
    const auto name = program_compatibility_image_name(image);
    for (const auto &item : program_compatibility)
        if (item.image == name) return &item;
    return nullptr;
}
}
