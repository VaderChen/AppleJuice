#pragma once
#include <cstdint>
#include <fcntl.h>
#include <optional>
#include <string>
#include <sys/stat.h>
#include <unistd.h>
namespace x64arm::detail {
// Windows 執行緒識別碼（session 內的 thread-id-<編號>）指向哪一份執行緒紀錄。
// 索引是獨立的小檔案，不用硬連結：macOS 對有兩個以上名稱的檔案每次 flock／OFD 鎖都要重新解析路徑，取鎖由 0.3 微秒變成 7～12 微秒。
struct ThreadIdentifierIndex {
    static constexpr std::uint64_t signature = UINT64_C(0x3149445452413458);
    std::uint64_t magic{signature}, birth{};
    std::uint32_t pid{}, thread_id{};
    bool valid() const { return magic == signature && birth && pid && pid <= INT32_MAX && thread_id; }
    bool operator==(const ThreadIdentifierIndex&) const = default;
};
static_assert(sizeof(ThreadIdentifierIndex) == 24);
// 讀取已開啟的索引；歸屬、大小或內容不符時沒有值。
inline std::optional<ThreadIdentifierIndex> read_thread_identifier_index(int descriptor) noexcept {
    struct stat info{};
    ThreadIdentifierIndex value;
    if (descriptor < 0 || ::fstat(descriptor, &info) || !S_ISREG(info.st_mode) || info.st_uid != ::geteuid() || (info.st_mode & 077) ||
        info.st_size != static_cast<off_t>(sizeof(value)) || ::pread(descriptor, &value, sizeof(value), 0) != static_cast<ssize_t>(sizeof(value)) ||
        !value.valid()) return std::nullopt;
    return value;
}
inline std::optional<ThreadIdentifierIndex> open_thread_identifier_index(int directory, const std::string& path) noexcept {
    const int descriptor = ::openat(directory, path.c_str(), O_RDONLY | O_CLOEXEC | O_NOFOLLOW);
    if (descriptor < 0) return std::nullopt;
    const auto value = read_thread_identifier_index(descriptor);
    (void)::close(descriptor);
    return value;
}
}
