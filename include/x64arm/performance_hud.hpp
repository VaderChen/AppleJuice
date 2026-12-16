#pragma once
#include <filesystem>

namespace x64arm {
// 監看 Launcher 的顯示設定快照，執行中切換這個程式的 Metal 效能 HUD；沒有快照（非 Launcher 啟動）時不做任何事。
void watch_performance_hud(const std::filesystem::path& program);
}
