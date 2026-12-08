#pragma once
// 程序快照發布頁：每個引擎程序在 session 目錄放一頁共用資料，內容是其他程序列舉程序／執行緒
// （NtQuerySystemInformation 類別 5、Toolhelp）時要向它請求的資料：程序名稱、父程序、基本優先順序、
// 執行緒清單、handle 數與 CPU 時間基準。列舉方直接讀取，不必逐一請求其他程序並等它們排到服務邊界才回覆。
//
// 一致性：擁有者在執行緒建立／結束、優先順序變更時遞增 generation（不必立即重寫），之後在排程邊界重新發布，
// 發布時把當下的 generation 記為 published。列舉方只在 published 與 generation 相同時採用名稱與執行緒清單，
// 否則沿用跨程序請求，因此不會讀到比請求更舊的清單。handle 數與週期數由擁有者定期更新（最多落後一個發布間隔，
// 與 Windows 快照本身的時間差同級）；CPU 時間由列舉方以宿主即時計算。X64ARM_PROCESS_SNAPSHOT_PAGE=0 停用讀取。
#include <array>
#include <cstdint>
#include <string>
#include <vector>

namespace x64arm {
struct ProcessState;
namespace detail {
struct ProcessSnapshotHeader {
    static constexpr std::uint64_t expected_magic = UINT64_C(0x3150534e52413458);
    static constexpr std::size_t page_size = 65536;
    std::uint64_t magic{expected_magic}, birth{};
    std::uint32_t pid{}, sequence{}, generation{}, published{};
    std::uint32_t parent{}, active_threads{}, base_priority{}, handle_count{};
    std::uint32_t name_bytes{}, thread_bytes{}, host_clock{}, reserved{};
    std::array<std::uint64_t, 5> accounting{}; // 發布當下的 local_process_accounting
    std::uint64_t user_start{}, kernel_start{}; // 宿主 CPU 時間基準（host_clock 時列舉方即時換算）
    // 之後依序接名稱（UTF-16LE，含結尾 0）與執行緒清單（每筆 12 bytes：識別碼、擁有程序、優先順序）。
};
struct PublishedProcessSnapshot {
    std::uint32_t parent{}, active_threads{}, base_priority{}, handle_count{};
    std::array<std::uint64_t, 5> accounting{};
    std::vector<std::uint8_t> name, threads;
};
bool process_snapshot_pages_enabled() noexcept;
// 讀取 pid 的發布頁；沒有發布頁（舊版引擎、已結束）、格式不符、清單不是最新或連續撞上寫入時回傳 false。
bool read_process_snapshot(const std::string& session, std::uint32_t pid, PublishedProcessSnapshot& out);
// 同一次列舉共用的讀取結果：類別 5 依序擷取程序清單、執行緒清單與 CPU 時間／handle 數，範圍內同一程序的發布頁
// 只讀一次（含讀不到的結果），session 的程序編號也只掃描一次；範圍結束即丟棄，不跨服務呼叫保留。
class ProcessSnapshotReadScope {
public:
    ProcessSnapshotReadScope();
    ~ProcessSnapshotReadScope();
    ProcessSnapshotReadScope(const ProcessSnapshotReadScope&) = delete;
    ProcessSnapshotReadScope& operator=(const ProcessSnapshotReadScope&) = delete;
    struct State;
private:
    State* state_;
    State* previous_;
};
// 範圍內已掃描的 session 程序編號：有就複製到 ids 並回傳 true；store 在範圍內保存掃描結果（沒有範圍時不做事）。
bool scoped_session_process_ids(std::vector<std::uint32_t>& ids);
void store_scoped_session_process_ids(const std::vector<std::uint32_t>& ids);
// 擁有者：狀態世代遞增；是否該重新發布（有未發布的變更，或距上次發布已超過定期間隔）。
void bump_process_snapshot(ProcessState&) noexcept;
bool process_snapshot_due(const ProcessState&) noexcept;
}
}
