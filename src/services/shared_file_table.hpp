#pragma once
#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#if defined(__APPLE__)
#include <os/lock.h>
namespace x64arm::detail {
// 一個命名空間共用一份的紀錄表：以（裝置、inode、種類）找到固定大小的格位，取代「每個檔案各建一份宿主紀錄檔」。
// 逐檔紀錄每次開檔要建立、截斷、映射並在最後刪除兩個檔案，檔案系統忙碌時特別慢，
// 而且都在協調者上執行；開啟大量素材的遊戲因此長時間沒有新畫面，也讓宿主的檔案事件服務跟著忙碌。
// 表是稀疏檔，只有用到的分頁占空間。跨程序互斥使用 open file description 範圍鎖：每格一個位元組、索引一個位元組，
// 程序異常結束時由核心釋放，與逐檔 flock 的語義相同。
// 取鎖順序是索引 → 格位；持有格位鎖時只能以不等待的方式取索引鎖。
class SharedFileTable {
public:
    struct Key {
        std::uint64_t device{}, inode{};
        std::uint32_t kind{};  // 1 檔案、2 磁碟區；0 保留給空格。
    };
    static constexpr std::uint32_t limit = 65536;
    static constexpr std::uint32_t none = UINT32_MAX;
    // 取得命名空間的表；record_size 是每格大小。回傳空指標表示沿用逐檔紀錄：命名空間已有舊格式紀錄
    //（更新 App 時舊版程序仍在執行）、被關閉，或建立失敗。X64ARM_SHARED_FILE_TABLE=0 關閉（對照用）；
    // X64ARM_SHARED_FILE_TABLE_SLOTS=<格數> 由建立者縮小上限（測試回收用）。
    static std::shared_ptr<SharedFileTable> attach(const std::string& session, std::size_t record_size);
    ~SharedFileTable();
    SharedFileTable(const SharedFileTable&) = delete;
    SharedFileTable& operator=(const SharedFileTable&) = delete;
    // 找到或配置格位；沒有找到且 create 為 false，或表已滿時回傳 none。新格位的內容全為 0。
    // 回傳後、取得格位鎖之前可能被其他程序退役，取得鎖後要以 matches 重新確認。
    std::uint32_t find(const Key&, bool create, bool& full);
    bool matches(std::uint32_t slot, const Key&) const;  // 呼叫者持有格位鎖。
    // 呼叫者持有格位鎖且已確認沒有參與者。clear 在格位離開索引之後、可被重新配置之前執行。
    template <class Clear> bool retire(std::uint32_t slot, const Key& key, const Clear& clear) {
        if (!try_lock_index()) return false;
        struct Unlock { SharedFileTable& table; ~Unlock() { table.unlock_index(); } } unlock{*this};
        if (!unlink(slot, key)) return false;
        clear();
        release(slot);
        return true;
    }
    bool lock(std::uint32_t slot) noexcept;
    bool try_lock(std::uint32_t slot) noexcept;  // 不等待；表滿時逐格回收用。
    void unlock(std::uint32_t slot) noexcept;
    Key key(std::uint32_t slot) const;           // 呼叫者持有格位鎖；空格的 kind 為 0。
    std::uint32_t used() const;
    void* map(std::uint32_t slot) const;  // 失敗時回傳空指標；以 record_size 解除映射。
    const std::string& session() const noexcept { return session_; }
    std::uint32_t allocated() const;      // 使用中的格數（測試與診斷用）。

private:
    struct Entry { std::uint64_t device{}, inode{}; std::uint32_t kind{}, next{}; };  // next：格號＋1，0 為結尾。
    struct Index {
        std::uint64_t signature{}, record_size{};
        std::uint32_t used{}, free{}, live{}, extent{};  // used：曾配置的最高格數；free：空格鏈；extent：檔案已涵蓋的格數。
        std::uint32_t slots{}, reserved{};               // slots：格數上限，由建立者決定。
        std::array<std::uint32_t, limit> buckets{};
        std::array<Entry, limit> entries{};
    };
    SharedFileTable(std::string session, int descriptor, Index* index, std::size_t record_size);
    static std::uint32_t bucket(const Key&) noexcept;
    static constexpr std::size_t index_bytes() { return (sizeof(Index) + 16383U) / 16384U * 16384U; }  // 格位由分頁邊界開始。
    // 多數檔案只用到一格的第一頁。檔案系統對分散寫入的稀疏檔每處配置數百 KiB，因此各格首頁集中成連續的一區，
    // 其餘部分放在後段，只有參與者很多的檔案才會用到。
    static constexpr std::size_t head_size = 16384;
    std::uint64_t tail_offset(std::uint32_t slot) const {
        return index_bytes() + static_cast<std::uint64_t>(limit) * head_size + static_cast<std::uint64_t>(slot) * (record_size_ - head_size);
    }
    bool lock_index() noexcept;
    bool try_lock_index() noexcept;
    void unlock_index() noexcept;
    bool unlink(std::uint32_t slot, const Key&);
    void release(std::uint32_t slot);
    std::string session_;
    int descriptor_{-1};
    Index* index_{};
    std::size_t record_size_{};
    std::mutex index_mutex_;
    // 分頁惰性清零，用到的格位才占記憶體。
    struct Free { void operator()(void* value) const noexcept; };
    std::unique_ptr<os_unfair_lock[], Free> locks_;  // 程序內每格一把：範圍鎖不排斥同一描述元的其他執行緒。
};
}
#endif
