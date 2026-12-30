#pragma once

#include "x64arm/readonly_files.hpp"

#include <cstdint>
#include <string>

namespace x64arm::detail {

// 協調者本地開檔的鎖外預先開啟（見 windows_services.cpp 的 CreateFile 分支）。
// 只在協調者執行緒使用：取狀態寫鎖前先完成宿主端開檔（逐層解析、open、跨程序共用檔案紀錄與租約），
// 鎖內的 invoke_file_open 只在路徑、權限、共用模式與旗標完全相同時取用，其餘仍照原流程開啟。
// 本地服務結束（不論完成、拒絕或例外）時清空，未取用的開檔隨 OpenHostFile 解構關閉並釋放租約。
struct FileOpenPrefetch {
    bool valid{};
    std::string path;
    std::uint32_t access{},sharing{},flags{};
    std::uint64_t thread{},cpu_ns{};
    // 主權杖已跨程序共用時，預先開檔當下的共用權杖版本；鎖內刷新後版本相同才代表權杖內容未變。
    bool token_shared{};std::uint64_t token_revision{};
    OpenHostFile opened;
};

inline FileOpenPrefetch& file_open_prefetch() noexcept {
    static thread_local FileOpenPrefetch value;
    return value;
}

// 檔案屬性查詢的鎖外預先讀取（見 windows_services.cpp 的 GetFileAttributes 分支），取用條件與 FileOpenPrefetch 相同。
struct FileAttributesPrefetch {
    bool valid{};
    std::u16string path;
    std::uint64_t thread{};
    bool token_shared{};std::uint64_t token_revision{};
    FileInformation information;
};

inline FileAttributesPrefetch& file_attributes_prefetch() noexcept {
    static thread_local FileAttributesPrefetch value;
    return value;
}

}  // namespace x64arm::detail
