#pragma once
#include <cstdint>
#include <memory>
#include <string>
#include <vector>
namespace x64arm::detail {
// 前景讓路：使用中的程式持續呈現畫面（遊戲）時，與它沒有上下層關係的其他客體程序退到 macOS 背景等級（效率核心），
// 失去前景或停止呈現就恢復。狀態放在客體工作階段共用目錄的一個小檔，不需跨程序請求。
// 讓路的程序只登記自己，等級由前景程式代為設定：macOS 分開記錄自行設定與他人設定的背景等級，只有後者能由他人解除。
// 讓路中的程序若持有跨程序鎖卻排不到核心，等鎖的一方以 lift() 先恢復它們，下一次輪詢再由前景程式重新設定。
// Steam 的網頁程序在遊戲執行時仍持續繪製（約 1.2～1.5 顆核心）；退到效率核心後遊戲的幀率明顯提高。
class ForegroundShare {
public:
    struct Input {
        std::uint64_t now_ns{};   // 全系統共用的單調時間
        std::uint64_t presents{}; // 本程序累計呈現次數
        bool input_active{};      // 本程序目前取得宿主前景
        bool has_active_window{}; // 本程序有客體作用中視窗
        bool (*alive)(std::uint32_t){}; // 程序是否仍存在
        bool standalone{};       // 由使用者直接開啟（上層不是客體程序）：可能是遊戲的啟動器或平台用戶端，正在回應遊戲的請求，不讓路
    };
    ForegroundShare(const std::string& directory, std::uint32_t pid, std::vector<std::uint32_t> ancestors);
    ~ForegroundShare();
    ForegroundShare(const ForegroundShare&) = delete;
    ForegroundShare& operator=(const ForegroundShare&) = delete;
    // 更新本程序的狀態，回傳本程序現在是否應讓路。
    bool poll(const Input& input);
    // 目前有其他程序被設為背景等級，且本程序不是其中之一。
    static bool lowering() noexcept;
    // 立即恢復所有讓路中程序的一般等級。
    static void lift() noexcept;
    // 設定某程序的背景等級；單元測試以假的程序編號執行，必須先換掉；空值恢復預設。
    using Applier = void (*)(std::uint32_t pid, bool background);
    static void set_applier(Applier applier) noexcept;
    // 最後取得宿主前景的客體程序；尚無登記時為 0。
    std::uint32_t active() const noexcept;
    static std::vector<std::uint32_t> ancestors_of(std::uint32_t pid);
    static constexpr std::uint64_t interval_ns = 250'000'000;

private:
    struct Shared;
    bool decide(const Input& input);
    void announce(bool yields);
    void settle(bool foreground);
    static void lift(Shared& shared) noexcept;
    Shared* shared_{};
    std::uint32_t pid_;
    std::vector<std::uint32_t> ancestors_; // 由近而遠，不含自己
    bool was_active_{}, presenter_{}, sustained_{};
    std::uint64_t window_start_{}, window_presents_{};
    unsigned fast_{}, slow_{};
    int slot_{-1};      // 登記讓路所用的格
    unsigned stuck_{};  // 已不必讓路、但仍無人解除的輪詢次數
};
}
