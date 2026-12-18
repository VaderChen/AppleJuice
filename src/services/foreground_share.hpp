#pragma once
#include <cstdint>
#include <memory>
#include <string>
#include <vector>
namespace x64arm::detail {
// 前景讓路：使用中的程式持續呈現畫面（遊戲）時，與它沒有上下層關係的其他客體程序退到 macOS 背景等級（效率核心），
// 失去前景或停止呈現就恢復。狀態放在客體工作階段共用目錄的一個小檔，不需跨程序請求。
// Steam 的網頁程序在遊戲執行時仍持續繪製（約 1.2～1.5 顆核心）；退到效率核心後遊戲的幀率明顯提高。
class ForegroundShare {
public:
    struct Input {
        std::uint64_t now_ns{};   // 全系統共用的單調時間
        std::uint64_t presents{}; // 本程序累計呈現次數
        bool input_active{};      // 本程序目前取得宿主前景
        bool has_active_window{}; // 本程序有客體作用中視窗
        bool (*alive)(std::uint32_t){}; // 程序是否仍存在
    };
    ForegroundShare(const std::string& directory, std::uint32_t pid, std::vector<std::uint32_t> ancestors);
    ~ForegroundShare();
    ForegroundShare(const ForegroundShare&) = delete;
    ForegroundShare& operator=(const ForegroundShare&) = delete;
    // 更新本程序的狀態，回傳本程序現在是否應讓路。
    bool poll(const Input& input);
    static std::vector<std::uint32_t> ancestors_of(std::uint32_t pid);
    static constexpr std::uint64_t interval_ns = 250'000'000;

private:
    struct Shared;
    Shared* shared_{};
    std::uint32_t pid_;
    std::vector<std::uint32_t> ancestors_; // 由近而遠，不含自己
    bool was_active_{}, presenter_{}, sustained_{};
    std::uint64_t window_start_{}, window_presents_{};
    unsigned fast_{}, slow_{};
};
}
