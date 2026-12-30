#include "session_reclaim.hpp"
#if defined(__APPLE__)
#include "shared_file_lock.hpp"
#include "shared_object_lifetime.hpp"
#include "x64arm/named_pipe.hpp"
#include "x64arm/process_identity.hpp"
#include <algorithm>
#include <array>
#include <atomic>
#include <cerrno>
#include <charconv>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <dirent.h>
#include <dispatch/dispatch.h>
#include <fcntl.h>
#include <libproc.h>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string_view>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>
#include <vector>
namespace x64arm::detail {
namespace {
constexpr const char* lock_name = ".session-reclaim-v1";
constexpr auto sweep_interval = std::chrono::seconds(30);
// 剛建立的項目不處理：建立者可能還在初始化。
constexpr std::time_t settle_seconds = 5;
// 程序結束後，仍持有其控制代碼的程式可以查詢 I/O 計數；計數檔多保留一段時間。
constexpr std::time_t counter_seconds = 600;
struct Descriptor {
    int value{-1};
    explicit Descriptor(int descriptor = -1) : value(descriptor) {}
    ~Descriptor() { if (value >= 0) ::close(value); }
    Descriptor(const Descriptor&) = delete;
    Descriptor& operator=(const Descriptor&) = delete;
};
struct DirectoryGuard {
    int descriptor;
    bool held;
    explicit DirectoryGuard(int value) : descriptor(value), held(lock_shared_file(value, LOCK_EX)) {}
    ~DirectoryGuard() { if (held) (void)::flock(descriptor, LOCK_UN); }
    DirectoryGuard(const DirectoryGuard&) = delete;
    DirectoryGuard& operator=(const DirectoryGuard&) = delete;
};
using Identity = std::pair<std::uint64_t, std::uint64_t>;
Identity identity_of(const struct stat& info) {
    return {static_cast<std::uint64_t>(static_cast<std::uint32_t>(info.st_dev)), static_cast<std::uint64_t>(info.st_ino)};
}
// 以 '-' 分隔的十進位欄位；格式不完全相符時不處理該檔。
template <std::size_t N>
std::optional<std::array<std::uint64_t, N>> fields(std::string_view text) {
    std::array<std::uint64_t, N> values{};
    const char* at = text.data();
    const char* const end = at + text.size();
    for (std::size_t n = 0; n < N; ++n) {
        if (n) {
            if (at == end || *at != '-') return std::nullopt;
            ++at;
        }
        const auto parsed = std::from_chars(at, end, values[n]);
        if (parsed.ec != std::errc{}) return std::nullopt;
        at = parsed.ptr;
    }
    if (at != end || !values[0] || values[0] > INT32_MAX) return std::nullopt;
    return values;
}
class Sweep {
public:
    Sweep(std::string session, int directory) : session_(std::move(session)), directory_(directory), now_(::time(nullptr)) {}
    std::size_t run() {
        const int copy = ::openat(directory_, ".", O_RDONLY | O_DIRECTORY | O_CLOEXEC);
        if (copy < 0) return 0;
        DIR* listing = ::fdopendir(copy);
        if (!listing) { ::close(copy); return 0; }
        while (const auto* entry = ::readdir(listing)) {
            const std::string_view name(entry->d_name);
            if (name.starts_with("section-")) sections_.emplace_back(name);
            else if (name.starts_with("thread-id-")) identifiers_.emplace_back(name);
            else if (name.starts_with("pipe-") || name.starts_with("mail-")) pipes_.emplace_back(name);
            else records_.emplace_back(name);
        }
        ::closedir(listing);
        for (const auto& name : records_) record(name);
        // 執行緒識別碼是執行緒紀錄的硬連結：紀錄移除後只剩一個連結，才需要讀內容核對。
        for (const auto& name : identifiers_) identifier(name);
        for (const auto& name : pipes_) if (named_pipe_detail::reclaim(directory_, name)) ++removed_;
        objects();
        return removed_;
    }
private:
    const process_identity::Status& status(std::uint32_t pid) {
        const auto [at, fresh] = processes_.try_emplace(pid);
        if (fresh) at->second = process_identity::query(pid);
        return at->second;
    }
    bool gone(std::uint64_t pid, std::uint64_t birth) {
        return birth && status(static_cast<std::uint32_t>(pid)).gone({static_cast<std::uint32_t>(pid), birth});
    }
    // 名稱只有 PID 的項目由程序自己在啟動後建立：程序不存在，或啟動時間晚於檔案建立時間（PID 已被重用）才算失效。
    bool gone(std::uint64_t pid, const struct stat& info) {
        const auto& current = status(static_cast<std::uint32_t>(pid));
        if (current.error) return current.error == 87;
        if (current.exited) return true;
        return current.identity && current.identity.birth / 1000000U > static_cast<std::uint64_t>(info.st_birthtimespec.tv_sec) + 1U;
    }
    bool settled(const std::string& name, struct stat& info) const {
        return !::fstatat(directory_, name.c_str(), &info, AT_SYMLINK_NOFOLLOW) && info.st_uid == ::geteuid() &&
               (S_ISREG(info.st_mode) || S_ISSOCK(info.st_mode)) && now_ - info.st_birthtimespec.tv_sec >= settle_seconds;
    }
    void remove(const std::string& name) { if (!::unlinkat(directory_, name.c_str(), 0)) ++removed_; }
    void record(const std::string& name) {
        const std::string_view text(name);
        struct stat info{};
        const auto after = [&](std::string_view prefix) { return text.substr(prefix.size()); };
        // 名稱含出生時間：只需核對身分，不受 PID 重用影響。
        if (text.starts_with("process-status-") || text.starts_with("process-snapshot-")) {
            const auto value = fields<2>(after(text.starts_with("process-status-") ? "process-status-" : "process-snapshot-"));
            if (value && gone((*value)[0], (*value)[1]) && settled(name, info)) remove(name);
        } else if (text.starts_with("thread-status-")) {
            const auto value = fields<3>(after("thread-status-"));
            if (value && gone((*value)[0], (*value)[1]) && settled(name, info)) remove(name);
        } else if (text.starts_with("io-")) {
            const auto value = fields<2>(after("io-"));
            if (value && gone((*value)[0], (*value)[1]) && settled(name, info) && now_ - info.st_mtimespec.tv_sec >= counter_seconds) remove(name);
        } else if (text.starts_with("peer-") || text.starts_with("fd-")) {
            const auto value = fields<2>(after(text.starts_with("peer-") ? "peer-" : "fd-"));
            if (value && settled(name, info) && S_ISSOCK(info.st_mode) && gone((*value)[0], info)) remove(name);
        } else if (text.starts_with("process-") || text.starts_with("debug-")) {
            const auto value = fields<1>(after(text.starts_with("process-") ? "process-" : "debug-"));
            if (value && settled(name, info) && S_ISSOCK(info.st_mode) && gone((*value)[0], info)) remove(name);
        }
    }
    void identifier(const std::string& name) {
        struct stat info{};
        if (!settled(name, info) || !S_ISREG(info.st_mode) || info.st_nlink != 1 || info.st_size != 4096) return;
        const Descriptor file(::openat(directory_, name.c_str(), O_RDONLY | O_CLOEXEC | O_NOFOLLOW));
        struct { std::uint64_t magic, birth; std::uint32_t pid, exited; } header{};  // 與 ProcessRecord::Header 開頭相同。
        if (file.value < 0 || ::pread(file.value, &header, sizeof(header), 0) != sizeof(header) ||
            header.magic != UINT64_C(0x3252504852413458) || !header.pid || header.pid > INT32_MAX) return;
        if (gone(header.pid, header.birth)) remove(name);
    }
    struct Object { std::string name; struct stat info{}; std::uint64_t references{}; unsigned references_at{}; off_t hint_at{}; };
    // 讀取具名物件標頭；不認得、匿名、持久或 KMT 物件不處理。
    static bool header(int file, Object& object) {
        std::array<std::uint8_t, 64> bytes{};
        if (::pread(file, bytes.data(), bytes.size(), 0) != static_cast<ssize_t>(bytes.size())) return false;
        const auto qword = [&](unsigned at) { std::uint64_t value; std::memcpy(&value, bytes.data() + at, sizeof(value)); return value; };
        const auto dword = [&](unsigned at) { std::uint32_t value; std::memcpy(&value, bytes.data() + at, sizeof(value)); return value; };
        unsigned characters = 0;
        switch (qword(0)) {
        case UINT64_C(0x544e564552413458):  // 事件
        case UINT64_C(0x504d455352413458):  // 號誌
            object.references_at = 8; characters = dword(24); object.hint_at = named_object_page_hint_offset; break;
        case UINT64_C(0x5854554d52413458):  // 互斥鎖
            object.references_at = 8; characters = dword(40); object.hint_at = named_object_page_hint_offset; break;
        case UINT64_C(0x50414d4d52413458):  // 區段
            object.references_at = 16; characters = dword(28); object.hint_at = named_object_mapping_hint_offset; break;
        default: return false;
        }
        object.references = qword(object.references_at);
        return characters && characters < 260;
    }
    // 系統中（同一使用者的程序）仍開著候選項目的描述元。每個持有具名物件的程序都保留描述元直到放棄參考。
    static bool held(const std::set<Identity>& candidates, std::set<Identity>& found) {
        const int estimate = ::proc_listpids(PROC_ALL_PIDS, 0, nullptr, 0);
        if (estimate <= 0) return false;
        std::vector<pid_t> pids(static_cast<std::size_t>(estimate) / sizeof(pid_t) + 256);
        const int listed = ::proc_listpids(PROC_ALL_PIDS, 0, pids.data(), static_cast<int>(pids.size() * sizeof(pid_t)));
        if (listed <= 0 || static_cast<std::size_t>(listed) >= pids.size() * sizeof(pid_t)) return false;
        std::vector<proc_fdinfo> descriptors(4096);
        for (std::size_t n = 0; n < static_cast<std::size_t>(listed) / sizeof(pid_t); ++n) {
            if (pids[n] <= 0) continue;
            int bytes = 0;
            for (;;) {
                const auto capacity = descriptors.size() * sizeof(proc_fdinfo);
                bytes = ::proc_pidinfo(pids[n], PROC_PIDLISTFDS, 0, descriptors.data(), static_cast<int>(capacity));
                if (bytes < static_cast<int>(capacity) || descriptors.size() >= (std::size_t{1} << 20)) break;
                descriptors.resize(descriptors.size() * 2);
            }
            for (std::size_t k = 0; bytes > 0 && k < static_cast<std::size_t>(bytes) / sizeof(proc_fdinfo); ++k) {
                if (descriptors[k].proc_fdtype != PROX_FDTYPE_VNODE) continue;
                vnode_fdinfo info{};
                if (::proc_pidfdinfo(pids[n], descriptors[k].proc_fd, PROC_PIDFDVNODEINFO, &info, sizeof(info)) != static_cast<int>(sizeof(info))) continue;
                const Identity identity{static_cast<std::uint64_t>(info.pvi.vi_stat.vst_dev), static_cast<std::uint64_t>(info.pvi.vi_stat.vst_ino)};
                if (candidates.contains(identity)) found.insert(identity);
            }
        }
        return true;
    }
    void objects() {
        std::vector<Object> candidates;
        std::set<Identity> identities, live;
        for (auto& name : sections_) {
            Object object;
            if (!settled(name, object.info) || !S_ISREG(object.info.st_mode)) continue;
            const Descriptor file(::openat(directory_, name.c_str(), O_RDONLY | O_CLOEXEC | O_NOFOLLOW));
            struct stat opened{};
            if (file.value < 0 || ::fstat(file.value, &opened) || identity_of(opened) != identity_of(object.info) || !header(file.value, object) ||
                named_object_hint_alive(file.value, object.hint_at, opened)) continue;
            object.name = std::move(name);
            identities.insert(identity_of(opened));
            candidates.push_back(std::move(object));
        }
        if (candidates.empty() || !held(identities, live)) return;
        for (const auto& object : candidates) {
            if (live.contains(identity_of(object.info))) continue;
            // 開啟同名物件的程序在命名空間鎖內增加參考並留下持有者提示；兩者都沒變才移除。描述元在解鎖後才關閉，釋放內容不占用鎖。
            const Descriptor file(::openat(directory_, object.name.c_str(), O_RDONLY | O_CLOEXEC | O_NOFOLLOW));
            if (file.value < 0) continue;
            const DirectoryGuard guard(directory_);
            if (!guard.held) return;
            Object current;
            struct stat opened{}, linked{};
            if (::fstat(file.value, &opened) || ::fstatat(directory_, object.name.c_str(), &linked, AT_SYMLINK_NOFOLLOW) ||
                identity_of(opened) != identity_of(object.info) || identity_of(linked) != identity_of(object.info) || !header(file.value, current) ||
                current.references != object.references || named_object_hint_alive(file.value, current.hint_at, opened)) continue;
            remove(object.name);
        }
    }
    std::string session_;
    int directory_;
    std::time_t now_;
    std::size_t removed_{};
    std::map<std::uint32_t, process_identity::Status> processes_;
    std::vector<std::string> records_, identifiers_, pipes_, sections_;
};
bool enabled() {
    static const bool value = [] {
        const char* setting = std::getenv("X64ARM_SESSION_RECLAIM");
        return !setting || std::string_view(setting) != "0";
    }();
    return value;
}
// 回收由命名空間內的一個程序進行；busy 表示別的程序正在回收，recent 表示剛回收過。
enum class Turn { taken, busy, recent, unavailable };
Turn take_turn(int directory, Descriptor& lock, bool force) {
    lock.value = ::openat(directory, lock_name, O_RDWR | O_CREAT | O_CLOEXEC | O_NOFOLLOW, 0600);
    struct stat info{};
    if (lock.value < 0 || ::fstat(lock.value, &info) || !S_ISREG(info.st_mode) || info.st_uid != ::geteuid()) return Turn::unavailable;
    if (::flock(lock.value, LOCK_EX | LOCK_NB)) return Turn::busy;
    std::int64_t last = 0;
    const auto now = static_cast<std::int64_t>(::time(nullptr));
    if (!force && ::pread(lock.value, &last, sizeof(last), 0) == sizeof(last) && last <= now && now - last < sweep_interval.count()) return Turn::recent;
    return Turn::taken;
}
Turn reclaim(const std::string& session, bool force, std::size_t& removed) {
    const Descriptor directory(::open(session.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC | O_NOFOLLOW));
    struct stat info{};
    if (directory.value < 0 || ::fstat(directory.value, &info) || info.st_uid != ::geteuid() || (info.st_mode & 077)) return Turn::unavailable;
    Descriptor lock;
    const auto turn = take_turn(directory.value, lock, force);
    if (turn != Turn::taken) return turn;
    removed = Sweep(session, directory.value).run();
    const auto finished = static_cast<std::int64_t>(::time(nullptr));
    (void)::pwrite(lock.value, &finished, sizeof(finished), 0);
    static const bool trace = std::getenv("X64ARM_TRACE_SESSION_RECLAIM") != nullptr;
    if (trace) std::fprintf(stderr, "[session_reclaim] pid=%d removed=%zu\n", ::getpid(), removed);
    return turn;
}
struct Request { std::string session; unsigned attempts{}; };  // attempts：還可以重試的次數。
std::atomic<bool> scheduled{false};
void run(void* context);
void submit(std::unique_ptr<Request> request, std::chrono::nanoseconds delay) {
    // 用一般等級而不是背景等級：移除具名物件時要短暫持有命名空間鎖，宿主滿載時背景等級可能拿著鎖等不到核心。
    ::dispatch_after_f(::dispatch_time(DISPATCH_TIME_NOW, delay.count()), ::dispatch_get_global_queue(QOS_CLASS_DEFAULT, 0), request.release(), run);
}
void run(void* context) {
    std::unique_ptr<Request> request(static_cast<Request*>(context));
    try {
        std::size_t removed = 0;
        const auto turn = reclaim(request->session, false, removed);
        if ((turn == Turn::busy || turn == Turn::recent) && request->attempts) { --request->attempts; submit(std::move(request), sweep_interval); return; }
    } catch (...) { /* 回收失敗不影響執行；下次再試。 */ }
    scheduled.store(false, std::memory_order_release);
}
}
void schedule_session_reclaim(const std::string& session, std::chrono::milliseconds delay, bool retry) noexcept {
    if (session.empty() || !enabled() || scheduled.exchange(true, std::memory_order_acq_rel)) return;
    try { submit(std::make_unique<Request>(Request{session, retry ? 3U : 0U}), delay); }
    catch (...) { scheduled.store(false, std::memory_order_release); }
}
std::size_t reclaim_session(const std::string& session) noexcept {
    std::size_t removed = 0;
    try { (void)reclaim(session, true, removed); } catch (...) {}
    return removed;
}
}
#else
namespace x64arm::detail {
void schedule_session_reclaim(const std::string&, std::chrono::milliseconds, bool) noexcept {}
std::size_t reclaim_session(const std::string&) noexcept { return 0; }
}
#endif
