#include "shared_file_table.hpp"
#if defined(__APPLE__)
#include "shared_file_lock.hpp"
#include <algorithm>
#include <atomic>
#include <cerrno>
#include <cstdlib>
#include <dirent.h>
#include <fcntl.h>
#include <new>
#include <string_view>
#include <sys/file.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>
#include <unordered_map>
namespace x64arm::detail {
namespace {
constexpr std::uint64_t table_signature = UINT64_C(0x32424154454c4946);  // FILETAB2
constexpr const char* table_name = "file-state-table-v1";
constexpr std::uint32_t extent_step = 64;  // 檔案每次延長的格數（稀疏，不占空間）。
struct Descriptor {
    int value{-1};
    ~Descriptor() { if (value >= 0) ::close(value); }
    int take() { const int result = value; value = -1; return result; }
};
bool owned(int descriptor, bool directory) {
    struct stat info{};
    return !::fstat(descriptor, &info) && (directory ? S_ISDIR(info.st_mode) : S_ISREG(info.st_mode)) &&
           info.st_uid == ::geteuid() && !(info.st_mode & 077);
}
// 命名空間內已有舊格式紀錄：舊版程序仍在使用，必須沿用同一種紀錄才能互相看到。
bool legacy_records(int directory) {
    const int copy = ::openat(directory, ".", O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    if (copy < 0) return true;
    DIR* entries = ::fdopendir(copy);
    if (!entries) { ::close(copy); return true; }
    bool found = false;
    while (const auto* entry = ::readdir(entries)) {
        const std::string_view name(entry->d_name);
        if (name.starts_with("file-lifetime-") || name.starts_with("volume-lifetime-")) { found = true; break; }
    }
    ::closedir(entries);
    return found;
}
}
SharedFileTable::SharedFileTable(std::string session, int descriptor, Index* index, std::size_t record_size)
    : session_(std::move(session)), descriptor_(descriptor), index_(index), record_size_(record_size),
      locks_(static_cast<os_unfair_lock*>(std::calloc(limit, sizeof(os_unfair_lock)))) {
    if (!locks_) throw std::bad_alloc{};
}
void SharedFileTable::Free::operator()(void* value) const noexcept { std::free(value); }
SharedFileTable::~SharedFileTable() {
    if (index_) ::munmap(index_, index_bytes());
    if (descriptor_ >= 0) ::close(descriptor_);
}
std::shared_ptr<SharedFileTable> SharedFileTable::attach(const std::string& session, std::size_t record_size) {
    static std::mutex mutex;
    static auto* tables = new std::unordered_map<std::string, std::shared_ptr<SharedFileTable>>;  // 程序結束時不解構。
    std::lock_guard lock(mutex);
    if (const auto found = tables->find(session); found != tables->end()) return found->second;
    const auto open_table = [&]() -> std::shared_ptr<SharedFileTable> {
        static const bool enabled = [] {
            const char* value = std::getenv("X64ARM_SHARED_FILE_TABLE");
            return !value || std::string_view(value) != "0";
        }();
        Descriptor directory{::open(session.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC | O_NOFOLLOW)};
        if (directory.value < 0 || !owned(directory.value, true)) return {};
        // 建立與檢查在目錄鎖內完成：逐檔紀錄的建立也取同一把鎖，不會同時選到兩種格式。
        if (!lock_shared_file(directory.value, LOCK_EX)) return {};
        struct Unlock { int value; ~Unlock() { (void)::flock(value, LOCK_UN); } } unlock{directory.value};
        constexpr std::size_t size = index_bytes();
        Descriptor file{::openat(directory.value, table_name, O_RDWR | O_CLOEXEC | O_NOFOLLOW)};
        if (file.value < 0) {
            if (errno != ENOENT || !enabled || legacy_records(directory.value)) return {};
            file.value = ::openat(directory.value, table_name, O_RDWR | O_CREAT | O_EXCL | O_CLOEXEC | O_NOFOLLOW, 0600);
            if (file.value < 0) return {};
        }
        if (!owned(file.value, false)) return {};
        struct stat info{};
        if (::fstat(file.value, &info)) return {};
        if (static_cast<std::uint64_t>(info.st_size) < size && ::ftruncate(file.value, static_cast<off_t>(size))) return {};
        void* mapped = ::mmap(nullptr, size, PROT_READ | PROT_WRITE, MAP_SHARED, file.value, 0);
        if (mapped == MAP_FAILED) return {};
        auto* index = static_cast<Index*>(mapped);
        // 簽章最後寫入；建立者中途結束時簽章仍為 0，其他欄位尚未使用，可直接完成初始化。
        if (!index->signature) {
            index->record_size = record_size;
            const char* slots = std::getenv("X64ARM_SHARED_FILE_TABLE_SLOTS");
            index->slots = slots && *slots ? static_cast<std::uint32_t>(std::clamp<unsigned long>(std::strtoul(slots, nullptr, 10), 16, limit)) : limit;
            std::atomic_thread_fence(std::memory_order_release);
            index->signature = table_signature;
        }
        if (index->signature != table_signature || index->record_size != record_size || !index->slots || index->slots > limit) { ::munmap(mapped, size); return {}; }
        return std::shared_ptr<SharedFileTable>(new SharedFileTable(session, file.take(), index, record_size));
    };
    auto table = open_table();
    tables->emplace(session, table);
    return table;
}
std::uint32_t SharedFileTable::bucket(const Key& key) noexcept {
    std::uint64_t value = (key.inode ^ (key.device << 32U) ^ key.kind) * UINT64_C(0x9e3779b97f4a7c15);
    return static_cast<std::uint32_t>(value >> 48U) % limit;
}
bool SharedFileTable::lock_index() noexcept {
    index_mutex_.lock();
    if (lock_shared_range(descriptor_, 0)) return true;
    index_mutex_.unlock();
    return false;
}
bool SharedFileTable::try_lock_index() noexcept {
    if (!index_mutex_.try_lock()) return false;
    if (try_lock_shared_range(descriptor_, 0)) return true;
    index_mutex_.unlock();
    return false;
}
void SharedFileTable::unlock_index() noexcept {
    unlock_shared_range(descriptor_, 0);
    index_mutex_.unlock();
}
std::uint32_t SharedFileTable::find(const Key& key, bool create, bool& full) {
    full = false;
    if (!lock_index()) { full = true; return none; }
    struct Unlock { SharedFileTable& table; ~Unlock() { table.unlock_index(); } } unlock{*this};
    auto& index = *index_;
    auto& head = index.buckets[bucket(key)];
    std::uint32_t steps = 0;
    for (std::uint32_t at = head; at && at <= limit && steps < limit; at = index.entries[at - 1].next, ++steps) {
        const auto& entry = index.entries[at - 1];
        if (entry.device == key.device && entry.inode == key.inode && entry.kind == key.kind) return at - 1;
    }
    if (!create) return none;
    std::uint32_t slot = none;
    if (index.free && index.free <= limit) {
        slot = index.free - 1;
        index.free = index.entries[slot].next;
    } else if (index.used < index.slots) {
        if (index.used >= index.extent) {
            const auto extent = std::min(limit, index.used + extent_step);
            const auto size = tail_offset(extent);
            if (::ftruncate(descriptor_, static_cast<off_t>(size))) { full = true; return none; }
            index.extent = extent;
        }
        slot = index.used++;
    }
    if (slot == none) { full = true; return none; }
    // 最後才接上索引：中途結束只會少一個可用格位，不會留下半個項目。
    index.entries[slot] = {key.device, key.inode, key.kind, head};
    ++index.live;
    std::atomic_thread_fence(std::memory_order_release);
    head = slot + 1;
    return slot;
}
bool SharedFileTable::matches(std::uint32_t slot, const Key& key) const {
    if (slot >= limit) return false;
    const auto& entry = index_->entries[slot];
    return entry.device == key.device && entry.inode == key.inode && entry.kind == key.kind;
}
bool SharedFileTable::unlink(std::uint32_t slot, const Key& key) {
    if (!matches(slot, key)) return false;
    auto& index = *index_;
    std::uint32_t steps = 0;
    for (auto* link = &index.buckets[bucket(key)]; *link && *link <= limit && steps < limit; link = &index.entries[*link - 1].next, ++steps)
        if (*link == slot + 1) { *link = index.entries[slot].next; return true; }
    return false;
}
void SharedFileTable::release(std::uint32_t slot) {
    auto& index = *index_;
    index.entries[slot] = {0, 0, 0, index.free};
    std::atomic_thread_fence(std::memory_order_release);
    index.free = slot + 1;
    if (index.live) --index.live;
}
bool SharedFileTable::lock(std::uint32_t slot) noexcept {
    ::os_unfair_lock_lock(&locks_[slot]);
    if (lock_shared_range(descriptor_, 1ULL + slot)) return true;
    ::os_unfair_lock_unlock(&locks_[slot]);
    return false;
}
bool SharedFileTable::try_lock(std::uint32_t slot) noexcept {
    if (!::os_unfair_lock_trylock(&locks_[slot])) return false;
    if (try_lock_shared_range(descriptor_, 1ULL + slot)) return true;
    ::os_unfair_lock_unlock(&locks_[slot]);
    return false;
}
void SharedFileTable::unlock(std::uint32_t slot) noexcept {
    unlock_shared_range(descriptor_, 1ULL + slot);
    ::os_unfair_lock_unlock(&locks_[slot]);
}
void* SharedFileTable::map(std::uint32_t slot) const {
    if (slot >= limit) return nullptr;
    // 先映射整格（首頁暫時落在前一格的尾端），再以集中存放的首頁蓋過去，呼叫者看到連續的一格。
    void* mapped = ::mmap(nullptr, record_size_, PROT_READ | PROT_WRITE, MAP_SHARED, descriptor_, static_cast<off_t>(tail_offset(slot) - head_size));
    if (mapped == MAP_FAILED) return nullptr;
    const auto head = static_cast<off_t>(index_bytes() + static_cast<std::uint64_t>(slot) * head_size);
    if (::mmap(mapped, head_size, PROT_READ | PROT_WRITE, MAP_SHARED | MAP_FIXED, descriptor_, head) == MAP_FAILED) {
        ::munmap(mapped, record_size_);
        return nullptr;
    }
    return mapped;
}
SharedFileTable::Key SharedFileTable::key(std::uint32_t slot) const {
    const auto& entry = index_->entries[slot];
    return {entry.device, entry.inode, entry.kind};
}
std::uint32_t SharedFileTable::used() const { return std::min(index_->used, limit); }
std::uint32_t SharedFileTable::allocated() const { return index_->live; }
}
#endif
