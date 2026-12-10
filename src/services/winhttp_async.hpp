#pragma once

#include <array>
#include <cstdint>
#include <map>
#include <vector>

// WinHTTP 非同步 session（WINHTTP_FLAG_ASYNC）的請求狀態。
//
// 宿主傳輸與同步流程共用同一個後端（請求本文到齊後開始傳輸，完整回應到齊後才交付），差別只在結果改由狀態回呼通知：
//   WinHttpSendRequest         → SENDREQUEST_COMPLETE（本文未齊時由 WinHttpWriteData 補齊）
//   WinHttpWriteData           → WRITE_COMPLETE（DWORD：寫入的位元組數）
//   WinHttpReceiveResponse     → HEADERS_AVAILABLE；傳輸失敗為 REQUEST_ERROR（WINHTTP_ASYNC_RESULT{API_RECEIVE_RESPONSE, 錯誤碼}）
//   WinHttpQueryDataAvailable  → DATA_AVAILABLE（DWORD：可讀取的位元組數）
//   WinHttpReadData            → READ_COMPLETE（呼叫端緩衝區位址與實際讀取長度）
//   等待回應期間關閉 handle    → REQUEST_ERROR（ERROR_WINHTTP_OPERATION_CANCELLED）之後才是 HANDLE_CLOSING
// 連線與送出階段的失敗在此後端要到傳輸結束才知道，一律在 WinHttpReceiveResponse 的結果回報。
//
// WebSocket handle（WinHttpWebSocketCompleteUpgrade 自非同步請求取得）的操作同樣立即回傳 NO_ERROR、結果由狀態回呼通知：
//   WinHttpWebSocketSend       → WRITE_COMPLETE（WINHTTP_WEB_SOCKET_STATUS：位元組數與緩衝區類型）
//   WinHttpWebSocketReceive    → READ_COMPLETE（WINHTTP_WEB_SOCKET_STATUS；函式的輸出指標可為 NULL、不寫入；等待期間不套用 receive timeout）
//   WinHttpWebSocketShutdown   → SHUTDOWN_COMPLETE（沒有狀態資訊）
//   WinHttpWebSocketClose      → CLOSE_COMPLETE（沒有狀態資訊）；呼叫當下取消等待中的接收（REQUEST_ERROR、OPERATION_CANCELLED），之後不可再接收
//   失敗、逾時、關閉 handle    → REQUEST_ERROR（WINHTTP_WEB_SOCKET_ASYNC_RESULT{{0, 錯誤碼}, 操作}；dwResult 固定為 0，以操作欄位辨識）
// 同類操作未完成前再次呼叫回傳 ERROR_INVALID_OPERATION（送出與 shutdown 互斥）。
// 回呼在受理時預先排入（保留工作執行緒）、完成時才填入狀態並放行；放行順序依完成先後，等待中的接收不擋住送出完成的通知。
//
// 同一個 handle 的回呼逐一執行、不會同時進入（queue_http_callback 的相依關係）；順序依放行先後，預先排入的回呼在結果到齊時才排入序列。
// 狀態以 handle 值為索引、每個客體程序一份，與 handle 表同樣只在 HTTP 服務及排程輪詢的序列化下存取。
namespace x64arm::winhttp_async {
inline constexpr std::uint32_t api_receive_response=1;
inline constexpr std::uint32_t status_headers_available=0x00020000,status_data_available=0x00040000,status_read_complete=0x00080000,
    status_write_complete=0x00100000,status_request_error=0x00200000,status_sendrequest_complete=0x00400000;
inline constexpr std::uint32_t status_close_complete=0x02000000,status_shutdown_complete=0x04000000;
inline constexpr std::uint32_t error_operation_cancelled=12017;
struct Request {
    bool waiting{};                // WinHttpReceiveResponse 已受理，等待宿主傳輸完成
    std::uint64_t callback_wait{}; // 為結果預先排入、尚未放行的回呼（queue_http_callback 的識別碼，0 表示呼叫端沒有登記這類通知）
    bool finished{};               // 傳輸結果已取回（poll_http_io），等待 poll_autoproxy 填入狀態並放行回呼
    std::uint32_t error{};         // finished 時的結果，0 為成功
};
inline std::map<std::uint64_t,Request>& requests(){static std::map<std::uint64_t,Request> items;return items;}
struct WebSocketOperation {
    bool active{};                 // 已受理、尚未通知
    std::uint64_t callback_wait{}; // 預先排入、尚未放行的回呼（0 表示呼叫端沒有登記這類通知）
    std::uint64_t ticket{};        // 送出、shutdown、關閉：訊框的送出序號
    std::uint64_t deadline{};      // steady 時鐘（ns），UINT64_MAX 為不限
    std::uint64_t buffer{};        // 接收：呼叫端緩衝區
    std::uint32_t length{};        // 接收：緩衝區容量；送出：位元組數
    std::uint32_t type{};          // 送出：呼叫端指定的緩衝區類型；接收：實際交付的類型
    bool finished{};               // 結果已確定（poll_http_io），等待 poll_autoproxy 寫回客體並放行回呼
    std::uint32_t error{};         // finished 時的結果，0 為成功
    std::vector<std::uint8_t> data; // 接收：已自連線取出、尚未寫回客體的資料
};
// 以 handle 值為索引；陣列索引即 WINHTTP_WEB_SOCKET_OPERATION（0 送出、1 接收、2 關閉、3 shutdown）。
inline constexpr std::array<unsigned,4> websocket_notify_order{0,3,1,2}; // 同一輪完成時的通知順序：送出類在前（對方收到後才會回應），關閉排最後
inline constexpr std::uint32_t websocket_completion(unsigned operation){
    return operation==0?status_write_complete:operation==1?status_read_complete:operation==2?status_close_complete:status_shutdown_complete;
}
inline std::map<std::uint64_t,std::array<WebSocketOperation,4>>& websockets(){static std::map<std::uint64_t,std::array<WebSocketOperation,4>> items;return items;}
}
