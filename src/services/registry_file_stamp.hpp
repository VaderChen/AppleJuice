#pragma once
// 登錄資料檔的戳記（裝置、inode、大小、修改與變更時間），與 RegistryTransaction 的唯讀免鎖判斷相同。
// 供不能開啟登錄交易的 worker 確認「自某次交易以來登錄檔未被任何程序取代」：每次成功的變更都原子取代資料檔，戳記必然不同。
#include <array>
#include <cstdint>
#include <filesystem>
#include <optional>

namespace x64arm {
std::optional<std::array<std::uint64_t,7>> registry_file_stamp(const std::filesystem::path& path) noexcept;
}
