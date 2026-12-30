#pragma once
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>

namespace x64arm::detail {
// GetProcAddress 成功結果的查詢表。名稱解析本身要走載入器狀態，由協調者完成；同一模組、同一名稱的結果在任何模組卸載之前不變，
// 之後由 worker 直接查表，不必讓全部 vCPU 停下。每幀重新查詢函式位址的程式（自行包裝的繪圖載入器、延遲匯入）原本每次都要全停。
// 只收沒有載入新模組的成功結果；失敗、需要執行 DllMain 的轉送目標與 LastError 都仍由完整路徑處理。
// X64ARM_PARALLEL_PROC_ADDRESS=0 關閉。
class ProcedureAddressCache {
public:
    static constexpr std::size_t name_limit=256;
    static bool enabled() noexcept {
        static const bool value=[] {const auto* text=std::getenv("X64ARM_PARALLEL_PROC_ADDRESS");return !text || std::string_view(text)!="0";}();
        return value;
    }
    static ProcedureAddressCache& instance() {static ProcedureAddressCache value;return value;}
    // 名稱為空時以序號查詢。owner 是服務物件：同一宿主程序建立另一份客體狀態時不得沿用前一份的位址。
    std::optional<std::uint64_t> find(const void* owner,std::uint64_t module,std::string_view name,std::uint16_t ordinal) {
        Key key(module,name,ordinal);const std::lock_guard lock(mutex_);
        if(owner_!=owner)return std::nullopt;
        const auto found=entries_.find(key.view());
        return found==entries_.end()?std::nullopt:std::optional(found->second);
    }
    void insert(const void* owner,std::uint64_t module,std::string_view name,std::uint16_t ordinal,std::uint64_t address) {
        if(!enabled() || !address || name.size()>name_limit)return;
        Key key(module,name,ordinal);const std::lock_guard lock(mutex_);
        if(owner_!=owner || entries_.size()>=entry_limit){entries_.clear();owner_=owner;}
        entries_.insert_or_assign(std::string(key.view()),address);
    }
    void clear() {const std::lock_guard lock(mutex_);entries_.clear();}
private:
    static constexpr std::size_t entry_limit=4096;
    // 模組代碼、序號與名稱串成一個鍵；名稱與序號不可能相混（有名稱時序號固定為 0，沒有名稱時長度為 0）。
    struct Key {
        char bytes[10+name_limit];std::size_t size;
        Key(std::uint64_t module,std::string_view name,std::uint16_t ordinal) noexcept {
            std::memcpy(bytes,&module,8);std::memcpy(bytes+8,&ordinal,2);
            const auto length=name.size()<=name_limit?name.size():name_limit;
            std::memcpy(bytes+10,name.data(),length);size=10+length;
        }
        std::string_view view() const noexcept {return {bytes,size};}
    };
    struct Hash {using is_transparent=void;std::size_t operator()(std::string_view value) const noexcept {return std::hash<std::string_view>{}(value);}};
    std::mutex mutex_;const void* owner_{};
    std::unordered_map<std::string,std::uint64_t,Hash,std::equal_to<>> entries_;
};
}
