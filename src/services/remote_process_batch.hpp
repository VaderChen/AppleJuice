#pragma once
// 跨程序資訊請求的批次版本：同一個服務內要向多個引擎程序查詢時（程序清單、執行緒清單、CPU 時間、handle 數），
// 先把全部請求送出，再一起等待回覆。各請求仍以 {pid, sequence} 對應回覆，錯誤碼、逾時與目標程序已結束的判定
// 與逐一請求相同；差別只在多個程序同時處理，不再逐一等待每個程序排到服務邊界。
#include <array>
#include <chrono>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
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
    // 具名交換檔的代號（非 0 時不隨請求傳 descriptor，對方依 named_exchange_path 開啟同一個檔案，見下）。
    std::uint64_t exchange{};
    // 回覆：error 為 0 時 values／mode／handle／type 是對方回覆的欄位。
    std::uint32_t error{}, type{};
    std::uint64_t handle{};
    // 內部狀態；done 預先為 true 的項目不送出（呼叫端已決定結果）。
    std::uint64_t sequence{};
    bool sent{}, done{};
};
// 具名交換檔（12-14）：快照類請求（kind 14）原本把未連結的暫存檔以 SCM_RIGHTS 隨請求傳給對方。FH6 每輪約 300 次
// 向 9 個 Steam 程序請求 handle 清單，描述元傳遞每次都要取核心全系統的 uipc_lock；兩次整機卡死都從這條通道開始。
// 對方支援時（程序端點帶 owner 執行位元，與逐對 socket 相同）改在 session 目錄建立 xfer-<請求者>-<代號>，請求只帶代號，
// 對方以路徑開啟、寫入後回覆，請求者讀完即刪除。X64ARM_TRANSFER_NAMED_FILES=0 停用（改回 SCM_RIGHTS）。
constexpr std::uint32_t named_exchange_protocol = 0x31585846U;
std::string named_exchange_path(const std::string& directory, std::uint32_t sender, std::uint64_t exchange);
bool named_exchange_supported(const std::string& directory, std::uint32_t pid);
std::uint64_t next_named_exchange() noexcept;
// poll：排空本程序的傳輸通道（收進回覆表）；available：目標程序是否仍存活。
void remote_process_batch(HandleTransferState& transfer, std::uint32_t self, std::vector<RemoteProcessBatchItem>& items,
                          const std::function<void()>& poll, const std::function<bool(std::uint32_t)>& available);
// 上列流程的單步版本：begin 配序號並回傳未完成數；step 送出未送的請求、收進已到的回覆、處理對方已結束，expired 時把其餘項目
// 標為逾時；回傳仍未完成數。都不等待。
std::size_t remote_process_batch_begin(HandleTransferState& transfer, std::vector<RemoteProcessBatchItem>& items);
std::size_t remote_process_batch_step(HandleTransferState& transfer, std::uint32_t self, std::vector<RemoteProcessBatchItem>& items,
                                      const std::function<bool(std::uint32_t)>& available, bool expired);
// 有未完成項目的回覆已到（尚未以 step 收進）。
bool remote_process_batch_replied(const HandleTransferState& transfer, const std::vector<RemoteProcessBatchItem>& items);
// 停駐中的系統快照請求（ThreadWaitKind::RemoteSnapshot）：Windows 只擋住呼叫 NtQuerySystemInformation 的執行緒，其他執行緒照常執行；
// 原本在全體靜止中等其他程序的回覆，FH6 每次約 27 ms、最長 235 ms，整個遊戲停住。全部到齊後重新執行原呼叫並取用結果。
struct RemoteSnapshotWait {
    std::vector<std::uint32_t> ids;                 // 送出請求時的程序清單
    std::vector<RemoteProcessBatchItem>* items{};   // owner 內的批次
    std::shared_ptr<void> owner;                    // RemoteSnapshotRequests（windows_process.cpp）
    std::chrono::steady_clock::time_point deadline{};
    bool done{};
};
// 只送出、不等回覆（非同步通知，例如 Ctrl+C 分送；Windows 也不回報個別成員失敗）：配序號並送出一次。暫時送不出
// （對方佇列滿、端點尚未綁定）時由之後的輪詢重送，回覆到達即丟棄（不佔回覆表），5 秒或對方結束後放棄。
// 不接受隨附描述元（重送時無法保證擁有權）；立即失敗時 item.done 為 true、item.error 為錯誤碼。
void remote_process_post(HandleTransferState& transfer, std::uint32_t self, RemoteProcessBatchItem& item);
// 不全停的等待解析（resident_resolve_waits）用的輕量排空：只處理 handle 匯入／匯出、回覆與確認，需要完整狀態的請求
// （執行緒控制、記憶體操作、程序資訊等）留在佇列，交給下一次完整排程。
// transfer_light_pending：本程序的轉移通道可讀、且沒有留待完整排程的請求。
bool transfer_light_pending(const HandleTransferState& transfer) noexcept;
// transfer_recent：最近（2 秒內）收過其他程序的 handle 匯入／匯出請求；協調者據此在客體運算時縮短輪詢期限。
bool transfer_recent(const HandleTransferState& transfer) noexcept;
// 不全停的等待解析上次輪詢管道重疊 I/O 時的 session 喚醒世代（與轉移通道同屬跨程序狀態，放在同一個結構）。
std::uint64_t& transfer_pipe_epoch(HandleTransferState& transfer) noexcept;
// 管道重疊 I/O 完成時記下時間；transfer_pipe_recent：最近（2 秒內）有管道重疊 I/O 完成。
void transfer_pipe_completed(HandleTransferState& transfer) noexcept;
bool transfer_pipe_recent(const HandleTransferState& transfer) noexcept;
// 範圍內的 poll_handle_transfers 走輕量排空。
struct TransferLightScope {
    HandleTransferState& transfer;
    explicit TransferLightScope(HandleTransferState& state) noexcept;
    ~TransferLightScope();
    TransferLightScope(const TransferLightScope&)=delete;
    TransferLightScope& operator=(const TransferLightScope&)=delete;
};
}
}
