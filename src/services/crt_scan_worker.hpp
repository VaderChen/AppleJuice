#pragma once
// worker 本地的字串掃描（sscanf 家族）：windows_parallel_services.cpp 在呼叫原掃描流程（WindowsServices::invoke_crt_scan）前
// 設定本執行緒的 Context，windows_crt_scan.cpp 依此改用呼叫執行緒的 errno 格位與 locale，並在任何需要協調者的情況丟出 Decline：
// 無效參數（要呼叫處理常式）、輸出落在寫入時複製頁（私有化需要獨占映射鎖）、沒有 errno 格位卻要寫 errno、非字串來源。
// 掃描輸出只由輸入決定，交回後協調者從頭重做會寫入相同的值。
#include <cstdint>
#include <string_view>

namespace x64arm {
struct CrtLocaleObject;
namespace crt_scan_worker {
struct Context {
    std::uint64_t errno_cell{};
    const CrtLocaleObject* locale{};
};
struct Decline {};
inline thread_local const Context* active=nullptr;
// 讀取客體字串的 scanf 家族（不含 stdin／檔案／主控台來源）。
bool string_symbol(std::string_view name);
}
}
