#include "foreground_share.hpp"
#include <algorithm>
#include <array>
#include <atomic>
#include <cerrno>
#include <stdexcept>
#if defined(__APPLE__)
#include <fcntl.h>
#include <libproc.h>
#include <spawn.h>
#include <sys/mman.h>
#include <sys/resource.h>
#include <sys/wait.h>
#include <sys/stat.h>
#include <unistd.h>
#endif
namespace x64arm::detail {
struct ForegroundShare::Shared {
    std::atomic<std::uint32_t> active; // 最後取得宿主前景的客體程序
    std::atomic<std::uint32_t> owner;  // 正在持續呈現的前景程序
    std::atomic<std::uint64_t> beat;   // owner 最近一次更新的時間
    std::array<std::atomic<std::uint32_t>, 12> ancestors; // owner 的上層程序，0 結束
    static constexpr std::size_t slots = 64;
    std::array<std::atomic<std::uint32_t>, slots> yielding; // 應讓路的程序，自行登記
    std::array<std::atomic<std::uint32_t>, slots> lowered;  // 已由其他程序設為背景等級的程序，與 yielding 同格
    std::array<std::atomic<std::uint64_t>, slots> birth;    // yielding 的啟動時間；避免 PID 重用後影響不相干的程序
};
namespace {
constexpr std::uint64_t second = 1'000'000'000, fresh = 2'500'000'000;
// 連續 3 秒達每秒 20 次以上才算持續呈現；讀取畫面短暫停頓時保留，連續 10 秒低於 5 次才取消。
constexpr unsigned fast_rate = 20, slow_rate = 5, fast_windows = 3, slow_windows = 10;
// 約 2 秒仍沒有其他程序解除本程序的背景等級，才自行處理。
constexpr unsigned stuck_polls = 8;
// 由其他程序設定的背景等級；核心一直以這個位元回報，公開標頭未定義名稱。
constexpr std::uint32_t lowered_by_others = 0x10000;
#if defined(__APPLE__)
std::uint64_t started(std::uint32_t pid) noexcept {
    proc_bsdinfo info{};
    if (::proc_pidinfo(static_cast<int>(pid), PROC_PIDTBSDINFO, 0, &info, sizeof info) != static_cast<int>(sizeof info)) return 0;
    return info.pbi_start_tvsec * 1'000'000 + info.pbi_start_tvusec;
}
void apply(std::uint32_t pid, bool background) {
    if (pid != static_cast<std::uint32_t>(::getpid())) {
        (void)::setpriority(PRIO_DARWIN_PROCESS, pid, background ? PRIO_DARWIN_BG : 0);
        return;
    }
    // 他人設定的背景等級不能由自己解除；其他客體程序都已結束時，改由系統工具代為解除。
    std::string target = std::to_string(pid);
    std::array<char*, 5> arguments{const_cast<char*>("taskpolicy"), const_cast<char*>("-B"), const_cast<char*>("-p"), target.data(), nullptr};
    char* environment[]{nullptr};
    pid_t child{};
    if (!::posix_spawn(&child, "/usr/sbin/taskpolicy", nullptr, nullptr, arguments.data(), environment)) {
        int status{};
        while (::waitpid(child, &status, 0) < 0 && errno == EINTR) {}
    }
}
#else
std::uint64_t started(std::uint32_t) noexcept { return 0; }
void apply(std::uint32_t, bool) {}
#endif
std::atomic<ForegroundShare::Applier> applier{apply};
// 供等鎖的一方使用；同一程序只有一份。映射保留到程序結束，其他執行緒隨時可能正在使用。
std::atomic<void*> process_shared{};
std::atomic<std::uint32_t> process_self{};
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
    const auto fd = ::open((directory + "/foreground-share-v2").c_str(), O_RDWR | O_CREAT | O_CLOEXEC | O_NOFOLLOW, 0600);
    if (fd < 0) return;
    struct stat status{};
    // 尺寸固定，多個程序同時擴充到相同大小的結果一致；新檔內容為 0，代表沒有前景程序。
    if (!::fstat(fd, &status) && S_ISREG(status.st_mode) && status.st_uid == ::geteuid() && !(status.st_mode & 077) &&
        (status.st_size == static_cast<off_t>(sizeof(Shared)) || (!status.st_size && !::ftruncate(fd, sizeof(Shared))))) {
        auto* mapped = ::mmap(nullptr, sizeof(Shared), PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
        if (mapped != MAP_FAILED) shared_ = static_cast<Shared*>(mapped);
    }
    ::close(fd);
    if (!shared_) return;
    // 由讓路中的程序建立的子程序會繼承背景等級；列入待解除清單，由下一個輪詢的程序恢復，應讓路時再重新設定。
    proc_bsdinfo info{};
    if (pid_ == static_cast<std::uint32_t>(::getpid()) && shared_->owner.load(std::memory_order_acquire) &&
        ::proc_pidinfo(static_cast<int>(pid_), PROC_PIDTBSDINFO, 0, &info, sizeof info) == static_cast<int>(sizeof info) &&
        (info.pbi_flags & lowered_by_others))
        for (std::size_t i = Shared::slots; i-- > 0;) {
            std::uint32_t none{};
            if (!shared_->yielding[i].load(std::memory_order_acquire) && shared_->lowered[i].compare_exchange_strong(none, pid_)) break;
        }
    process_self.store(pid_, std::memory_order_relaxed);
    process_shared.store(shared_, std::memory_order_release);
}
ForegroundShare::~ForegroundShare() {
    if (!shared_) return;
    announce(false);
    if (auto self = pid_; shared_->owner.compare_exchange_strong(self, 0)) lift(*shared_);
}
#else
std::vector<std::uint32_t> ForegroundShare::ancestors_of(std::uint32_t) { return {}; }
ForegroundShare::ForegroundShare(const std::string&, std::uint32_t pid, std::vector<std::uint32_t> ancestors)
    : pid_(pid), ancestors_(std::move(ancestors)) {}
ForegroundShare::~ForegroundShare() = default;
#endif
std::uint32_t ForegroundShare::active() const noexcept {
    return shared_ ? shared_->active.load(std::memory_order_acquire) : 0;
}
void ForegroundShare::set_applier(Applier value) noexcept { applier.store(value ? value : apply, std::memory_order_release); }
bool ForegroundShare::lowering() noexcept {
    const auto* shared = static_cast<const Shared*>(process_shared.load(std::memory_order_acquire));
    if (!shared) return false;
    const auto self = process_self.load(std::memory_order_relaxed);
    bool any{};
    for (const auto& entry : shared->lowered)
        if (const auto pid = entry.load(std::memory_order_acquire)) {
            if (pid == self) return false;
            any = true;
        }
    return any;
}
void ForegroundShare::lift() noexcept {
    if (auto* shared = static_cast<Shared*>(process_shared.load(std::memory_order_acquire))) lift(*shared);
}
void ForegroundShare::lift(Shared& shared) noexcept {
    const auto set = applier.load(std::memory_order_acquire);
    // 先清記錄再解除：前景程式設定後會重查記錄，兩邊交錯時不會留下無人知道的背景等級。
    for (auto& entry : shared.lowered)
        if (const auto pid = entry.load(std::memory_order_acquire) ? entry.exchange(0) : 0) set(pid, false);
}
// 登記或取消本程序的讓路。
void ForegroundShare::announce(bool yields) {
    if (!yields) {
        if (slot_ >= 0) shared_->yielding[static_cast<std::size_t>(slot_)].store(0, std::memory_order_release);
        slot_ = -1;
        return;
    }
    // 登記途中（啟動時間尚未寫入）可能被別人當成殘留而回收，發現後重新登記。
    if (slot_ >= 0 && shared_->yielding[static_cast<std::size_t>(slot_)].load(std::memory_order_acquire) == pid_) return;
    slot_ = -1;
    for (std::size_t i = 0; i < Shared::slots; ++i) {
        // 未正常收尾的程序留下的格可以回收。
        if (auto old = shared_->yielding[i].load(std::memory_order_acquire);
            old && old != pid_ && started(old) != shared_->birth[i].load(std::memory_order_acquire))
            shared_->yielding[i].compare_exchange_strong(old, 0);
        if (shared_->lowered[i].load(std::memory_order_acquire)) continue;
        std::uint32_t none{};
        if (!shared_->yielding[i].compare_exchange_strong(none, pid_)) continue;
        shared_->birth[i].store(started(pid_), std::memory_order_release);
        slot_ = static_cast<int>(i);
        return;
    }
}
// 讓實際等級與登記一致。解除由任何程序執行，前景程式當掉時其他程序仍會被還原；設定只由前景程式執行。
void ForegroundShare::settle(bool foreground) {
    const auto set = applier.load(std::memory_order_acquire);
    bool stuck{};
    for (std::size_t i = 0; i < Shared::slots; ++i) {
        const auto want = shared_->yielding[i].load(std::memory_order_acquire);
        auto low = shared_->lowered[i].load(std::memory_order_acquire);
        if (low && low != want) {
            if (low == pid_ && ++stuck_ < stuck_polls) { stuck = true; continue; }
            if (shared_->lowered[i].compare_exchange_strong(low, 0)) set(low, false);
        }
        if (!foreground || !want || want == pid_ || low) continue;
        if (started(want) != shared_->birth[i].load(std::memory_order_acquire)) continue;
        std::uint32_t none{};
        if (!shared_->lowered[i].compare_exchange_strong(none, want)) continue;
        set(want, true);
        if (shared_->lowered[i].load() != want) set(want, false);
    }
    if (!stuck) stuck_ = 0;
}
bool ForegroundShare::poll(const Input& input) {
    if (!shared_) return false;
    const bool yields = decide(input) && !input.standalone;
    announce(yields);
    settle(!yields && shared_->owner.load(std::memory_order_acquire) == pid_ && shared_->active.load(std::memory_order_acquire) == pid_);
    return yields;
}
bool ForegroundShare::decide(const Input& input) {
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
