#pragma once
// CNG 雜湊家族（BCryptOpenAlgorithmProvider（雜湊演算法）／GetProperty／CreateHash／DuplicateHash／HashData／FinishHash／
// DestroyHash／Hash／CloseAlgorithmProvider）
// 的 worker 本地完成。與協調者 invoke_crypto 共用同一份狀態（RuntimeState::crypto_algorithms／crypto_hashes）與語義：
// 檢查順序、NTSTATUS 與寫入內容都相同；任何 worker 無法原生存取的記憶體、需要金鑰或其他提供者的物件、多重雜湊等情況
// 回傳 std::nullopt，由協調者以完整路徑重做（此時狀態與客體記憶體都尚未改變）。
//
// 同步：協調者 invoke_crypto 全程持有 crypto_state_mutex（遞迴，巢狀服務可重入）；worker 只 try_lock，取不到就交回協調者。
// worker 持鎖期間只做宿主運算與原生記憶體複製，不等待協調者，所以協調者排空 worker（映射寫入鎖）時不會互鎖。
// worker 建立的雜湊 handle 取自獨立的原子計數範圍（見 cng_worker_handle_base），不與協調者其他服務共用的
// next_crypto_handle 競爭。
#include "x64arm/windows_runtime.hpp"
#include <array>
#include <cstdint>
#include <filesystem>
#include <mutex>
#include <optional>
#include <span>
#include <string_view>

namespace x64arm::detail {
std::recursive_mutex& crypto_state_mutex() noexcept;
// worker 建立的 CNG 雜湊 handle 從此值起遞增（協調者的 next_crypto_handle 自 0x80000 起逐一遞增，不會到達此範圍）。
inline constexpr std::uint64_t cng_worker_handle_base=UINT64_C(0x100000000);
// worker 存取客體記憶體的介面（實作只經原生視窗，不改變映射、不寫寫入時複製頁與可執行頁）。
struct CngGuestAccess {
    // 全部可讀才回 true；不可讀時 bytes 內容未定義。
    virtual bool read(std::uint64_t address,std::span<std::uint8_t> bytes) const=0;
    // 整段可由 worker 直接寫入（不與返回位址槽重疊）。
    virtual bool writable(std::uint64_t address,std::size_t size) const=0;
    // 呼叫前已以 writable 核對同一範圍。
    virtual void write(std::uint64_t address,std::span<const std::uint8_t> bytes) const=0;
protected:
    ~CngGuestAccess()=default;
};
bool cng_hash_worker_symbol(std::string_view symbol) noexcept;
// cng_function_enabled（BCryptOpenAlgorithmProvider 的 Default 內容檢查）結果快取，呼叫者須持 crypto_state_mutex。
// 協調者每次實際查登錄後寫入（含當時登錄資料檔的戳記）；worker 查詢時重新取檔案戳記，與記錄相同才採用，
// 否則（或沒有記錄）回傳空值交回協調者。與登錄無關的固定結果（不在目錄中的演算法、沒有外部 I/O 的登錄）不需戳記。
void cng_function_cache_store(std::u16string_view algorithm,bool enabled,const std::filesystem::path& registry,
                              const std::array<std::uint64_t,7>* stamp);
std::optional<bool> cng_function_cache_lookup(std::u16string_view algorithm);
// args：Win64 引數 0～6（第 5～7 個取自堆疊）。回傳 NTSTATUS；std::nullopt＝交回協調者。
std::optional<std::uint32_t> cng_hash_worker_call(RuntimeState& runtime,std::string_view symbol,std::span<const std::uint64_t,7> args,
                                                  const CngGuestAccess& guest);
}
