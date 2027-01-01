#include "session_reclaim.hpp"
#include "process_exit_trace.hpp"
#include "foreground_share.hpp"
#include "host_policy.hpp"
#include "../platform/macos/metal_gpu_pace.hpp"
#include "dwm_thumbnails.hpp"
#include "visible_processors.hpp"
#include "smart_card_state.hpp"
#include "gdi_driver_surfaces.hpp"
#include "kmt_primary_surface.hpp"
#include "ansi_codepage.hpp"
#include "system_object_identity.hpp"
#include "x64arm/windows_services.hpp"
#include "windows_forced_thread_stop.hpp"
#include "x64arm/windows_cpu_time.hpp"
#include "x64arm/cpu_features.hpp"
#include "x64arm/unicode.hpp"
#include "x64arm/windows_paths.hpp"
#include "x64arm/windows_default_environment.hpp"
#include "x64arm/windows_security_attributes.hpp"
#include "x64arm/security_access.hpp"
#include "x64arm/process_debugger.hpp"
#include "x64arm/process_identity.hpp"
#include "x64arm/startup_profile.hpp"
#include "process_manifest.hpp"
#include "crt_lowio_abi.hpp"
#include "crt_os_error.hpp"
#include "monotonic_clock.hpp"
#include "windows_native_process_parameters.hpp"
#include "windows_display_identity.hpp"
#include "windows_session_identity.hpp"
#include "child_presentation_options.hpp"
#include "service_callback_task.hpp"
#include "remote_process_batch.hpp"
#include "process_snapshot_page.hpp"
#include "builtin_pe_images.hpp"
#include <algorithm>
#include <array>
#include <atomic>
#include <cerrno>
#include <chrono>
#include <condition_variable>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <thread>
#include <mutex>
#include <unordered_map>
#include <sstream>
#include <set>
#if !defined(_WIN32)
#include <fcntl.h>
#include <signal.h>
#include <spawn.h>
#include <sys/resource.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>
#include "thread_identifier_index.hpp"
extern char **environ;
#endif
#if defined(__APPLE__)
#include <dlfcn.h>
#include <mach-o/dyld.h>
#include <pthread.h>
#include <libproc.h>
#include <sys/proc_info.h>
#endif
namespace x64arm {
bool WindowsServices::executable_needs_current_directory(std::u16string_view image)const{
    return image.find(u'\\')!=image.npos || !runtime_.environment.contains(u"NODEFAULTCURRENTDIRECTORYINEXEPATH");
}
namespace {
// 診斷（X64ARM_TRACE_SNAPSHOT_PAGES=1，預設關閉）：程序／執行緒清單採用發布頁或退回跨程序請求的次數、原因與請求耗時。
// 原因：1 身分查詢、2 頁不存在、3 檔案屬性、4 映射、5 序號一直在寫入、6 標頭不符、7 有未發布的變更（generation）。
thread_local int snapshot_page_miss_reason = 0;
bool snapshot_page_trace_enabled() {
    static const bool value = std::getenv("X64ARM_TRACE_SNAPSHOT_PAGES") != nullptr;
    return value;
}
struct SnapshotPageTrace {
    std::mutex lock;
    std::uint64_t calls{}, hits{}, requests{}, request_calls{}, request_ns{}, max_ns{};
    std::array<std::uint64_t, 8> reasons{};
    std::unordered_map<std::uint32_t, std::uint64_t> pids;
};
SnapshotPageTrace &snapshot_page_trace() {
    static SnapshotPageTrace value;
    return value;
}
struct Packet {
    std::uint64_t magic{0x4352504d52413458ULL};
    std::uint32_t kind{}, value{};
};
// 程序身分與完整 DWORD 結束狀態隨 handle 共用；PID 重用不能把舊 handle 指向新程序。
#if !defined(_WIN32)
struct ProcessRecord {
    struct Header {
        std::uint64_t magic{UINT64_C(0x3252504852413458)}, birth{};
        std::uint32_t pid{}, exited{}, code{}, idle{}, information_valid{}, bits{};
        std::array<std::uint64_t, 5> information{}, accounting{};
        std::uint32_t accounting_valid{};
        std::uint32_t thread_id{}, object_kind{}, public_thread_id{};
        std::uint64_t console_identity{};std::uint32_t console_group{};
        // 舊版 4096-byte 紀錄的尾端原為零；保留原欄位位置，以版本辨認新增登錄。
        struct alignas(8) RestartSettings {
            std::uint32_t version{}, flags{}, length{};
            std::array<char16_t, 1025> command_line{};
        } restart;
        // Application Recovery 的回呼登記（舊紀錄此處為零：version 0 表示沒有登記）。
        struct alignas(8) RecoverySettings {
            std::uint32_t version{}, flags{}, ping{}, reserved{};
            std::uint64_t callback{}, parameter{};
        } recovery;
        // 固定 4096 位元組紀錄的零初始化尾端。由裝置生命週期發布，列舉不喚醒其他客體。
        std::uint32_t kmt_adapter_active{};
        std::uint32_t session_number{}; // session ID + 1，舊紀錄保留 0。
        // 核心驅動：kernel_modules_published 為 1 表示這個程序會發布 kernel_drivers_active（目前有沒有執行中的核心驅動，
        // 有才需要經遠端請求取得它的核心模組）；舊版引擎的紀錄兩者皆為 0，列舉核心模組時照舊向該程序查詢。
        std::uint32_t kernel_modules_published{}, kernel_drivers_active{};
        // 1：背景預先備妥、尚未指派給執行緒的紀錄（thread_record_pool.inc），查找時視為不存在。
        std::uint32_t reserved{};
    };
    static_assert(sizeof(Header) <= 4096);
    int descriptor{-1};
    Header *data{};
    std::shared_ptr<process_identity::Lifetime> lifetime;
    std::string path;
    std::string identifier_path;
    bool owner{};
    ~ProcessRecord() {
        if (owner && !identifier_path.empty())
            (void)::unlink(identifier_path.c_str());
        if (owner && !path.empty())
            (void)::unlink(path.c_str());
        if (data)
            ::munmap(data, 4096);
        if (descriptor >= 0)
            ::close(descriptor);
    }
    static std::shared_ptr<ProcessRecord> inherit(int descriptor) {
        auto record = std::make_shared<ProcessRecord>();
        record->descriptor = descriptor;
        (void)::fcntl(descriptor, F_SETFD, FD_CLOEXEC);
        struct stat info{};
        Header header;
        if (::fstat(descriptor, &info) || !S_ISREG(info.st_mode) || info.st_uid != ::geteuid() ||
            (info.st_mode & 077) || info.st_size != 4096 ||
            ::pread(descriptor, &header, sizeof(header), 0) != sizeof(header) || header.magic != Header{}.magic ||
            !header.pid || !header.birth || header.object_kind>2 || (header.object_kind==2 && !header.public_thread_id) ||
            ((header.object_kind!=0)!=(header.thread_id!=0)))
            throw HostCallFault("程序 handle 身分紀錄無效");
        const auto mapped = ::mmap(nullptr, 4096, PROT_READ | PROT_WRITE, MAP_SHARED, descriptor, 0);
        if (mapped == MAP_FAILED)
            throw HostCallFault("無法映射程序 handle 身分紀錄");
        record->data = static_cast<Header *>(mapped);
        record->lifetime = process_identity::observe({record->data->pid, record->data->birth});
        return record;
    }
    static std::shared_ptr<ProcessRecord> open(const std::string &session, std::uint32_t pid, bool create,
                                              std::uint32_t thread_id=0,std::uint32_t public_thread_id=0,bool reserve=false) {
        const auto status = process_identity::query(pid);
        if (status.error || status.exited || !status.identity)
            return {};
        const auto birth = status.identity.birth;
        const auto path = session + (thread_id?"/thread-status-":"/process-status-") + std::to_string(pid) + "-" + std::to_string(birth)+
                          (thread_id?"-"+std::to_string(thread_id):std::string{});
        int descriptor = -1;
        bool created = false;
        if (create) {
            descriptor = ::open(path.c_str(), O_RDWR | O_CREAT | O_EXCL | O_CLOEXEC | O_NOFOLLOW, 0600);
            created = descriptor >= 0;
            if (!created && errno != EEXIST)
                return {};
        }
        if (descriptor < 0)
            descriptor = ::open(path.c_str(), O_RDWR | O_CLOEXEC | O_NOFOLLOW);
        if (descriptor < 0)
            return {};
        if (created) {
            Header header;
            header.pid = pid;
            header.birth = birth;
            header.thread_id=thread_id;header.object_kind=thread_id?2U:0U;
            header.public_thread_id=thread_id?(public_thread_id?public_thread_id:thread_id==1?pid:thread_id):0U;
            header.reserved=reserve?1U:0U;
            if (::ftruncate(descriptor, 4096) || ::pwrite(descriptor, &header, sizeof(header), 0) != sizeof(header)) {
                ::close(descriptor);
                (void)::unlink(path.c_str());
                return {};
            }
        }
        auto record = inherit(descriptor);
        record->path = path;
        if (record->data->pid != pid || record->data->birth != birth || record->data->thread_id!=thread_id)
            throw HostCallFault("程序身分紀錄與宿主不符");
        if (!create && record->reserved())
            return {};
        return record;
    }
    bool reserved() const { return std::atomic_ref(data->reserved).load(std::memory_order_acquire) != 0; }
    void activate() { std::atomic_ref(data->reserved).store(0, std::memory_order_release); }
    std::uint32_t thread_identifier()const{return data->object_kind==2?data->public_thread_id:data->thread_id;}
    void publish_identifier(const std::string& session){
        if(!data->object_kind || thread_identifier()<0x80000000U)return;
        const auto index_path=session+"/thread-id-"+std::to_string(thread_identifier());
        detail::ThreadIdentifierIndex index;index.birth=data->birth;index.pid=data->pid;index.thread_id=data->thread_id;
        const auto file=::open(index_path.c_str(),O_WRONLY|O_CREAT|O_EXCL|O_CLOEXEC|O_NOFOLLOW,0600);
        if(file>=0){
            const bool stored=::write(file,&index,sizeof(index))==static_cast<ssize_t>(sizeof(index));
            ::close(file);
            if(!stored){(void)::unlink(index_path.c_str());throw HostCallFault("無法發布 Windows 執行緒識別碼");}
        }else if(errno!=EEXIST)throw HostCallFault("無法發布 Windows 執行緒識別碼");
        else if(detail::open_thread_identifier_index(AT_FDCWD,index_path)!=index)throw HostCallFault("Windows 執行緒識別碼已屬於其他物件");
        identifier_path=index_path;
    }
    static std::shared_ptr<ProcessRecord> find_thread(const std::string& session,std::uint32_t identifier){
        if(!identifier)return {};
        if(identifier<0x80000000U)return open(session,identifier,false,1);
        const auto index=detail::open_thread_identifier_index(AT_FDCWD,session+"/thread-id-"+std::to_string(identifier));
        if(!index)return {};
        auto record=open(session,index->pid,false,index->thread_id); // 程序不存在、已結束或紀錄尚未指派時沒有值。
        if(!record || record->data->birth!=index->birth || !record->data->object_kind || record->thread_identifier()!=identifier)return {};
        return record;
    }
    static std::uint32_t allocate_thread_identifier(const std::string& session){
        // POSIX PID 為正的有號整數；次要執行緒使用 DWORD 高半部的共用單調序號，避免跨程序碰撞。
        struct Sequence {std::uint64_t magic{UINT64_C(0x3251495441523458)},next{0x80000000U};};
        const auto path=session+"/thread-id-sequence";
        struct Descriptor {int value;~Descriptor(){if(value>=0)::close(value);}} descriptor{::open(path.c_str(),O_RDWR|O_CREAT|O_CLOEXEC|O_NOFOLLOW,0600)};
        if(descriptor.value<0)throw HostCallFault("無法開啟 Windows 執行緒識別碼序號");
        SharedEventLock lock(descriptor.value);struct stat info{};
        if(::fstat(descriptor.value,&info) || !S_ISREG(info.st_mode) || info.st_uid!=::geteuid() || (info.st_mode&077))throw HostCallFault("Windows 執行緒識別碼序號歸屬無效");
        Sequence sequence;
        if(info.st_size && (info.st_size!=sizeof(sequence) || ::pread(descriptor.value,&sequence,sizeof(sequence),0)!=sizeof(sequence) || sequence.magic!=Sequence{}.magic || sequence.next<0x80000000U || sequence.next>UINT64_C(0x100000000)))throw HostCallFault("Windows 執行緒識別碼序號損毀");
        if(sequence.next>UINT32_MAX)throw HostCallFault("Windows 執行緒識別碼已耗盡");
        const auto identifier=static_cast<std::uint32_t>(sequence.next++);
        if(::pwrite(descriptor.value,&sequence,sizeof(sequence),0)!=sizeof(sequence))throw HostCallFault("無法保存 Windows 執行緒識別碼序號");
        return identifier;
    }
    bool exited() const { return std::atomic_ref(data->exited).load(std::memory_order_acquire) != 0; }
    bool alive() const { return !exited() && lifetime && lifetime->alive(); }
    void finish(std::uint32_t code) {
        if(data->object_kind && exited())return;
        data->code = code;
        std::atomic_ref(data->exited).store(1, std::memory_order_release);
    }
};
#include "thread_record_pool.inc"
std::weak_ptr<ProcessRecord> local_process_record;
std::map<std::uint32_t,std::weak_ptr<ProcessRecord>> local_thread_records;
#endif
int result_descriptor = -1;
bool reported_idle = false;
bool trace_process_protocol() {
    static const bool enabled = std::getenv("X64ARM_TRACE_PROCESS_PROTOCOL") != nullptr;
    return enabled;
}
void send_packet(std::uint32_t kind, std::uint32_t value) {
#if !defined(_WIN32)
    if (result_descriptor < 0)
        return;
    Packet packet;
    packet.kind = kind;
    packet.value = value;
    const auto *bytes = reinterpret_cast<const char *>(&packet);
    std::size_t at = 0;
    while (at < sizeof(packet)) {
        const auto count = ::write(result_descriptor, bytes + at, sizeof(packet) - at);
        if (count < 0 && errno == EINTR)
            continue;
        if (count <= 0) {
            if (trace_process_protocol())
                std::fprintf(stderr, "process_protocol_send pid=%d fd=%d kind=%u value=%u written=%zu errno=%d\n",
                             ::getpid(), result_descriptor, kind, value, at, errno);
            break;
        }
        at += static_cast<std::size_t>(count);
    }
    if (trace_process_protocol() && at == sizeof(packet))
        std::fprintf(stderr, "process_protocol_send pid=%d fd=%d kind=%u value=%u written=%zu\n", ::getpid(),
                     result_descriptor, kind, value, at);
#else
    (void)kind;
    (void)value;
#endif
}
#if !defined(_WIN32)
std::filesystem::path executable_path(std::filesystem::path hint) {
#if defined(__APPLE__)
    std::uint32_t size = 0;
    (void)::_NSGetExecutablePath(nullptr, &size);
    std::vector<char> path(size);
    if (!::_NSGetExecutablePath(path.data(), &size))
        return std::filesystem::canonical(path.data());
#elif defined(__linux__)
    std::array<char, 4096> path{};
    const auto count = ::readlink("/proc/self/exe", path.data(), path.size() - 1);
    if (count > 0)
        return std::filesystem::path(std::string(path.data(), static_cast<std::size_t>(count)));
#endif
    return std::filesystem::canonical(hint);
}
struct Child {
    pid_t pid{-1};
    std::shared_ptr<ProcessRecord> record;
    int pipe{-1}, host_status{};
    std::uint32_t exit_code{259};
    bool gui{}, idle{}, exited{}, have_result{}, success{}, terminated{}, job_started{}, startup_ready{}, independent{};
    std::uint32_t job_error{}, startup_error{};
    bool host_clock{};
    std::array<std::uint64_t, 3> baseline{};
    std::uint32_t baseline_parts{}, accounting_parts{};
    std::array<std::uint64_t, 5> accounting{};
    std::vector<std::shared_ptr<void>> inherited;
    bool diagnostics_saved{},failure_reported{};
    std::array<std::uint8_t, sizeof(Packet)> partial{};
    std::size_t received{};
    std::filesystem::path diagnostics;
    ~Child() {
        if (pid > 0 && !exited && !independent) {
            (void)::kill(pid, SIGKILL);
            int status{};
            while (::waitpid(pid, &status, 0) < 0 && errno == EINTR) {
            }
        }
        if (pipe >= 0)
            ::close(pipe);
        std::error_code ignored;
        std::filesystem::remove(diagnostics, ignored);
    }
    void poll() {
        if (pipe >= 0)
            for (;;) {
                const auto count = ::read(pipe, partial.data() + received, partial.size() - received);
                if (count < 0 && errno == EINTR)
                    continue;
                if (count < 0 && (errno == EAGAIN || errno == EWOULDBLOCK))
                    break;
                if (count <= 0) {
                    ::close(pipe);
                    pipe = -1;
                    break;
                }
                received += static_cast<std::size_t>(count);
                if (received == partial.size()) {
                    Packet packet;
                    std::memcpy(&packet, partial.data(), sizeof(packet));
                    received = 0;
                    if (trace_process_protocol())
                        std::fprintf(stderr, "process_protocol_receive parent=%d child=%d kind=%u value=%u\n",
                                     ::getpid(), pid, packet.kind, packet.value);
                    if (packet.magic != Packet{}.magic)
                        throw HostCallFault("子程序回傳協議無效");
                    if (packet.kind >= 6 && packet.kind <= 11) {
                        const auto part = packet.kind - 6;
                        auto &value = baseline[part / 2];
                        value = (value & ~(UINT64_C(0xffffffff) << (32 * (part % 2)))) |
                                (static_cast<std::uint64_t>(packet.value) << (32 * (part % 2)));
                        baseline_parts |= 1U << part;
                    } else if (packet.kind >= 12 && packet.kind <= 21) {
                        const auto part = packet.kind - 12;
                        auto &value = accounting[part / 2];
                        value = (value & ~(UINT64_C(0xffffffff) << (32 * (part % 2)))) |
                                (static_cast<std::uint64_t>(packet.value) << (32 * (part % 2)));
                        accounting_parts |= 1U << part;
                    } else if (packet.kind == 5) {
                        job_started = true;
                        job_error = packet.value;
                    } else if (packet.kind == 22) {
                        if (packet.value)
                            startup_error = packet.value;
                        else
                            startup_ready = true;
                    } else if (packet.kind == 4)
                        inherited.clear();
                    else if (packet.kind == 1)
                        idle = true;
                    else if (packet.kind == 2 || packet.kind == 3) {
                        have_result = true;
                        success = packet.kind == 2;
                        exit_code = packet.value;
                    } else
                        throw HostCallFault("子程序回傳種類無效");
                }
            }
        if (!exited) {
            int status{};
            rusage usage{};
            const auto done = ::wait4(pid, &status, WNOHANG, &usage);
            if (done == pid) {
                host_status = status;
                exited = true;
                poll();
                // 子程序被強制結束：它的紀錄與具名物件由背景回收（身分紀錄就在工作階段目錄內）。
                if (WIFSIGNALED(status) && record && !record->path.empty())
                    detail::schedule_session_reclaim(std::filesystem::path(record->path).parent_path().string(), std::chrono::seconds(6), true);
                if (host_clock && accounting_parts != 0x3ffU && baseline_parts == 0x3fU) {
                    const auto ticks = [](const timeval &value) {
                        return static_cast<std::uint64_t>(value.tv_sec) * 10000000 +
                               static_cast<std::uint64_t>(value.tv_usec) * 10;
                    };
                    const auto user = ticks(usage.ru_utime), kernel = ticks(usage.ru_stime);
                    accounting[0] = baseline[2];
                    accounting[1] = UINT64_C(116444736000000000) +
                                    static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::nanoseconds>(
                                                                   std::chrono::system_clock::now().time_since_epoch())
                                                                   .count() /
                                                               100);
                    accounting[2] = kernel >= baseline[1] ? kernel - baseline[1] : 0;
                    accounting[3] = user >= baseline[0] ? user - baseline[0] : 0;
                    accounting_parts = 0xffU;
                }
            } else if (done < 0 && errno != EINTR)
                throw HostCallFault("無法查詢客體子程序狀態");
        }
        if (exited && !have_result && record && WIFSIGNALED(host_status) && WTERMSIG(host_status) == SIGKILL) {
            // 其他客體程序可以合法終止本子程序；與終止端的發布鎖配對，避免遺失完整退出碼。
            SharedEventLock lock(record->descriptor);
            if (record->exited()) {
                exit_code = record->data->code;
                terminated = have_result = success = true;
            }
        }
        if (exited && !diagnostics_saved) {
            if (const auto *directory = std::getenv("X64ARM_PROCESS_DIAGNOSTICS_DIR"); directory && *directory) {
                std::error_code ignored;
                std::filesystem::create_directories(directory, ignored);
                diagnostics_saved = std::filesystem::copy_file(
                    diagnostics, std::filesystem::path(directory) / ("child-" + std::to_string(pid) + ".txt"),
                    std::filesystem::copy_options::overwrite_existing, ignored);
            }
        }
        if (exited && !terminated && (!have_result || !success) && !failure_reported) {
            if (trace_process_protocol())
                std::fprintf(stderr,
                             "process_protocol_failure parent=%d child=%d host_status=%d have_result=%d success=%d "
                             "partial=%zu\n",
                             ::getpid(), pid, host_status, have_result, success, received);
            std::ifstream input(diagnostics, std::ios::binary);
            std::string details((std::istreambuf_iterator<char>(input)), {});
            // 停止原因位於模組清單之前；保留真正的 fault，避免大量可選匯入淹沒根因。
            if (const auto position = details.find("reason="); position != std::string::npos)
                details = details.substr(position, 4096);
            else if (details.size() > 4096)
                details.resize(4096);
            // Windows 的 process handle 只公開該子程序的結束狀態；不能把其 fault
            // 當成父程序 Wait／GetExitCode 的 HostCallFault。原始診斷仍完整保存。
            if(!have_result || !exit_code)exit_code=0xc0000001U;
            failure_reported=true;
            std::fprintf(stderr,"process_child_failure parent=%d child=%d exit_code=%u; %s\n",::getpid(),pid,exit_code,details.c_str());
        }
    }
};
struct DebugHandleLife {
    bool exited{};
    std::uint32_t code{259};
};
struct Handle {
    std::shared_ptr<Child> child;
    bool thread{};
    std::uint32_t access{0x1fffff}, remote_pid{};
    std::shared_ptr<ProcessRecord> record{};
    std::uint64_t identity{};
    bool exited{};
    std::uint32_t remote_tid{};
    std::shared_ptr<DebugHandleLife> debug_life{};
    std::shared_ptr<ProcessRecord> parent_record{};
};
void refresh_thread_exit(Handle& object){
    if(object.thread && object.record && object.record->data->object_kind && !object.record->exited() &&
       object.parent_record && object.parent_record->exited())object.record->finish(object.parent_record->data->code);
}
void resolve_thread_record(Handle& object,const std::string& session){
    if(!object.thread)return;
    if(!object.record || !object.record->data->object_kind){
        const auto pid=object.child?static_cast<std::uint32_t>(object.child->pid):object.remote_pid;
        if(auto record=ProcessRecord::open(session,pid,false,object.remote_tid?object.remote_tid:1)){
            object.parent_record=object.record?object.record:ProcessRecord::open(session,pid,false);
            object.record=std::move(record);object.remote_tid=object.record->data->thread_id;
        }
    }
    refresh_thread_exit(object);
}
// 其他程序的快照發布頁與身分紀錄：擁有者只建立一次，不截斷也不換檔，所以映射可以跨查詢沿用；每次使用前仍以宿主查詢核對
// 對方存活且出生時間相同。逐次開檔、映射、解除映射再關檔會搶宿主的程序映射鎖與檔案系統鎖，其他程式大量讀寫檔案時一次程序
// 清單查詢可以拖到數十毫秒以上。身分紀錄只供讀取狀態欄位：沿用同一個 descriptor 的 flock 不能互斥同程序的執行緒，要上鎖的
// 呼叫端仍自行以 ProcessRecord::open 開啟。
struct PeerMappings {
    struct Page {
        const void *address{};
        explicit Page(const void *value) : address(value) {}
        Page(const Page &) = delete;
        Page &operator=(const Page &) = delete;
        ~Page() { ::munmap(const_cast<void *>(address), detail::ProcessSnapshotHeader::page_size); }
    };
    struct Peer {
        std::uint64_t birth{};
        std::shared_ptr<const Page> page;
        std::shared_ptr<ProcessRecord> record;
    };
    static constexpr std::size_t limit = 64;
    std::mutex lock;
    std::string session;
    std::unordered_map<std::uint32_t, Peer> peers;
    // 以下兩個函式須持有 lock。
    Peer *find(const std::string &directory, std::uint32_t pid, std::uint64_t birth) {
        const auto found = peers.find(pid);
        return found != peers.end() && found->second.birth == birth && session == directory ? &found->second : nullptr;
    }
    Peer &slot(const std::string &directory, std::uint32_t pid, std::uint64_t birth) {
        if (auto *peer = find(directory, pid, birth))
            return *peer;
        if (session != directory) {
            peers.clear();
            session = directory;
        }
        // 只在加入新程序時整理：移除已結束者，仍滿就整批重來。
        std::erase_if(peers, [](const auto &item) { return process_identity::query(item.first).gone({item.first, item.second.birth}); });
        if (peers.size() >= limit)
            peers.clear();
        auto &peer = peers[pid];
        peer = {};
        peer.birth = birth;
        return peer;
    }
};
PeerMappings &peer_mappings() {
    static auto *value = new PeerMappings; // 結束期間仍可能有查詢，不解構。
    return *value;
}
// 只供讀取狀態欄位的身分紀錄（見 PeerMappings）；程序不存在、已結束或沒有紀錄時為空。
std::shared_ptr<ProcessRecord> peer_record(const std::string &session, std::uint32_t pid) {
    const auto status = process_identity::query(pid);
    if (status.error || status.exited || !status.identity)
        return {};
    auto &mappings = peer_mappings();
    {
        const std::lock_guard guard(mappings.lock);
        if (const auto *peer = mappings.find(session, pid, status.identity.birth); peer && peer->record)
            return peer->record;
    }
    auto record = ProcessRecord::open(session, pid, false);
    if (record && record->data->birth == status.identity.birth) {
        const std::lock_guard guard(mappings.lock);
        mappings.slot(session, pid, status.identity.birth).record = record;
    }
    return record;
}
// 具名交換檔（remote_process_batch.hpp）的重複使用：對方已正常回覆的檔案不會再被寫入，留給下一次請求，省去每次查詢對每個
// 程序各建立、刪除一個檔案。逾時或失敗的請求可能仍有遲到的寫入，那些檔案照舊刪除。
struct ExchangeFiles {
    struct File {
        int descriptor{-1};
        std::uint64_t exchange{};
        std::string path;
    };
    static constexpr off_t size = 65534;
    static constexpr std::size_t limit = 32;
    std::mutex lock;
    std::vector<File> idle;
    static void discard(File &file) {
        if (file.descriptor >= 0)
            ::close(file.descriptor);
        if (!file.path.empty())
            (void)::unlink(file.path.c_str());
        file = {};
    }
    ExchangeFiles() = default;
    ExchangeFiles(const ExchangeFiles &) = delete;
    ExchangeFiles &operator=(const ExchangeFiles &) = delete;
    ~ExchangeFiles() {
        for (auto &file : idle)
            discard(file);
    }
    std::optional<File> take() {
        const std::lock_guard guard(lock);
        if (idle.empty())
            return {};
        auto file = std::move(idle.back());
        idle.pop_back();
        return file;
    }
    // written：對方寫入的長度；超過標準長度者先截回，對方會核對檔案大小。
    void give(File file, std::uint64_t written) {
        {
            const std::lock_guard guard(lock);
            if (idle.size() < limit && (written <= static_cast<std::uint64_t>(size) || !::ftruncate(file.descriptor, size))) {
                idle.push_back(std::move(file));
                return;
            }
        }
        discard(file);
    }
};
// 遠端程序快照（kind 14）的批次請求：每個仍存活的遠端程序配一個暫存檔給對方寫入，全部送出後一起等回覆
// （remote_process_batch.hpp）。各陣列與 ids 同序；沒有請求（本程序、紀錄不存在或已結束）時 item_of 為 SIZE_MAX。
struct RemoteSnapshotRequests {
    std::vector<std::shared_ptr<ProcessRecord>> records;
    std::vector<int> descriptors;
    std::vector<std::size_t> item_of;
    std::vector<detail::RemoteProcessBatchItem> items;
    // 對方的快照發布頁已是最新時直接取用其內容（process_snapshot_page.hpp），不送請求也不配暫存檔。
    std::vector<std::vector<std::uint8_t>> published;
    std::vector<bool> from_page;
    // 具名交換檔（remote_process_batch.hpp）的路徑；正常回覆者讀完後交回 exchanges 供下次使用，其餘與描述元一起關閉並刪除。
    std::vector<std::string> names;
    std::shared_ptr<ExchangeFiles> exchanges;
    ~RemoteSnapshotRequests() {
        for (std::size_t index = 0; index < descriptors.size(); ++index) {
            if (descriptors[index] < 0)
                continue;
            ExchangeFiles::File file{descriptors[index], 0, names[index]};
            const auto *item = item_of[index] < items.size() ? &items[item_of[index]] : nullptr;
            if (exchanges && !file.path.empty() && item && item->done && !item->error) {
                file.exchange = item->exchange;
                exchanges->give(std::move(file), item->values[0]);
            } else
                ExchangeFiles::discard(file);
        }
    }
};
std::uint32_t request_remote_snapshots(const std::string &session, const std::vector<std::uint32_t> &ids, std::uint32_t self,
                                       std::uint32_t operation, HandleTransferState *transfer, bool external_io,
                                       RemoteSnapshotRequests &out, const std::function<void()> &poll,
                                       const std::function<bool(std::uint32_t)> &available, bool deferred = false) {
    out.records.assign(ids.size(), nullptr);
    out.descriptors.assign(ids.size(), -1);
    out.item_of.assign(ids.size(), SIZE_MAX);
    out.published.assign(ids.size(), {});
    out.from_page.assign(ids.size(), false);
    out.names.assign(ids.size(), {});
    const bool trace = snapshot_page_trace_enabled();
    std::uint64_t traced_hits = 0;
    std::vector<std::pair<std::uint32_t, int>> traced_misses;
    for (std::size_t index = 0; index < ids.size(); ++index) {
        const auto pid = ids[index];
        if (pid == self)
            continue;
        if ((operation == 8 || operation == 12) && detail::process_snapshot_pages_enabled()) {
            // 發布頁的讀取已核對對方存活與出生時間；採用時不必再開身分紀錄（只有請求失敗的路徑會用到）。
            detail::PublishedProcessSnapshot page;
            snapshot_page_miss_reason = 0;
            const bool hit = detail::read_process_snapshot(session, pid, page);
            if (trace) {
                if (hit)
                    ++traced_hits;
                else
                    traced_misses.emplace_back(pid, snapshot_page_miss_reason);
            }
            if (hit) {
                // 回覆欄位與對方處理 kind 14 時相同：名稱 bytes 數、父程序、執行中執行緒數、基本優先順序／清單 bytes 數。
                detail::RemoteProcessBatchItem item;
                item.pid = pid;
                item.kind = 14;
                item.operation = operation;
                item.done = true;
                if (operation == 8) {
                    item.values = {page.name.size(), page.parent, page.active_threads, page.base_priority, 0};
                    out.published[index] = std::move(page.name);
                } else {
                    item.values = {page.threads.size(), 0, 0, 0, 0};
                    out.published[index] = std::move(page.threads);
                }
                out.from_page[index] = true;
                out.item_of[index] = out.items.size();
                out.items.push_back(item);
                continue;
            }
        }
        auto record = peer_record(session, pid);
        if (!record || !record->alive())
            continue;
        // 對方支援時在 session 目錄建立具名交換檔，請求只帶代號（不以 SCM_RIGHTS 傳描述元）；否則沿用未連結的暫存檔。
        std::uint64_t exchange = 0;
        int fd = -1;
        std::optional<ExchangeFiles::File> reused;
        if (transfer && external_io && detail::named_exchange_supported(session, pid) && !(out.exchanges && (reused = out.exchanges->take()))) {
            exchange = detail::next_named_exchange();
            auto path = detail::named_exchange_path(session, self, exchange);
            do
                fd = ::open(path.c_str(), O_RDWR | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0600);
            while (fd < 0 && errno == EINTR);
            if (fd >= 0) {
                static const bool trace_exchange = std::getenv("X64ARM_TRACE_PEER_SOCKETS") != nullptr;
                static std::atomic<unsigned> traced{};
                if (trace_exchange && traced.fetch_add(1, std::memory_order_relaxed) < 16)
                    std::fprintf(stderr, "[named_exchange] pid=%u peer=%u operation=%u %s\n", self, pid, operation, path.c_str());
                out.names[index] = std::move(path);
            } else
                exchange = 0;
        }
        if (reused) {
            fd = reused->descriptor;
            exchange = reused->exchange;
            out.names[index] = std::move(reused->path);
        }
        if (fd < 0) {
            auto pattern = (std::filesystem::temp_directory_path() / "x64arm-snapshot-XXXXXX").string();
            std::vector<char> name(pattern.begin(), pattern.end());
            name.push_back(0);
            fd = ::mkstemp(name.data());
            if (fd < 0)
                return 8;
            (void)::unlink(name.data());
        }
        out.descriptors[index] = fd;
        (void)::fcntl(fd, F_SETFD, FD_CLOEXEC);
        if (!reused && (::fchmod(fd, 0600) || ::ftruncate(fd, ExchangeFiles::size)))
            return 8;
        detail::RemoteProcessBatchItem item;
        item.pid = pid;
        item.kind = 14;
        item.operation = operation;
        item.birth = record->data->birth;
        item.descriptor = fd;
        item.exchange = exchange;
        // 與逐一請求相同的前提：需要外部 I/O、傳輸通道與出生時間，缺一即為 50。
        if (!external_io || !transfer || !item.birth) {
            item.error = 50;
            item.done = true;
        }
        out.item_of[index] = out.items.size();
        out.items.push_back(item);
        out.records[index] = std::move(record);
    }
    if (deferred) { // 呼叫端自行以 remote_process_batch_step 推進（見 park_system_handle_snapshot）。
        if (transfer)
            (void)detail::remote_process_batch_begin(*transfer, out.items);
        return 0;
    }
    const auto started = std::chrono::steady_clock::now();
    if (transfer && !out.items.empty())
        detail::remote_process_batch(*transfer, self, out.items, poll, available);
    if (trace) {
        const auto ns = static_cast<std::uint64_t>(
            std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - started).count());
        auto &stats = snapshot_page_trace();
        const std::lock_guard guard(stats.lock);
        ++stats.calls;
        stats.hits += traced_hits;
        stats.requests += traced_misses.size();
        if (!traced_misses.empty()) {
            ++stats.request_calls;
            stats.request_ns += ns;
            stats.max_ns = std::max(stats.max_ns, ns);
        }
        for (const auto &[pid, reason] : traced_misses) {
            ++stats.reasons[static_cast<std::size_t>(reason) < stats.reasons.size() ? static_cast<std::size_t>(reason) : 0];
            ++stats.pids[pid];
        }
        if (!(stats.calls & (stats.calls - 1)) || !(stats.calls % 512)) {
            std::fprintf(stderr, "[snapshot_pages] pid=%u op=%u calls=%llu hits=%llu requests=%llu request_calls=%llu request_ms=%.1f max_ms=%.1f"
                                 " reasons=%llu/%llu/%llu/%llu/%llu/%llu/%llu/%llu",
                         self, operation, static_cast<unsigned long long>(stats.calls), static_cast<unsigned long long>(stats.hits),
                         static_cast<unsigned long long>(stats.requests), static_cast<unsigned long long>(stats.request_calls),
                         static_cast<double>(stats.request_ns) / 1e6, static_cast<double>(stats.max_ns) / 1e6,
                         static_cast<unsigned long long>(stats.reasons[0]), static_cast<unsigned long long>(stats.reasons[1]),
                         static_cast<unsigned long long>(stats.reasons[2]), static_cast<unsigned long long>(stats.reasons[3]),
                         static_cast<unsigned long long>(stats.reasons[4]), static_cast<unsigned long long>(stats.reasons[5]),
                         static_cast<unsigned long long>(stats.reasons[6]), static_cast<unsigned long long>(stats.reasons[7]));
            for (const auto &[pid, count] : stats.pids)
                std::fprintf(stderr, " miss_pid=%u:%llu", pid, static_cast<unsigned long long>(count));
            std::fputc('\n', stderr);
        }
    }
    return 0;
}
// 取回快照回覆的資料：發布頁的內容已在記憶體中，否則從對方寫入的暫存檔讀出。
bool remote_snapshot_bytes(const RemoteSnapshotRequests &remote, std::size_t index, std::size_t size,
                           std::vector<std::uint8_t> &bytes) {
    if (remote.from_page[index]) {
        if (remote.published[index].size() != size)
            return false;
        bytes = remote.published[index];
        return true;
    }
    bytes.assign(size, 0);
    const auto fd = remote.descriptors[index];
    std::size_t done = 0;
    while (done < size) {
        const auto count = ::pread(fd, bytes.data() + done, size - done, static_cast<off_t>(done));
        if (count < 0 && errno == EINTR)
            continue;
        if (count <= 0)
            return false;
        done += static_cast<std::size_t>(count);
    }
    return true;
}
#endif
} // namespace
void set_child_result_descriptor(int descriptor) {
    if (descriptor < 0)
        throw std::invalid_argument("子程序結果描述符無效");
#if !defined(_WIN32)
    // 父程序可以先退出；內部結果管道失去讀端時不可把合法子程序終止。
    std::signal(SIGPIPE, SIG_IGN);
#endif
    result_descriptor = descriptor;
    reported_idle = false;
}
void report_child_job_status(std::uint32_t error) { send_packet(5, error); }
void report_child_startup_ready() { send_packet(22, 0); }
void report_child_creation_time(std::uint64_t filetime) {
    send_packet(10, static_cast<std::uint32_t>(filetime));
    send_packet(11, static_cast<std::uint32_t>(filetime >> 32));
}
void report_child_startup_failure(std::uint32_t error) { send_packet(22, error); }
void report_child_input_idle() {
    if (!reported_idle) {
        reported_idle = true;
#if !defined(_WIN32)
        if (const auto record = local_process_record.lock())
            std::atomic_ref(record->data->idle).store(1, std::memory_order_release);
#endif
        send_packet(1, 0);
    }
}
void report_child_result(std::uint32_t code, bool success) {
    if(!success && !code)code=0xc0000001U;
#if !defined(_WIN32)
    if (const auto record = local_process_record.lock())
        record->finish(code);
    for(auto it=local_thread_records.begin();it!=local_thread_records.end();){
        if(const auto record=it->second.lock()){record->finish(code);++it;}else it=local_thread_records.erase(it);
    }
#endif
    send_packet(success ? 2 : 3, code);
}
std::uint32_t host_process_id() noexcept {
#if !defined(_WIN32)
    return static_cast<std::uint32_t>(::getpid());
#else
    return 1;
#endif
}
struct ProcessState {
    std::unique_ptr<DwmThumbnails> dwm_thumbnails;
    std::shared_ptr<SmartCardState> smart_cards;
    std::unique_ptr<GdiDriverSurfaces> gdi_surfaces;
    KmtPrimaryBinding primary;
    ProcessOptions options;
    std::uint32_t identity{1}, parent{};
    struct CrtWait {std::uint64_t handle{},status{};bool cwait{};};
    std::map<std::uint64_t,CrtWait> crt_waits;
    std::map<std::uint64_t,std::uint64_t> crt_pipes; // _popen 的 FILE* 對應子程序 handle。
    struct PssSnapshot {std::vector<std::uint8_t> process;std::array<std::uint64_t,12> performance{};std::uint64_t storage{};std::uint32_t flags{};bool vm{};};
    std::map<std::uint64_t,PssSnapshot> pss_snapshots;
#if !defined(_WIN32)
    std::map<std::uint64_t, Handle> handles;
    std::shared_ptr<ProcessRecord> record;
    std::map<std::uint32_t,std::shared_ptr<ProcessRecord>> thread_records;
    ThreadRecordPool thread_pool;
    // 最近以 OpenProcess 開啟的其他程序：程式常以「開啟→查詢結束碼→關閉」反覆確認另一個程序是否存在（每秒數百次），每次都重新開檔、
    // 映射共用紀錄並登記結束通知，還要數次宿主程序查詢（每次約 100 µs）。紀錄的結束通知尚未觸發表示同一個程序還在，PID 不可能已被重用，
    // 直接沿用；已結束的不沿用。
    std::array<std::shared_ptr<ProcessRecord>,4> opened;
    unsigned opened_next{};
    // 已取用識別碼、尚未登錄（configure_thread_record）的預備紀錄。
    std::pair<std::uint32_t,ThreadRecordPool::Entry> prepared_thread;
    std::vector<std::shared_ptr<Child>> children;
    struct Creation {
        std::shared_ptr<Child> child;
        std::shared_ptr<ProcessRecord> record;
        std::uint64_t output{},resume_sequence{};
        std::uint32_t flags{};
        unsigned arguments{};
        bool process_inherit{},thread_inherit{},require_job{};
        std::chrono::steady_clock::time_point deadline;
        bool process_only{};
    };
    std::map<std::uint64_t,Creation> creations;
    std::map<std::uint64_t,NativeProcessParameters> native_parameters;
    std::map<std::uint64_t,ProcessImageSource> native_images;
    // 本程序的快照發布頁（process_snapshot_page.hpp）；建立失敗時不重試，其他程序改用跨程序請求。
    detail::ProcessSnapshotHeader* snapshot_page{};
    int snapshot_descriptor{-1};
    std::string snapshot_path;
    bool snapshot_attempted{};
    std::chrono::steady_clock::time_point snapshot_next{},snapshot_cycles_next{};
    std::shared_ptr<ExchangeFiles> exchanges=std::make_shared<ExchangeFiles>(); // 跨程序快照請求重複使用的具名交換檔。
    ~ProcessState() {
        if (snapshot_page)
            ::munmap(snapshot_page, detail::ProcessSnapshotHeader::page_size);
        if (snapshot_descriptor >= 0)
            ::close(snapshot_descriptor);
        if (!snapshot_path.empty())
            (void)::unlink(snapshot_path.c_str());
        // Windows 的程序／執行緒 handles 與建立者生命週期不擁有子程序。
        // 長期存活的宿主需要回收 waitpid；CLI 宿主退出後由作業系統接管。
        std::erase_if(children, [](const auto &child) { return child->exited; });
        if (children.empty())
            return;
        try {
            std::thread([remaining = std::move(children)]() mutable {
                std::set<pid_t> reported;
                while (!remaining.empty()) {
                    for (auto &child : remaining) {
                        try {
                            child->poll();
                        } catch (const std::exception &error) {
                            if (reported.insert(child->pid).second)
                                std::fprintf(stderr, "子程序回收診斷：%s\n", error.what());
                        }
                    }
                    std::erase_if(remaining, [](const auto &child) { return child->exited; });
                    if (!remaining.empty())
                        std::this_thread::sleep_for(std::chrono::milliseconds(10));
                }
            }).detach();
        } catch (const std::system_error &) {
            // 無法建立回收執行緒時，仍保留已成功建立的獨立程序。
        }
    }
#endif
};
namespace detail {
bool process_snapshot_pages_enabled() noexcept {
    static const bool enabled = [] {
        const auto *value = std::getenv("X64ARM_PROCESS_SNAPSHOT_PAGE");
        return !value || std::string_view(value) != "0";
    }();
    return enabled;
}
void bump_process_snapshot(ProcessState &state) noexcept {
#if !defined(_WIN32)
    if (state.snapshot_page)
        __atomic_fetch_add(&state.snapshot_page->generation, 1U, __ATOMIC_RELEASE);
#else
    (void)state;
#endif
}
bool process_snapshot_due(const ProcessState &state) noexcept {
#if !defined(_WIN32)
    if (!state.snapshot_page)
        return false;
    if (__atomic_load_n(&state.snapshot_page->generation, __ATOMIC_ACQUIRE) != state.snapshot_page->published)
        return true;
    return std::chrono::steady_clock::now() >= state.snapshot_next;
#else
    (void)state;
    return false;
#endif
}
struct ProcessSnapshotReadScope::State {
    std::map<std::uint32_t, std::optional<PublishedProcessSnapshot>> pages;
    std::optional<std::vector<std::uint32_t>> ids;
};
namespace {
thread_local ProcessSnapshotReadScope::State *current_snapshot_scope = nullptr;
bool read_process_snapshot_page(const std::string &session, std::uint32_t pid, PublishedProcessSnapshot &out);
}
ProcessSnapshotReadScope::ProcessSnapshotReadScope()
    : state_(current_snapshot_scope ? current_snapshot_scope : new State), previous_(current_snapshot_scope) {
    current_snapshot_scope = state_;
}
ProcessSnapshotReadScope::~ProcessSnapshotReadScope() {
    current_snapshot_scope = previous_;
    if (state_ != previous_)
        delete state_;
}
bool scoped_session_process_ids(std::vector<std::uint32_t> &ids) {
    if (!current_snapshot_scope || !current_snapshot_scope->ids)
        return false;
    ids = *current_snapshot_scope->ids;
    return true;
}
void store_scoped_session_process_ids(const std::vector<std::uint32_t> &ids) {
    if (current_snapshot_scope)
        current_snapshot_scope->ids = ids;
}
bool read_process_snapshot(const std::string &session, std::uint32_t pid, PublishedProcessSnapshot &out) {
    auto *scope = current_snapshot_scope;
    if (!scope)
        return read_process_snapshot_page(session, pid, out);
    auto found = scope->pages.find(pid);
    if (found == scope->pages.end()) {
        PublishedProcessSnapshot page;
        found = scope->pages.emplace(pid, read_process_snapshot_page(session, pid, page)
                                              ? std::optional<PublishedProcessSnapshot>{std::move(page)}
                                              : std::nullopt).first;
    }
    if (!found->second)
        return false;
    out = *found->second;
    return true;
}
namespace {
bool read_process_snapshot_page(const std::string &session, std::uint32_t pid, PublishedProcessSnapshot &out) {
#if !defined(_WIN32)
    const auto status = process_identity::query(pid);
    if (status.error || status.exited || !status.identity)
        return snapshot_page_miss_reason = 1, false;
    const auto birth = status.identity.birth;
    constexpr auto size = ProcessSnapshotHeader::page_size;
    auto &mappings = peer_mappings();
    std::shared_ptr<const PeerMappings::Page> mapping;
    {
        const std::lock_guard guard(mappings.lock);
        if (const auto *peer = mappings.find(session, pid, birth))
            mapping = peer->page;
    }
    if (!mapping) {
        const auto path = session + "/process-snapshot-" + std::to_string(pid) + "-" + std::to_string(birth);
        const int fd = ::open(path.c_str(), O_RDONLY | O_CLOEXEC | O_NOFOLLOW);
        if (fd < 0)
            return snapshot_page_miss_reason = 2, false;
        struct Close {
            int fd;
            ~Close() { ::close(fd); }
        } close_guard{fd};
        struct stat info{};
        if (::fstat(fd, &info) || !S_ISREG(info.st_mode) || info.st_uid != ::geteuid() || (info.st_mode & 077) ||
            info.st_size != static_cast<off_t>(size))
            return snapshot_page_miss_reason = 3, false;
        void *mapped = ::mmap(nullptr, size, PROT_READ, MAP_SHARED, fd, 0);
        if (mapped == MAP_FAILED)
            return snapshot_page_miss_reason = 4, false;
        mapping = std::make_shared<const PeerMappings::Page>(mapped);
        const std::lock_guard guard(mappings.lock);
        mappings.slot(session, pid, birth).page = mapping;
    }
    const void *mapped = mapping->address;
    const auto *page = static_cast<const ProcessSnapshotHeader *>(mapped);
    const auto *data = static_cast<const std::uint8_t *>(mapped) + sizeof(ProcessSnapshotHeader);
    constexpr auto capacity = size - sizeof(ProcessSnapshotHeader);
    // seqlock：序號為奇數表示擁有者寫入中；讀完後序號不變才代表內容一致。
    for (unsigned attempt = 0; attempt < 8; ++attempt) {
        const auto first = __atomic_load_n(&page->sequence, __ATOMIC_ACQUIRE);
        if (first & 1U) {
            std::this_thread::yield();
            continue;
        }
        ProcessSnapshotHeader header;
        std::memcpy(&header, page, sizeof header);
        std::atomic_thread_fence(std::memory_order_acquire);
        if (__atomic_load_n(&page->sequence, __ATOMIC_RELAXED) != first)
            continue;
        if (header.magic != ProcessSnapshotHeader::expected_magic || header.pid != pid || header.birth != birth ||
            header.name_bytes < 2 || header.name_bytes > 520 || header.name_bytes % 2 || header.thread_bytes % 12 ||
            header.thread_bytes > capacity - header.name_bytes)
            return snapshot_page_miss_reason = 6, false;
        PublishedProcessSnapshot result;
        result.parent = header.parent;
        result.active_threads = header.active_threads;
        result.base_priority = header.base_priority;
        result.handle_count = header.handle_count;
        result.accounting = header.accounting;
        result.name.assign(data, data + header.name_bytes);
        result.threads.assign(data + header.name_bytes, data + header.name_bytes + header.thread_bytes);
        std::atomic_thread_fence(std::memory_order_acquire);
        if (__atomic_load_n(&page->sequence, __ATOMIC_RELAXED) != first)
            continue;
        // 擁有者有尚未發布的執行緒／優先順序變更：清單可能比請求的回覆舊，改走請求。
        if (__atomic_load_n(&page->generation, __ATOMIC_ACQUIRE) != header.published)
            return snapshot_page_miss_reason = 7, false;
        if (header.host_clock)
            if (const auto cpu = host_process_cpu_time(static_cast<int>(pid))) {
                result.accounting[2] = cpu->kernel >= header.kernel_start ? cpu->kernel - header.kernel_start : 0;
                result.accounting[3] = cpu->user >= header.user_start ? cpu->user - header.user_start : 0;
            }
        out = std::move(result);
        return true;
    }
    return snapshot_page_miss_reason = 5, false;
#else
    (void)session;
    (void)pid;
    (void)out;
    return false;
#endif
}
}
}
std::shared_ptr<SmartCardState>& process_smart_cards(std::shared_ptr<ProcessState>& process){
    if(!process)process=std::make_shared<ProcessState>();
    return process->smart_cards;
}
const SmartCardState* process_smart_cards(const std::shared_ptr<ProcessState>& process) noexcept {
    return process?process->smart_cards.get():nullptr;
}
DwmThumbnails* dwm_thumbnails(std::shared_ptr<ProcessState>& process, bool create) {
    if (create) {
        if (!process) process = std::make_shared<ProcessState>();
        if (!process->dwm_thumbnails) process->dwm_thumbnails = std::make_unique<DwmThumbnails>();
    }
    return process ? process->dwm_thumbnails.get() : nullptr;
}
GdiDriverSurfaces* gdi_driver_surfaces(std::shared_ptr<ProcessState>& process, bool create) {
    if (create) {
        if (!process) process = std::make_shared<ProcessState>();
        if (!process->gdi_surfaces) process->gdi_surfaces = std::make_unique<GdiDriverSurfaces>();
    }
    return process ? process->gdi_surfaces.get() : nullptr;
}
KmtPrimaryBinding& kmt_primary_binding(std::shared_ptr<ProcessState>& process){
    if(!process)process=std::make_shared<ProcessState>();
    return process->primary;
}

#if !defined(_WIN32)
namespace {
// 同步包裝與可排程的 Win32 建立流程共用同一發布點，維持 handle 權限、
// 繼承、完整 PID 身分及輸出記憶體契約；完成前不把暫存子程序變成獨立程序。
void publish_created_process(ProcessState& processes,RuntimeState& runtime,GuestMemory& memory,bool x86,const ProcessState::Creation& creation){
    memory.check(GuestAddress{creation.output},x86?16:24,Access::Write);
    const auto process=runtime.allocate_wait_handle(),thread=creation.process_only?0:runtime.allocate_wait_handle();
    const auto& child=creation.child;const auto birth=creation.record->data->birth;
    child->record=creation.record;
    try{
        processes.handles.emplace(process,Handle{child,false,0x1fffffU,0,creation.record,birth});
        if(thread)processes.handles.emplace(thread,Handle{child,true,0x1fffffU,0,creation.record,birth});
        if(creation.process_inherit)runtime.handle_flags[process]=1;
        if(thread && creation.thread_inherit)runtime.handle_flags[thread]=1;
        memory.store(GuestAddress{creation.output},x86?32:64,process);
        memory.store(GuestAddress{creation.output+(x86?4U:8U)},x86?32:64,thread);
        memory.store(GuestAddress{creation.output+(x86?8U:16U)},32,static_cast<std::uint32_t>(child->pid));
        memory.store(GuestAddress{creation.output+(x86?12U:20U)},32,thread?static_cast<std::uint32_t>(child->pid):0U);
        processes.children.push_back(child);child->independent=true;
    }catch(...){
        processes.handles.erase(process);processes.handles.erase(thread);
        runtime.handle_flags.erase(process);runtime.handle_flags.erase(thread);throw;
    }
}
}
#endif
void WindowsServices::cancel_guest_process_creation(std::uint64_t thread){
#if !defined(_WIN32)
    if(!processes_)return;
    const auto found=processes_->creations.find(thread);if(found==processes_->creations.end())return;
    if(found->second.resume_sequence)cancel_remote_family_request(static_cast<std::uint32_t>(found->second.child->pid),found->second.resume_sequence);
    processes_->creations.erase(found); // 尚未發布的 Child 回收其程序與描述元。
#else
    (void)thread;
#endif
}
bool WindowsServices::finish_guest_process_creation(GuestState& state,GuestMemory& memory,std::uint64_t thread){
#if !defined(_WIN32)
    if(!processes_)return true;
    const auto found=processes_->creations.find(thread);if(found==processes_->creations.end())return true;
    auto& op=found->second;auto& child=*op.child;std::uint32_t error=0;
    child.poll();
    if(child.startup_error || child.job_error)error=child.startup_error?child.startup_error:child.job_error;
    else if((child.exited && !child.startup_ready) || std::chrono::steady_clock::now()>=op.deadline)error=1460;
    bool ready=child.startup_ready && (!op.require_job || child.job_started);
    if(!error && ready && !op.process_only && !(op.flags&4U)){
        if(!op.resume_sequence)error=begin_remote_process_thread_control(static_cast<std::uint32_t>(child.pid),op.record->data->birth,3,op.resume_sequence);
        if(!error){const auto result=poll_remote_family_request(memory,static_cast<std::uint32_t>(child.pid),op.resume_sequence);
            ready=result.ready;if(ready){error=result.error;op.resume_sequence=0;}}
    }
    if(!error && !ready){
        // 管線就緒與 RPC 回覆有外部通知；有限期限也保留重試及子程序死亡的補查。
        threads_.items.at(thread).wait.deadline=(runtime_.host_clock?detail::monotonic_ticks():runtime_.clock_ticks)+10000;
        return false;
    }
    if(!error)try{publish_created_process(*processes_,runtime_,memory,x86_,op);}
        catch(const MemoryFault&){error=998;}
        catch(const std::bad_alloc&){error=8;}
    const auto arguments=op.arguments;
    if(error){
        memory.store(GuestAddress{threads_.items.at(thread).teb+(x86_?0x34:0x68)},32,error);
        if(thread==threads_.current)last_error_=error;
    }
    cancel_guest_process_creation(thread);
    WindowsCall(state,memory,arguments).return_to(state,error?0:1);return true;
#else
    (void)state;(void)memory;(void)thread;return true;
#endif
}
std::uint32_t WindowsServices::thread_access(std::uint64_t handle)const{
    if(thread_id(handle)){
        if(handle==(x86_?UINT32_MAX-1:UINT64_MAX-1))return kernel_pseudo_access(true);
        const auto found=runtime_.thread_handle_access.find(handle);return found==runtime_.thread_handle_access.end()?0x1fffffU:found->second;
    }
#if !defined(_WIN32)
    if(processes_)if(const auto found=processes_->handles.find(handle);found!=processes_->handles.end() && found->second.thread)return found->second.access;
#endif
    return 0;
}
void WindowsServices::configure_process_identity() {
#if !defined(_WIN32)
    if (!processes_ || processes_->record)
        return;
    processes_->record = ProcessRecord::open(mapping_session(), process_id(), true);
    if (!processes_->record)
        throw HostCallFault("無法建立共用程序身分紀錄");
    initialize_tokens();
    {
        SharedEventLock lock(processes_->record->descriptor);
        if (shared_object_security(processes_->record->descriptor).empty())
            set_shared_object_security(processes_->record->descriptor, runtime_.process_security_descriptor);
        if (shared_object_security(processes_->record->descriptor, true).empty())
            set_shared_object_security(processes_->record->descriptor, runtime_.initial_thread_security_descriptor,
                                       true);
    }
    processes_->record->owner = true;
    local_process_record = processes_->record;
    {
        const std::lock_guard lock(graphics_mutex());
        publish_kmt_adapter_presence(!gui_.kmt_devices.empty());
    }
    publish_process_information();
    publish_console_identity(console_identity_!=0);
    configure_thread_record(1);
#endif
}
void WindowsServices::publish_kmt_adapter_presence(bool active){
#if !defined(_WIN32)
    if(processes_ && processes_->record)
        std::atomic_ref(processes_->record->data->kmt_adapter_active).store(active,std::memory_order_release);
#else
    (void)active;
#endif
}
#if !defined(_WIN32)
namespace {
// 已結束且沒有客體 handle 的執行緒不再需要身分紀錄（描述元、共用頁與兩個目錄項目）；其他程序已持有的參照各自保留。
// 之後若又需要（例如仍有等待中的操作），configure_thread_record 會依執行緒狀態重新建立。
// 初始執行緒的紀錄保留到程序結束：父程序的主執行緒 handle 可能到使用時才以編號 1 查找。
template<class Threads,class Handles>
void release_exited_thread_records(ProcessState& state,const Threads& threads,const Handles& handles,std::uint64_t configuring){
    if(state.thread_records.size()<16)return;
    std::set<std::uint64_t> held{1,configuring};
    for(const auto& [handle,owner]:handles){(void)handle;held.insert(owner.first);}
    for(auto it=state.thread_records.begin();it!=state.thread_records.end();){
        const auto thread=threads.find(it->first);
        if(thread==threads.end() || thread->second.status!=ThreadStatus::Exited || held.contains(it->first)){++it;continue;}
        local_thread_records.erase(it->first);
        state.thread_pool.retire(std::move(it->second));
        it=state.thread_records.erase(it);
    }
}
}
#endif
void WindowsServices::configure_thread_record(std::uint64_t id){
#if !defined(_WIN32)
    if(!processes_ || !processes_->record || !threads_.items.contains(id) || processes_->thread_records.contains(static_cast<std::uint32_t>(id)))return;
    if(id>UINT32_MAX)throw HostCallFault("執行緒身分超出 Windows DWORD 範圍");
    auto& thread=threads_.items.at(id);auto security=thread.security_descriptor;
    if(id==1){SharedEventLock lock(processes_->record->descriptor);security=shared_object_security(processes_->record->descriptor,true);}
    if(security.empty())security=synchronization_descriptor(GuestMemory{},0).bytes;
    std::shared_ptr<ProcessRecord> record;
    if(auto prepared=std::exchange(processes_->prepared_thread,{});prepared.second.record && prepared.first==id && prepared.second.record->thread_identifier()==thread_identifier(id)){
        record=std::move(prepared.second.record);
        if(prepared.second.security!=security){SharedEventLock lock(record->descriptor);set_shared_object_security(record->descriptor,security,true);}
        record->activate();
    }else{
        record=ProcessRecord::open(mapping_session(),process_id(),true,static_cast<std::uint32_t>(id),thread_identifier(id));
        if(!record)throw HostCallFault("無法建立共用執行緒身分紀錄");
        record->owner=true;
        {SharedEventLock lock(record->descriptor);if(shared_object_security(record->descriptor,true).empty())set_shared_object_security(record->descriptor,security,true);}
        record->publish_identifier(mapping_session());
    }
    if(thread.status==ThreadStatus::Exited)record->finish(thread.exit_code);
    processes_->thread_records.emplace(static_cast<std::uint32_t>(id),record);local_thread_records[static_cast<std::uint32_t>(id)]=record;
    release_exited_thread_records(*processes_,threads_.items,runtime_.process_thread_handles,id);
    if(id>1)processes_->thread_pool.refill(mapping_session(),process_id(),static_cast<std::uint32_t>(id)+1,security);
#else
    (void)id;
#endif
}
void WindowsServices::discard_thread_record(std::uint64_t id){
#if !defined(_WIN32)
    if(processes_){processes_->thread_records.erase(static_cast<std::uint32_t>(id));processes_->prepared_thread={};}
    local_thread_records.erase(static_cast<std::uint32_t>(id));
#else
    (void)id;
#endif
}
std::uint32_t WindowsServices::allocate_thread_identifier(std::uint64_t id){
#if !defined(_WIN32)
    if(processes_ && processes_->record){
        processes_->prepared_thread={};
        if(id<=UINT32_MAX)if(auto entry=processes_->thread_pool.take(static_cast<std::uint32_t>(id));entry.record){
            const auto identifier=entry.record->thread_identifier();
            processes_->prepared_thread={static_cast<std::uint32_t>(id),std::move(entry)};
            return identifier;
        }
        return ProcessRecord::allocate_thread_identifier(mapping_session());
    }
#endif
    return static_cast<std::uint32_t>(id);
}
std::uint32_t WindowsServices::remote_thread_identifier(std::uint32_t pid,std::uint64_t birth,std::uint32_t id){
#if !defined(_WIN32)
    if(pid==process_id())return thread_identifier(id);
    if(processes_)for(const auto& [handle,object]:processes_->handles){(void)handle;if(object.thread && object.record && object.record->data->object_kind && object.record->data->pid==pid && object.record->data->birth==birth && object.record->data->thread_id==id)return object.record->thread_identifier();}
    if(const auto record=ProcessRecord::open(mapping_session(),pid,false,id);record && record->data->birth==birth)return record->thread_identifier();
#endif
    return id==1?pid:id;
}
void WindowsServices::publish_thread_lifetime(std::uint64_t id,std::uint32_t code){
    release_thread_ordering(id);
#if !defined(_WIN32)
    if(processes_)if(const auto found=processes_->thread_records.find(static_cast<std::uint32_t>(id));found!=processes_->thread_records.end())found->second->finish(code);
#else
    (void)id;(void)code;
#endif
}
std::uint32_t WindowsServices::process_security_location(std::uint64_t handle, std::uint32_t needed,
                                                         std::vector<std::uint8_t> *&local, int &native, int &lock,
                                                         bool &thread) {
    initialize_tokens();
    const auto id = thread_id(handle);
    if (id) {
        thread = true;
        if ((thread_access(handle) & needed) != needed)
            return 5;
        auto &object = threads_.items.at(id);
        if (object.security_descriptor.empty())
            object.security_descriptor = id == 1 ? runtime_.initial_thread_security_descriptor
                                                 : synchronization_descriptor(GuestMemory{}, 0).bytes;
#if !defined(_WIN32)
        if (processes_ && processes_->record) {
            configure_thread_record(id);
            native = lock = processes_->thread_records.at(static_cast<std::uint32_t>(id))->descriptor;
            return 0;
        }
#endif
        local = &object.security_descriptor;
        return 0;
    }
#if !defined(_WIN32)
    const bool pseudo = handle == (x86_ ? UINT32_MAX : UINT64_MAX);
    const auto found = processes_ ? processes_->handles.find(handle) : std::map<std::uint64_t, Handle>::iterator{};
    if (!pseudo && (!processes_ || found == processes_->handles.end()))
        return 6;
    thread = !pseudo && found->second.thread;
    if(thread)resolve_thread_record(found->second,mapping_session());
    if (!pseudo && (found->second.access & needed) != needed)
        return 5;
    auto record = pseudo ? processes_ ? processes_->record : nullptr : found->second.record;
    if (record) {
        native = lock = record->descriptor;
        if (pseudo && (kernel_pseudo_access(false) & needed) != needed)
            return 5;
        return 0;
    }
    if (!pseudo && (found->second.child || found->second.remote_pid))
        return 1338;
    if (pseudo && (kernel_pseudo_access(false) & needed) != needed)
        return 5;
    local = thread ? &runtime_.initial_thread_security_descriptor : &runtime_.process_security_descriptor;
    return 0;
#else
    if (handle != (x86_ ? UINT32_MAX : UINT64_MAX))
        return 6;
    if ((kernel_pseudo_access(false) & needed) != needed)
        return 5;
    local = &runtime_.process_security_descriptor;
    return 0;
#endif
}
bool WindowsServices::export_process_handle(std::uint64_t handle, InheritedHandle &item) {
#if !defined(_WIN32)
    if (!processes_)
        return false;
    if(const auto id=thread_id(handle)){
        configure_process_identity();configure_thread_record(id);
        const auto found=processes_->thread_records.find(static_cast<std::uint32_t>(id));if(found==processes_->thread_records.end())return false;
        item.type=7;item.mode=2;item.access=thread_access(handle);item.auxiliary=process_id();item.descriptor=found->second->descriptor;item.lifetime=found->second;return true;
    }
    const bool pseudo = handle == (x86_ ? UINT32_MAX : UINT64_MAX);
    const auto found = processes_->handles.find(handle);
    if (!pseudo && found == processes_->handles.end())
        return false;
    const auto source = pseudo ? Handle{{}, false, kernel_pseudo_access(false), 0, processes_->record} : found->second;
    auto record = source.record;
    if(source.thread && (!record || !record->data->object_kind)){
        const auto pid=source.child?static_cast<std::uint32_t>(source.child->pid):source.remote_pid;
        if(auto actual=ProcessRecord::open(mapping_session(),pid,false,source.remote_tid?source.remote_tid:1))record=std::move(actual);
    }
    if (!record) {
        const auto pid = source.child ? static_cast<std::uint32_t>(source.child->pid) : source.remote_pid;
        record = pid ? ProcessRecord::open(mapping_session(), pid, false) : processes_->record;
    }
    if (!record)
        return false;
    item.type = 7;
    item.mode = source.thread ? record->data->object_kind?2U:1U : 0U;
    item.access = source.access;
    item.auxiliary = record->data->pid;
    item.descriptor = record->descriptor;
    item.lifetime = std::move(record);
    return true;
#else
    (void)handle;
    (void)item;
    return false;
#endif
}
void WindowsServices::import_process_handle(const InheritedHandle &item) {
#if !defined(_WIN32)
    auto record = ProcessRecord::inherit(item.descriptor);
    if (!processes_ || record->data->pid != item.auxiliary || item.mode > 2 || item.access & ~0x1fffffU ||
        ((item.mode==2)!=(record->data->object_kind!=0)))
        throw HostCallFault("繼承程序／主執行緒 handle 內容無效");
    const auto pid = record->data->pid;
    if(item.mode==2 && pid==process_id() && processes_->record && processes_->record->data->birth==record->data->birth &&
       threads_.items.contains(record->data->thread_id) && thread_identifier(record->data->thread_id)==record->thread_identifier()){
        runtime_.process_thread_handles[item.handle]={record->data->thread_id,false};runtime_.thread_handle_access[item.handle]=item.access;return;
    }
    const auto tid=record->data->thread_id;const auto birth=record->data->birth;
    processes_->handles.emplace(
        item.handle, Handle{{}, item.mode != 0, item.access, item.mode==2?pid:pid == process_id() ? 0U : pid, std::move(record)});
    auto& imported=processes_->handles.at(item.handle);imported.remote_tid=tid;imported.identity=birth;
    if(item.mode==2)imported.parent_record=ProcessRecord::open(mapping_session(),pid,false);
#else
    (void)item;
    throw HostCallFault("此平台不支援程序 handle 傳輸");
#endif
}
void WindowsServices::configure_native_startup(GuestMemory& memory,const NativeProcessParameters& native,std::uint64_t parameters){
    const auto layout=detail::ProcessParameterLayout::for_x86(x86_);const auto bits=static_cast<std::uint8_t>(layout.unit*8);
    const auto text=[](const std::vector<std::uint8_t>& bytes){
        std::u16string value;for(std::size_t i=0;i<bytes.size();i+=2)value.push_back(static_cast<char16_t>(bytes[i]|(unsigned{bytes[i+1]}<<8)));return value;
    };
    runtime_.standard_handles=native.standard_handles;
    runtime_.startup_handles=(native.window[7]&0x100U)?std::optional{native.standard_handles}:std::nullopt;
    runtime_.startup_show=(native.window[7]&1U)?native.window[8]:UINT32_MAX;runtime_.startup_show_used=false;
    runtime_.native_startup_window=native.window;runtime_.native_dll_path=text(native.strings[1]);
    for(unsigned i=4;i<=5;++i){
        const auto index=i==5?0U:1U;
        runtime_.native_startup_text[index]=memory.load(GuestAddress{parameters+layout.strings[i]+layout.unit},bits);
        const auto ansi=utf16_to_ansi(text(native.strings[i]));std::vector<std::uint8_t> bytes(ansi.begin(),ansi.end());bytes.push_back(0);
        runtime_.native_startup_text[index+2]=runtime_allocate(memory,bytes);
    }
    runtime_.startup_reserved2=native.strings[7];runtime_.startup_reserved2_pointer_bytes=layout.unit;
    runtime_.startup_reserved2_address=native.strings[7].empty()?0:memory.load(GuestAddress{parameters+layout.strings[7]+layout.unit},bits);
}
std::uint32_t WindowsServices::adopt_initial_process_parameters(GuestState& state,GuestMemory& memory){
    try{
        const auto layout=detail::ProcessParameterLayout::for_x86(x86_);const auto bits=static_cast<std::uint8_t>(layout.unit*8);
        const auto parameters=memory.load(GuestAddress{peb_base_.value+(x86_?0x10U:0x20U)},bits);
        if(!parameters)return 0; // 沒有安裝參數的 Native 入口仍可執行純執行緒工作。
        if(parameters%layout.unit)return 0x80000002U;
        const auto native=detail::capture_native_process_parameters(memory,parameters,x86_);
        const auto environment=detail::capture_native_environment(memory,memory.load(GuestAddress{parameters+layout.environment},bits));
        if(!decode_guest_environment(environment,true))return 0xc000000dU;
        const auto text=[](const std::vector<std::uint8_t>& bytes){
            std::u16string value;for(std::size_t i=0;i<bytes.size();i+=2)value.push_back(static_cast<char16_t>(bytes[i]|(unsigned{bytes[i+1]}<<8)));return value;
        };
        auto directory=text(native.strings[0]);
        if(!directory.empty())directory=normalized_windows_path(directory,runtime_.current_directory);
        detail::normalize_process_parameter_pointers(memory,parameters,x86_,true);
        // Windows 字串的 Length 不含結尾 NUL。無尾端空間的輸入補一份系統持有副本，PEB 與公開指標保持一致。
        const auto command_field=parameters+layout.strings[3];
        auto command=memory.load(GuestAddress{command_field+layout.unit},bits);
        const auto length=native.strings[3].size();const auto capacity=memory.load(GuestAddress{command_field+2},16);
        if(!command || capacity<length+2 || memory.load(GuestAddress{command+length},16)){
            auto bytes=native.strings[3];bytes.resize(bytes.size()+2);command=runtime_allocate(memory,bytes);
            memory.store(GuestAddress{command_field+2},16,bytes.size());memory.store(GuestAddress{command_field+layout.unit},bits,command);
        }
        configure_runtime_arguments(memory,text(native.strings[3]),command);
        configure_initial_environment(memory,state,environment);
        if(!directory.empty())set_process_directory(memory,std::move(directory));
        configure_native_startup(memory,native,parameters);
        return 0;
    }catch(const detail::NativeProcessError& error){return error.status;}
     catch(const MemoryFault&){return 0xc0000005U;}
     catch(const std::bad_alloc&){return 0xc0000017U;}
     catch(const std::invalid_argument&){return 0xc000000dU;}
     catch(const std::length_error&){return 0xc0000106U;}
     catch(const HostCallFault&){return 0xc000009aU;}
}
void WindowsServices::configure_processes(ProcessOptions options, GuestMemory &memory) {
    if (processes_)
        throw std::invalid_argument("子程序執行環境已設定");
#if !defined(_WIN32)
    options.engine = executable_path(std::move(options.engine));
#endif
    for (unsigned i = 0; i < 3; ++i) {
        const auto value = i == 0   ? runtime_.process_start_user
                           : i == 1 ? runtime_.process_start_kernel
                                    : runtime_.process_creation_time;
        send_packet(6 + 2 * i, static_cast<std::uint32_t>(value));
        send_packet(7 + 2 * i, static_cast<std::uint32_t>(value >> 32));
    }
    runtime_.startup_show = options.startup_show;
    runtime_.startup_show_used = false;
    runtime_.startup_handles = options.startup_handles;
    detached_console_=options.startup_detached;
    if(detached_console_ && !options.startup_handles){runtime_.standard_handles={0,0,0};standard_open_={false,false,false};}
    runtime_.startup_reserved2=options.startup_data.reserved2;
    runtime_.startup_reserved2_pointer_bytes=options.startup_data.pointer_bytes;
    runtime_.startup_reserved2_address=0;
    if(runtime_.startup_reserved2.size()>65535 || (!runtime_.startup_reserved2.empty() && runtime_.startup_reserved2_pointer_bytes!=4 && runtime_.startup_reserved2_pointer_bytes!=8))throw std::invalid_argument("程序啟動保留資料的大小或來源 ABI 無效");
    if(!runtime_.startup_reserved2.empty())runtime_.startup_reserved2_address=runtime_allocate(memory,runtime_.startup_reserved2);
    if (options.startup_handles)
        runtime_.standard_handles = *options.startup_handles;
    if(options.startup_data.native){
        const auto& native=*options.startup_data.native;const auto layout=detail::ProcessParameterLayout::for_x86(x86_);
        runtime_.standard_handles=native.standard_handles;
        const auto bits=static_cast<std::uint8_t>(layout.unit*8);
        const auto parameters=memory.load(GuestAddress{peb_base_.value+(x86_?0x10U:0x20U)},x86_?32:64);
        memory.store(GuestAddress{parameters+8},32,native.flags|1U);memory.store(GuestAddress{parameters+layout.console_flags},32,native.console_flags);
        for(unsigned i=0;i<native.strings.size();++i){
            auto bytes=native.strings[i];const auto length=bytes.size();bytes.push_back(0);bytes.push_back(0);
            const auto buffer=runtime_allocate(memory,bytes);const auto offset=layout.strings[i];
            memory.store(GuestAddress{parameters+offset},16,length);memory.store(GuestAddress{parameters+offset+2},16,bytes.size());
            memory.store(GuestAddress{parameters+offset+layout.unit},bits,buffer);

        }
        for(unsigned i=0;i<3;++i)memory.store(GuestAddress{parameters+(x86_?0x18U:0x20U)+i*layout.unit},bits,runtime_.standard_handles[i]);
        for(unsigned i=0;i<native.window.size();++i)memory.store(GuestAddress{parameters+(x86_?0x4cU:0x88U)+4*i},32,native.window[i]);
        configure_native_startup(memory,native,parameters);
    }
    if(detached_console_)for(unsigned i=0;i<3;++i)if(!runtime_.standard_handles[i] || runtime_.standard_handles[i]==(x86_?UINT64_C(0xffffffff):UINT64_MAX))standard_open_[i]=false;
    if (options.startup_suspended) {
        threads_.items.at(1).suspended = 1;
        threads_.yield = true;
    }
    processes_ = std::make_shared<ProcessState>();
    processes_->options = std::move(options);
    initialize_gui_timing(memory,true);
    processes_->identity = host_process_id();
    if(const auto initial=threads_.items.find(1);initial!=threads_.items.end())initial->second.public_id=process_id();
    const auto pid_offset = x86_ ? 0x20U : 0x40U;
    const std::uint8_t pid_bits = x86_ ? 32 : 64;
    if (memory.mapped(GuestAddress{teb_base_.value + pid_offset}))
        memory.store(GuestAddress{teb_base_.value + pid_offset}, pid_bits, process_id());
    if(memory.mapped(GuestAddress{teb_base_.value+pid_offset+(x86_?4U:8U)}))
        memory.store(GuestAddress{teb_base_.value+pid_offset+(x86_?4U:8U)},pid_bits,thread_identifier(1));
    for (const auto &[id, thread] : threads_.items) {
        (void)id;
        if (thread.teb && thread.teb != teb_base_.value)
            memory.store(GuestAddress{thread.teb + pid_offset}, pid_bits, process_id());
    }
#if !defined(_WIN32)
    processes_->parent = static_cast<std::uint32_t>(::getppid());
    console_identity_=processes_->options.console_identity;console_group_=processes_->options.console_group==UINT32_MAX?process_id():processes_->options.console_group;
    runtime_.ignore_ctrl_c=processes_->options.ignore_ctrl_c;sync_console_interrupt_ignored();
    publish_console_identity(console_identity_!=0);
#endif
}
void WindowsServices::publish_console_identity(bool attached,bool fresh){
    if(!attached)console_identity_=0;
    else {
        // 連接主控台的程序（不論標準串流是否重新導向）都接收 Ctrl+C：SIGINT 改由排程點轉成 CTRL_C_EVENT，不以預設處置直接結束引擎。
        install_console_interrupt();
        if(fresh || !console_identity_)console_identity_=process_identity_birth();
        if(!console_identity_)console_identity_=process_id();
        if(!console_group_)console_group_=process_id();
    }
#if !defined(_WIN32)
    if(processes_ && processes_->record){
        SharedEventLock lock(processes_->record->descriptor);
        processes_->record->data->console_identity=console_identity_;
        processes_->record->data->console_group=console_group_;
    }
#endif
}
// 同一主控台的程序（自己與 console_identity 相同的存活程序）；控制事件分送與 GetConsoleProcessList 共用。
std::uint32_t WindowsServices::console_members(std::vector<ConsoleMember>& members){
    members.clear();if(!console_identity_)return 6;
    std::vector<std::uint32_t> ids;if(const auto error=session_process_ids(ids))return error;
    for(const auto pid:ids){
        if(pid==process_id()){members.push_back({pid,console_group_,process_identity_birth()});continue;}
#if !defined(_WIN32)
        const auto record=ProcessRecord::open(mapping_session(),pid,false);if(!record || !record->alive())continue;
        SharedEventLock lock(record->descriptor);if(record->data->console_identity!=console_identity_)continue;
        members.push_back({pid,record->data->console_group,record->data->birth});
#endif
    }
    return 0;
}
// 主控台身分為 identity 的存活程序（不含目前程序）：ClosePseudoConsole 結束連在虛擬主控台上的全部程序（直接用戶端已結束或
// FreeConsole 後，沿用該主控台的後代仍在內；已分離的程序不在內），Ctrl+C 在直接用戶端都結束後挑一個成員轉送。
std::vector<std::uint32_t> WindowsServices::console_attached_processes(std::uint64_t identity){
    std::vector<std::uint32_t> result;
#if !defined(_WIN32)
    std::vector<std::uint32_t> ids;
    if(identity && !session_process_ids(ids))
        for(const auto pid:ids){
            if(pid==process_id())continue;
            const auto record=ProcessRecord::open(mapping_session(),pid,false);if(!record || !record->alive())continue;
            SharedEventLock lock(record->descriptor);if(record->data->console_identity==identity)result.push_back(pid);
        }
#else
    (void)identity;
#endif
    return result;
}
std::uint32_t WindowsServices::generate_console_control(GuestMemory& memory,std::uint32_t event,std::uint32_t group,bool post,std::uint64_t origin){
    if(event>1)return 87;
    if(!console_identity_)return 6;
    // CTRL_C 的非零群組契約是成功但不傳送，不改成 CTRL_BREAK 的群組選擇。
    if(!event && group)return 0;
    std::vector<ConsoleMember> members;if(const auto error=console_members(members))return error;
    // 每個成員各自接收：其他程序的請求一起送出、共用一個等待期限，一個沒有回應的成員不會讓名單後面的成員漏收；
    // 回傳第一個仍存活成員的錯誤（已結束的成員不算失敗）。
    bool matched=false;std::uint32_t failure=0;
#if !defined(_WIN32)
    std::vector<detail::RemoteProcessBatchItem> remote;
#endif
    for(const auto& member:members){
        if(group && member.group!=group)continue;
        matched=true;
        if(member.pid==process_id()){if(const auto error=queue_console_control(memory,event);error && !failure)failure=error;continue;}
#if !defined(_WIN32)
        detail::RemoteProcessBatchItem item;item.pid=member.pid;item.kind=20;item.operation=event;item.birth=member.birth;
        item.values={console_identity_,group,origin};remote.push_back(item);
#endif
    }
#if !defined(_WIN32)
    // 排程點的轉送（post）在全停中執行：只送出，回覆在之後的輪詢回收，不讓本程序的客體（含剛排入的 CTRL_C 分派執行緒）停住。
    if(post && handle_transfers_){for(auto& item:remote)detail::remote_process_post(*handle_transfers_,process_id(),item);remote.clear();}
    if(!remote.empty()){
        detail::remote_process_batch(*handle_transfers_,process_id(),remote,[&]{poll_handle_transfers(memory,true);},
                                     [&](std::uint32_t pid){return remote_process_available(pid);});
        for(const auto& item:remote)if(item.error && !failure){
            const auto record=ProcessRecord::open(mapping_session(),item.pid,false);if(record && record->alive())failure=item.error;}
    }
#endif
    if(failure)return failure;
    return group && !matched?87U:0U;
}
std::uint32_t WindowsServices::receive_console_control(GuestMemory& memory,std::uint32_t sender,std::uint64_t birth,std::uint64_t identity,std::uint32_t group,std::uint32_t event,std::uint64_t origin){
    if(event>1 || !birth || birth!=process_identity_birth() || !identity || identity!=console_identity_ || (group && group!=console_group_))return 87;
#if !defined(_WIN32)
    const auto record=ProcessRecord::open(mapping_session(),sender,false);if(!record || !record->alive())return 87;
    {SharedEventLock lock(record->descriptor);if(record->data->console_identity!=identity)return 5;}
#else
    (void)sender;(void)origin;return 50;
#endif
    // 分送的 Ctrl+C 帶來源時間：同一次已由本程序自己的 SIGINT 或其他成員的分送排入過時略過（成功、不重複排入）。
    if(!event && !detail::console_interrupt_accept(origin,sender))return 0;
    return queue_console_control(memory,event);
}
void WindowsServices::poll_foreground_share() {
#if defined(__APPLE__)
    const auto now = detail::monotonic_ticks() * 100;
    if (now < foreground_share_next_ || !processes_ || !runtime_.network.external_io)
        return;
    static const bool enabled = [] {
        const auto *value = std::getenv("X64ARM_FOREGROUND_SHARE");
        return !value || std::string_view(value) != "0";
    }();
    if (!enabled) {
        foreground_share_next_ = UINT64_MAX;
        return;
    }
    foreground_share_next_ = now + detail::ForegroundShare::interval_ns;
    if (!foreground_share_)
        foreground_share_ = std::make_shared<detail::ForegroundShare>(mapping_session(), process_id(),
                                                                      detail::ForegroundShare::ancestors_of(process_id()));
    const bool yields = foreground_share_->poll(
        {now, host_present_count(), native_gui_ && native_gui_->input_active(), native_gui_ && gui_.active,
         [](std::uint32_t pid) { return !::kill(static_cast<pid_t>(pid), 0) || errno == EPERM; },
         !remote_process_available(process_parent_id())});
    if (yields == foreground_yielding_)
        return;
    static const bool trace = std::getenv("X64ARM_TRACE_FOREGROUND_SHARE") != nullptr;
    if (trace)
        std::fprintf(stderr, "[foreground-share] pid=%u yields=%d\n", process_id(), yields);
    foreground_yielding_ = yields; // 等級由前景程式代為設定，與客體自行設定的背景模式分開記錄
#endif
}
std::uint32_t WindowsServices::process_parent_id() const { return processes_ ? processes_->parent : 0; }
std::vector<ProcessSnapshot::Thread> WindowsServices::local_thread_snapshot() {
    std::vector<ProcessSnapshot::Thread> entries;
    for (const auto &[id, thread] : live_items()) {
        if (thread.status == ThreadStatus::Exited)
            continue;
        std::array<std::uint64_t, 5> values{0, 0, 0, 0, id};
        std::uint32_t bits{};
        if (local_process_information(1, values, bits, -1))
            throw HostCallFault("無法查詢本機執行緒快照");
        entries.push_back({thread_identifier(id), process_id(), static_cast<std::uint32_t>(values[4])});
    }
    return entries;
}
std::uint32_t WindowsServices::capture_thread_snapshot(GuestMemory &memory,
                                                        std::vector<ProcessSnapshot::Thread> &entries) {
    std::vector<std::uint32_t> ids;
    if (const auto error = session_process_ids(ids))
        return error;
    std::vector<ProcessSnapshot::Thread> captured;
#if !defined(_WIN32)
    // 遠端程序的執行緒清單一起請求，再依程序編號順序組合。
    RemoteSnapshotRequests remote;
    if (processes_)
        remote.exchanges = processes_->exchanges;
    if (const auto error = request_remote_snapshots(mapping_session(), ids, process_id(), 12, handle_transfers_.get(),
                                                    runtime_.network.external_io, remote, [&] { poll_handle_transfers(memory, true); },
                                                    [&](std::uint32_t pid) { return remote_process_available(pid); }))
        return error;
#endif
    for (std::size_t index = 0; index < ids.size(); ++index) {
        const auto pid = ids[index];
        if (pid == process_id()) {
            const auto local = local_thread_snapshot();
            captured.insert(captured.end(), local.begin(), local.end());
        } else {
#if !defined(_WIN32)
            if (remote.item_of[index] == SIZE_MAX)
                continue;
            const auto &record = remote.records[index];
            const auto &reply = remote.items[remote.item_of[index]];
            const auto &values = reply.values;
            const auto error = reply.error;
            if (error) {
                if (!record->alive() || !remote_process_available(pid))
                    continue;
                return error;
            }
            if (values[0] > 4096 * 12 || values[0] % 12)
                return 13;
            std::vector<std::uint8_t> bytes;
            if (!remote_snapshot_bytes(remote, index, static_cast<std::size_t>(values[0]), bytes))
                return 13;
            const auto get = [&](std::size_t at) {
                std::uint32_t value{};
                for (unsigned n = 0; n < 4; ++n)
                    value |= static_cast<std::uint32_t>(bytes[at + n]) << (8 * n);
                return value;
            };
            for (std::size_t at = 0; at < bytes.size(); at += 12) {
                ProcessSnapshot::Thread thread{get(at), get(at + 4), get(at + 8)};
                if (!thread.id || thread.owner != pid || thread.priority > 31)
                    return 13;
                captured.push_back(thread);
            }
#else
            return 50;
#endif
        }
        if (captured.size() > 65536)
            return 8;
    }
    entries = std::move(captured);
    return 0;
}
// 推進停駐中的請求；全部到齊（或逾時）時回傳 true。
bool WindowsServices::advance_remote_snapshot(detail::RemoteSnapshotWait& wait){
    if(wait.done || !wait.items || !handle_transfers_)return true;
    wait.done=!detail::remote_process_batch_step(*handle_transfers_,process_id(),*wait.items,[&](std::uint32_t pid){return remote_process_available(pid);},
                                                 std::chrono::steady_clock::now()>=wait.deadline);
    return wait.done;
}
bool WindowsServices::park_system_handle_snapshot(GuestState& state,GuestMemory& memory){
#if !defined(_WIN32)
    // X64ARM_REMOTE_SNAPSHOT_PARK=0 恢復在服務內同步等待（對照）。
    static const bool enabled=[] {const auto* value=std::getenv("X64ARM_REMOTE_SNAPSHOT_PARK");return !value || std::string_view(value)!="0";}();
    const auto current=threads_.items.find(threads_.current);
    // 巢狀呼叫（宿主端轉接）與協調者本地模式不能讓出執行緒；沒有其他執行緒時停駐沒有意義。
    if(!enabled || local_plain_service_ || !runtime_.network.external_io || !handle_transfers_ || current==threads_.items.end() || threads_.items.size()<=1 ||
       memory.load(GuestAddress{state.reg(Gpr::Rsp)},x86_?32:64)==nested_service_return)return false;
    auto entry=remote_snapshot_waits_.find(threads_.current);
    if(entry==remote_snapshot_waits_.end()){
        // 等待期間被終止的執行緒不會回來取用，連同其暫存檔一起回收。
        std::erase_if(remote_snapshot_waits_,[&](const auto& item){const auto thread=threads_.items.find(item.first);
            return thread==threads_.items.end() || thread->second.status==ThreadStatus::Exited;});
        auto requests=std::make_shared<RemoteSnapshotRequests>();if(processes_)requests->exchanges=processes_->exchanges;
        auto wait=std::make_shared<detail::RemoteSnapshotWait>();
        if(session_process_ids(wait->ids))return false;
        if(request_remote_snapshots(mapping_session(),wait->ids,process_id(),14,handle_transfers_.get(),true,*requests,{},
                                    [&](std::uint32_t pid){return remote_process_available(pid);},true))return false;
        wait->items=&requests->items;wait->owner=std::move(requests);wait->deadline=std::chrono::steady_clock::now()+std::chrono::seconds(5);
        entry=remote_snapshot_waits_.emplace(threads_.current,std::move(wait)).first;
    }
    if(advance_remote_snapshot(*entry->second))return false;
    auto& thread=current->second;thread.status=ThreadStatus::Waiting;thread.wait={};thread.wait.kind=ThreadWaitKind::RemoteSnapshot;
    // 回覆抵達由轉移通道喚醒；期限只用來重送、核對對方是否仍存活與整體逾時。
    thread.wait.deadline=runtime_.clock_ticks+remote_snapshot_recheck_ticks;
    schedule(state,memory);return true;
#else
    (void)state;(void)memory;return false;
#endif
}
std::uint32_t WindowsServices::capture_system_handles(GuestMemory& memory,std::vector<SystemHandleRecord>& entries){
    // 診斷：X64ARM_TRACE_SYSINFO 下分段累計（session 程序編號／遠端批次等待／本地與組裝），每 64 次印一次 [sysinfo16]。
    static const bool phase_trace=std::getenv("X64ARM_TRACE_SYSINFO")!=nullptr;
    struct PhaseStats{std::mutex lock;std::uint64_t calls{},remote_items{};std::array<std::uint64_t,3> ns{};std::uint64_t max_wait{};};
    static PhaseStats phase_stats;
    struct PhaseClock{
        bool on;PhaseStats& stats;std::chrono::steady_clock::time_point mark=std::chrono::steady_clock::now();std::array<std::uint64_t,3> parts{};unsigned next{};std::uint64_t items{};
        void step(){if(!on)return;const auto now=std::chrono::steady_clock::now();if(next<parts.size())parts[next++]=static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::nanoseconds>(now-mark).count());mark=now;}
        ~PhaseClock(){
            if(!on)return;step();const std::lock_guard guard(stats.lock);++stats.calls;stats.remote_items+=items;
            for(unsigned n=0;n<parts.size();++n)stats.ns[n]+=parts[n];stats.max_wait=std::max(stats.max_wait,parts[1]);
            if(stats.calls%64)return;
            std::fprintf(stderr,"[sysinfo16] calls=%llu remote_items=%llu ids_ms=%.1f wait_ms=%.1f local_ms=%.1f max_wait_ms=%.1f\n",static_cast<unsigned long long>(stats.calls),
                         static_cast<unsigned long long>(stats.remote_items),static_cast<double>(stats.ns[0])/1e6,static_cast<double>(stats.ns[1])/1e6,
                         static_cast<double>(stats.ns[2])/1e6,static_cast<double>(stats.max_wait)/1e6);
        }
    } phase_clock{phase_trace,phase_stats};
    // 停駐後重新執行的呼叫：取用送出請求時的程序清單與已到齊的回覆。
    std::shared_ptr<detail::RemoteSnapshotWait> parked;
    if(const auto entry=remote_snapshot_waits_.find(threads_.current);entry!=remote_snapshot_waits_.end()){parked=std::move(entry->second);remote_snapshot_waits_.erase(entry);}
    std::vector<std::uint32_t> ids;
    if(parked && parked->done)ids=std::move(parked->ids);
    else if(parked.reset();const auto error=session_process_ids(ids))return error;
    phase_clock.step();
    std::vector<SystemHandleRecord> captured;
#if !defined(_WIN32)
    // 其他程序的 handle 清單一起送出請求、一起等回覆（各自寫入暫存檔），總耗時是最慢的一個而不是逐一相加。
    RemoteSnapshotRequests requested;if(processes_)requested.exchanges=processes_->exchanges;
    auto& remote=parked?*static_cast<RemoteSnapshotRequests*>(parked->owner.get()):requested;
    if(parked){}
    else if(const auto error=request_remote_snapshots(mapping_session(),ids,process_id(),14,handle_transfers_.get(),runtime_.network.external_io,remote,
                                                 [&]{poll_handle_transfers(memory,true);},[&](std::uint32_t pid){return remote_process_available(pid);}))
        return error;
    phase_clock.items=remote.items.size();
#endif
    phase_clock.step();
    for(std::size_t index=0;index<ids.size();++index){
        const auto pid=ids[index];
        if(pid==process_id()){
            std::vector<SystemHandleRecord> local;if(const auto error=local_system_handles(local))return error;
            captured.insert(captured.end(),local.begin(),local.end());
        }else{
#if !defined(_WIN32)
            if(remote.item_of[index]==SIZE_MAX)continue;
            const auto& record=remote.records[index];const auto& reply=remote.items[remote.item_of[index]];const auto& values=reply.values;
            if(reply.error){
                if(!record || !record->alive() || !remote_process_available(pid))continue;
                return reply.error;
            }
            if(values[0]>32*1024*1024 || values[0]%32)return 13;
            std::vector<std::uint8_t> bytes;
            if(!remote_snapshot_bytes(remote,index,static_cast<std::size_t>(values[0]),bytes))return 13;
            const auto get=[&](std::size_t at,unsigned size){std::uint64_t value=0;for(unsigned n=0;n<size;++n)value|=std::uint64_t{bytes[at+n]}<<(n*8);return value;};
            for(std::size_t at=0;at<bytes.size();at+=32){
                SystemHandleRecord item{get(at,8),get(at+8,8),static_cast<std::uint32_t>(get(at+16,4)),static_cast<std::uint32_t>(get(at+20,4)),static_cast<std::uint16_t>(get(at+24,2)),static_cast<std::uint16_t>(get(at+26,2))};
                if(item.pid!=pid || item.type<2 || item.type>=2+detail::system_object_types.size() || item.object<0x80000010U || item.object>0xffffffe0U || (item.object&15U) || (item.flags&~3U) || get(at+28,4))return 13;
                captured.push_back(item);
            }
#else
            return 50;
#endif
        }
        if(captured.size()>1024*1024)return 8;
    }
    entries=std::move(captured);return 0;
}
std::uint32_t WindowsServices::capture_kernel_modules(GuestMemory& memory,std::vector<KernelModuleRecord>& entries){
    std::vector<std::uint32_t> ids;if(const auto error=session_process_ids(ids))return error;
    std::vector<KernelModuleRecord> captured;std::size_t baseline_count=0;
    {
        // Windows 的核心模組串列固定以核心映像（LoadOrderIndex 0）與 HAL 開頭，接著是開機載入的系統驅動；
        // 使用者模式程式常以只容得下前幾筆的緩衝取得 ntoskrnl。sandbox 沒有真正的核心，以 Windows 10 22H2
        // 的系統映像基線表示：位址在核心位址空間（使用者模式不可存取），每次開機固定；微碼更新模組依虛擬 CPU 廠商。
        const auto vendor=virtual_cpuid(0,0,std::max(1U,runtime_.processor_count));
        const bool amd=vendor[1]==0x68747541U && vendor[3]==0x69746e65U && vendor[2]==0x444d4163U;
        const struct {const char16_t* path;std::uint32_t size;} baseline[]{
            {u"\\SystemRoot\\system32\\ntoskrnl.exe",0x1046000},{u"\\SystemRoot\\system32\\hal.dll",0x6000},
            {amd?u"\\SystemRoot\\system32\\mcupdate_AuthenticAMD.dll":u"\\SystemRoot\\system32\\mcupdate_GenuineIntel.dll",amd?0x37000U:0x2c7000U},
            {u"\\SystemRoot\\System32\\drivers\\CLFS.SYS",0x6a000},{u"\\SystemRoot\\System32\\drivers\\tm.sys",0x27000},
            {u"\\SystemRoot\\system32\\PSHED.dll",0x1a000},{u"\\SystemRoot\\system32\\BOOTVID.dll",0xb000},
            {u"\\SystemRoot\\System32\\drivers\\FLTMGR.SYS",0x6f000},{u"\\SystemRoot\\System32\\drivers\\msrpc.sys",0x62000},
            {u"\\SystemRoot\\System32\\drivers\\ksecdd.sys",0x2b000},{u"\\SystemRoot\\system32\\CI.dll",0xe4000},
            {u"\\SystemRoot\\System32\\drivers\\cng.sys",0xb3000},{u"\\SystemRoot\\System32\\drivers\\Wdf01000.sys",0xd4000},
            {u"\\SystemRoot\\System32\\drivers\\ACPI.sys",0xcc000},{u"\\SystemRoot\\System32\\drivers\\volmgr.sys",0x1b000},
            {u"\\SystemRoot\\System32\\drivers\\mountmgr.sys",0x1c000},{u"\\SystemRoot\\System32\\drivers\\disk.sys",0x1e000},
            {u"\\SystemRoot\\System32\\drivers\\Ntfs.sys",0x2e9000},{u"\\SystemRoot\\System32\\drivers\\NETIO.SYS",0x94000},
            {u"\\SystemRoot\\System32\\drivers\\tcpip.sys",0x2fc000},{u"\\SystemRoot\\System32\\drivers\\dxgkrnl.sys",0x3de000},
            {u"\\SystemRoot\\System32\\win32k.sys",0x93000},{u"\\SystemRoot\\System32\\win32kbase.sys",0x2b4000},
            {u"\\SystemRoot\\System32\\win32kfull.sys",0x3b7000}};
        std::uint64_t base=UINT64_C(0xfffff80462000000);baseline_count=std::size(baseline);
        for(const auto& image:baseline){
            captured.push_back({base,image.size,1,image.path});
            base=(base+image.size+UINT64_C(0xffff))&~UINT64_C(0xffff);
        }
    }
    for(auto pid:ids){
        if(pid==process_id()){
            auto local=local_kernel_modules();captured.insert(captured.end(),local.begin(),local.end());
        }else{
#if !defined(_WIN32)
            const auto record=peer_record(mapping_session(),pid);if(!record || !record->alive())continue;
            // 對方已發布「沒有執行中的核心驅動」就不必送遠端請求：每個請求要等對方的排程迴圈處理，工作階段裡每個程序各一次。
            // 保護層在啟動時反覆列舉核心模組（Forza Horizon 6 啟動早期主執行緒每次停在這裡約 50 ms，程序 CPU 只有 10～20%）。
            if(std::atomic_ref(record->data->kernel_modules_published).load(std::memory_order_acquire) &&
               !std::atomic_ref(record->data->kernel_drivers_active).load(std::memory_order_acquire))continue;
            if(local_plain_service_)throw LocalServiceRefused{}; // 需要對方回覆：由完整路徑處理。
            auto pattern=(std::filesystem::temp_directory_path()/"x64arm-modules-XXXXXX").string();
            std::vector<char> name(pattern.begin(),pattern.end());name.push_back(0);const auto fd=::mkstemp(name.data());if(fd<0)return 8;
            struct Close{int fd;~Close(){::close(fd);}} cleanup{fd};
            (void)::unlink(name.data());(void)::fcntl(fd,F_SETFD,FD_CLOEXEC);
            if(::fchmod(fd,0600) || ::ftruncate(fd,65534))return 8;
            std::array<std::uint64_t,5> values{};std::uint32_t bits{};
            if(const auto error=remote_process_request(memory,pid,record->data->birth,14,13,values,bits,fd)){
                if(!record->alive() || !remote_process_available(pid))continue;
                return error;
            }
            if(values[0]>4*1024*1024)return 13;
            std::vector<std::uint8_t> bytes(static_cast<std::size_t>(values[0]));std::size_t done=0;
            while(done<bytes.size()){
                const auto count=::pread(fd,bytes.data()+done,bytes.size()-done,static_cast<off_t>(done));
                if(count<0 && errno==EINTR)continue;if(count<=0)return 13;done+=static_cast<std::size_t>(count);
            }
            const auto get=[&](std::size_t at,unsigned size){std::uint64_t value=0;for(unsigned n=0;n<size;++n)value|=std::uint64_t{bytes[at+n]}<<(n*8);return value;};
            for(std::size_t at=0;at<bytes.size();){
                if(bytes.size()-at<24)return 13;
                const auto length=get(at+20,4);if(length>65534 || length%2 || length>bytes.size()-at-24)return 13;
                KernelModuleRecord module{get(at,8),get(at+8,8),static_cast<std::uint32_t>(get(at+16,4)),{}};
                if(!module.base || !module.size || module.size>UINT32_MAX)return 13;
                for(std::size_t n=0;n<length;n+=2)module.path.push_back(static_cast<char16_t>(get(at+24+n,2)));
                captured.push_back(std::move(module));at+=24+static_cast<std::size_t>(length);
            }
#else
            return 50;
#endif
        }
        if(captured.size()>65535)return 8;
    }
    // 驅動匯入的內建核心映像（ntoskrnl.exe、hal.dll…）就是基線中的同名模組：併入基線那一筆（位址改為實際映像），不重複列出。
    const auto file_name=[](const std::u16string& path){
        const auto slash=path.find_last_of(u"\\/");auto name=path.substr(slash==path.npos?0:slash+1);
        for(auto& ch:name)if(ch>=u'A' && ch<=u'Z')ch=static_cast<char16_t>(ch-u'A'+u'a');
        return name;};
    std::vector<KernelModuleRecord> merged(captured.begin(),captured.begin()+static_cast<std::ptrdiff_t>(baseline_count));
    std::vector<bool> replaced(baseline_count);
    for(std::size_t n=baseline_count;n<captured.size();++n){
        const auto name=file_name(captured[n].path);std::size_t slot=0;
        while(slot<baseline_count && file_name(merged[slot].path)!=name)++slot;
        if(slot==baseline_count){merged.push_back(std::move(captured[n]));continue;}
        if(!replaced[slot]){replaced[slot]=true;merged[slot].base=captured[n].base;merged[slot].size=captured[n].size;merged[slot].references=0;}
        merged[slot].references+=captured[n].references;
    }
    entries=std::move(merged);return 0;
}
std::uint32_t WindowsServices::capture_process_snapshot(GuestMemory &memory,
                                                        std::vector<ProcessSnapshot::Process> &entries) {
    std::vector<std::uint32_t> ids;
    const auto status = session_process_ids(ids);
    if (status)
        return status;
    std::vector<ProcessSnapshot::Process> captured;
#if !defined(_WIN32)
    // 遠端程序的程序資訊一起請求，再依程序編號順序組合。
    RemoteSnapshotRequests remote;
    if (processes_)
        remote.exchanges = processes_->exchanges;
    if (const auto error = request_remote_snapshots(mapping_session(), ids, process_id(), 8, handle_transfers_.get(),
                                                    runtime_.network.external_io, remote, [&] { poll_handle_transfers(memory, true); },
                                                    [&](std::uint32_t pid) { return remote_process_available(pid); }))
        return error;
#endif
    for (std::size_t index = 0; index < ids.size(); ++index) {
        const auto pid = ids[index];
        ProcessSnapshot::Process entry;
        entry.id = pid;
        if (pid == process_id()) {
            std::array<std::uint64_t, 5> values{};
            std::uint32_t bits{};
            const auto error = local_process_information(0, values, bits, -1);
            if (error)
                return error;
            entry.parent = process_parent_id();
            entry.priority = static_cast<std::uint32_t>(values[3]);
            entry.threads = active_thread_count();
            entry.executable = runtime_.image.path;
            if (entry.executable.empty()) {
                const auto argv = memory.load(GuestAddress{runtime_.wargv_cell}, x86_ ? 32 : 64);
                const auto first = memory.load(GuestAddress{argv}, x86_ ? 32 : 64);
                if (first)
                    entry.executable = read_utf16(memory, GuestAddress{first});
            }
            const auto slash = entry.executable.find_last_of(u"\\/");
            if (slash != entry.executable.npos)
                entry.executable.erase(0, slash + 1);
        } else {
#if !defined(_WIN32)
            if (remote.item_of[index] == SIZE_MAX)
                continue;
            const auto &record = remote.records[index];
            const auto &reply = remote.items[remote.item_of[index]];
            const auto &values = reply.values;
            const auto error = reply.error;
            if (error) {
                if (!record->alive() || !remote_process_available(pid))
                    continue;
                return error;
            }
            if (values[0] < 2 || values[0] > 520 || values[0] % 2 || values[1] > UINT32_MAX || values[2] > UINT32_MAX ||
                values[3] > 31)
                return 13;
            std::vector<std::uint8_t> bytes;
            if (!remote_snapshot_bytes(remote, index, static_cast<std::size_t>(values[0]), bytes))
                return 13;
            if (bytes[bytes.size() - 2] || bytes.back())
                return 13;
            for (std::size_t i = 0; i + 2 < bytes.size(); i += 2)
                entry.executable += static_cast<char16_t>(bytes[i] | (static_cast<unsigned>(bytes[i + 1]) << 8));
            entry.parent = static_cast<std::uint32_t>(values[1]);
            entry.threads = static_cast<std::uint32_t>(values[2]);
            entry.priority = static_cast<std::uint32_t>(values[3]);
#else
            return 50;
#endif
        }
        captured.push_back(std::move(entry));
    }
    entries = std::move(captured);
    return 0;
}
std::uint32_t WindowsServices::process_image_path(GuestMemory &memory, std::uint32_t pid, std::u16string &path, std::uint64_t expected_birth) {
    if (pid == process_id()) {
        path = runtime_.image.path;
        if (path.empty()) {
            const auto argv = memory.load(GuestAddress{runtime_.wargv_cell}, x86_ ? 32 : 64);
            const auto first = memory.load(GuestAddress{argv}, x86_ ? 32 : 64);
            if (first)
                path = read_utf16(memory, GuestAddress{first});
            // 與 GetModuleFileName 相同：命令列名稱沒有磁碟代號時視為 C:\ 下。
            if (!path.empty() && path.find(u':') == path.npos)
                path = u"C:\\" + path;
        }
        return path.empty() ? 1168U : 0U;
    }
#if !defined(_WIN32)
    // 與程序快照相同的遠端資訊請求；選項 6 回傳 \Device\HarddiskVolumeN\… 形式的 NT 路徑。
    std::vector<std::uint32_t> ids;
    if (const auto status = session_process_ids(ids))
        return status;
    if (!std::binary_search(ids.begin(), ids.end(), pid))
        return 1168;
    const auto record = ProcessRecord::open(mapping_session(), pid, false);
    if (!record || !record->alive() || (expected_birth && record->data->birth != expected_birth))
        return 1168;
    auto pattern = (std::filesystem::temp_directory_path() / "x64arm-image-XXXXXX").string();
    std::vector<char> name(pattern.begin(), pattern.end());
    name.push_back(0);
    const auto fd = ::mkstemp(name.data());
    if (fd < 0)
        return 8;
    struct Close {
        int fd;
        ~Close() { ::close(fd); }
    } cleanup{fd};
    (void)::unlink(name.data());
    (void)::fcntl(fd, F_SETFD, FD_CLOEXEC);
    if (::fchmod(fd, 0600) || ::ftruncate(fd, 65534))
        return 8;
    std::array<std::uint64_t, 5> values{};
    std::uint32_t bits{};
    if (const auto error = remote_process_request(memory, pid, record->data->birth, 14, 6, values, bits, fd))
        return record->alive() && remote_process_available(pid) ? error : 1168U;
    if (values[0] < 2 || values[0] > 65534 || values[0] % 2)
        return 13;
    std::vector<std::uint8_t> bytes(static_cast<std::size_t>(values[0]));
    std::size_t done = 0;
    while (done < bytes.size()) {
        const auto count = ::pread(fd, bytes.data() + done, bytes.size() - done, static_cast<off_t>(done));
        if (count < 0 && errno == EINTR)
            continue;
        if (count <= 0)
            return 13;
        done += static_cast<std::size_t>(count);
    }
    std::u16string device;
    for (std::size_t i = 0; i + 1 < bytes.size(); i += 2) {
        const auto c = static_cast<char16_t>(bytes[i] | (static_cast<unsigned>(bytes[i + 1]) << 8));
        if (!c)
            break;
        device += c;
    }
    // NT 裝置名稱換回磁碟代號：比對每個代號的 \Device\HarddiskVolumeN 前綴。
    for (char16_t letter = u'A'; letter <= u'Z'; ++letter) {
        const auto prefix = windows_device_name(letter);
        if (device.size() > prefix.size() && device.compare(0, prefix.size(), prefix) == 0 && device[prefix.size()] == u'\\') {
            path = std::u16string{letter, u':'} + device.substr(prefix.size());
            return 0;
        }
    }
    return 13;
#else
    (void)memory;
    return 50;
#endif
}
namespace {
template <class Runtime>
std::uint32_t process_accounting(const Runtime &runtime, std::uint64_t cycles, std::array<std::uint64_t, 5> &values) {
    const auto cpu = runtime.host_clock ? host_process_cpu_time()
                                        : std::optional<ProcessCpuTime>{ProcessCpuTime{runtime.clock_ticks, 0}};
    if (!cpu)
        return 50;
    const auto kernel_start = runtime.host_clock ? runtime.process_start_kernel : 0,
               user_start = runtime.host_clock ? runtime.process_start_user : 0;
    values = {runtime.process_creation_time, 0, cpu->kernel >= kernel_start ? cpu->kernel - kernel_start : 0,
              cpu->user >= user_start ? cpu->user - user_start : 0, cycles};
    return 0;
}
}
std::uint32_t WindowsServices::local_process_accounting(std::array<std::uint64_t, 5> &values) const {
    // 程序的累計週期數包含已結束的執行緒，須走訪整張表。
    std::uint64_t cycles = 0;
    for (const auto &[id, thread] : threads_.items) {
        (void)id;
        cycles += thread.cycles;
    }
    return process_accounting(runtime_, cycles, values);
}
void WindowsServices::report_process_accounting() {
    publish_process_information();
    std::array<std::uint64_t, 5> values{};
    if (local_process_accounting(values))
        return;
    values[1] = runtime_.system_filetime();
#if !defined(_WIN32)
    if (processes_ && processes_->record) {
        auto &record = *processes_->record;
        SharedEventLock lock(record.descriptor);
        record.data->accounting = values;
        std::atomic_ref(record.data->accounting_valid).store(1, std::memory_order_release);
    }
#endif
    for (unsigned i = 0; i < values.size(); ++i) {
        send_packet(12 + 2 * i, static_cast<std::uint32_t>(values[i]));
        send_packet(13 + 2 * i, static_cast<std::uint32_t>(values[i] >> 32));
    }
}
std::uint32_t WindowsServices::query_process_accounting(GuestMemory &memory, std::uint64_t handle,
                                                        std::array<std::uint64_t, 5> &values, bool cycles) {
    if (current_process_handle(handle))
        return local_process_accounting(values);
#if !defined(_WIN32)
    if (!processes_)
        return 6;
    const auto found = processes_->handles.find(handle);
    if (found == processes_->handles.end() || found->second.thread)
        return 6;
    const auto child = found->second.child;
    const auto record = found->second.record;
    const auto required = cycles ? 0x3ffU : 0xffU;
    // 客體已完成，但宿主仍在寫診斷／釋放資源時，IPC 可能已關閉；以已發布的完整終值查詢。
    const auto final_snapshot = [&] {
        if (record && std::atomic_ref(record->data->accounting_valid).load(std::memory_order_acquire)) {
            SharedEventLock lock(record->descriptor);
            values = record->data->accounting;
            return true;
        }
        if (child && (child->exited || (child->have_result && child->success)) &&
            (child->accounting_parts & required) == required) {
            values = child->accounting;
            return true;
        }
        return false;
    };
    if (child)
        child->poll();
    if (final_snapshot())
        return 0;
    if (child && child->exited)
        return 50;
    // 直接子程序已回報建立時間與起始 CPU 基準：以宿主 proc_pid_rusage 計算，不經 IPC。
    // 對方正在結束或尚未輪詢時不回應 IPC，原本要等滿 5 秒逾時；Steam 切頁時 browser 因此停頓約 5 秒。
    if (!cycles && child && child->host_clock && (child->baseline_parts & 0x3fU) == 0x3fU)
        if (const auto cpu = host_process_cpu_time(static_cast<int>(child->pid))) {
            const auto &base = child->baseline;
            values = {base[2], 0, cpu->kernel >= base[1] ? cpu->kernel - base[1] : 0,
                      cpu->user >= base[0] ? cpu->user - base[0] : 0, 0};
            return 0;
        }
    const auto pid = child ? static_cast<std::uint32_t>(child->pid) : found->second.remote_pid;
    const auto error = remote_process_accounting(memory, pid, values);
    if (child)
        child->poll();
    if (final_snapshot())
        return 0;
    return error;
#else
    (void)memory;
    (void)values;
    (void)cycles;
    return 50;
#endif
}
void WindowsServices::publish_process_information() {
#if !defined(_WIN32)
    if (!processes_ || !processes_->record)
        return;
    std::array<std::uint64_t, 5> values{};
    std::uint32_t bits{};
    if (local_process_information(0, values, bits, -1))
        return;
    auto &record = *processes_->record;
    const std::uint32_t drivers_active = local_kernel_modules().empty() ? 0U : 1U;
    {
        SharedEventLock lock(record.descriptor);
        record.data->information = values;
        record.data->bits = bits;
        record.data->session_number=runtime_.token_objects.at(1).session+1;
        std::atomic_ref(record.data->information_valid).store(1, std::memory_order_release);
        // 先寫狀態再標記已發布：讀取端看到 published 時 active 一定是有效值。
        std::atomic_ref(record.data->kernel_drivers_active).store(drivers_active, std::memory_order_release);
        std::atomic_ref(record.data->kernel_modules_published).store(1, std::memory_order_release);
    }
    // 快照發布頁（process_snapshot_page.hpp）：第一次發布時建立，之後由排程邊界在有變更或定期間隔到時重寫。
    auto &state = *processes_;
    constexpr auto page_size = detail::ProcessSnapshotHeader::page_size;
    if (!state.snapshot_attempted) {
        state.snapshot_attempted = true;
        const auto path = mapping_session() + "/process-snapshot-" + std::to_string(process_id()) + "-" +
                          std::to_string(record.data->birth);
        const int fd = ::open(path.c_str(), O_RDWR | O_CREAT | O_EXCL | O_CLOEXEC | O_NOFOLLOW, 0600);
        if (fd >= 0) {
            void *mapped = ::ftruncate(fd, static_cast<off_t>(page_size)) ? MAP_FAILED
                           : ::mmap(nullptr, page_size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
            if (mapped != MAP_FAILED) {
                auto *page = static_cast<detail::ProcessSnapshotHeader *>(mapped);
                page->birth = record.data->birth;
                page->pid = process_id();
                std::atomic_thread_fence(std::memory_order_release);
                __atomic_store_n(&page->magic, detail::ProcessSnapshotHeader::expected_magic, __ATOMIC_RELEASE);
                state.snapshot_page = page;
                state.snapshot_descriptor = fd;
                state.snapshot_path = path;
            } else {
                ::close(fd);
                (void)::unlink(path.c_str());
            }
        }
    }
    auto *page = state.snapshot_page;
    if (!page)
        return;
    const auto generation = __atomic_load_n(&page->generation, __ATOMIC_ACQUIRE);
    // 名稱與執行緒清單沿用對方處理 kind 14（操作 8／12）時的同一來源與格式。
    auto name = runtime_.image.path;
    if (const auto slash = name.find_last_of(u"\\/"); slash != name.npos)
        name.erase(0, slash + 1);
    name.resize(std::min<std::size_t>(259, name.size()));
    std::vector<std::uint8_t> name_bytes, thread_bytes;
    std::array<std::uint64_t, 5> accounting{};
    std::uint32_t handles = 0, active = 0;
    bool valid = false;
    try {
        name_bytes = utf16_bytes(name);
        const auto threads = local_thread_snapshot();
        thread_bytes.reserve(threads.size() * 12);
        for (const auto &thread : threads)
            for (const auto value : {thread.id, thread.owner, thread.priority})
                for (unsigned shift = 0; shift < 32; shift += 8)
                    thread_bytes.push_back(static_cast<std::uint8_t>(value >> shift));
        // 週期數要走訪建立過的全部執行緒，只在定期間隔重算；因執行緒建立／結束而提前發布時沿用上次的值。
        const auto now = std::chrono::steady_clock::now();
        const bool refresh = now >= state.snapshot_cycles_next;
        if (refresh ? local_process_accounting(accounting) : process_accounting(runtime_, page->accounting[4], accounting))
            accounting = {};
        if (refresh)
            state.snapshot_cycles_next = now + std::chrono::milliseconds(50);
        handles = local_process_handle_count();
        active = active_thread_count();
        valid = name_bytes.size() >= 2 && name_bytes.size() <= 520 &&
                name_bytes.size() + thread_bytes.size() <= page_size - sizeof(detail::ProcessSnapshotHeader);
    } catch (const std::exception &) {
        valid = false;
    }
    const auto sequence = page->sequence;
    __atomic_store_n(&page->sequence, sequence + 1, __ATOMIC_RELAXED);
    std::atomic_thread_fence(std::memory_order_release);
    if (valid) {
        auto *data = reinterpret_cast<std::uint8_t *>(page) + sizeof(detail::ProcessSnapshotHeader);
        page->parent = static_cast<std::uint32_t>(values[4]);
        page->active_threads = active;
        page->base_priority = static_cast<std::uint32_t>(values[3]);
        page->handle_count = handles;
        page->name_bytes = static_cast<std::uint32_t>(name_bytes.size());
        page->thread_bytes = static_cast<std::uint32_t>(thread_bytes.size());
        page->host_clock = runtime_.host_clock ? 1U : 0U;
        page->accounting = accounting;
        page->user_start = runtime_.host_clock ? runtime_.process_start_user : 0;
        page->kernel_start = runtime_.host_clock ? runtime_.process_start_kernel : 0;
        std::memcpy(data, name_bytes.data(), name_bytes.size());
        if (!thread_bytes.empty())
            std::memcpy(data + name_bytes.size(), thread_bytes.data(), thread_bytes.size());
    } else
        page->name_bytes = 0; // 無法完整發布：列舉方改走請求。
    page->published = generation;
    __atomic_store_n(&page->sequence, sequence + 2, __ATOMIC_RELEASE);
    state.snapshot_next = std::chrono::steady_clock::now() + std::chrono::milliseconds(50);
#endif
}
std::uint32_t WindowsServices::collect_pss_process_data(GuestMemory& memory,std::vector<std::uint8_t>& bytes){
    std::array<std::uint64_t,5> basic{},times{};std::uint32_t bits{};
    if(const auto error=local_process_information(0,basic,bits,-1))return error;
    if(const auto error=local_process_accounting(times))return error;
    const auto usage=memory.usage();std::array<std::uint64_t,26> values{};
    values[0]=basic[0];values[1]=basic[1];values[2]=basic[2];values[3]=basic[3];values[4]=process_id();values[5]=basic[4];values[6]=x86_?2U:0U;
    for(unsigned i=0;i<4;++i)values[7+i]=times[i];values[11]=runtime_.process_priority_class;
    values[12]=usage.peak_virtual_size;values[13]=usage.virtual_size;values[15]=usage.peak_committed;values[16]=usage.committed;
    const auto quota=kernel_pool_quota();
    std::copy(quota.begin(),quota.end(),values.begin()+17);
    values[21]=usage.private_commit;values[22]=usage.peak_private_commit;values[23]=usage.private_commit;values[25]=bits;
    bytes.resize(values.size()*8);
    for(unsigned i=0;i<values.size();++i)for(unsigned b=0;b<8;++b)bytes[i*8+b]=static_cast<std::uint8_t>(values[i]>>(b*8));
    const auto path=utf16_bytes(runtime_.image.path.substr(0,259));bytes.insert(bytes.end(),path.begin(),path.end());return 0;
}
std::uint32_t WindowsServices::process_memory_target(GuestMemory &memory, std::uint64_t handle, std::uint32_t needed,
                                                     std::uint32_t &pid, std::uint64_t &birth) {
    if (current_process_handle(handle, needed)) {
        pid = process_id();
        birth = process_identity_birth();
        return 0;
    }
    if (current_process_handle(handle))
        return 5;
#if !defined(_WIN32)
    if (!processes_)
        return 6;
    const auto found = processes_->handles.find(handle);
    if (found == processes_->handles.end() || found->second.thread)
        return 6;
    const auto target = found->second;
    if ((target.access & needed) != needed)
        return 5;
    if (!runtime_.network.external_io)
        throw HostCallFault("比較模式不允許操作跨程序位址空間");
    if (target.exited || (target.debug_life && target.debug_life->exited))
        return 87;
    if (target.child) {
        target.child->poll();
        if (target.child->exited)
            return 87;
    }
    if (!target.record || !target.record->alive())
        return 87;
    pid = target.record->data->pid;
    birth = target.record->data->birth;
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    while (!remote_process_available(pid)) {
        if (!target.record->alive())
            return 87;
        if (std::chrono::steady_clock::now() >= deadline)
            return 121;
        poll_handle_transfers(memory, true);
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    return 0;
#else
    (void)memory;
    (void)handle;
    (void)needed;
    (void)pid;
    (void)birth;
    return 50;
#endif
}
std::uint32_t WindowsServices::query_process_debug_state(GuestMemory& memory,std::uint64_t handle,bool& present) {
    if(process_object_type(handle)!=u"Process")return 6;
    const auto pid=process_handle_pid(handle,0x400U);if(!pid)return 5;
    process_debugger::Result debug;
    if (pid == process_id())
        debug = debugger_attached()
                    ? process_debugger::Result{0, true, 0, false}
                    : process_debugger::self(memory, peb_base_, runtime_.network.external_io);
    else {
        if (!runtime_.network.external_io)
            throw HostCallFault("比較模式不查詢外部程序的偵錯狀態");
#if !defined(_WIN32)
        const auto found = processes_->handles.find(handle);
        auto &object = found->second;
        if (object.exited || (object.child && object.child->exited) ||
            (object.debug_life && object.debug_life->exited))
            debug = {0, false, object.identity, true};
        else {
            debug = process_debugger::query(pid);
            // handle 保有原程序身分；死亡／PID 重用不會變成另一個程序的旗標。
            if (debug.error == 87 || (!debug.error && object.identity && debug.identity != object.identity))
                debug = {0, false, object.identity, true};
            std::error_code endpoint_error;
            const bool guest_endpoint =
                debug_memory_ && std::filesystem::exists(std::filesystem::path(mapping_session()) /
                                                             ("debug-" + std::to_string(pid)),
                                                         endpoint_error);
            // P_TRACED 已是肯定答案；原生 debugger 可能停止整個 host，不能等待它服務 IPC。
            if (!debug.error && !debug.exited && !debug.present && guest_endpoint) {
                std::vector<std::uint8_t> reply;
                debug.error = transfer_debug_memory(memory, pid, object.identity, 8, 0, 0, reply);
                if (!debug.error) {
                    if (reply.size() != 8 || reply[0] > 1 ||
                        std::any_of(reply.begin() + 1, reply.end(), [](auto byte) { return byte != 0; }))
                        debug.error = 13;
                    else
                        debug.present = reply[0] != 0;
                }
            }
        }
        if (debug.exited)
            object.exited = true;
#else
        debug = process_debugger::query(pid);
#endif
    }
    if(debug.error)return debug.error;
    present=debug.present;return 0;
}

std::uint32_t WindowsServices::process_basic_information(GuestMemory &memory, std::uint64_t handle,
                                                         std::array<std::uint64_t, 5> &values, std::uint32_t &pid,
                                                         std::uint32_t &bits) {
    if (current_process_handle(handle, 0x400) || current_process_handle(handle, 0x1000)) {
        pid = process_id();
        return local_process_information(0, values, bits, -1);
    }
    if (current_process_handle(handle))
        return 5;
#if !defined(_WIN32)
    if (!processes_)
        return 6;
    const auto found = processes_->handles.find(handle);
    if (found == processes_->handles.end() || found->second.thread)
        return 6;
    const auto target = found->second;
    if (!(target.access & 0x1400U))
        return 5;
    if (!target.record)
        return 6;
    if (target.child)
        target.child->poll();
    pid = target.record->data->pid;
    if (target.record->exited()) {
        SharedEventLock lock(target.record->descriptor);
        if (!std::atomic_ref(target.record->data->information_valid).load(std::memory_order_acquire))
            return 50;
        values = target.record->data->information;
        values[0] = target.record->data->code;
        bits = target.record->data->bits;
        return 0;
    }
    std::uint32_t endpoint_pid{};
    std::uint64_t birth{};
    auto error = process_memory_target(memory, handle, target.access & 0x400U ? 0x400U : 0x1000U, endpoint_pid, birth);
    return error ? error : remote_process_request(memory, pid, birth, 14, 0, values, bits);
#else
    (void)memory;
    (void)handle;
    (void)values;
    (void)pid;
    (void)bits;
    return 50;
#endif
}
std::optional<std::uint32_t> WindowsServices::process_thread_target(GuestMemory &memory, std::uint64_t handle,
                                                                    std::uint32_t needed, std::uint32_t &pid,
                                                                    std::uint64_t *birth) {
#if !defined(_WIN32)
    if (!processes_)
        return {};
    const auto found = processes_->handles.find(handle);
    if (found == processes_->handles.end() || !found->second.thread)
        return {};
    if ((found->second.access & needed) != needed)
        return 5;
    // 等待 IPC 時可能接收關閉／回滾請求；本次操作持有自己的物件引用。
    const auto target = found->second;
    const auto child = target.child;
    if (child) {
        child->poll();
        if (child->exited)
            return 87;
    }
    if (!target.record || !target.record->alive())
        return 87;
    pid = target.record->data->pid;
    if (birth)
        *birth = target.record->data->birth;
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    while (!remote_process_available(pid)) {
        if (child) {
            child->poll();
            if (child->exited)
                return 87;
        }
        if (!target.record->alive())
            return 87;
        if (std::chrono::steady_clock::now() >= deadline)
            return 121;
        poll_handle_transfers(memory, true);
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    return 0;
#else
    (void)memory;
    (void)handle;
    (void)needed;
    (void)pid;
    (void)birth;
    return {};
#endif
}
std::uint64_t WindowsServices::process_identity_birth() const {
#if !defined(_WIN32)
    return processes_ && processes_->record ? processes_->record->data->birth : 0;
#else
    return 0;
#endif
}
std::optional<std::uint32_t> WindowsServices::process_token_target(GuestMemory &memory, std::uint64_t handle,
                                                                   std::uint32_t operation, std::uint32_t &pid,
                                                                   std::uint64_t &birth) {
#if !defined(_WIN32)
    if (!processes_)
        return {};
    const auto found = processes_->handles.find(handle);
    if (found == processes_->handles.end())
        return {};
    const auto target = found->second;
    if (operation == 1) {
        if (target.thread)
            return 6;
        if (current_process_handle(handle))
            return {};
        if (!(target.access & 0x1400U))
            return 5;
    } else {
        if (!target.thread)
            return 6;
        if (!(target.access & (operation == 0 ? 0x80U : 0x840U)))
            return 5;
    }
    if (target.child) {
        target.child->poll();
        if (target.child->exited)
            return 87;
    }
    if (!target.record || !target.record->alive())
        return 87;
    pid = target.record->data->pid;
    birth = target.record->data->birth;
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    while (!remote_process_available(pid)) {
        if (!target.record->alive())
            return 87;
        if (std::chrono::steady_clock::now() >= deadline)
            return 121;
        poll_handle_transfers(memory, true);
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    return 0;
#else
    (void)memory;
    (void)handle;
    (void)operation;
    (void)pid;
    (void)birth;
    return {};
#endif
}
std::optional<std::uint32_t> WindowsServices::process_thread_control(GuestMemory &memory, std::uint64_t handle,
                                                                     std::uint32_t operation, std::uint32_t &value) {
    std::uint32_t pid{};
    const auto target = process_thread_target(memory, handle, 2U, pid);
    if (!target || *target)
        return target;
    return remote_process_thread_control(memory, pid, operation, value);
}
std::optional<std::uint32_t> WindowsServices::process_thread_context(GuestMemory &memory, std::uint64_t handle,
                                                                     std::uint64_t address, bool setting) {
    std::uint32_t pid{};
    const auto target = process_thread_target(memory, handle, setting ? 16U : 8U, pid);
    if (!target || *target)
        return target;
    if (address % (x86_ ? 4U : 16U))
        return 87;
    try {
        const auto size = x86_ ? 716U : 1232U;
        std::vector<std::uint8_t> bytes(size);
        memory.read(GuestAddress{address}, bytes);
        if (!setting)
            memory.check(GuestAddress{address}, size, Access::Write);
        const auto error = remote_thread_context(memory, pid, bytes, setting);
        if (!error && !setting)
            memory.write(GuestAddress{address}, bytes);
        return error;
    } catch (const MemoryFault &) {
        return 998;
    } catch (const std::bad_alloc &) {
        return 8;
    }
}
std::uint32_t WindowsServices::local_process_thread_control(std::uint32_t operation, std::uint32_t &value) {
    const auto found = threads_.items.find(1);
    if (found == threads_.items.end())
        return 6;
    auto &thread = found->second;
    if (thread.status == ThreadStatus::Exited)
        return 87;
    if (operation != 2 && operation != 3)
        return 87;
    if (operation == 2 && thread.suspended >= 127)
        return 87;
    value = thread.suspended;
    if (operation == 2) {
        ++thread.suspended;
        if (threads_.current == 1)
            threads_.yield = true;
    } else if (thread.suspended)
        --thread.suspended;
    notify_concurrency_changed();
    return 0;
}
std::uint32_t WindowsServices::local_process_handle_count() const {
    std::vector<std::uint64_t> additional;append_kernel_device_handles(additional);append_transaction_handles(additional);
    std::size_t count = power_requests_.size() + files_.size() + job_handle_count() + mapping_handle_count() +
                        runtime_.object_directories.size() + additional.size() +
                        runtime_.wait_objects.size() + runtime_.completion_ports.size() + wait_completion_handles_.size() + debug_object_handles_.size() + reserve_object_handles_.size() +
                        runtime_.process_thread_handles.size() + runtime_.token_handles.size() +
                        runtime_.process_snapshots.size() + runtime_.network.sockets.size() +
                        runtime_.registry.handles.size() + runtime_.directory_searches.size();
    for (const auto open : standard_open_)
        count += open ? 1 : 0;
    // CRT 尚未物化成 Win32 handle 的 descriptor 仍代表一個開啟項目；已物化者由 files_ 計數。
    for (const auto &[pointer, file] : runtime_.streams) {
        (void)pointer;
        if (!file.standard_handle && !file.os_handle)
            ++count;
    }
#if !defined(_WIN32)
    if (processes_)
        count += processes_->handles.size();
#endif
    return static_cast<std::uint32_t>(std::min<std::size_t>(count-wait_completion_targets_.size(), UINT32_MAX));
}
// wait_objects 為 false 時不含等待物件表的 handle（同時也在其他表的仍列出）。
std::vector<std::uint64_t> WindowsServices::local_process_handles(bool wait_objects) const {
    std::vector<std::uint64_t> result;
    const auto append = [&](const auto &entries) {
        for (const auto &[handle, item] : entries) {
            (void)item;
            result.push_back(handle);
        }
    };
    append(power_requests_);
    append(files_);
    append_kernel_device_handles(result);
    append_transaction_handles(result);
    append_job_handles(result);
    append_mapping_handles(result);
    if (wait_objects)
        append(runtime_.wait_objects);
    append(runtime_.object_directories);
    append(runtime_.completion_ports);
    append(wait_completion_handles_);
    append(debug_object_handles_);
    append(reserve_object_handles_);
    append(runtime_.process_thread_handles);
    append(runtime_.token_handles);
    append(runtime_.process_snapshots);
    append(runtime_.network.sockets);
    append(runtime_.registry.handles);
    append(runtime_.directory_searches);
    for (unsigned n = 0; n < 3; ++n)
        if (standard_open_[n])
            result.push_back(0x100 + n);
#if !defined(_WIN32)
    if (processes_)
        append(processes_->handles);
#endif
    std::sort(result.begin(), result.end());
    result.erase(std::unique(result.begin(), result.end()), result.end());
    std::erase_if(result,[&](auto handle){return wait_completion_targets_.contains(handle);});
    return result;
}
std::uint32_t WindowsServices::process_id() const noexcept { return processes_ ? processes_->identity : 1; }
std::string WindowsServices::process_diagnostics() const {
    std::string result;
#if !defined(_WIN32)
    if (processes_)
        for (const auto &child : processes_->children) {
            result += "child_process=" + std::to_string(child->pid) + " exited=" + (child->exited ? "1" : "0") +
                      " terminated=" + (child->terminated ? "1" : "0") +
                      " exit_code=" + std::to_string(child->exit_code);
            std::string details;
            if (child->exited && !child->terminated) {
                std::ifstream input(child->diagnostics, std::ios::binary);
                std::string line;
                char character{};
                bool oversized = false;
                for (std::size_t scanned = 0; scanned < 1024U * 1024U && input.get(character); ++scanned) {
                    if (character == '\n') {
                        if (!oversized && line.starts_with("gpu_memory_limit_bytes=")) {
                            result += ' ';
                            result += line;
                        } else if (!oversized && (line.starts_with("reason=") || line.starts_with("RAX=") ||
                                                  line.starts_with("診斷：") || line.starts_with("fault_address=") ||
                                                  line.starts_with("bytes=") || line.starts_with("instruction=") ||
                                                  line.starts_with("exit_code="))) {
                            details += "child_diagnostic=" + std::to_string(child->pid) + " " + line + '\n';
                        }
                        line.clear();
                        oversized = false;
                    } else if (line.size() < 1024)
                        line.push_back(character);
                    else
                        oversized = true;
                }
            }
            result += '\n';
            result += details;
        }
#endif
    return result;
}
void WindowsServices::import_process_handles(const std::string &encoded) {
#if !defined(_WIN32)
    // 父程序傳來的清單不會觸發下列大小與描述符檢查，所以不另設項目上限：第 N 項放在描述符 199+N，
    // create_guest_process 在描述符達到 OPEN_MAX 時不啟動子程序，最多 10040 項、每項最多 76 位元組，約 745 KiB。
    if (encoded.size() > 1024 * 1024)
        throw HostCallFault("繼承清單過大");
    std::istringstream stream(encoded);
    std::string row;
    while (std::getline(stream, row, ';')) {
        std::replace(row.begin(), row.end(), ',', ' ');
        std::istringstream entry(row);
        InheritedHandle item;
        std::string extra;
        if (!(entry >> item.handle >> item.type >> item.access >> item.flags >> item.mode >> item.pipe_mode >>
              item.auxiliary >> item.descriptor) ||
            (entry >> extra) ||
            (item.type == 8 ? (item.handle < 0x100 || item.handle > 0x102) : item.handle < 0x1000) ||
            item.handle > 0x7fffffff || item.descriptor < 200 || item.descriptor > 65535 || (item.flags & ~3U) ||
            files_.contains(item.handle) || mapping_handle(item.handle) ||
            runtime_.wait_objects.contains(item.handle) || runtime_.object_directories.contains(item.handle) || !process_object_type(item.handle).empty())
            throw HostCallFault("繼承清單內容無效");
        if (item.type == 1) {
            auto opened =
                NamedPipe::inherit(mapping_session(), item.descriptor, item.auxiliary, (item.mode & 0x80000000U) != 0);
            if (opened.error)
                throw HostCallFault("無法匯入繼承管道：" + std::to_string(opened.error));
            FileHandle file;
            file.bytes = std::make_shared<const std::vector<std::uint8_t>>();
            file.pipe = std::move(opened.pipe);
            file.access = item.access;
            file.mode = item.mode & 0x7fffffffU;
            file.pipe_mode = item.pipe_mode;
            file.object = item.handle;
            files_.emplace(item.handle, std::move(file));
            runtime_.win_file_positions[item.handle] = 0;
        } else if (item.type == 2)
            import_mapping_handle(item);
        else if (item.type == 4)
            import_job_handle(item);
        else if (item.type == 3 || item.type == 5 || item.type == 6 || item.type == 7 || item.type == 8 ||
                 item.type == 9 || item.type == 10 || item.type == 11) {
            import_transfer_handle(item);
            continue;
        } else
            throw HostCallFault("未知的繼承物件種類");
        runtime_.handle_flags[item.handle] = item.flags;
        runtime_.next_wait_handle = std::max(runtime_.next_wait_handle, (item.handle + 4) & ~UINT64_C(3));
    }
    send_packet(4, 0);
#else
    (void)encoded;
    throw HostCallFault("此平台不支援繼承 handle");
#endif
}
void WindowsServices::set_process_directory(GuestMemory& memory,std::u16string directory) {
    if (change_current_directory(memory,std::move(directory)))
        throw std::invalid_argument("客體子程序工作目錄無效");
}
std::uint32_t WindowsServices::kernel_pseudo_access(bool thread) const {
    // Vista 之後的自身 pseudo handle 是既有完整能力；重新 Open 才依物件 DACL 授權。
    return thread ? threads_.items.at(threads_.current).pseudo_access : 0x1fffffU;
}
bool WindowsServices::current_process_handle(std::uint64_t handle, std::uint32_t access) const {
    if (handle == (x86_ ? UINT32_MAX : UINT64_MAX)) {
        if (!access)
            return true;
        return (kernel_pseudo_access(false) & access) == access;
    }
#if !defined(_WIN32)
    if (processes_) {
        const auto found = processes_->handles.find(handle);
        return found != processes_->handles.end() && !found->second.thread && !found->second.child &&
               !found->second.remote_pid && (found->second.access & access) == access;
    }
#else
    (void)access;
#endif
    return false;
}
std::uint32_t WindowsServices::process_handle_pid(std::uint64_t handle, std::uint32_t rights) const {
    if (current_process_handle(handle, rights))
        return process_id();
#if !defined(_WIN32)
    if (processes_) {
        const auto found = processes_->handles.find(handle);
        if (found != processes_->handles.end() && !found->second.thread && (found->second.access & rights) == rights)
            return found->second.child ? static_cast<std::uint32_t>(found->second.child->pid)
                                       : found->second.remote_pid;
    }
#endif
    return 0;
}
std::uint32_t WindowsServices::remote_thread_process_identity(std::uint64_t handle,std::uint32_t rights,std::uint32_t& pid,std::uint64_t& birth){
#if !defined(_WIN32)
    if(!runtime_.network.external_io || !processes_)return 50;
    const auto found=processes_->handles.find(handle);
    if(found==processes_->handles.end() || found->second.thread)return 6;
    auto& object=found->second;if((object.access&rights)!=rights)return 5;
    if(object.child)object.child->poll();
    if(object.exited || (object.child && object.child->exited) || !object.record || !object.record->alive())return 87;
    pid=object.record->data->pid;birth=object.record->data->birth;
    return pid && birth && pid!=process_id()?0U:87U;
#else
    (void)handle;(void)rights;(void)pid;(void)birth;return 50;
#endif
}
std::uint64_t WindowsServices::import_created_thread(std::uint32_t pid,std::uint64_t birth,std::uint32_t tid,std::uint32_t identifier,std::uint32_t access,bool inherit){
#if !defined(_WIN32)
    if(!processes_)return 0;
    auto record=ProcessRecord::open(mapping_session(),pid,false,tid);
    if(!record || !record->data->object_kind || record->data->birth!=birth || record->thread_identifier()!=identifier)return 0;
    const auto handle=runtime_.allocate_wait_handle();
    Handle object{{},true,access,pid,std::move(record),birth};object.remote_tid=tid;
    object.parent_record=ProcessRecord::open(mapping_session(),pid,false);
    try{processes_->handles.emplace(handle,std::move(object));if(inherit)runtime_.handle_flags[handle]=1;}
    catch(...){processes_->handles.erase(handle);runtime_.handle_flags.erase(handle);throw;}
    return handle;
#else
    (void)pid;(void)birth;(void)tid;(void)identifier;(void)access;(void)inherit;return 0;
#endif
}
void WindowsServices::configure_process_io() {
#if defined(__APPLE__)
    if (io_publisher_)
        return;
    const auto birth = process_debugger::query(host_process_id());
    if (birth.error || !birth.identity)
        throw HostCallFault("無法識別程序 I/O 計數的原生出生身分");
    io_publisher_ =
        std::make_shared<process_io::Publisher>(mapping_session(), process_id(), birth.identity, runtime_.io_counters);
#endif
}
std::uint32_t WindowsServices::query_process_io(std::uint64_t handle, process_io::Counters &counters) {
    if (process_object_type(handle) != u"Process")
        return 6;
    auto pid = process_handle_pid(handle, 0x400);
    if (!pid)
        pid = process_handle_pid(handle, 0x1000);
    if (!pid)
        return 5;
    if (pid == process_id()) {
        counters = runtime_.io_counters;
        return 0;
    }
    if (!runtime_.network.external_io)
        throw HostCallFault("比較模式不允許查詢跨程序 I/O 計數");
#if defined(__APPLE__)
    auto &object = processes_->handles.at(handle);
    if (!object.identity) {
        const auto birth = process_debugger::query(pid);
        if (birth.error)
            return birth.error;
        if (!birth.identity)
            return 31;
        object.identity = birth.identity;
    }
    // 檔名與內容均繫結出生身分；程序退出後仍保留最後已完成的 I/O。
    return process_io::Publisher::read(mapping_session(), pid, object.identity, counters);
#else
    return 50;
#endif
}
std::uint32_t WindowsServices::process_thread_target(std::uint64_t handle, std::uint32_t &pid, std::uint32_t &rights,
                                                     std::uint64_t *birth, std::uint32_t *tid) {
#if !defined(_WIN32)
    if (!processes_)
        return 6;
    const auto found = processes_->handles.find(handle);
    if (found == processes_->handles.end() || !found->second.thread)
        return 6;
    if (!runtime_.network.external_io)
        throw HostCallFault("比較模式不允許查詢跨程序執行緒");
    auto &object = found->second;
    resolve_thread_record(object,mapping_session());
    rights = object.access;
    if (tid)
        *tid = object.remote_tid ? object.remote_tid : 1;
    if ((object.debug_life && object.debug_life->exited) || (object.record && object.record->data->object_kind && object.record->exited()))
        return 87;
    pid = object.child ? static_cast<std::uint32_t>(object.child->pid) : object.remote_pid;
    if (!pid || object.exited)
        return 87;
    const auto current = process_debugger::query(pid);
    if (current.error || current.exited || (object.identity && current.identity != object.identity)) {
        object.exited = true;
        return 87;
    }
    if (!current.identity)
        return 31;
    object.identity = current.identity;
    if (birth)
        *birth = object.identity;
    return 0;
#else
    (void)handle;
    (void)pid;
    (void)rights;
    (void)birth;
    (void)tid;
    return 6;
#endif
}
std::uint32_t WindowsServices::process_remote_target(std::uint64_t handle, std::uint32_t rights, std::uint32_t &pid,
                                                     std::uint64_t &birth) {
#if !defined(_WIN32)
    if (!processes_)
        return 6;
    const auto found = processes_->handles.find(handle);
    if (found == processes_->handles.end() || found->second.thread)
        return 6;
    auto &object = found->second;
    if ((object.access & rights) != rights)
        return 5;
    if (!runtime_.network.external_io)
        throw HostCallFault("比較模式不允許操作跨程序位址空間");
    pid = object.child ? static_cast<std::uint32_t>(object.child->pid) : object.remote_pid;
    if (!object.identity && object.record)
        object.identity = process_debugger::query(pid).identity;
    if (!pid || object.exited || !object.identity || (object.debug_life && object.debug_life->exited))
        return 87;
    const auto current = process_debugger::query(pid);
    if (current.error || current.exited || current.identity != object.identity) {
        object.exited = true;
        return 87;
    }
    birth = object.identity;
    return 0;
#else
    (void)handle;
    (void)rights;
    (void)pid;
    (void)birth;
    return 50;
#endif
}
std::uint64_t WindowsServices::open_process_thread(GuestMemory &memory, std::uint32_t identifier, std::uint32_t rights,
                                                   bool inherit) {
#if !defined(_WIN32)
    if (!runtime_.network.external_io)
        throw HostCallFault("比較模式不允許開啟跨程序執行緒");
    const auto fail = [&](std::uint32_t error) {
        last_error_ = error;
        return UINT64_C(0);
    };
    auto record=ProcessRecord::find_thread(mapping_session(),identifier);
    const auto pid=record?record->data->pid:identifier;
    const auto tid=record?record->data->thread_id:1U;
    if (!identifier || (!record && identifier>=0x80000000U) || !remote_process_available(pid))
        return fail(87);
    if (processes_ && processes_->handles.size() >= 1024)
        return fail(8);
    const auto birth = process_debugger::query(pid);
    if (birth.error || birth.exited || !birth.identity)
        return fail(87);
    std::uint32_t value = 0;
    std::vector<std::uint8_t> context;
    if(!record || !record->exited())if (const auto error = transfer_thread_control(memory, pid, 0, ExecutionMode::X86, 0, value, context,birth.identity,tid))return fail(error);
    const auto current = process_debugger::query(pid);
    if (current.error || current.exited || current.identity != birth.identity)
        return fail(87);
    if (!processes_)
        processes_ = std::make_shared<ProcessState>();
    if(!record)record=ProcessRecord::open(mapping_session(),pid,false);
    auto granted = rights;
    if (record) {
        SharedEventLock lock(record->descriptor);
        granted = kernel_security_access(shared_object_security(record->descriptor, true), rights, true);
    }
    const auto handle = runtime_.allocate_wait_handle();
    Handle object{{},true,granted,pid,std::move(record),birth.identity,false,tid};object.parent_record=ProcessRecord::open(mapping_session(),pid,false);
    processes_->handles.emplace(handle,std::move(object));
    runtime_.handle_flags[handle] = inherit ? 1U : 0U;
    return handle;
#else
    (void)memory;
    (void)identifier;
    (void)rights;
    (void)inherit;
    last_error_ = 50;
    return 0;
#endif
}
std::uint64_t WindowsServices::make_debug_handle(std::uint32_t pid, std::uint64_t birth, std::uint32_t tid) {
#if !defined(_WIN32)
    if (!processes_)
        processes_ = std::make_shared<ProcessState>();
    if (processes_->handles.size() >= 1024) {
        last_error_ = 8;
        return 0;
    }
    const auto identity = process_debugger::query(pid);
    if (identity.error || identity.exited || !birth || birth != identity.identity) {
        last_error_ = 87;
        return 0;
    }
    Handle object;
    object.thread = tid != 0;
    object.remote_pid = pid;
    object.remote_tid = tid;
    object.identity = birth;
    object.record = ProcessRecord::open(mapping_session(), pid, false,tid);
    if(tid)object.parent_record=ProcessRecord::open(mapping_session(),pid,false);
    if(!object.record)object.record=ProcessRecord::open(mapping_session(),pid,false);
    object.access = tid ? 0x10005aU : 0x1fffffU;
    object.debug_life = std::make_shared<DebugHandleLife>();
    const auto handle = runtime_.allocate_wait_handle();
    processes_->handles.emplace(handle, std::move(object));
    return handle;
#else
    (void)pid;
    (void)birth;
    (void)tid;
    last_error_ = 50;
    return 0;
#endif
}
void WindowsServices::finish_debug_handles(std::uint32_t pid, std::uint64_t birth, std::uint32_t tid,
                                           std::uint32_t code) {
#if !defined(_WIN32)
    if (processes_)
        for (auto &[handle, object] : processes_->handles) {
            (void)handle;
            if (object.remote_pid == pid && object.identity == birth && object.debug_life &&
                (!tid || object.remote_tid == tid)) {
                object.debug_life->exited = true;
                object.debug_life->code = code;
                // 已確認的 guest 偵錯退出事件也提交到共用生命週期，複製／繼承的 handle 讀取同一退出碼。
                if(object.record && (!tid || object.record->data->object_kind))object.record->finish(code);
            }
        }
#else
    (void)pid;
    (void)birth;
    (void)tid;
    (void)code;
#endif
}
std::optional<WindowsServices::ObjectMetadata> WindowsServices::process_object_metadata(std::uint64_t handle) const {
    const auto type = process_object_type(handle);
    if (type.empty())
        return {};
    ObjectMetadata out;
    out.access = 0x1fffffU;
    out.identity = type==u"Thread"?(std::uint64_t{process_id()}<<32)|1U:process_id();
    out.system_key=detail::object_key(detail::system_object_type_index(type),'p',{process_id(),process_identity_birth(),type==u"Thread"?1U:0U});
#if !defined(_WIN32)
    const auto identity = [&](const auto &item) {
        const auto pid=item.child        ? static_cast<std::uint64_t>(item.child->pid)
               : item.remote_pid ? static_cast<std::uint64_t>(item.remote_pid)
                                 : static_cast<std::uint64_t>(process_id());
        return item.thread?(pid<<32)|(item.remote_tid?item.remote_tid:1U):pid;
    };
    if (processes_) {
        const auto found = processes_->handles.find(handle);
        if (found != processes_->handles.end()) {
            out.access = found->second.access;
            out.identity = identity(found->second);
            if(const auto& record=found->second.record;record)
                out.system_key=detail::object_key(detail::system_object_type_index(type),'p',{record->data->pid,record->data->birth,found->second.thread?record->data->thread_id:0U});
        }
        if (!detail::object_metadata_counts_skipped)
            for (const auto &[h, item] : processes_->handles) {
                (void)h;
                if (item.thread == (type == u"Thread") && identity(item) == out.identity)
                    ++out.handles;
            }
    }
#endif
    out.pointers = out.handles + 1;
    return out;
}
std::u16string_view WindowsServices::process_object_type(std::uint64_t handle) const {
    if (handle == (x86_ ? UINT32_MAX : UINT64_MAX))
        return u"Process";
#if !defined(_WIN32)
    if (processes_) {
        const auto found = processes_->handles.find(handle);
        if (found != processes_->handles.end())
            return found->second.thread ? u"Thread" : u"Process";
    }
#endif
    return {};
}
std::uint64_t WindowsServices::retain_wait_completion_process(std::uint64_t handle) {
#if !defined(_WIN32)
    if(!processes_)return 0;const auto at=processes_->handles.find(handle);if(at==processes_->handles.end())return 0;
    const auto copy=runtime_.allocate_wait_handle();processes_->handles.emplace(copy,at->second);return copy;
#else
    (void)handle;return 0;
#endif
}
void WindowsServices::release_crt_pipe_child(std::uint64_t stream){
    if(!processes_)return;
    const auto found=processes_->crt_pipes.find(stream);
    if(found==processes_->crt_pipes.end())return;
    const auto child=found->second;
    processes_->crt_pipes.erase(found);
    (void)close_process(child);
    runtime_.handle_flags.erase(child);
}

bool WindowsServices::close_process(std::uint64_t handle) {
#if !defined(_WIN32)
    return processes_ && processes_->handles.erase(handle);
#else
    (void)handle;
    return false;
#endif
}
bool WindowsServices::plain_process_handle(std::uint64_t handle) const {
#if !defined(_WIN32)
    if(!processes_)return false;
    const auto found=processes_->handles.find(handle);
    return found!=processes_->handles.end() && !found->second.thread && !found->second.child && !found->second.debug_life;
#else
    (void)handle;
    return false;
#endif
}
std::optional<bool> WindowsServices::process_signaled(std::uint64_t handle, bool input_idle) {
    if(current_process_handle(handle))return false;
#if !defined(_WIN32)
    if (!processes_)
        return {};
    const auto found = processes_->handles.find(handle);
    if (found == processes_->handles.end())
        return {};
    resolve_thread_record(found->second,mapping_session());
    if(found->second.thread && found->second.record && found->second.record->data->object_kind)
        return found->second.record->exited() || !found->second.record->alive();
    if (found->second.debug_life && found->second.debug_life->exited)
        return true;
    if (found->second.remote_pid) {
        const auto &record = found->second.record;
        return record ? (record->exited() || !record->alive() ||
                         (input_idle && std::atomic_ref(record->data->idle).load(std::memory_order_acquire)))
                      : !remote_process_available(found->second.remote_pid);
    }
    if (!found->second.child)
        return false;
    found->second.child->poll();
    return found->second.child->exited || (input_idle && found->second.child->idle);
#else
    (void)handle;
    (void)input_idle;
    return {};
#endif
}
std::vector<int> WindowsServices::child_pipe_descriptors() const {
    std::vector<int> result;
#if !defined(_WIN32)
    if (processes_)
        for (const auto &child : processes_->children)
            if (!child->exited && child->pipe >= 0)
                result.push_back(child->pipe);
#endif
    return result;
}
void WindowsServices::drain_child_pipes() {
#if !defined(_WIN32)
    // 子程序回報原本只在全部客體都等待時讀取；有可執行客體時管線保持可讀，監看執行緒每次
    // 恢復都會立即再通知整個 session 的共用喚醒，所有程序的排程器因此持續空轉。
    if (processes_)
        for (auto &child : processes_->children)
            child->poll();
#endif
}
bool WindowsServices::processes_waiting() {
#if !defined(_WIN32)
    if (!processes_)
        return false;
    bool pending = false;
    for(auto it=processes_->crt_waits.begin();it!=processes_->crt_waits.end();){
        const auto owner=threads_.items.find(it->first);
        if(owner==threads_.items.end() || owner->second.status==ThreadStatus::Exited){
            if(!it->second.cwait){(void)close_process(it->second.handle);runtime_.handle_flags.erase(it->second.handle);}
            it=processes_->crt_waits.erase(it);
        }else ++it;
    }
    // 管線仍開啟且由監看執行緒等待的子程序不需輪詢；EOF 後到 wait4 回收的短暫空窗仍以輪詢補上。
    const bool watched=handle_transfers_ && !handle_transfer_polling();
    for (auto &child : processes_->children) {
        child->poll();
        pending |= !child->exited && !(watched && child->pipe >= 0);
    }
    return pending || handle_transfer_polling();
#else
    return false;
#endif
}
std::span<const WindowsServiceDescriptor> process_service_descriptors() {
    static constexpr WindowsServiceDescriptor table[]{
        {"gdi32.dll","D3DKMTEnumProcesses",1},{"gdi32.dll","D3DKMTGetProcessList",1},
        {"psapi.dll","EnumDeviceDrivers",3,0,0,0x2},{"psapi.dll","GetDeviceDriverBaseNameA",3,0,0,0x4},{"psapi.dll","GetDeviceDriverBaseNameW",3,0,0,0x4},
        {"psapi.dll","GetDeviceDriverFileNameA",3,0,0,0x4},{"psapi.dll","GetDeviceDriverFileNameW",3,0,0,0x4},
        {"kernel32.dll","PssCaptureSnapshot",4,0,0,0x6},{"kernel32.dll","PssQuerySnapshot",4,0,0,0xa},
        {"kernel32.dll","PssFreeSnapshot",2},{"kernel32.dll","PssDuplicateSnapshot",5,0,0,0x10},
        {"crt","_spawnv",3},{"crt","_spawnve",4},{"crt","_spawnvp",3},{"crt","_spawnvpe",4},
        {"crt","_wspawnv",3},{"crt","_wspawnve",4},{"crt","_wspawnvp",3},{"crt","_wspawnvpe",4},
        {"crt","_execv",2},{"crt","_execve",3},{"crt","_execvp",2},{"crt","_execvpe",3},
        {"crt","_wexecv",2},{"crt","_wexecve",3},{"crt","_wexecvp",2},{"crt","_wexecvpe",3},
        {"crt","_cwait",3},{"crt","system",1},{"crt","_wsystem",1},
        {"crt","_popen",2},{"crt","_wpopen",2},{"crt","_pclose",1},
        {"msvcrtd.dll","_popen",2,0,0,0,true},{"msvcrtd.dll","_wpopen",2,0,0,0,true},
        {"kernel32.dll", "DebugActiveProcess", 1},
        {"kernel32.dll", "DebugActiveProcessStop", 1},
        {"kernel32.dll", "WaitForDebugEvent", 2},
        {"kernel32.dll", "WaitForDebugEventEx", 2},
        {"kernel32.dll", "ContinueDebugEvent", 3},
        {"kernel32.dll", "DebugSetProcessKillOnExit", 1},
        {"kernel32.dll", "DebugBreakProcess", 1},
        {"ntdll.dll", "DbgUiIssueRemoteBreakin", 1},
        // NT debug object 家族；NtCreateDebugObject／NtSetInformationDebugObject 在 nt_native（需 OBJECT_ATTRIBUTES）。
        {"ntdll.dll", "NtDebugActiveProcess", 2}, {"ntdll.dll", "ZwDebugActiveProcess", 2},
        {"ntdll.dll", "NtRemoveProcessDebug", 2}, {"ntdll.dll", "ZwRemoveProcessDebug", 2},
        {"ntdll.dll", "NtWaitForDebugEvent", 4, 0, 0, 0x2}, {"ntdll.dll", "ZwWaitForDebugEvent", 4, 0, 0, 0x2},
        {"ntdll.dll", "NtDebugContinue", 3, 0, 0, 0x4}, {"ntdll.dll", "ZwDebugContinue", 3, 0, 0, 0x4},
        {"ntdll.dll", "DbgUiConnectToDbg", 0}, {"ntdll.dll", "DbgUiGetThreadDebugObject", 0}, {"ntdll.dll", "DbgUiSetThreadDebugObject", 1},
        {"ntdll.dll", "DbgUiWaitStateChange", 2}, {"ntdll.dll", "DbgUiContinue", 2, 0, 0, 0x2},
        {"ntdll.dll", "DbgUiStopDebugging", 1}, {"ntdll.dll", "DbgUiDebugActiveProcess", 1},
        {"ntdll.dll", "DbgUiConvertStateChangeStructure", 2}, {"ntdll.dll", "DbgUiConvertStateChangeStructureEx", 2},
        {"kernel32.dll", "InitializeProcThreadAttributeList", 4, 0, 0, 0x6},
        {"kernel32.dll", "UpdateProcThreadAttribute", 7, 0, 0, 0x2},
        {"kernel32.dll", "DeleteProcThreadAttributeList", 1},
        {"kernel32.dll", "CreateProcessW", 10, 0, 0, 0x30},
        {"kernel32.dll", "CreateProcessA", 10, 0, 0, 0x30},
        {"internal-native-process", "CreateProcessW", 10, 0, 0, 0x30},
        {"internal-native-process-only", "CreateProcessW", 10, 0, 0, 0x30},
        {"ntdll.dll", "NtCreateProcess", 8, 0, 0, 0x12},
        {"ntdll.dll", "ZwCreateProcess", 8, 0, 0, 0x12},
        {"ntdll.dll", "NtCreateProcessEx", 9, 0, 0, 0x112},
        {"ntdll.dll", "ZwCreateProcessEx", 9, 0, 0, 0x112},
        {"ntdll.dll", "NtCreateUserProcess", 11, 0, 0, 0xcc},
        {"ntdll.dll", "ZwCreateUserProcess", 11, 0, 0, 0xcc},
        {"advapi32.dll", "CreateProcessAsUserW", 11, 0, 0, 0x60},
        {"advapi32.dll", "CreateProcessWithLogonW", 11},
        {"advapi32.dll", "CreateProcessWithTokenW", 9},
        {"kernel32.dll", "CreateProcessInternalW", 12, 0, 0, 0x60}, {"kernel32.dll", "CreateProcessInternalA", 12, 0, 0, 0x60}, {"kernel32.dll", "BaseThreadInitThunk", 3},
        {"kernel32.dll", "IsEnclaveTypeSupported", 1, 0, 0, 1}, {"kernel32.dll", "QueueUserAPC2", 4, 0, 0, 8}, {"kernel32.dll", "RequestWakeupLatency", 1, 0, 0, 1},
        {"kernel32.dll", "RequestDeviceWakeup", 1}, {"kernel32.dll", "ConvertToGlobalHandle", 1}, {"kernel32.dll", "MakeCriticalSectionGlobal", 1},
        {"kernel32.dll", "RegisterServiceProcess", 2, 0, 0, 3}, {"kernel32.dll", "GetProcessFlags", 1, 0, 0, 1}, {"kernel32.dll", "BaseFlushAppcompatCache", 0},
        {"advapi32.dll", "OpenThreadWaitChainSession", 2, 0, 0, 1}, {"advapi32.dll", "GetThreadWaitChain", 7, 0, 0, 0xc},
        {"advapi32.dll", "CloseThreadWaitChainSession", 1}, {"advapi32.dll", "RegisterWaitChainCOMCallback", 2},
        {"kernel32.dll", "CreateProcessAsUserW", 11, 0, 0, 0x60},
        {"advapi32.dll", "CreateProcessAsUserA", 11, 0, 0, 0x60},
        {"kernel32.dll", "OpenProcess", 3, 0, 0, 0x7},
        {"kernel32.dll", "GetExitCodeProcess", 2},
        {"kernel32.dll", "GetProcessId", 1},
        {"kernel32.dll", "GetProcessVersion", 1},
        {"kernel32.dll", "CheckRemoteDebuggerPresent", 2},
        {"kernel32.dll", "GetProcessIoCounters", 2},
        {"kernel32.dll", "SetProcessAffinityMask", 2},
        {"kernel32.dll", "SetProcessAffinityUpdateMode", 2, 0, 0, 0x2},
        {"kernel32.dll", "QueryProcessAffinityUpdateMode", 2},
        {"kernel32.dll", "GetProcessAffinityMask", 3},
        {"kernel32.dll", "SetProcessShutdownParameters", 2, 0, 0, 0x3},
        {"kernel32.dll", "GetProcessShutdownParameters", 2},
        {"kernel32.dll", "ProcessIdToSessionId", 2, 0, 0, 0x1},
        {"kernel32.dll", "GetProcessHandleCount", 2},
        {"kernel32.dll", "RegisterApplicationRestart", 2, 0, 0, 0x2},
        {"kernel32.dll", "GetApplicationRestartSettings", 4},
        {"kernel32.dll", "RegisterApplicationRecoveryCallback", 4}, {"kernel32.dll", "UnregisterApplicationRecoveryCallback", 0}, {"kernel32.dll", "GetApplicationRecoveryCallback", 5},
        {"kernel32.dll", "ApplicationRecoveryInProgress", 1}, {"kernel32.dll", "ApplicationRecoveryFinished", 1},
        {"kernel32.dll", "UnregisterApplicationRestart", 0},
        {"kernel32.dll", "GetProcessMitigationPolicy", 4, 0, 0, 0x2},
        {"kernel32.dll", "SetProcessMitigationPolicy", 3, 0, 0, 0x1},
        {"kernel32.dll", "SetProcessInformation", 4}, {"kernel32.dll", "GetProcessInformation", 4},
        {"kernel32.dll", "GetProcessDEPPolicy", 3},
        {"kernel32.dll", "SetProcessDEPPolicy", 1, 0, 0, 0x1},
        {"kernel32.dll", "GetSystemDEPPolicy", 0},
        {"kernel32.dll", "CreateJobObjectA", 2},
        {"kernel32.dll", "CreateJobObjectW", 2},
        {"kernel32.dll", "OpenJobObjectA", 3, 0, 0, 0x3},
        {"kernel32.dll", "OpenJobObjectW", 3, 0, 0, 0x3},
        {"kernel32.dll", "SetInformationJobObject", 4, 0, 0, 0xa},
        {"kernel32.dll", "QueryInformationJobObject", 5, 0, 0, 0xa},
        {"kernel32.dll", "AssignProcessToJobObject", 2},
        {"kernel32.dll", "TerminateJobObject", 2, 0, 0, 0x2},
        {"kernel32.dll", "IsProcessInJob", 3},
        {"kernel32.dll", "GetPriorityClass", 1},
        {"kernel32.dll", "SetPriorityClass", 2, 0, 0, 0x2},
        {"kernel32.dll", "GetProcessPriorityBoost", 2},
        {"kernel32.dll", "SetProcessPriorityBoost", 2, 0, 0, 0x2},
        {"kernel32.dll", "TerminateProcess", 2, 0, 0, 0x2},
        {"ntdll.dll", "NtTerminateProcess", 2, 0, 0, 0x2},
        {"ntdll.dll", "ZwTerminateProcess", 2, 0, 0, 0x2},
        {"user32.dll", "WaitForInputIdle", 2, 0, 0, 0x2}};
    return table;
}
bool WindowsServices::create_guest_process(GuestMemory &memory, const std::array<std::uint64_t, 10> &call_arguments,
                                           bool wide, bool as_user, std::uint64_t token_handle, unsigned privilege,unsigned completion_arguments,const NativeProcessParameters* native_parameters,const ProcessImageSource* image_source) {
    startup_profile::ProcessLaunch launch;
    initialize_tokens();
    if ((runtime_.child_process_policy & 1U) || runtime_.token_objects.at(1).child_process_restricted) {
        last_error_ = 367;
        launch.result(last_error_);
        return false;
    }
#if defined(_WIN32)
    (void)memory;
    (void)call_arguments;
    (void)wide;
    (void)as_user;
    (void)token_handle;
    (void)privilege;
    (void)completion_arguments;
    (void)native_parameters;
    (void)image_source;
    last_error_ = 50;
    launch.result(last_error_);
    return false;
#else
    const auto arg = [&](unsigned i) { return call_arguments.at(i); };
    std::uint64_t result = 0;
    SynchronizationDescriptor process_security, thread_security;
    const auto fail = [&](std::uint32_t error) {
        last_error_ = error;
        launch.result(error);
        result = 0;
        if (trace_process_protocol()) {
            std::fprintf(stderr, "process_creation_failure pid=%u error=%u flags=%x as_user=%u\n", process_id(), error,
                         static_cast<unsigned>(arg(5)), as_user ? 1U : 0U);
            try {
                if (arg(8)) {
                    const auto startup = arg(8), size = memory.load(GuestAddress{startup}, 32),
                               startup_flags = memory.load(GuestAddress{startup + (x86_ ? 44U : 60U)}, 32);
                    std::fprintf(stderr, "process_startup size=%llu flags=%llx", static_cast<unsigned long long>(size),
                                 static_cast<unsigned long long>(startup_flags));
                    if (startup_flags & 0x100U)
                        for (unsigned i = 0; i < 3; ++i)
                            std::fprintf(stderr, " std%u=%llx", i,
                                         static_cast<unsigned long long>(memory.load(
                                             GuestAddress{startup + (x86_ ? 56U : 80U) + i * (x86_ ? 4U : 8U)},
                                             x86_ ? 32 : 64)));
                    std::fputc('\n', stderr);
                }
            } catch (const MemoryFault &) {
            }
        }
    };
    if (!runtime_.network.external_io)
        throw HostCallFault("子程序不支援 deterministic compare");
    const auto text = [&](std::uint64_t pointer) {
        return !pointer ? std::u16string{}
               : wide   ? read_utf16(memory, GuestAddress{pointer})
                        : ansi_to_utf16(read_ansi(memory, pointer));
    };
    const auto application = text(arg(0));
    auto command = text(arg(1));
    const auto arguments = parse_windows_arguments(command);
    auto image = application.empty() ? (arguments.empty() ? std::u16string{} : arguments.front()) : application;
    const auto flags = static_cast<std::uint32_t>(arg(5));
    auto [token_bytes, token_error] = process_creation_token(as_user ? token_handle : 0, privilege);
    std::uint32_t job_error = 0;
    auto job_descriptor = inherited_job_descriptor(flags, job_error);
    if (as_user && !token_handle)
        fail(6);
    else if (token_error)
        fail(token_error);
    else if (job_error)
        fail(job_error);
    else if (!processes_ || processes_->options.engine.empty())
        fail(50);
    else if (image.empty() || !arg(8) || !arg(9))
        fail(87);
    else if (flags & ~0x0908063cU)
        fail(50);
    else if (memory.load(GuestAddress{arg(8)}, 32) < (x86_ ? 68U : 104U))
        fail(87);
    else if (processes_->children.size()+processes_->creations.size() >= 1024)
        fail(8);
    else {
        std::vector<std::uint8_t> environment_bytes;
        ProcessStartupData startup_data;startup_data.pointer_bytes=x86_?4U:8U;
        if(native_parameters)startup_data.native=*native_parameters;
        try {
            const auto reserved_size=memory.load(GuestAddress{arg(8)+(x86_?50U:66U)},16);
            const auto reserved_pointer=memory.load(GuestAddress{arg(8)+(x86_?52U:72U)},x86_?32:64);
            if(reserved_size){if(!reserved_pointer){fail(87);return false;}startup_data.reserved2.resize(static_cast<std::size_t>(reserved_size));memory.read(GuestAddress{reserved_pointer},startup_data.reserved2);}
            if (arg(6)) {
                const bool unicode = flags & 0x400;
                const unsigned character_size = unicode ? 2 : 1;
                std::vector<std::uint8_t> bytes;
                bool zero = false, terminated = false;
                for (std::uint64_t offset = 0; offset < output_limit; offset += character_size) {
                    if (arg(6) > UINT64_MAX - offset)
                        throw std::invalid_argument("環境區塊位址溢位");
                    const auto c = memory.load(GuestAddress{arg(6) + offset}, unicode ? 16 : 8);
                    bytes.push_back(static_cast<std::uint8_t>(c));
                    if (unicode)
                        bytes.push_back(static_cast<std::uint8_t>(c >> 8));
                    if (!c && zero) {
                        terminated = true;
                        break;
                    }
                    zero = c == 0;
                }
                const auto parsed = terminated ? decode_guest_environment(bytes, unicode) : std::nullopt;
                if (!parsed)
                    throw std::invalid_argument("環境區塊格式無效");
                environment_bytes = encode_guest_environment(*parsed);
            } else
                environment_bytes = encode_guest_environment(runtime_.environment);
        } catch (const std::invalid_argument &) {
            fail(87);
            return false;
        } catch (const std::length_error &) {
            fail(203);
            return false;
        } catch (const std::bad_alloc &) {
            fail(8);
            return false;
        }
        memory.check(GuestAddress{arg(9)}, x86_ ? 16 : 24, Access::Write);
        std::vector<std::uint64_t> selected, startup_jobs;
        bool explicit_list = false, explicit_policy = false, explicit_jobs = false;
        std::uint64_t pseudo_console = 0; // PROC_THREAD_ATTRIBUTE_PSEUDOCONSOLE 的 HPCON
        std::uint32_t inherit_error = 0, child_policy = 0;
        const std::uint8_t width = x86_ ? 4 : 8, bits = x86_ ? 32 : 64;
        if (flags & 0x80000U) {
            if (memory.load(GuestAddress{arg(8)}, 32) < (x86_ ? 72U : 112U))
                inherit_error = 87;
            else if (const auto list = memory.load(GuestAddress{arg(8) + (x86_ ? 68U : 104U)}, bits)) {
                const auto count = memory.load(GuestAddress{list + 4}, 32),
                           used = memory.load(GuestAddress{list + 8}, 32);
                if (memory.load(GuestAddress{list}, 32) != 0x54544158 || !count || count > 64 || used > count)
                    inherit_error = 87;
                else
                    for (std::uint64_t i = 0; i < used; ++i) {
                        const auto entry = list + 16 + i * 3 * width,
                                   attribute = memory.load(GuestAddress{entry}, bits),
                                   pointer = memory.load(GuestAddress{entry + width}, bits),
                                   size = memory.load(GuestAddress{entry + 2 * width}, bits);
                        if (!pointer) {
                            inherit_error = 87;
                            break;
                        }
                        if (attribute == 0x2000e) {
                            if (explicit_policy || size != 4) {
                                inherit_error = 87;
                                break;
                            }
                            explicit_policy = true;
                            child_policy = static_cast<std::uint32_t>(memory.load(GuestAddress{pointer}, 32));
                            if (child_policy & ~7U) {
                                inherit_error = 87;
                                break;
                            }
                            if (child_policy & 4U) {
                                inherit_error = 50;
                                break;
                            }
                        } else if (attribute == 0x20016) {
                            // PROC_THREAD_ATTRIBUTE_PSEUDOCONSOLE：lpValue 本身就是 HPCON，大小為指標寬度。
                            if (pseudo_console || size != width) {
                                inherit_error = 87;
                                break;
                            }
                            if (pseudo_console_terminal(pointer) < 0) {
                                inherit_error = 6;
                                break;
                            }
                            pseudo_console = pointer;
                        } else if (attribute == 0x20002 || attribute == 0x2000d) {
                            auto &seen = attribute == 0x20002 ? explicit_list : explicit_jobs;
                            if (seen || (attribute == 0x20002 && !arg(4)) || !size || size % width ||
                                size / width > 4096) {
                                inherit_error = 87;
                                break;
                            }
                            seen = true;
                            auto &handles = attribute == 0x20002 ? selected : startup_jobs;
                            for (std::uint64_t j = 0; j < size / width; ++j)
                                handles.push_back(memory.load(GuestAddress{pointer + j * width}, bits));
                        } else {
                            inherit_error = 50;
                            break;
                        }
                    }
            }
        }
        if (inherit_error) {
            fail(inherit_error);
            return false;
        }
        auto creation_token = decode_virtual_token(token_bytes);
        if (!creation_token) {
            fail(13);
            return false;
        }
        if (creation_token->child_process_restricted && !(child_policy & 2U)) {
            fail(367);
            return false;
        }
        // 建立者的限制已在共用入口檢查；只調整新程序的權杖副本。
        if (child_policy & 2U)
            creation_token->child_process_restricted = false;
        if (child_policy & 1U)
            creation_token->child_process_restricted = true;
        token_bytes = encode_virtual_token(*creation_token);
        try {
            const auto creation_security = [&](std::uint64_t address) {
                if (!as_user)
                    return synchronization_descriptor(memory, address);
                auto attributes = read_security_attributes(memory, address, x86_);
                auto &sd = attributes.descriptor;
                // 切換至沙盒使用者時，預設擁有者由已通過檢查的目標權杖決定。顯式指定的擁有者仍須驗證。
                const bool target_default=sd.data[0].empty() &&
                    creation_token->user.sid!=runtime_.token_objects.at(1).user.sid;
                if (sd.data[0].empty())
                    sd.data[0] = creation_token->owner;
                if (sd.data[1].empty())
                    sd.data[1] = creation_token->primary_group;
                if (!(sd.control & 4U)) {
                    sd.control |= 4;
                    sd.data[3] = creation_token->default_dacl;
                }
                return SynchronizationDescriptor{attributes.inherit,
                                                 object_security_descriptor(std::move(sd), !target_default, false)};
            };
            process_security = creation_security(arg(2));
            thread_security = creation_security(arg(3));
            const auto label = [&](auto &object) {
                auto sd = security::parse_relative_descriptor(object.bytes);
                if (sd.data[2].empty() && creation_token->integrity != 0x2000) {
                    sd.control |= 16;
                    sd.data[2] = security::integrity_label(creation_token->integrity);
                    object.bytes = security::relative_descriptor(sd);
                }
            };
            label(process_security);
            label(thread_security);
            token_bytes = process_startup_blob(token_bytes, process_security.bytes, thread_security.bytes);
        } catch (const SecurityDescriptorError &error) {
            fail(error.code);
            return false;
        } catch (const MemoryFault &) {
            fail(87);
            return false;
        }
        if (explicit_jobs) {
            job_descriptor = startup_job_descriptor(startup_jobs, job_descriptor, job_error);
            if (job_error) {
                fail(job_error);
                return false;
            }
        }
        if (arg(4) && !explicit_list)
            for (const auto &[handle, attributes] : runtime_.handle_flags)
                if (attributes & 1)
                    selected.push_back(handle);
        std::sort(selected.begin(), selected.end());
        selected.erase(std::unique(selected.begin(), selected.end()), selected.end());
        std::vector<InheritedHandle> inherited;
        for (const auto handle : selected) {
            if(pseudo_console && handle>=0x100 && handle<=0x102 && console_handle(handle))continue;
            if((flags&8U) && !explicit_list && handle>=0x100 && handle<=0x102){
                bool requested=false;
                if(memory.load(GuestAddress{arg(8)+(x86_?44U:60U)},32)&0x100U)
                    for(unsigned i=0;i<3;++i)requested|=memory.load(GuestAddress{arg(8)+(x86_?56U:80U)+i*width},bits)==handle;
                if(!requested || console_handle(handle))continue;
            }
            const auto attributes = runtime_.handle_flags.find(handle);
            if (attributes == runtime_.handle_flags.end() || !(attributes->second & 1)) {
                inherit_error = 6;
                break;
            }
            InheritedHandle item;
            item.handle = handle;
            item.flags = attributes->second;
            if (const auto file = files_.find(handle); file != files_.end() && file->second.pipe) {
                item.type = 1;
                item.pipe_mode = file->second.pipe_mode;
                item.access = file->second.access;
                item.mode = file->second.mode | (file->second.pipe->server() ? 0x80000000U : 0);
                item.auxiliary = file->second.pipe->identity();
                item.descriptor = file->second.pipe->descriptor();
                item.lifetime = file->second.pipe;
            } else {
                const auto error = export_transfer_handle(handle, item);
                if (error) {
                    if (trace_process_protocol()) {
                        const auto type = object_type(handle);
                        std::array<char, 64> type_name{};
                        for (std::size_t index = 0; index < std::min(type.size(), type_name.size() - 1); ++index)
                            type_name[index] = type[index] <= 0x7f ? static_cast<char>(type[index]) : '?';
                        std::fprintf(stderr, "process_inherit_failure pid=%u handle=%llx error=%u type=%s\n", process_id(),
                                     static_cast<unsigned long long>(handle), error, type.empty() ? "unknown" : type_name.data());
                    }
                    inherit_error = error;
                    break;
                }
            }
            inherited.push_back(std::move(item));
        }
        if (inherit_error) {
            fail(inherit_error);
            return false;
        }
        // CreateProcess 文件：lpApplicationName 為 NULL 且命令列開頭的路徑未加引號又含空白時，依空白逐段嘗試
        // （C:\Program.exe、C:\Program Files\Sub.exe…，無副檔名補 .exe），第一個存在的模組即為映像；客體命令列不改寫。
        if(application.empty() && image.find_first_of(u"\\/:")!=image.npos){
            const auto begin=command.find_first_not_of(u" \t");
            const auto exists=[&](std::u16string candidate)->std::optional<std::u16string>{
                const auto leaf=candidate.find_last_of(u"\\/");
                if(candidate.find(u'.',leaf==candidate.npos?0:leaf)==candidate.npos)candidate+=u".exe";
                try{
                    const auto path=normalized_windows_path(candidate,runtime_.current_directory);
                    if(!filesystem_.executable_path(utf16_to_utf8(path),runtime_.application_source,utf16_to_utf8(runtime_.application_directory)).second)return candidate;
                }catch(const std::invalid_argument&){}
                return std::nullopt;
            };
            if(begin!=command.npos && command[begin]!=u'"' && !exists(image))
                for(auto end=command.find_first_of(u" \t",begin);end!=command.npos;){
                    const auto next=command.find_first_of(u" \t",end+1);
                    if(const auto found=exists(command.substr(begin,(next==command.npos?command.size():next)-begin))){image=*found;break;}
                    end=next;
                }
        }
        std::string full;
        try {
            if(application.empty() && image.find_first_of(u"\\/:")==image.npos){
                auto leaf=image;if(leaf.find(u'.')==leaf.npos)leaf+=u".exe";
                std::vector<std::u16string> directories{runtime_.application_directory};
                if(executable_needs_current_directory(image))directories.push_back(runtime_.current_directory);
                const auto root=runtime_.environment.find(u"SYSTEMROOT");const auto system=root==runtime_.environment.end()?u"C:\\Windows":root->second.second;
                directories.push_back(std::u16string(system)+u"\\System32");directories.push_back(system);
                if(const auto path_environment=runtime_.environment.find(u"PATH");path_environment!=runtime_.environment.end()){
                    const auto& value=path_environment->second.second;std::size_t begin=0;
                    do{const auto end=value.find(u';',begin);auto directory=value.substr(begin,end==value.npos?value.size()-begin:end-begin);
                        if(directory.size()>=2 && directory.front()==u'"' && directory.back()==u'"')directory=directory.substr(1,directory.size()-2);
                        if(!directory.empty())directories.push_back(std::move(directory));if(end==value.npos)break;begin=end+1;
                    }while(begin<value.size());
                }
                std::uint32_t search_error=2;
                for(const auto& directory:directories){if(directory.empty())continue;const auto candidate=normalized_windows_path(directory+u"\\"+leaf,runtime_.current_directory);
                    const auto executable_result=filesystem_.executable_path(utf16_to_utf8(candidate),runtime_.application_source,utf16_to_utf8(runtime_.application_directory));
                    if(!executable_result.second ||
                       ((executable_result.second==2 || executable_result.second==3) &&
                        !detail::builtin_program_at(candidate,x86_).name.empty())){
                        image=candidate;search_error=0;break;
                    }
                    if(executable_result.second!=2 && executable_result.second!=3){search_error=executable_result.second;break;}}
                if(search_error){fail(search_error);return false;}
            }
            full = utf16_to_utf8(normalized_windows_path(image, runtime_.current_directory));
        } catch (const std::invalid_argument &) {
            fail(123);
            return false;
        }
        const auto executable_file = image_source?OpenHostFile{}:filesystem_.open_library_reader(full, runtime_.application_source,
                                                            utf16_to_utf8(runtime_.application_directory));
        const auto builtin_program=!image_source && (executable_file.error==2 || executable_file.error==3)?
            detail::builtin_program_at(utf8_to_utf16(full),x86_):detail::BuiltinProgram{};
        const bool embedded=!builtin_program.name.empty();
        const auto host=image_source || embedded?std::filesystem::path{full}:executable_file.source;
        if (executable_file.error && !embedded)
            fail(executable_file.error);
        else {
            process_manifest::Inspection image_metadata;
            try {
                if(image_source){
                    image_metadata.machine=image_source->machine;image_metadata.subsystem=image_source->subsystem;
                    image_metadata.file_bytes=image_source->size;
                }else if(embedded){
                    image_metadata.machine=builtin_program.x86?0x14c:0x8664;
                    image_metadata.subsystem=3;
                    image_metadata.file_bytes=detail::builtin_program_bytes(builtin_program.name,builtin_program.x86).size();
                    if(!image_metadata.file_bytes){fail(193);return false;}
                }else image_metadata=process_manifest::inspect(*executable_file.file,host);
                const auto level=image_metadata.level;
                if((image_metadata.flags&0x2000U) || (image_metadata.subsystem!=2 && image_metadata.subsystem!=3)){fail(193);return false;}
                if(trace_process_protocol())std::fprintf(stderr,"process_image_probe file_bytes=%llu read_bytes=%llu read_calls=%llu\n",
                    static_cast<unsigned long long>(image_metadata.file_bytes),static_cast<unsigned long long>(image_metadata.read_bytes),static_cast<unsigned long long>(image_metadata.read_calls));
                const auto administrators=security::account_sid(*security::find_account("Administrators"));
                const bool admin=security::token_sid_matches(*creation_token,administrators,false) &&
                    (!creation_token->restriction_check || security::token_sid_matches(*creation_token,administrators,false,true));
                if((level==process_manifest::Level::Administrator && (!admin || creation_token->integrity<0x3000U)) ||
                   (level==process_manifest::Level::HighestAvailable && admin && creation_token->integrity<0x3000U)){
                    fail(740);return false;
                }
            }catch(const SecurityDescriptorError& manifest_error){fail(manifest_error.code);return false;}
            catch(const std::invalid_argument&){fail(193);return false;}
            catch(const std::bad_alloc&){fail(8);return false;}
            std::u16string current_directory;
            try {
                current_directory = arg(7) ? normalized_windows_path(text(arg(7)), runtime_.current_directory)
                                           : runtime_.current_directory;
            } catch (const std::invalid_argument &) {
                fail(267);
                return false;
            }
            const auto directory = filesystem_.information(utf16_to_utf8(current_directory));
            if (arg(7) && (directory.error || !(directory.metadata.attributes & 0x10)))
                fail(267);
            else {
                if (command.empty())
                    command = u"\"" + image + u"\"";
                auto child = std::make_shared<Child>();
                child->host_clock = uses_host_clock();
                {
                    child->gui = image_metadata.subsystem == 2;
                    // 這三個值是父引擎自己的 UI 控制通道，並非 Windows 環境區塊。
                    // 其他宿主選項照常承襲，避免改變共用效能／圖形設定。
                    std::vector<char *> environment;
                    const auto presentation=detail::child_presentation_options(host);
                    std::array<std::string,5> presentation_environment;
                    if(presentation)presentation_environment=presentation->environment();
                    for (auto item = environ; item && *item; ++item) {
                        const std::string_view value(*item);
                        if (value.starts_with("X64ARM_GUI_AUTOMATION=") ||
                            value.starts_with("X64ARM_GUI_AUTOMATION_FD=") || value.starts_with("X64ARM_GUI_STATE=") ||
                            value.starts_with("X64ARM_GUI_CHILD_AUTOMATION_DIR="))
                            continue;
                        if(presentation && (value.starts_with("X64ARM_AUDIO_ENVIRONMENT=") ||
                            value.starts_with("X64ARM_PRESENT_UPSCALE=") || value.starts_with("X64ARM_PRESENT_INTERPOLATION=") ||
                            value.starts_with("X64ARM_METAL_HUD=") || value.starts_with("X64ARM_PRESENTATION_PROFILE=")))continue;
                        environment.push_back(*item);
                    }
                    if(presentation){
                        for(auto& value:presentation_environment)environment.push_back(value.data());
                        if(std::getenv("X64ARM_TRACE_PROCESS_PROTOCOL"))
                            std::fprintf(stderr,"child_presentation_options spatial=%u upscale=%u interpolation=%u hud=%u profile=%s\n",
                                static_cast<unsigned>(presentation->spatial),presentation->upscale,
                                static_cast<unsigned>(presentation->interpolation),static_cast<unsigned>(presentation->hud),presentation->profile.c_str());
                    }
                    // 測試可為每個子程序明確提供獨立腳本；不重播父程序的控制通道。
                    std::vector<std::string> automation_environment;
                    if (const char *directory_name = std::getenv("X64ARM_GUI_CHILD_AUTOMATION_DIR");
                        directory_name && *directory_name) {
                        const auto child_directory =
                            std::filesystem::path(directory_name) / std::to_string(processes_->children.size());
                        std::error_code probe_error;
                        if (std::filesystem::is_regular_file(child_directory / "actions.json", probe_error)) {
                            automation_environment.push_back("X64ARM_GUI_AUTOMATION=" +
                                                             (child_directory / "actions.json").string());
                            automation_environment.push_back("X64ARM_GUI_STATE=" +
                                                             (child_directory / "state.json").string());
                            automation_environment.push_back("X64ARM_GUI_CHILD_AUTOMATION_DIR=" +
                                                             (child_directory / "children").string());
                            for (auto &value : automation_environment)
                                environment.push_back(value.data());
                        }
                    }
                    environment.push_back(nullptr);
                    int pipes[2]{};
                    if (::pipe(pipes))
                        fail(8);
                    else {
                        child->pipe = pipes[0];
                        watch_descriptor(child->pipe); // 子程序回報與結束（EOF）由監看執行緒喚醒，父程序不必輪詢。
                        (void)::fcntl(pipes[0], F_SETFD, FD_CLOEXEC);
                        (void)::fcntl(pipes[1], F_SETFD, FD_CLOEXEC);
                        (void)::fcntl(pipes[0], F_SETFL, O_NONBLOCK);
                        auto pattern = (std::filesystem::temp_directory_path() / "x64arm-child-XXXXXX").string();
                        std::vector<char> name(pattern.begin(), pattern.end());
                        name.push_back(0);
                        const auto diagnostic_fd = ::mkstemp(name.data());
                        if (diagnostic_fd < 0) {
                            ::close(pipes[1]);
                            fail(8);
                        } else {
                            ::close(diagnostic_fd);
                            child->diagnostics = name.data();
                            const auto &settings = processes_->options;
                            struct StartupDescriptor {int fd{-1};~StartupDescriptor(){if(fd>=0)::close(fd);}} passed_startup,passed_image;
                            if(image_source){
                                passed_image.fd=::fcntl(image_source->descriptor,F_DUPFD_CLOEXEC,static_cast<int>(200+inherited.size()));
                                if(passed_image.fd<0){::close(pipes[1]);fail(8);return false;}
                            }
                            if(!startup_data.reserved2.empty() || startup_data.native){
                                passed_startup.fd=create_process_startup_descriptor(startup_data,static_cast<int>(200+inherited.size()));
                                if(passed_startup.fd<0){::close(pipes[1]);fail(8);return false;}
                            }
                            StartupDescriptor passed_terminal;
                            if(pseudo_console){
                                const auto terminal=pseudo_console_terminal(pseudo_console);
                                if(terminal>=0)passed_terminal.fd=::fcntl(terminal,F_DUPFD_CLOEXEC,static_cast<int>(200+inherited.size()));
                                if(passed_terminal.fd<0){::close(pipes[1]);fail(terminal<0?6:8);return false;}
                            }
                            std::vector<std::string> values{settings.engine.string(),
                                                            "run-pe",
                                                            host.string(),
                                                            "--backend",
                                                            settings.jit ? "jit" : "interpreter",
                                                            "--gui",
                                                            settings.native_gui ? "native" : "headless",
                                                            "--clock",
                                                            uses_host_clock() ? "host" : "virtual",
                                                            "--max-instructions",
                                                            std::to_string(settings.max_instructions),
                                                            "--memory-limit-mib",
                                                            std::to_string(settings.memory_limit_mib),
                                                            "--gpu-memory-mib",
                                                            std::to_string(settings.gpu_memory_mib),
                                                            "--unresolved-imports",
                                                            settings.trap_unresolved ? "trap" : "reject",
                                                            "--fs-mode",
                                                            settings.writable_files ? "read-write" : "read-only",
                                                            "--command-line",
                                                            utf16_to_utf8(command),
                                                            "--mapping-session",
                                                            mapping_session(),
                                                            "--process-result-fd",
                                                            "198",
                                                            "--process-directory",
                                                            utf16_to_utf8(current_directory),
                                                            "--diagnostics-file",
                                                            child->diagnostics.string()};
                            if (memory.load(GuestAddress{arg(8) + (x86_ ? 44U : 60U)}, 32) & 1U) {
                                values.push_back("--process-startup-show");
                                values.push_back(
                                    std::to_string(memory.load(GuestAddress{arg(8) + (x86_ ? 48U : 64U)}, 16)));
                            }
                            if(passed_startup.fd>=0){values.push_back("--process-startup-data-fd");values.push_back("193");}
                            // 虛擬主控台的用戶端如同 CREATE_NEW_CONSOLE：不分離、不沿用父程序主控台，標準串流接 pty 從端並以即時模式建立主控台。
                            // 同一個 HPCON 的用戶端連到同一個主控台（Windows 的同一個 conhost）：共用虛擬主控台的身分，各自是新程序群組的根。
                            const auto console_flags=pseudo_console?((flags&~8U)|0x10U):flags;
                            if(pseudo_console){values.push_back("--stdio");values.push_back("live");
                                values.push_back("--process-console-id");values.push_back(std::to_string(pseudo_console_identity(pseudo_console)));}
                            if(console_flags&8U){values.push_back("--process-detached");values.push_back("1");}
                            if(!(console_flags&0x18U) && console_identity_){values.push_back("--process-console-id");values.push_back(std::to_string(console_identity_));}
                            values.push_back("--process-console-group");values.push_back(std::to_string(pseudo_console || ((console_flags&0x200U) && !(console_flags&0x10U))?UINT32_MAX:console_group_));
                            if(runtime_.ignore_ctrl_c || ((console_flags&0x200U) && !(console_flags&0x10U))){values.push_back("--process-ignore-ctrl-c");values.push_back("1");}
                            // 客體進入點先暫停；完成身分紀錄與啟動握手後才依 CREATE_SUSPENDED 決定放行。
                            values.push_back(image_source?"--process-no-initial-thread":"--process-startup-suspended");
                            values.push_back("1");
                            if(embedded){
                                values.push_back("--process-builtin-program");
                                values.push_back(std::string(builtin_program.x86?"x86:":"x64:")+std::string(builtin_program.name));
                            }
                            if(image_source){
                                values.push_back("--process-image-source");
                                values.push_back("192:"+std::to_string(image_source->offset)+":"+std::to_string(image_source->size));
                                if(!runtime_.application_source.empty()){
                                    values.push_back("--process-loader-directory");values.push_back(runtime_.application_source.string());
                                }
                            }
                            if (memory.load(GuestAddress{arg(8) + (x86_ ? 44U : 60U)}, 32) & 0x100U) {
                                std::string handles;
                                for (unsigned i = 0; i < 3; ++i) {
                                    if (i)
                                        handles += ',';
                                    auto value = memory.load(GuestAddress{arg(8) + (x86_ ? 56U : 80U) + i * (x86_ ? 4U : 8U)},
                                                             x86_ ? 32 : 64);
                                    // 新主控台（虛擬主控台）的 NULL 標準 handle 由主控台 handle 取代。
                                    if (pseudo_console && !value)
                                        value = 0x100U + i;
                                    handles += std::to_string(value);
                                }
                                values.push_back("--process-startup-handles");
                                values.push_back(std::move(handles));
                            }
                            const bool child_x64 = image_metadata.machine == 0x8664;
                            const auto child_cores = std::min(settings.processor_count, child_x64 ? 64U : 32U);
                            const auto child_system_mask =
                                child_cores == 64 ? UINT64_MAX : (UINT64_C(1) << child_cores) - 1;
                            const auto child_affinity = runtime_.process_affinity & child_system_mask;
                            values.push_back("--cpu-count");
                            values.push_back(std::to_string(child_cores));
                            // 保留相同架構的核心與 affinity；跨架構時縮至目標遮罩可表示的核心。
                            values.push_back("--process-affinity");
                            values.push_back(std::to_string(child_affinity ? child_affinity : child_system_mask));
                            if (!settings.filesystem_root.empty()) {
                                values.push_back("--fs-root");
                                values.push_back(settings.filesystem_root.string());
                            }
                            if (!settings.registry_file.empty()) {
                                values.push_back("--registry-file");
                                values.push_back(settings.registry_file.string());
                            }
                            if (!settings.c_drive.empty()) {
                                values.push_back("--c-drive");
                                values.push_back(settings.c_drive.string());
                            }
                            if (!settings.certificate_roots_file.empty()) {
                                values.push_back("--certificate-roots-file");
                                values.push_back(settings.certificate_roots_file);
                            }
                            for (const auto &[letter, path] : settings.drive_mappings) {
                                values.push_back("--drive");
                                values.push_back(std::string(1, letter) + "=" + path.string());
                            }
                            if (!settings.install_root.empty()) {
                                values.push_back("--install-root");
                                values.push_back(settings.install_root.string());
                            }
                            // 先複製到高位描述符，避免 dup2 的目標覆寫其他來源。
                            std::vector<int> passed;
                            std::string encoded;
                            int transfer_error = 0;
                            for (const auto &item : inherited) {
                                const int source =
                                    ::fcntl(item.descriptor, F_DUPFD_CLOEXEC, static_cast<int>(200 + inherited.size()));
                                if (source < 0) {
                                    transfer_error = 8;
                                    break;
                                }
                                passed.push_back(source);
                                const auto target = 199 + passed.size();
                                if (!encoded.empty())
                                    encoded += ';';
                                encoded += std::to_string(item.handle) + "," + std::to_string(item.type) + "," +
                                           std::to_string(item.access) + "," + std::to_string(item.flags) + "," +
                                           std::to_string(item.mode) + "," + std::to_string(item.pipe_mode) + "," +
                                           std::to_string(item.auxiliary) + "," + std::to_string(target);
                                child->inherited.push_back(item.lifetime);
                            }
                            if (transfer_error) {
                                for (auto fd : passed)
                                    ::close(fd);
                                ::close(pipes[1]);
                                fail(static_cast<std::uint32_t>(transfer_error));
                                return false;
                            }
                            if (!encoded.empty()) {
                                values.push_back("--inherit-handles");
                                values.push_back(std::move(encoded));
                            }
                            int passed_job = -1;
                            if (job_descriptor >= 0) {
                                passed_job =
                                    ::fcntl(job_descriptor, F_DUPFD_CLOEXEC, static_cast<int>(200 + inherited.size()));
                                if (passed_job < 0) {
                                    for (auto fd : passed)
                                        ::close(fd);
                                    ::close(pipes[1]);
                                    fail(8);
                                    return false;
                                }
                                values.push_back("--process-job-fd");
                                values.push_back("197");
                            }
                            auto token_pattern =
                                (std::filesystem::temp_directory_path() / "x64arm-token-XXXXXX").string();
                            std::vector<char> token_name(token_pattern.begin(), token_pattern.end());
                            token_name.push_back(0);
                            const auto temporary_token = ::mkstemp(token_name.data());
                            int passed_token = -1;
                            bool token_written = false;
                            if (temporary_token >= 0) {
                                (void)::unlink(token_name.data());
                                std::size_t offset = 0;
                                while (offset < token_bytes.size()) {
                                    const auto written = ::write(temporary_token, token_bytes.data() + offset,
                                                                 token_bytes.size() - offset);
                                    if (written < 0 && errno == EINTR)
                                        continue;
                                    if (written <= 0)
                                        break;
                                    offset += static_cast<std::size_t>(written);
                                }
                                token_written = offset == token_bytes.size();
                                if (token_written)
                                    passed_token = ::fcntl(temporary_token, F_DUPFD_CLOEXEC,
                                                           static_cast<int>(200 + inherited.size()));
                                ::close(temporary_token);
                            }
                            if (passed_token < 0 || !token_written) {
                                if (passed_token >= 0)
                                    ::close(passed_token);
                                if (passed_job >= 0)
                                    ::close(passed_job);
                                for (auto fd : passed)
                                    ::close(fd);
                                ::close(pipes[1]);
                                fail(8);
                                return false;
                            }
                            auto environment_pattern =
                                (std::filesystem::temp_directory_path() / "x64arm-environment-XXXXXX").string();
                            std::vector<char> environment_name(environment_pattern.begin(), environment_pattern.end());
                            environment_name.push_back(0);
                            const auto temporary_environment = ::mkstemp(environment_name.data());
                            int passed_environment = -1;
                            if (temporary_environment >= 0) {
                                (void)::unlink(environment_name.data());
                                std::size_t offset = 0;
                                while (offset < environment_bytes.size()) {
                                    const auto written =
                                        ::write(temporary_environment, environment_bytes.data() + offset,
                                                environment_bytes.size() - offset);
                                    if (written < 0 && errno == EINTR)
                                        continue;
                                    if (written <= 0)
                                        break;
                                    offset += static_cast<std::size_t>(written);
                                }
                                if (offset == environment_bytes.size())
                                    passed_environment = ::fcntl(temporary_environment, F_DUPFD_CLOEXEC,
                                                                 static_cast<int>(200 + inherited.size()));
                                ::close(temporary_environment);
                            }
                            if (passed_environment < 0) {
                                ::close(passed_token);
                                if (passed_job >= 0)
                                    ::close(passed_job);
                                for (auto fd : passed)
                                    ::close(fd);
                                ::close(pipes[1]);
                                fail(8);
                                return false;
                            }
                            values.push_back("--process-environment-fd");
                            values.push_back("195");
                            values.push_back("--process-token-fd");
                            values.push_back("196");
                            // macOS 的 adddup2(fd,fd) 不會清除 FD_CLOEXEC；結果管道也先移到目標範圍之外。
                            const auto passed_result =
                                ::fcntl(pipes[1], F_DUPFD_CLOEXEC, static_cast<int>(200 + inherited.size()));
                            if (passed_result < 0) {
                                for (auto fd : passed)
                                    ::close(fd);
                                if (passed_job >= 0)
                                    ::close(passed_job);
                                ::close(passed_token);
                                ::close(passed_environment);
                                ::close(pipes[1]);
                                fail(8);
                                return false;
                            }
                            // 子程序載入 PE 之前也必須保有命名空間；父程序可立即退出。
                            const auto passed_session = ::fcntl(mapping_session_descriptor(), F_DUPFD_CLOEXEC,
                                                                static_cast<int>(200 + inherited.size()));
                            if (passed_session < 0) {
                                ::close(passed_result);
                                for (auto fd : passed)
                                    ::close(fd);
                                if (passed_job >= 0)
                                    ::close(passed_job);
                                ::close(passed_token);
                                ::close(passed_environment);
                                ::close(pipes[1]);
                                fail(8);
                                return false;
                            }
                            values.push_back("--mapping-session-fd");
                            values.push_back("194");
                            std::vector<char *> argv;
                            for (auto &item : values)
                                argv.push_back(item.data());
                            argv.push_back(nullptr);
                            posix_spawn_file_actions_t actions;
                            // 傳遞上限：libSystem 的 adddup2／addclose 對 >= OPEN_MAX（sys/syslimits.h 的 10240，不隨 RLIMIT_NOFILE 放寬）的描述符
                            // 回 EBADF 且不加入動作（已呼叫本機 libSystem 核對）。忽略的話子程序少了描述符，會在匯入或啟動時中止，所以任一動作失敗就不啟動。
                            // 繼承項目的來源放在目標 200+N 之上，最多約 5000 項（200+2N < 10240）；低位描述符被占用時更少，
                            // 10240 以下全部占滿時連不繼承 handle 也無法建立子程序。
                            int action_error = ::posix_spawn_file_actions_init(&actions);
                            const auto add_close = [&](int descriptor) {
                                if (!action_error)
                                    action_error = ::posix_spawn_file_actions_addclose(&actions, descriptor);
                            };
                            const auto move_descriptor = [&](int descriptor, int destination) {
                                if (!action_error)
                                    action_error = ::posix_spawn_file_actions_adddup2(&actions, descriptor, destination);
                                add_close(descriptor);
                            };
                            if(passed_image.fd>=0)move_descriptor(passed_image.fd,192);
                            if(passed_startup.fd>=0)move_descriptor(passed_startup.fd,193);
                            move_descriptor(passed_result, 198);
                            const auto transfer_target=[&](int fd){return (fd>=192 && fd<=198) ||
                                (fd>=200 && static_cast<std::size_t>(fd-200)<passed.size());};
                            if (!transfer_target(pipes[0]))
                                add_close(pipes[0]);
                            if (!transfer_target(pipes[1]))
                                add_close(pipes[1]);
                            for (std::size_t i = 0; i < passed.size(); ++i)
                                move_descriptor(passed[i], static_cast<int>(200 + i));
                            move_descriptor(passed_environment, 195);
                            move_descriptor(passed_session, 194);
                            move_descriptor(passed_token, 196);
                            if (passed_job >= 0)
                                move_descriptor(passed_job, 197);
                            if(passed_terminal.fd>=0){
                                // 最後才接到 0～2（之前的關閉動作可能涉及低位描述元）；來源位於 200+N 之上，不會被其他轉移目標覆寫。
                                for(int stream=0;stream<3 && !action_error;++stream)
                                    action_error=::posix_spawn_file_actions_adddup2(&actions,passed_terminal.fd,stream);
                                add_close(passed_terminal.fd);
                            }
                            // 子引擎與本程序是同一個已授權引擎。本程序已在 4 KiB 頁面時直接以相同頁面大小啟動子程序，
                            // 省去子程序啟動後再以 4 KiB 屬性重新 exec 一次（每個子程序約 15–25 ms）。
                            // 屬性不可用或帶屬性的啟動失敗時，退回原本的啟動方式，由子程序自行切換。
                            auto spawned = -1;
                            launch.event("spawn_begin");
                            // 虛擬主控台的用戶端放進自己的程序群組（後代沿用）：真實終端機的 Ctrl+C 只送給宿主所在的前景程序群組，
                            // 不會傳到另一個主控台的程序；虛擬主控台的 Ctrl+C 由轉接執行緒轉送。設定失敗時照常啟動（只少了這層隔離）。
                            // 虛擬主控台的用戶端：自成程序群組（外層終端的 SIGINT 送不到），SIGINT 恢復預設處置——宿主引擎繼承了
                            // SIG_IGN 時，用戶端仍要接收轉接執行緒送來的 Ctrl+C（忽略 Ctrl+C 的語義另以 --process-ignore-ctrl-c 傳遞）。
                            const auto group_attributes=[&](posix_spawnattr_t& attributes){
                                if(!pseudo_console)return true;
                                short spawn_flags=0;sigset_t defaults;sigemptyset(&defaults);sigaddset(&defaults,SIGINT);
                                return ::posix_spawnattr_getflags(&attributes,&spawn_flags)==0 &&
                                    ::posix_spawnattr_setflags(&attributes,static_cast<short>(spawn_flags|POSIX_SPAWN_SETPGROUP|POSIX_SPAWN_SETSIGDEF))==0 &&
                                    ::posix_spawnattr_setpgroup(&attributes,0)==0 && ::posix_spawnattr_setsigdefault(&attributes,&defaults)==0;
                            };
#if defined(__APPLE__) && defined(__aarch64__)
                            if (!action_error && ::getpagesize() == 4096) {
                                using SetPages = int (*)(posix_spawnattr_t *);
                                static const auto set_pages = reinterpret_cast<SetPages>(
                                    ::dlsym(RTLD_DEFAULT, "posix_spawnattr_set_4k_page_size_np"));
                                posix_spawnattr_t attributes;
                                if (set_pages && ::posix_spawnattr_init(&attributes) == 0) {
                                    if (set_pages(&attributes) == 0 && group_attributes(attributes))
                                        spawned = ::posix_spawn(&child->pid, settings.engine.c_str(), &actions, &attributes,
                                                                argv.data(), environment.data());
                                    ::posix_spawnattr_destroy(&attributes);
                                }
                            }
#endif
                            if (action_error)
                                spawned = action_error;
                            else if (spawned) {
                                posix_spawnattr_t attributes;bool grouped=false;
                                if(pseudo_console && ::posix_spawnattr_init(&attributes)==0){
                                    grouped=group_attributes(attributes);
                                    if(!grouped)::posix_spawnattr_destroy(&attributes);
                                }
                                spawned = ::posix_spawn(&child->pid, settings.engine.c_str(), &actions, grouped ? &attributes : nullptr,
                                                        argv.data(), environment.data());
                                if(grouped)::posix_spawnattr_destroy(&attributes);
                            }
                            if (!spawned)
                                launch.peer(static_cast<std::uint32_t>(child->pid));
                            launch.event("spawn_end");
                            if (trace_process_protocol())
                                std::fprintf(stderr,
                                             "process_protocol_spawn parent=%d child=%d result_original=%d "
                                             "result_source=%d target=198 error=%d diagnostics=%s mapping_session=%s\n",
                                             ::getpid(), child->pid, pipes[1], passed_result, spawned,
                                             child->diagnostics.c_str(), mapping_session().c_str());
                            ::posix_spawn_file_actions_destroy(&actions);
                            ::close(passed_session);
                            ::close(passed_result);
                            ::close(pipes[1]);
                            for (auto fd : passed)
                                ::close(fd);
                            if (passed_job >= 0)
                                ::close(passed_job);
                            ::close(passed_token);
                            ::close(passed_environment);
                            if (spawned) {
                                child->pid = -1;
                                // E2BIG：繼承清單加環境變數超過 kern.argmax；EBADF：描述符達到 OPEN_MAX。子程序尚未啟動，
                                // 都回資源不足。這是本流程的慣例，不是 Windows 的查證結果。
                                fail(spawned == ENOENT ? 2 : (spawned == E2BIG || spawned == ENOMEM || spawned == EBADF) ? 8 : 5);
                            } else {
                                auto record = ProcessRecord::open(mapping_session(),
                                                                  static_cast<std::uint32_t>(child->pid), true);
                                if (!record)
                                    throw HostCallFault("無法保存子程序身分");
                                {
                                    SharedEventLock lock(record->descriptor);
                                    if (shared_object_security(record->descriptor).empty())
                                        set_shared_object_security(record->descriptor, process_security.bytes);
                                    if (shared_object_security(record->descriptor, true).empty())
                                        set_shared_object_security(record->descriptor, thread_security.bytes, true);
                                    record->data->session_number=creation_token->session+1;
                                }
                                // 虛擬主控台記住用戶端：Ctrl+C 轉送與 ClosePseudoConsole 結束用戶端時只處理仍存活的同一程序。
                                if(pseudo_console)
                                    attach_pseudo_console_client(pseudo_console,static_cast<std::uint32_t>(child->pid),[record]{return record->alive();});
                                launch.event("startup_wait_begin");
                                const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(30);
                                ProcessState::Creation creation{child,record,arg(9),0,flags,completion_arguments,
                                    process_security.inherit,thread_security.inherit,job_descriptor>=0,deadline};
                                creation.process_only=image_source!=nullptr;
                                if(completion_arguments){
                                    processes_->creations.emplace(threads_.current,std::move(creation));
                                    launch.event("startup_deferred");launch.result(997);return false;
                                }
                                while (!child->startup_ready && !child->startup_error && !child->job_error &&
                                       !child->exited && std::chrono::steady_clock::now() < deadline) {
                                    child->poll();
                                    poll_handle_transfers(memory, true);
                                    std::this_thread::sleep_for(std::chrono::milliseconds(1));
                                }
                                launch.event("startup_wait_end");
                                if (!child->startup_ready || (job_descriptor >= 0 && !child->job_started) ||
                                    child->job_error) {
                                    fail(child->startup_error ? child->startup_error
                                         : child->job_error   ? child->job_error
                                                              : 1460U);
                                    return false;
                                }
                                if (!image_source && !(flags & 4U)) {
                                    std::uint32_t suspended = 0;
                                    launch.event("resume_begin");
                                    const auto resume_error = remote_process_thread_control(
                                        memory, static_cast<std::uint32_t>(child->pid), 3, suspended);
                                    launch.event("resume_end");
                                    if (resume_error) {
                                        fail(resume_error);
                                        return false;
                                    }
                                }
                                publish_created_process(*processes_,runtime_,memory,x86_,creation);
                                result = 1;
                            }
                        }
                    }
                }
            }
        }
    }
    launch.result(result ? 0U : last_error_);
    return result != 0;
#endif
}
std::uint32_t WindowsServices::local_process_priority_operation(std::uint32_t operation, std::uint32_t &value) {
    if (operation == 0) {
        value = runtime_.process_priority_class;
        return 0;
    }
    if (operation == 2) {
        value = runtime_.priority_boost_disabled ? 1U : 0U;
        return 0;
    }
    if (operation == 3) {
        runtime_.priority_boost_disabled = value != 0;
        if (value)
            for (auto &[id, thread] : threads_.items) {
                (void)id;
                thread.dynamic_priority_boost = 0;
            }
        return 0;
    }
    if (operation != 1)
        return 87;
    auto priority = runtime_.process_priority_class;
    bool background = runtime_.process_background;
    if (value == 0x100000) {
        if (background)
            return 402;
        background = true;
    } else if (value == 0x200000) {
        if (!background)
            return 403;
        background = false;
    } else if (value == 0x20 || value == 0x40 || value == 0x80 || value == 0x4000 || value == 0x8000)
        priority = value;
    else if (value == 0x100)
        return 5; // 尚未提供客體即時排程權限，不冒稱即時成功。
    else
        return 87;
#if defined(__APPLE__)
    if (runtime_.network.external_io) {
        const auto qos = background || priority == 0x40 ? QOS_CLASS_BACKGROUND
                         : priority == 0x4000           ? QOS_CLASS_UTILITY
                         : priority == 0x80             ? QOS_CLASS_USER_INTERACTIVE
                         : priority == 0x8000           ? QOS_CLASS_USER_INITIATED
                                                        : QOS_CLASS_DEFAULT;
        HostExecutionScope probe;
        const auto policy=qos==QOS_CLASS_BACKGROUND?detail::eased_execution_policy():
            qos==QOS_CLASS_UTILITY?ExecutionPolicy::Utility:
            qos==QOS_CLASS_USER_INTERACTIVE?ExecutionPolicy::Interactive:
            qos==QOS_CLASS_USER_INITIATED?ExecutionPolicy::Responsive:ExecutionPolicy::Automatic;
        if (!probe.apply(policy))return 5;
        if (background != runtime_.process_background &&
            ::setpriority(PRIO_DARWIN_PROCESS, 0, background ? PRIO_DARWIN_BG : 0)) {
            return 5;
        }
    }
#elif !defined(_WIN32)
    if (runtime_.network.external_io)
        return 50;
#endif
    runtime_.process_priority_class = priority;
    runtime_.process_background = background;
    if (processes_)
        detail::bump_process_snapshot(*processes_); // 基本優先順序列在其他程序的程序快照
    notify_concurrency_changed();
    return 0;
}
std::optional<std::uint32_t> WindowsServices::invoke_process(GuestState &state, GuestMemory &memory,
                                                             const WindowsServiceDescriptor &service) {
#include "wait_chain.inc"
#include "windows_native_user_process.inc"
#include "windows_native_process_only.inc"
#include "windows_process_logon.inc"
#include "windows_device_drivers.inc"
    if(service.symbol.starts_with("Pss")){
#include "windows_pss_snapshot.inc"
    }
    if(service.family=="crt" || service.family=="msvcrtd.dll"){
#include "windows_crt_process.inc"
    }
    if (service.symbol == "DebugActiveProcess" || service.symbol == "DebugActiveProcessStop" ||
        service.symbol == "WaitForDebugEvent" || service.symbol == "WaitForDebugEventEx" ||
        service.symbol == "ContinueDebugEvent" || service.symbol == "DebugSetProcessKillOnExit" ||
        service.symbol == "DebugBreakProcess" || service.symbol == "DbgUiIssueRemoteBreakin" ||
        (service.symbol.starts_with("DbgUi") && service.symbol != "DbgUiRemoteBreakin") || service.symbol == "NtDebugActiveProcess" || service.symbol == "ZwDebugActiveProcess" ||
        service.symbol == "NtRemoveProcessDebug" || service.symbol == "ZwRemoveProcessDebug" || service.symbol == "NtWaitForDebugEvent" ||
        service.symbol == "ZwWaitForDebugEvent" || service.symbol == "NtDebugContinue" || service.symbol == "ZwDebugContinue")
        return invoke_debugger(state, memory, service);
    if (service.symbol == "GetProcessMitigationPolicy" || service.symbol == "SetProcessMitigationPolicy" ||
        service.symbol == "SetProcessInformation" || service.symbol == "GetProcessInformation" ||
        service.symbol == "GetProcessDEPPolicy" || service.symbol == "SetProcessDEPPolicy" ||
        service.symbol == "GetSystemDEPPolicy")
        return invoke_process_policy(state, memory, service);
    for (const auto name :
         {"CreateJobObjectA", "CreateJobObjectW", "OpenJobObjectA", "OpenJobObjectW", "SetInformationJobObject",
          "QueryInformationJobObject", "AssignProcessToJobObject", "TerminateJobObject", "IsProcessInJob"})
        if (service.symbol == name)
            return invoke_job(state, memory, service);
    const WindowsCall call(state, memory, service);
    const auto symbol = service.symbol;
    if(symbol=="D3DKMTEnumProcesses" || symbol=="D3DKMTGetProcessList"){
#include "windows_kmt_process_list.inc"
    }
    const bool as_user = symbol.starts_with("CreateProcessAsUser");
    const auto arg = [&](unsigned index) { return call(index + (as_user ? 1U : 0U)); };
    std::uint64_t result = 0;
    const auto fail = [&](std::uint32_t error) {
        last_error_ = error;
        result = 0;
    };
#include "windows_application_restart.inc"
#include "windows_application_recovery.inc"
#include "windows_process_termination.inc"
    if (symbol == "GetProcessVersion") {
        // 版本取自目標 EXE 的 OptionalHeader.SubsystemVersion，不是宿主或 Windows 版本。
        // 遠端查詢沿用具身分／權限核對的 PEB 與客體記憶體協定，亦相容既有執行中的程序。
        const auto pid=static_cast<std::uint32_t>(arg(0));std::uint64_t handle=0,scratch=0;
        struct VersionError {std::uint32_t code;};
        try {
            std::uint64_t base=runtime_.image.base;std::uint32_t target_bits=x86_?32U:64U;
            if(pid && pid!=process_id()){
#if !defined(_WIN32)
                if(!processes_)throw VersionError{87};
                auto record=ProcessRecord::open(mapping_session(),pid,false);
                if(!record || !record->alive())throw VersionError{87};
                std::uint32_t access{};{SharedEventLock lock(record->descriptor);access=kernel_security_access(shared_object_security(record->descriptor),0x410U,false);}
                handle=runtime_.allocate_wait_handle();processes_->handles.emplace(handle,Handle{{},false,access,pid,record,record->data->birth});
                std::array<std::uint64_t,5> info{};std::uint32_t found_pid{};
                if(const auto error=process_basic_information(memory,handle,info,found_pid,target_bits))throw VersionError{error};
                if(x86_ && target_bits!=32)throw VersionError{299};
                scratch=allocate_heap(memory,16);if(!scratch)throw VersionError{8};
                std::uint64_t copied{};const auto size=target_bits/8U;
                if(const auto error=process_memory_copy(memory,handle,info[1]+(target_bits==32?8U:16U),scratch,size,false,copied))throw VersionError{error};
                if(copied!=size)throw VersionError{299};base=memory.load(GuestAddress{scratch},static_cast<std::uint8_t>(target_bits));
#else
                throw VersionError{87};
#endif
            }
            const auto read=[&](std::uint64_t offset,unsigned bits){
                if(offset>UINT64_MAX-base)throw VersionError{193};
                if(!handle)return memory.load(GuestAddress{base+offset},static_cast<std::uint8_t>(bits));
                std::uint64_t copied{};const auto size=bits/8U;
                if(const auto error=process_memory_copy(memory,handle,base+offset,scratch,size,false,copied))throw VersionError{error};
                if(copied!=size)throw VersionError{299};return memory.load(GuestAddress{scratch},static_cast<std::uint8_t>(bits));
            };
            if(!base || read(0,16)!=0x5a4d)throw VersionError{193};
            const auto pe=read(60,32);if(pe>UINT32_MAX-76U || read(pe,32)!=0x4550)throw VersionError{193};
            const auto magic=read(pe+24,16);if(magic!=0x10b && magic!=0x20b)throw VersionError{193};
            result=(read(pe+72,16)<<16)|read(pe+74,16);
        }catch(const VersionError& error){fail(error.code);}catch(const SecurityDescriptorError& error){fail(error.code);}
        catch(const MemoryFault&){fail(998);}catch(const std::bad_alloc&){fail(8);}
        if(scratch)free_heap(memory,scratch,state);
#if !defined(_WIN32)
        if(handle)processes_->handles.erase(handle);
#endif
        call.return_to(state,result);return std::nullopt;
    } else if (symbol == "GetProcessIoCounters") {
        if (!arg(1))
            fail(87);
        else
            try {
                memory.check(GuestAddress{arg(1)}, 48, Access::Write);
                process_io::Counters counters;
                const auto error = query_process_io(arg(0), counters);
                if (error)
                    fail(error);
                else {
                    for (unsigned i = 0; i < 6; ++i)
                        memory.store(GuestAddress{arg(1) + 8ULL * i}, 64, counters.values[i]);
                    result = 1;
                }
            } catch (const MemoryFault &) {
                fail(998);
            }
        call.return_to(state, result);
        return std::nullopt;
    }
    if (symbol == "CheckRemoteDebuggerPresent") {
        const auto pid = process_handle_pid(arg(0), 0x400);
        if (process_object_type(arg(0)) != u"Process")
            fail(6);
        else if (!pid)
            fail(5);
        else if (!arg(1))
            fail(87);
        else
            try {
                memory.check(GuestAddress{arg(1)}, 4, Access::Write);
                bool present=false;
                const auto error=query_process_debug_state(memory,arg(0),present);
                if (error)
                    fail(error);
                else {
                    memory.store(GuestAddress{arg(1)}, 32, present);
                    result = 1;
                }
            } catch (const MemoryFault &) {
                fail(998);
            }
        call.return_to(state, result);
        return std::nullopt;
    }
#if defined(_WIN32)
    fail(50);
#else
    if (symbol == "GetPriorityClass" || symbol == "SetPriorityClass" || symbol == "GetProcessPriorityBoost" ||
        symbol == "SetProcessPriorityBoost") {
        const bool setting = symbol.starts_with("Set"), boost = symbol.ends_with("PriorityBoost");
        auto pid = process_handle_pid(arg(0), setting ? 0x200U : 0x400U);
        if (!pid && !setting)
            pid = process_handle_pid(arg(0), 0x1000);
        if (process_object_type(arg(0)) != u"Process")
            fail(6);
        else if (!pid)
            fail(5);
        else if (!setting && boost && !arg(1))
            fail(87);
        else if (setting && !boost && (arg(1) == 0x100000 || arg(1) == 0x200000) && !current_process_handle(arg(0)))
            fail(87);
        else {
            if (!setting && boost)
                memory.check(GuestAddress{arg(1)}, 4, Access::Write);
            std::uint32_t value = static_cast<std::uint32_t>(arg(1));
            const auto error =
                process_priority_operation(memory, pid, boost ? (setting ? 3U : 2U) : (setting ? 1U : 0U), value);
            if (error)
                fail(error);
            else if (setting)
                result = 1;
            else if (boost) {
                memory.store(GuestAddress{arg(1)}, 32, value);
                result = 1;
            } else
                result = value;
        }
    } else if (symbol == "GetProcessHandleCount") {
        auto pid = process_handle_pid(arg(0), 0x400);
        if (!pid)
            pid = process_handle_pid(arg(0), 0x1000);
        if (!pid)
            fail(process_object_type(arg(0)) == u"Process" ? 5U : 6U);
        else if (!arg(1))
            fail(87);
        else {
            memory.check(GuestAddress{arg(1)}, 4, Access::Write);
            std::uint32_t count = 0;
            const auto error = query_process_handle_count(memory, pid, count);
            if (error)
                fail(error);
            else {
                memory.store(GuestAddress{arg(1)}, 32, count);
                result = 1;
            }
        }
    } else if (symbol == "SetProcessAffinityUpdateMode" || symbol == "QueryProcessAffinityUpdateMode") {
        // 只接受本程序的 handle；旗標只有 PROCESS_AFFINITY_ENABLE_AUTO_UPDATE（1）。Query 的輸出可省略。
        if (!current_process_handle(arg(0)))
            fail(87);
        else if (symbol == "SetProcessAffinityUpdateMode") {
            if (static_cast<std::uint32_t>(arg(1)) & ~1U)
                fail(87);
            else {
                runtime_.process_affinity_update_mode = static_cast<std::uint32_t>(arg(1));
                result = 1;
            }
        } else {
            if (arg(1)) {
                memory.check(GuestAddress{arg(1)}, 4, Access::Write);
                memory.store(GuestAddress{arg(1)}, 32, runtime_.process_affinity_update_mode);
            }
            result = 1;
        }
    } else if (symbol == "GetProcessAffinityMask" || symbol == "SetProcessAffinityMask") {
        const bool setting = symbol.starts_with("Set");
        if (process_object_type(arg(0)) != u"Process")
            fail(6);
        else if (!(setting ? process_handle_pid(arg(0), 0x200) != 0
                           : (process_handle_pid(arg(0), 0x400) != 0 || process_handle_pid(arg(0), 0x1000) != 0)))
            fail(5);
        else if (!current_process_handle(arg(0)))
            fail(50);
        else if (setting) {
            // 遮罩是客體可見處理器；程序親和性以 vCPU 槽位保存（見 visible_processors.hpp）。
            const auto visible = visible_processors(runtime_.processor_count, x86_);
            if (!arg(1) || (arg(1) & ~visible.mask()) || !set_process_affinity(state, visible.fold(arg(1))))
                fail(87);
            else
                result = 1;
        } else if (!arg(1) || !arg(2))
            fail(87);
        else {
            const unsigned unit = x86_ ? 4 : 8;
            const std::uint8_t width = x86_ ? 32 : 64;
            memory.check(GuestAddress{arg(1)}, unit, Access::Write);
            memory.check(GuestAddress{arg(2)}, unit, Access::Write);
            const auto visible = visible_processors(runtime_.processor_count, x86_);
            memory.store(GuestAddress{arg(1)}, width, visible.expand(runtime_.process_affinity));
            memory.store(GuestAddress{arg(2)}, width, visible.mask());
            result = 1;
        }
    } else if (symbol == "SetProcessShutdownParameters") {
        const auto level = static_cast<std::uint32_t>(arg(0)), flags = static_cast<std::uint32_t>(arg(1));
        if (level > 0x4ff || (flags & ~1U))
            fail(87);
        else {
            runtime_.shutdown_level = level;
            runtime_.shutdown_flags = flags;
            result = 1;
        }
    } else if (symbol == "GetProcessShutdownParameters") {
        if (!arg(0) || !arg(1))
            fail(87);
        else {
            memory.check(GuestAddress{arg(0)}, 4, Access::Write);
            memory.check(GuestAddress{arg(1)}, 4, Access::Write);
            memory.store(GuestAddress{arg(0)}, 32, runtime_.shutdown_level);
            memory.store(GuestAddress{arg(1)}, 32, runtime_.shutdown_flags);
            result = 1;
        }
    } else if (symbol == "ProcessIdToSessionId") {
        const auto pid = static_cast<std::uint32_t>(arg(0));
        if (!arg(1) || !pid)
            fail(87);
        else {
            const bool local=pid==process_id();
            bool known=local;
            std::uint32_t session=windows_session::console;
            if(local){
                initialize_tokens();
                session=runtime_.token_objects.at(1).session;
            }
#if !defined(_WIN32)
            const auto read_session=[&](const std::shared_ptr<ProcessRecord>& record) {
                if(!record)return;
                const SharedEventLock lock(record->descriptor);
                if(record->data->session_number)session=record->data->session_number-1;
            };
#endif
            if (!known && processes_)
                for (const auto &child : processes_->children) {
                    child->poll();
                    if (static_cast<std::uint32_t>(child->pid) == pid && !child->exited) {
                        known = true;
#if !defined(_WIN32)
                        read_session(child->record);
#endif
                        break;
                    }
                }
            if (!known) {
#if !defined(_WIN32)
                const auto record=processes_?ProcessRecord::open(mapping_session(),pid,false):nullptr;
                known=record && record->alive();
                if(known)read_session(record);
#else
                known=remote_process_available(pid);
#endif
            }
            if (!known)
                fail(87);
            else {
                memory.store(GuestAddress{arg(1)}, 32, session);
                result = 1;
            }
        }
    } else if (symbol == "InitializeProcThreadAttributeList") {
        const auto count = static_cast<std::uint32_t>(arg(1));
        const unsigned width = x86_ ? 4 : 8;
        if (!arg(3) || arg(2) || !count || count > 64)
            fail(87);
        else {
            const auto capacity = memory.load(GuestAddress{arg(3)}, static_cast<std::uint8_t>(width * 8)),
                       needed = 16 + std::uint64_t{count} * 3 * width;
            memory.store(GuestAddress{arg(3)}, static_cast<std::uint8_t>(width * 8), needed);
            if (!arg(0) || capacity < needed)
                fail(122);
            else {
                memory.write(GuestAddress{arg(0)}, std::vector<std::uint8_t>(static_cast<std::size_t>(needed)));
                memory.store(GuestAddress{arg(0)}, 32, 0x54544158);
                memory.store(GuestAddress{arg(0) + 4}, 32, count);
                result = 1;
            }
        }
    } else if (symbol == "DeleteProcThreadAttributeList") {
        if (arg(0))
            memory.store(GuestAddress{arg(0)}, 32, 0);
    } else if (symbol == "UpdateProcThreadAttribute") {
        const unsigned width = x86_ ? 4 : 8;
        const auto attribute = arg(2), size = arg(4);
        if (!arg(0) || arg(1) || !arg(3) || arg(5) || arg(6))
            fail(87);
        else if (memory.load(GuestAddress{arg(0)}, 32) != 0x54544158)
            fail(87);
        else {
            const auto count = memory.load(GuestAddress{arg(0) + 4}, 32),
                       used = memory.load(GuestAddress{arg(0) + 8}, 32);
            if (!count || count > 64 || used > count)
                fail(87);
            else if (attribute != 0x20002 && attribute != 0x2000d && attribute != 0x2000e && attribute != 0x20016)
                fail(50);
            else if (attribute == 0x2000e ? size != 4 : attribute == 0x20016 ? size != width : (!size || size % width || size / width > 4096))
                fail(24);
            else if (attribute == 0x2000e && (memory.load(GuestAddress{arg(3)}, 32) & ~7U))
                fail(87);
            else if (attribute == 0x2000e && (memory.load(GuestAddress{arg(3)}, 32) & 4U))
                fail(50);
            else {
                bool duplicate = false;
                for (std::uint64_t i = 0; i < used; ++i)
                    duplicate |= memory.load(GuestAddress{arg(0) + 16 + i * 3 * width},
                                             static_cast<std::uint8_t>(width * 8)) == attribute;
                if (duplicate)
                    fail(698);
                else if (used == count)
                    fail(122);
                else {
                    memory.check(GuestAddress{arg(3)}, static_cast<std::size_t>(size), Access::Read);
                    const auto entry = arg(0) + 16 + used * 3 * width;
                    memory.check(GuestAddress{entry}, 3 * width, Access::Write);
                    memory.store(GuestAddress{entry}, static_cast<std::uint8_t>(width * 8), attribute);
                    memory.store(GuestAddress{entry + width}, static_cast<std::uint8_t>(width * 8), arg(3));
                    memory.store(GuestAddress{entry + 2 * width}, static_cast<std::uint8_t>(width * 8), size);
                    memory.store(GuestAddress{arg(0) + 8}, 32, used + 1);
                    result = 1;
                }
            }
        }
    } else if (symbol == "DuplicateHandle") {
        const bool pseudo = arg(1) == (x86_ ? UINT32_MAX : UINT64_MAX);
        if (pseudo && !processes_)
            processes_ = std::make_shared<ProcessState>();
        const auto source = processes_ ? processes_->handles.find(arg(1)) : std::map<std::uint64_t, Handle>::iterator{};
        if (!processes_ || (!pseudo && source == processes_->handles.end()) || !current_process_handle(arg(0), 0x40) ||
            !current_process_handle(arg(2), 0x40))
            fail(6);
        else if (!arg(3) || (arg(6) & ~3U))
            fail(87);
        else if (!(arg(6) & 2) && (arg(4) & ~(pseudo ? kernel_pseudo_access(false) : source->second.access)))
            fail(5);
        else if ((arg(6) & 1) && (runtime_.handle_flags[arg(1)] & 2U))
            fail(5);
        else {
            memory.check(GuestAddress{arg(3)}, x86_ ? 4 : 8, Access::Write);
            const auto handle = runtime_.allocate_wait_handle();
            auto copy = pseudo ? Handle{{}, false, kernel_pseudo_access(false), 0, processes_->record} : source->second;
            if (!(arg(6) & 2))
                copy.access = static_cast<std::uint32_t>(arg(4));
            processes_->handles.emplace(handle, std::move(copy));
            runtime_.handle_flags[handle] = arg(5) ? 1 : 0;
            memory.store(GuestAddress{arg(3)}, x86_ ? 32 : 64, handle);
            result = 1;
            if ((arg(6) & 1) && !pseudo) {
                processes_->handles.erase(source);
                runtime_.handle_flags.erase(arg(1));
            }
        }
    } else if (symbol == "OpenProcess") {
        try {
            const auto pid = static_cast<std::uint32_t>(arg(2)), rights = static_cast<std::uint32_t>(arg(0));
            if (!pid)
                fail(87);
            else if (rights & 0x1000000U)
                fail(1314);
            else if (rights & ~0xf21fffffU)
                fail(50);
            else if (processes_ && processes_->handles.size() >= 1024)
                fail(8);
            else if (!processes_) {
                if (pid != process_id())
                    fail(5);
                else {
                    const auto granted = kernel_security_access(runtime_.process_security_descriptor, rights, false);
                    processes_ = std::make_shared<ProcessState>();
                    result = runtime_.allocate_wait_handle();
                    processes_->handles.emplace(result, Handle{{}, false, granted});
                    runtime_.handle_flags[result] = arg(1) ? 1 : 0;
                }
            } else {
                const auto child =
                    std::find_if(processes_->children.begin(), processes_->children.end(),
                                 [&](const auto &item) { return static_cast<std::uint32_t>(item->pid) == pid; });
                std::shared_ptr<ProcessRecord> known;
                if (pid != process_id())
                    for (const auto &item : processes_->opened)
                        if (item && item->data->pid == pid && item->lifetime && item->lifetime->alive())
                            known = item;
                // 沒有這個 PID 的程序回 ERROR_INVALID_PARAMETER；宿主上有但不屬於本沙箱的程序回 ERROR_ACCESS_DENIED。
                if (pid != process_id() && !known && child == processes_->children.end() && !remote_process_available(pid))
                    fail(process_identity::query(pid).error == 87 ? 87U : 5U);
                else {
                    result = runtime_.allocate_wait_handle();
                    const auto birth = pid == process_id() ? 0 : known ? known->data->birth : process_debugger::query(pid).identity;
                    auto record = pid == process_id() ? processes_->record
                                  : known             ? known
                                                      : ProcessRecord::open(mapping_session(), pid, false);
                    if (record && !known && pid != process_id())
                        processes_->opened[processes_->opened_next++ % processes_->opened.size()] = record;
                    // 已結束的子程序在宿主上查不到，但只要還有 handle 持有它，程序物件就存在：沿用建立時的共享紀錄。
                    if (!record && pid != process_id() && child != processes_->children.end() && child->use_count() > 1)
                        record = (*child)->record;
                    std::uint32_t granted{};
                    if (record) {
                        SharedEventLock lock(record->descriptor);
                        granted = kernel_security_access(shared_object_security(record->descriptor), rights, false);
                    } else if (pid == process_id())
                        granted = kernel_security_access(runtime_.process_security_descriptor, rights, false);
                    else
                        throw SecurityDescriptorError{87}; // 子程序已結束且沒有 handle 持有它：程序物件不存在。
                    processes_->handles.emplace(
                        result,
                        Handle{pid == process_id() || child == processes_->children.end() ? std::shared_ptr<Child>{}
                                                                                          : *child,
                               false, granted, pid != process_id() && child == processes_->children.end() ? pid : 0U,
                               std::move(record), birth});
                    runtime_.handle_flags[result] = arg(1) ? 1 : 0;
                }
            }
        } catch (const SecurityDescriptorError &error) {
            fail(error.code);
            result = 0;
        } catch (const std::bad_alloc &) {
            fail(8);
            result = 0;
        }
    } else if (symbol.starts_with("CreateProcess")) {
        std::array<std::uint64_t, 10> arguments{};
        for (unsigned i = 0; i < arguments.size(); ++i)
            arguments[i] = arg(i);
        const NativeProcessParameters* native=nullptr;
        const ProcessImageSource* image_source=nullptr;
        if(service.family=="internal-native-process"){
#if !defined(_WIN32)
            if(!processes_){last_error_=50;call.return_to(state,0);return std::nullopt;}
            const auto found=processes_->native_parameters.find(threads_.current);
            if(found==processes_->native_parameters.end()){last_error_=87;call.return_to(state,0);return std::nullopt;}native=&found->second;
#else
            last_error_=50;call.return_to(state,0);return std::nullopt;
#endif
        }
        if(service.family=="internal-native-process-only"){
#if !defined(_WIN32)
            if(!processes_){last_error_=50;call.return_to(state,0);return {};}
            const auto found=processes_->native_images.find(threads_.current);
            if(found==processes_->native_images.end()){last_error_=87;call.return_to(state,0);return {};}
            image_source=&found->second;
#else
            last_error_=50;call.return_to(state,0);return {};
#endif
        }
        result = create_guest_process(memory, arguments, symbol.ends_with('W'), as_user, as_user ? call(0) : 0,0,as_user?11U:10U,native,image_source);
#if !defined(_WIN32)
        if(processes_ && processes_->creations.contains(threads_.current)){
            auto& thread=threads_.items.at(threads_.current);thread.status=ThreadStatus::Waiting;
            thread.wait={};thread.wait.kind=ThreadWaitKind::ProcessCreation;
            thread.wait.deadline=(runtime_.host_clock?detail::monotonic_ticks():runtime_.clock_ticks)+10000;
            schedule(state,memory);return std::nullopt;
        }
#endif
    } else if ((symbol == "GetExitCodeProcess" || symbol == "GetProcessId") && current_process_handle(arg(0))) {
        if (!current_process_handle(arg(0), 0x400) && !current_process_handle(arg(0), 0x1000))
            fail(5);
        else if (symbol == "GetProcessId")
            result = process_id();
        else {
            memory.store(GuestAddress{arg(1)}, 32, 259);
            result = 1;
        }
    } else {
        auto found = processes_ ? processes_->handles.find(arg(0)) : std::map<std::uint64_t, Handle>::iterator{};
        if (!processes_ || found == processes_->handles.end())
            fail(6);
        else {
            if(symbol=="GetThreadId" || symbol=="GetExitCodeThread" || symbol=="GetProcessIdOfThread"){
                auto& object=found->second;
                if(!object.thread)fail(6);
                else if(!(object.access&0x840U))fail(5);
                else{
                    resolve_thread_record(object,mapping_session());
                    if(symbol=="GetProcessIdOfThread"){
                        result=object.record?object.record->data->pid:object.child?static_cast<std::uint32_t>(object.child->pid):object.remote_pid;
                        if(!result)fail(6);call.return_to(state,result);return std::nullopt;
                    }
                    if(object.record && object.record->data->object_kind){
                        if(symbol=="GetThreadId")result=object.record->thread_identifier();
                        else{
                            if(!arg(1))fail(87);
                            // 宿主程序異常結束（訊號）而未回報狀態：與等待邏輯一致視為已結束，結束碼沿用子程序故障的 0xC0000001。
                            else if(!object.record->exited() && !object.record->alive()){object.record->finish(0xC0000001U);memory.store(GuestAddress{arg(1)},32,object.record->data->code);result=1;}
                            else{memory.store(GuestAddress{arg(1)},32,object.record->exited()?object.record->data->code:259U);result=1;}
                        }
                        call.return_to(state,result);return std::nullopt;
                    }
                }
                if(last_error_ && !result && (!object.thread || !(object.access&0x840U))){call.return_to(state,0);return std::nullopt;}
            }
            if (found->second.remote_pid) {
                const auto &record = found->second.record;
                if (!(found->second.access & (found->second.thread ? 0x840U : 0x1400U)))
                    fail(5);
                else if (symbol == (found->second.thread ? "GetThreadId" : "GetProcessId"))
                    result = found->second.thread && found->second.remote_tid ? found->second.remote_tid
                                                                              : found->second.remote_pid;
                else if (found->second.debug_life &&
                         symbol == (found->second.thread ? "GetExitCodeThread" : "GetExitCodeProcess")) {
                    memory.store(GuestAddress{arg(1)}, 32,
                                 found->second.debug_life->exited ? found->second.debug_life->code : 259);
                    result = 1;
                } else if (symbol == (found->second.thread ? "GetExitCodeThread" : "GetExitCodeProcess") && record) {
                    // 宿主程序異常結束（訊號）而未回報狀態：與等待邏輯一致視為已結束，結束碼沿用子程序故障的 0xC0000001，
                    // 不讓父程序（例如 Steam 查詢崩潰的 webhelper）因此中止。
                    if (!record->exited() && !record->alive()) {
                        if (local_plain_service_) throw LocalServiceRefused{}; // 補記結束狀態會喚醒等待者。
                        record->finish(0xC0000001U);
                    }
                    memory.store(GuestAddress{arg(1)}, 32, record->exited() ? record->data->code : 259U);
                    result = 1;
                } else
                    fail(50);
                call.return_to(state, result);
                return std::nullopt;
            }
            if (!found->second.child) {
                fail(5);
                call.return_to(state, result);
                return std::nullopt;
            }
            const auto rights = found->second.access;
            if ((symbol == "GetProcessId" || symbol == "GetExitCodeProcess" || symbol == "GetPriorityClass") &&
                !(rights & 0x1400)) {
                fail(5);
                call.return_to(state, result);
                return std::nullopt;
            }
            auto &child = *found->second.child;
            if (local_plain_service_ && !child.exited) throw LocalServiceRefused{}; // 收回子程序要由完整路徑解析等待。
            child.poll();
            if (symbol == "GetExitCodeProcess" || symbol == "GetExitCodeThread") {
                memory.store(GuestAddress{arg(1)}, 32, child.exited ? child.exit_code : 259);
                result = 1;
            } else if (symbol == "GetProcessId" || symbol == "GetThreadId")
                result = static_cast<std::uint32_t>(child.pid);
            else if (symbol == "WaitForInputIdle") {
                if (!child.gui) {
                    last_error_ = 1471;
                    result = UINT32_MAX;
                } else if (child.idle || child.exited)
                    result = 0;
                else if (!arg(1))
                    result = 258;
                else {
                    auto &thread = threads_.items.at(threads_.current);
                    thread.status = ThreadStatus::Waiting;
                    thread.wait = {};
                    thread.wait.kind = ThreadWaitKind::ProcessInputIdle;
                    thread.wait.handles = {arg(0)};
                    thread.wait.deadline =
                        static_cast<std::uint32_t>(arg(1)) == UINT32_MAX
                            ? UINT64_MAX
                            : runtime_.clock_ticks +
                                  static_cast<std::uint64_t>(static_cast<std::uint32_t>(arg(1))) * 10000;
                    schedule(state, memory);
                    return std::nullopt;
                }
            } else
                throw HostCallFault("未知子程序服務");
        }
    }
#endif
    call.return_to(state, result);
    return std::nullopt;
}
} // namespace x64arm
