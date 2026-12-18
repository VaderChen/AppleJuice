#include "foreground_share.hpp"
#include <algorithm>
#include <array>
#include <atomic>
#include <stdexcept>
#if defined(__APPLE__)
#include <fcntl.h>
#include <libproc.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>
#endif
namespace x64arm::detail {
struct ForegroundShare::Shared {
    std::atomic<std::uint32_t> active; // 最後取得宿主前景的客體程序
    std::atomic<std::uint32_t> owner;  // 正在持續呈現的前景程序
    std::atomic<std::uint64_t> beat;   // owner 最近一次更新的時間
    std::array<std::atomic<std::uint32_t>, 12> ancestors; // owner 的上層程序，0 結束
};
namespace {
constexpr std::uint64_t second = 1'000'000'000, fresh = 2'500'000'000;
// 連續 3 秒達每秒 20 次以上才算持續呈現；讀取畫面短暫停頓時保留，連續 10 秒低於 5 次才取消。
constexpr unsigned fast_rate = 20, slow_rate = 5, fast_windows = 3, slow_windows = 10;
}
#if defined(__APPLE__)
std::vector<std::uint32_t> ForegroundShare::ancestors_of(std::uint32_t pid) {
    std::vector<std::uint32_t> chain;
    while (chain.size() < 11) {
        proc_bsdinfo info{};
        if (::proc_pidinfo(static_cast<int>(pid), PROC_PIDTBSDINFO, 0, &info, sizeof info) != static_cast<int>(sizeof info) || info.pbi_ppid <= 1)
            break;
        pid = info.pbi_ppid;
        chain.push_back(pid);
    }
    return chain;
}
ForegroundShare::ForegroundShare(const std::string& directory, std::uint32_t pid, std::vector<std::uint32_t> ancestors)
    : pid_(pid), ancestors_(std::move(ancestors)) {
    const auto fd = ::open((directory + "/foreground-share-v1").c_str(), O_RDWR | O_CREAT | O_CLOEXEC | O_NOFOLLOW, 0600);
    if (fd < 0) return;
    struct stat status{};
    // 尺寸固定，多個程序同時擴充到相同大小的結果一致；新檔內容為 0，代表沒有前景程序。
    if (!::fstat(fd, &status) && S_ISREG(status.st_mode) && status.st_uid == ::geteuid() && !(status.st_mode & 077) &&
        (status.st_size == static_cast<off_t>(sizeof(Shared)) || (!status.st_size && !::ftruncate(fd, sizeof(Shared))))) {
        auto* mapped = ::mmap(nullptr, sizeof(Shared), PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
        if (mapped != MAP_FAILED) shared_ = static_cast<Shared*>(mapped);
    }
    ::close(fd);
}
ForegroundShare::~ForegroundShare() {
    if (!shared_) return;
    auto self = pid_;
    shared_->owner.compare_exchange_strong(self, 0);
    ::munmap(shared_, sizeof(Shared));
}
#else
std::vector<std::uint32_t> ForegroundShare::ancestors_of(std::uint32_t) { return {}; }
ForegroundShare::ForegroundShare(const std::string&, std::uint32_t pid, std::vector<std::uint32_t> ancestors)
    : pid_(pid), ancestors_(std::move(ancestors)) {}
ForegroundShare::~ForegroundShare() = default;
#endif
bool ForegroundShare::poll(const Input& input) {
    if (!shared_) return false;
    // 只在取得前景的瞬間登記；切到其他 macOS App 時遊戲仍視為使用中，切到 Steam 視窗則由 Steam 接手。
    if (input.input_active && !was_active_) {
        shared_->active.store(pid_, std::memory_order_release);
        presenter_ = true;
    }
    was_active_ = input.input_active;
    if (!window_start_) {
        window_start_ = input.now_ns;
        window_presents_ = input.presents;
    } else if (const auto elapsed = input.now_ns - window_start_; elapsed >= second) {
        const auto rate = static_cast<unsigned>(std::min<std::uint64_t>((input.presents - window_presents_) * second / elapsed, 100000));
        fast_ = rate >= fast_rate ? fast_ + 1 : 0;
        slow_ = rate < slow_rate ? slow_ + static_cast<unsigned>(elapsed / second) : 0;
        if (fast_ >= fast_windows) sustained_ = true;
        if (slow_ >= slow_windows) sustained_ = false;
        window_start_ = input.now_ns;
        window_presents_ = input.presents;
    }
    auto active = shared_->active.load(std::memory_order_acquire);
    // 沒有任何程式登記前景（背景顯示模式），或登記者已經結束：由持續呈現且有作用中視窗的程式認領。
    if (sustained_ && input.has_active_window && active != pid_ && (!active || (input.alive && !input.alive(active))) &&
        shared_->active.compare_exchange_strong(active, pid_)) {
        presenter_ = true;
        active = pid_;
    }
    if (sustained_ && active == pid_) {
        if (shared_->owner.load(std::memory_order_relaxed) != pid_) {
            for (std::size_t i = 0; i < shared_->ancestors.size(); ++i)
                shared_->ancestors[i].store(i < ancestors_.size() ? ancestors_[i] : 0, std::memory_order_relaxed);
            shared_->owner.store(pid_, std::memory_order_release);
        }
        shared_->beat.store(input.now_ns, std::memory_order_release);
        return false;
    }
    // 曾取得前景且仍在持續呈現的程式（切到背景的另一個遊戲）照常執行。
    if (presenter_ && sustained_) return false;
    const auto owner = shared_->owner.load(std::memory_order_acquire);
    const auto beat = shared_->beat.load(std::memory_order_acquire);
    if (!owner || owner == pid_ || active != owner || (input.now_ns > beat && input.now_ns - beat > fresh)) return false;
    // 上層（啟動器）可能正在回應遊戲的請求，下層是遊戲自己的程序：都不讓路。
    if (std::find(ancestors_.begin(), ancestors_.end(), owner) != ancestors_.end()) return false;
    return std::none_of(shared_->ancestors.begin(), shared_->ancestors.end(),
                        [&](const auto& entry) { return entry.load(std::memory_order_relaxed) == pid_; });
}
}
