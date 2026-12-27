#include "shared_file_lock.hpp"
#include "foreground_share.hpp"
#include "x64arm/host_yield.hpp"
#include <cerrno>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#if !defined(_WIN32)
#include <fcntl.h>
#include <mutex>
#include <string>
#include <unordered_map>
#include <utility>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>
#endif
namespace x64arm::detail {
#if !defined(_WIN32)
namespace {
// attempt：不等待的取鎖，0 表示取得、否則為 errno；block：等到取得為止，語義相同。
template <class Attempt, class Block>
bool lock_patiently(const Attempt& attempt_lock, const Block& block) noexcept {
    for (;;) {
        const int code = attempt_lock();
        if (!code) return true;
        if (code == EINTR) continue;
        if (code != EWOULDBLOCK) return false;
        break;
    }
    if (ForegroundShare::lowering()) {
        using Clock = std::chrono::steady_clock;
        // 一般持鎖只有數微秒到數百微秒；超過 2 毫秒多半是持有者排不到核心。
        const auto start = Clock::now();
        auto lift = start + std::chrono::milliseconds(2);
        bool lifted{};
        for (unsigned attempt = 0;; ++attempt) {
            host_backoff(attempt);
            const int code = attempt_lock();
            if (!code) {
                static const bool trace = std::getenv("X64ARM_TRACE_FOREGROUND_SHARE") != nullptr;
                if (trace && lifted)
                    std::fprintf(stderr, "[foreground-share] pid=%d lock_wait_ms=%.1f lifted\n", static_cast<int>(::getpid()),
                                 std::chrono::duration<double, std::milli>(Clock::now() - start).count());
                return true;
            }
            if (code != EWOULDBLOCK && code != EINTR) return false;
            if (attempt >= 64 && Clock::now() >= lift) {
                ForegroundShare::lift();
                lifted = true;
                lift = Clock::now() + std::chrono::milliseconds(10);
            }
        }
    }
    for (;;) {
        const int code = block();
        if (!code) return true;
        if (code != EINTR) return false;
    }
}
int range_operation(int descriptor, int command, short type, unsigned long long position) noexcept {
    struct flock range{};
    range.l_type = type;
    range.l_whence = SEEK_SET;
    range.l_start = static_cast<off_t>(position);
    range.l_len = 1;
    if (!::fcntl(descriptor, command, &range)) return 0;
    return errno == EACCES || errno == EAGAIN ? EWOULDBLOCK : errno;
}
}
#endif
bool lock_shared_file(int descriptor, int mode) noexcept {
#if defined(_WIN32)
    (void)descriptor;
    (void)mode;
    return false;
#else
    return lock_patiently([&] { return ::flock(descriptor, mode | LOCK_NB) ? errno : 0; },
                          [&] { return ::flock(descriptor, mode) ? errno : 0; });
#endif
}
#if defined(__APPLE__)
bool lock_shared_range(int descriptor, unsigned long long position) noexcept {
    return lock_patiently([&] { return range_operation(descriptor, F_OFD_SETLK, F_WRLCK, position); },
                          [&] { return range_operation(descriptor, F_OFD_SETLKW, F_WRLCK, position); });
}
bool try_lock_shared_range(int descriptor, unsigned long long position) noexcept {
    int code;
    do code = range_operation(descriptor, F_OFD_SETLK, F_WRLCK, position);
    while (code == EINTR);
    return !code;
}
void unlock_shared_range(int descriptor, unsigned long long position) noexcept {
    (void)range_operation(descriptor, F_OFD_SETLK, F_UNLCK, position);
}
#else
bool lock_shared_range(int, unsigned long long) noexcept { return false; }
bool try_lock_shared_range(int, unsigned long long) noexcept { return false; }
void unlock_shared_range(int, unsigned long long) noexcept {}
#endif
namespace {
// 同一個開啟描述由多條執行緒共用時範圍鎖不互斥，程序內另以互斥鎖序列化。
std::mutex& name_mutex() { static auto* mutex = new std::mutex; return *mutex; }  // 程序結束時不解構。
#if defined(__APPLE__)
int name_lock_file(const std::string& session) {  // 呼叫者持有 name_mutex。
    static auto* files = new std::unordered_map<std::string, int>;
    if (session.empty()) return -1;
    if (const auto found = files->find(session); found != files->end()) return found->second;
    const int file = ::open((session + "/file-name-locks-v1").c_str(), O_RDWR | O_CREAT | O_CLOEXEC | O_NOFOLLOW, 0600);
    files->emplace(session, file);
    return file;
}
unsigned long long name_position(int directory) {
    struct stat info{};
    if (directory < 0 || ::fstat(directory, &info)) return 0;
    const auto mixed = (static_cast<unsigned long long>(info.st_ino) ^ (static_cast<unsigned long long>(info.st_dev) << 40U)) * 0x9e3779b97f4a7c15ULL;
    return 1ULL + (mixed >> 24U);
}
#endif
}
DirectoryNameLock::DirectoryNameLock(const std::string& session, int first, int second) {
    name_mutex().lock();
#if defined(__APPLE__)
    try { descriptor_ = name_lock_file(session); } catch (...) { name_mutex().unlock(); throw; }
    if (descriptor_ < 0) return;
    auto one = name_position(first), two = name_position(second);
    if (one > two) std::swap(one, two);  // 固定順序，兩個方向的改名不會互等。
    if (one == two) one = 0;
    if (one && lock_shared_range(descriptor_, one)) held_[0] = one;
    if (two && lock_shared_range(descriptor_, two)) held_[1] = two;
#else
    (void)session; (void)first; (void)second;
#endif
}
DirectoryNameLock::~DirectoryNameLock() {
    const int saved = errno;  // 呼叫端在解鎖後才讀取更動檔名的錯誤碼。
    for (const auto position : held_) if (position) unlock_shared_range(descriptor_, position);
    errno = saved;
    name_mutex().unlock();
}
}
