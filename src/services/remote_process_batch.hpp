#pragma once
// 跨程序資訊請求的批次版本：同一個服務內要向多個引擎程序查詢時（程序清單、執行緒清單、CPU 時間、handle 數），
// 先把全部請求送出，再一起等待回覆。各請求仍以 {pid, sequence} 對應回覆，錯誤碼、逾時與目標程序已結束的判定
// 與逐一請求相同；差別只在多個程序同時處理，不再逐一等待每個程序排到服務邊界。
#include <array>
#include <cstdint>
#include <functional>
#include <vector>

namespace x64arm {
struct HandleTransferState;
namespace detail {
struct RemoteProcessBatchItem {
    // 請求：kind／operation／birth／values／mode 與逐一請求的同名欄位相同；descriptor 隨請求傳給對方（不轉移擁有權）。
    std::uint32_t pid{}, kind{}, operation{}, mode{};
    std::uint64_t birth{};
    std::array<std::uint64_t, 5> values{};
    int descriptor{-1};
    // 回覆：error 為 0 時 values／mode／handle／type 是對方回覆的欄位。
    std::uint32_t error{}, type{};
    std::uint64_t handle{};
    // 內部狀態；done 預先為 true 的項目不送出（呼叫端已決定結果）。
    std::uint64_t sequence{};
    bool sent{}, done{};
};
// poll：排空本程序的傳輸通道（收進回覆表）；available：目標程序是否仍存活。
void remote_process_batch(HandleTransferState& transfer, std::uint32_t self, std::vector<RemoteProcessBatchItem>& items,
                          const std::function<void()>& poll, const std::function<bool(std::uint32_t)>& available);
}
}
