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
    unsigned processors;         // 使用的 vCPU 數（取代 --cpu；不超過宿主實體核心數）
    unsigned visible_processors; // 客體可見的邏輯處理器數（大於 vCPU 數時以 SMT 呈現，見 services/visible_processors.hpp；0＝與 vCPU 數相同）
    unsigned smc_rate{};         // 熱自修改頁門檻（X64ARM_AOT_SMC_RATE，每秒影響轉譯的寫入次數；0＝核心預設 64；明確設定環境變數時以設定為準）
};
inline constexpr ProgramCompatibility program_compatibility[]{
    // Forza Horizon 6：邏輯處理器少於 5 個即顯示 FH101 並只能結束。6 個 vCPU 的協調（全停）成本過高，
    // 因此只對 FH6 改以 4 個 vCPU 模擬 6 個邏輯處理器（2 核 × 2 SMT＋2 核 × 1），不改變回報的處理器身分。
    // 保護層逐頁、每秒只改寫數次已轉譯的遊戲函式入口（分散數千頁），預設門檻 64 永遠達不到熱頁，每次寫入都全體靜止撤銷；
    // 門檻 2 時開機期間的全體靜止次數約降為十分之一以下。
    {"forzahorizon6.exe", 4, 6, 2},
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
