#include "ansi_codepage.hpp"
#include "file_read_prefetch.hpp"
#include "native_segments.hpp"
#include "parallel_mapping_lock.hpp"
#include "x64arm/process_io.hpp"
#include "idle_cost.hpp"
#include "x64arm/windows_services.hpp"
#include "remote_process_batch.hpp"
#include "windows_file_copy.hpp"
#include "default_pipe_acl.hpp"
#include "mailslot_path.hpp"
#include "x64arm/windows_default_environment.hpp"
#include "service_callback_task.hpp"
#include "x64arm/windows_security_attributes.hpp"
#include "x64arm/security_access.hpp"
#include "x64arm/serial.hpp"
#include "x64arm/windows_raw_input.hpp"
#include "x64arm/unicode.hpp"
#include "x64arm/shared_wake.hpp"
#include "x64arm/startup_profile.hpp"
#include <algorithm>
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <string_view>
#include <unistd.h>

namespace x64arm {
namespace {
// 管道建立失敗的診斷，預設輸出供事後判讀。未設定 X64ARM_TRACE_PIPE_CREATE 時只略過具名管道路徑的輪詢常態
// （CreateFile／CreateNamedPipe 的 2、5、231）；CreatePipe 沒有輪詢常態，任何失敗都輸出。
// 設為 0 全部關閉，設為其他值連輪詢常態也輸出。
void trace_pipe_create_failure(std::uint32_t pid,std::string_view api,std::uint32_t error,std::size_t files){
    static const char* const setting=std::getenv("X64ARM_TRACE_PIPE_CREATE");
    if(setting && setting[0]=='0' && !setting[1])return;
    if(!setting && api!="CreatePipe" && (error==2 || error==5 || error==231))return;
    std::fprintf(stderr,"[pipe_create_failure] pid=%u api=%.*s error=%u files=%zu\n",pid,static_cast<int>(api.size()),api.data(),error,files);
}
}
std::uint32_t WindowsServices::file_io_status(std::uint32_t error) {
    switch (error) {
    case 1: return 0xc0000010;
    case 2: return 0xc0000034;
    case 3: return 0xc000003a;
    case 4: return 0xc000011f;
    case 6: return 0xc0000008;
    case 13: return 0xc000003e;
    case 19: return 0xc00000a2;
    case 31: return 0xc0000001;
    case 112: return 0xc000007f;
    case 154: return 0xc0000086;
    case 4390: return 0xc0000275;
    case 4393: return 0xc0000278;
    case 4394: return 0xc0000277;
    case 50: return 0xc00000bb;
    case 158: return 0xc000007e;
    case 267: return 0xc0000103;
    case 0:
        return 0;
    case 5:
        return 0xc0000022;
    case 8:
        return 0xc0000017;
    case 122:
        return 0xc0000023;
    case 998:
        return 0xc0000005;
    case 33:
        return 0xc0000054;
    case 38:
        return 0xc0000011;
    case 234:
        return 0x80000005;
    case 109:
        return 0xc000014b;
    case 233:
        return 0xc00000b0;
    case 232:
        return 0xc00000b1;
    case 536:
        return 0xc00000b3;
    case 995:
        return 0xc0000120;
    case 1022:
        return 0x10c;
    case 121:
        return 0xc00000b5;
    case 1117:
        return 0xc0000185;
    case 1167:
        return 0xc000009d;
    default:
        return 0xc000000d;
    }
}
namespace {
std::uint32_t pipe_error(std::uint32_t status) {
    switch (status) {
    case 0:
        return 0;
    case 0xc0000022:
        return 5;
    case 0xc0000017:
        return 8;
    case 0xc0000023:
        return 122;
    case 0xc0000005:
        return 998;
    case 0xc0000054:
    case 0xc0000055:
        return 33;
    case 0xc0000011:
        return 38;
    case 0x80000005:
        return 234;
    case 0xc000014b:
        return 109;
    case 0xc00000b0:
        return 233;
    case 0xc00000b1:
        return 232;
    case 0xc00000b3:
        return 536;
    case 0xc0000120:
        return 995;
    case 0x10c:
        return 1022;
    case 0xc00000b5:
        return 121;
    case 0xc0000185:
        return 1117;
    case 0xc000009d:
        return 1167;
    case 0x103:
        return 996;
    default:
        return 87;
    }
}
} // namespace
std::optional<std::uint32_t> WindowsServices::invoke_overlapped_result(GuestState& state,GuestMemory& memory,const WindowsServiceDescriptor& service) {
    const WindowsCall arg(state,memory,service);
    const bool extended=service.symbol=="GetOverlappedResultEx",winsock=service.symbol=="WSAGetOverlappedResult";
    // Win64 的 BOOL 仍為 32 bits；堆疊參數的上半部沒有值的語義。
    const bool alertable=extended && static_cast<std::uint32_t>(arg(4))!=0;
    const auto unit=x86_?4U:8U;const auto bits=static_cast<std::uint8_t>(unit*8);
    auto& thread=threads_.items.at(threads_.current);
    const auto done=[&](std::uint64_t value,std::uint32_t error=0){thread.wait={};if(error)last_error_=error;arg.return_to(state,value);return std::optional<std::uint32_t>{};};
    try {
        const bool socket=runtime_.network.sockets.contains(arg(0));
        const auto notification=address_notifications_.find(arg(0));
        if(winsock && !runtime_.network.startups)return done(0,10093);
        if(winsock?!socket:(!socket && notification==address_notifications_.end() && !files_.contains(arg(0))))return done(0,winsock?10038:6);
        if(!arg(1) || !arg(2) || (winsock && !arg(4)))return done(0,winsock?10014:87);
        memory.check(GuestAddress{arg(1)},x86_?20:32,Access::Read);memory.check(GuestAddress{arg(2)},4,Access::Write);
        if(winsock)memory.check(GuestAddress{arg(4)},4,Access::Write);
        if(notification!=address_notifications_.end() && notification->second.overlapped!=arg(1))return done(0,87);
        const bool resumed=thread.wait.kind==ThreadWaitKind::FileIo && thread.wait.handles.size()==3 && thread.wait.handles[0]==arg(0) && thread.wait.handles[1]==arg(1);
        if(resumed && thread.wait.handles[2] && !runtime_.wait_objects.contains(thread.wait.handles[2]) && !file_io_signaled(thread.wait.handles[2]).has_value())return done(0,6);
        if(resumed && thread.wait.timed_out)return done(0,258);
        if(resumed && thread.wait.alertable && !thread.apcs.empty()){
            thread.wait={};if(dispatch_user_apc(state,memory,0))return std::nullopt;
        }
        if(socket)poll_network_io(memory);
        else if(notification!=address_notifications_.end())poll_address_notifications(memory);
        else if(!local_plain_service_){if(files_.at(arg(0)).metadata.attributes&0x10U)poll_directory_notifications();poll_file_io(memory);}
        const auto status=static_cast<std::uint32_t>(memory.load(GuestAddress{arg(1)},bits));
        // 協調者本地只取回已完成的結果；還在進行的要求可能要登記等待，交回完整路徑。
        if(local_plain_service_ && status==0x103U)throw LocalServiceRefused{};
        if(status==0x103) {
            const auto timeout=extended?static_cast<std::uint32_t>(arg(3)):static_cast<std::uint32_t>(arg(3))?UINT32_MAX:0U;
            if(!timeout || (resumed && thread.wait.signaled))return done(0,996);
            const auto event=memory.load(GuestAddress{arg(1)+(x86_?16:24)},bits)&~UINT64_C(1);
            if(event){const auto found=runtime_.wait_objects.find(event);if(found==runtime_.wait_objects.end() || found->second.kind!=WaitObject::Kind::Event)return done(0,6);if(!(found->second.access&0x100000U))return done(0,5);}
            if(alertable && !thread.apcs.empty()){
                thread.wait={};if(dispatch_user_apc(state,memory,0))return std::nullopt;
            }
            if(!resumed) {
                thread.wait={};thread.wait.kind=ThreadWaitKind::FileIo;
                thread.wait.handles={arg(0),arg(1),event?event:notification!=address_notifications_.end()?0:arg(0)};
                thread.wait.alertable=alertable;
                const auto duration=std::uint64_t{timeout}*10000;
                thread.wait.deadline=timeout==UINT32_MAX || duration>UINT64_MAX-runtime_.clock_ticks?UINT64_MAX:runtime_.clock_ticks+duration;
            }
            thread.status=ThreadStatus::Waiting;schedule(state,memory);return std::nullopt;
        }
        if(!winsock)memory.store(GuestAddress{arg(2)},32,memory.load(GuestAddress{arg(1)+unit},bits));
        if(status) {
            auto error=pipe_error(status);
            if(socket)error=winsock?socket_io_error(status):status==0xc000020d?64U:status==0xc0000241?1236U:status==0xc000009a?1450U:status==0xc00000b5?121U:status==0xc000000d?87U:socket_io_error(status);
            if(winsock){const auto completed=runtime_.network.completion_errors.find(arg(1));if(completed!=runtime_.network.completion_errors.end() && completed->second.first==arg(0) && socket_io_status(completed->second.second)==status)error=completed->second.second;}
            return done(0,error);
        }
        if(winsock){memory.store(GuestAddress{arg(2)},32,memory.load(GuestAddress{arg(1)+unit},bits));const auto flags=runtime_.network.completion_flags.find(arg(1));memory.store(GuestAddress{arg(4)},32,flags!=runtime_.network.completion_flags.end() && flags->second.first==arg(0)?flags->second.second:0);}
        return done(1);
    }catch(const MemoryFault&){return done(0,winsock?10014:998);}catch(const std::bad_alloc&){return done(0,8);}
}
std::optional<bool> WindowsServices::file_io_signaled(std::uint64_t handle) {
    if (handle == 0x100 && console_handle(handle))
        return console_input_ready(handle);
    if (const auto file = files_.find(handle); file != files_.end())
        return file->second.io_signaled;
    if (const auto socket = runtime_.network.sockets.find(handle); socket != runtime_.network.sockets.end())
        return socket->second->io_signaled;
    return {};
}
bool WindowsServices::resident_file_wait_pending(std::uint64_t handle) const noexcept {
    static const bool enabled=[] {
        const auto* value=std::getenv("X64ARM_RESIDENT_BLOCK_FILE_WAIT");
        return !value || std::string_view(value)!="0";
    }();
    if(!enabled)return false;
    // 協調者獨佔寫入 I/O 狀態。單槽只登記等待；完成與逾時由既有排程器解析。
    const auto file=files_.find(handle);
    return file!=files_.end() && !file->second.io_signaled;
}
std::uint32_t WindowsServices::bind_file_completion_port(std::uint64_t handle,std::uint64_t port,
        std::uint64_t key,bool replace) {
    const auto file=files_.find(handle);const auto socket=runtime_.network.sockets.find(handle);
    if(file==files_.end() && socket==runtime_.network.sockets.end())return 6;
    if(port && !runtime_.completion_ports.contains(port))return 6;
    if(port && !(runtime_.completion_ports.at(port).access&2U))return 5;
    const auto previous=file!=files_.end()?file->second.completion_port:socket->second->completion_port;
    if(!replace && (!port || (previous && previous!=port)))return 87;
    if(!replace && previous)return 0; // 同一關聯不得藉重複呼叫改寫 completion key。
    if(file!=files_.end())for(auto& [id,item]:files_){
        (void)id;if(item.object==file->second.object){item.completion_port=port;item.completion_key=port?key:0;}
    }
    if(socket!=runtime_.network.sockets.end()){socket->second->completion_port=port;socket->second->completion_key=port?key:0;}
    return 0;
}
std::uint32_t WindowsServices::set_file_completion_modes(std::uint64_t handle,std::uint32_t modes) {
    if(modes&~3U)return 87;
    const auto file=files_.find(handle);const auto socket=runtime_.network.sockets.find(handle);
    if(file==files_.end() && socket==runtime_.network.sockets.end())return 6;
    if(file!=files_.end())for(auto& [id,item]:files_){
        (void)id;if(item.object==file->second.object)item.completion_modes|=modes;
    }
    if(socket!=runtime_.network.sockets.end())socket->second->completion_modes|=modes;
    return 0;
}
void WindowsServices::set_file_io_signaled(std::uint64_t handle, bool signaled) {
    if (const auto file = files_.find(handle); file != files_.end()) {
        if (signaled && (file->second.completion_modes & 2))
            return;
        // 每個檔案物件建立時各自配置 directory，複製控制代碼才共用（FileHandle::directory）：計數為 1 表示沒有其他 handle
        // 指向同一檔案物件，不必掃描全部檔案。每次同步 ReadFile 呼叫兩次，上萬個 handle 時全表掃描是主要成本。
        if (file->second.directory && file->second.directory.use_count() == 1) {
            file->second.io_signaled = signaled;
            return;
        }
        for (auto &[id, item] : files_) {
            (void)id;
            if (item.object == file->second.object)
                item.io_signaled = signaled;
        }
    } else if (const auto socket = runtime_.network.sockets.find(handle); socket != runtime_.network.sockets.end()) {
        if (!signaled || !(socket->second->completion_modes & 2))
            socket->second->io_signaled = signaled;
    }
}
std::optional<std::uint64_t> WindowsServices::file_io_poll_deadline(const SharedWake* wake) const {
    auto deadline=UINT64_MAX;
    // 目錄變更（ReadDirectoryChangesW）由 poll_file_io 依宿主監看結果完成，沒有即時性要求：有共用喚醒時最多 50 ms
    // 核對一次，不讓整個程序退回每 1 ms 短輪詢。X64ARM_LAZY_EXTERNAL_WAIT=0 恢復短輪詢。
    static const bool lazy_directory=[] {const auto* value=std::getenv("X64ARM_LAZY_EXTERNAL_WAIT");return !value || std::string_view(value)!="0";}();
    for(const auto& io:pending_file_io_){
        if(io.done)continue;
        if(lazy_directory && wake && runtime_.host_clock &&
           (io.kind==PendingFileIo::Kind::Directory || io.kind==PendingFileIo::Kind::ProviderChange) &&
           io.attempted && io.result.pending && !io.result.error){
            deadline=std::min(deadline,runtime_.clock_ticks+UINT64_C(500000));continue;
        }
        const auto file=files_.find(io.handle);
        if(!wake || !io.attempted || !io.result.pending || io.result.error || !io.pipe_poll_deadline ||
           io.flush || io.serial || io.hid || io.kind==PendingFileIo::Kind::Lock || io.kind==PendingFileIo::Kind::Directory ||
           file==files_.end() || !file->second.pipe || !file->second.pipe->uses_wake(wake))return {};
        deadline=std::min(deadline,io.pipe_poll_deadline);
    }
    for(const auto& [id,thread]:live_items()){
        if(thread.status!=ThreadStatus::Waiting || thread.wait.kind!=ThreadWaitKind::FileIo)continue;
        // WaitNamedPipe、OVERLAPPED／event 查詢與 socket 等待沿用原輪詢；僅接受已登錄的普通管道 I/O。
        if(thread.wait.handles.size()!=1 || !thread.wait.handles.front() ||
           !std::any_of(pending_file_io_.begin(),pending_file_io_.end(),[&](const auto& io){
               return !io.done && (!io.overlapped || io.blocking) && io.thread==id && io.handle==thread.wait.handles.front();
           }))return {};
    }
    return deadline;
}
void WindowsServices::cancel_file_io(GuestMemory &memory, std::uint64_t handle, std::uint64_t thread,
                                     std::uint64_t overlapped) {
    // 只有真的取消到要求時才立即輪詢讓它們以 995 完成；沒有符合的要求時，其他 I/O 照常由排程器輪詢完成。
    // CloseHandle 每次都經過這裡，FH6 這類同時有管線／目錄監看等待處理項的程式原本每次關檔都要全部輪詢一遍。
    bool cancelled=false;
    (void)cancel_device_requests(memory,handle,thread,overlapped);
    for (auto &io : pending_file_io_)
        if ((io.handle == handle || (io.copy && io.source_handle==handle)) && !io.done && (!thread || io.thread == thread) &&
            (!overlapped || io.overlapped == overlapped || io.native_iosb == overlapped))
            {if(io.copy)io.copy->cancel.store(true,std::memory_order_relaxed);else io.result = {0, 995};cancelled=true;}
    if(cancelled)poll_file_io(memory);
}
// 執行緒結束時取消它發出、handle 沒有關聯完成連接埠的裝置要求；關聯 IOCP 的要求與執行緒無關，繼續擱置（ExitThread 的 I/O 取消規則）。
void WindowsServices::cancel_thread_device_requests(GuestMemory& memory,std::uint64_t thread){
    std::vector<std::pair<std::uint64_t,std::uint64_t>> orphaned;
    for(const auto& request:device_requests_){
        if(request.thread!=thread)continue;
        const auto file=files_.find(request.handle);
        if(file==files_.end() || !file->second.completion_port)orphaned.emplace_back(request.handle,request.overlapped);
    }
    for(const auto& [handle,overlapped]:orphaned)(void)cancel_device_requests(memory,handle,thread,overlapped);
}
// 與 handle 指向同一裝置物件的所有客體可見 handle（DuplicateHandle 的複本共用 FileHandle::object）。
// 等待完成封包的內部保留複本（wait_completion_targets_）持有的是物件參照，客體看不到也不能關閉，不列入。
std::vector<std::uint64_t> WindowsServices::device_object_handles(std::uint64_t handle)const{
    std::vector<std::uint64_t> handles{handle};
    const auto file=files_.find(handle);if(file==files_.end() || !file->second.object || device_requests_.empty())return handles;
    for(const auto& [other,entry]:files_)
        if(other!=handle && !wait_completion_targets_.contains(other) && entry.object==file->second.object && entry.path==file->second.path)handles.push_back(other);
    return handles;
}
// handle 即將關閉：裝置要求屬於裝置物件，還有其他客體可見的 handle 指向同一物件時移交給它（successor 指定時優先，例如 DuplicateHandle
// 剛建立的複本）；最後一個 handle 關閉時才以 ERROR_OPERATION_ABORTED 取消（IRP_MJ_CLEANUP）。CloseHandle 與 DUPLICATE_CLOSE_SOURCE 共用。
void WindowsServices::release_device_requests(GuestMemory& memory,std::uint64_t handle,std::uint64_t successor){
    if(std::none_of(device_requests_.begin(),device_requests_.end(),[&](const DeviceRequest& request){return request.handle==handle;}))return;
    auto target=successor;
    if(!target){const auto handles=device_object_handles(handle);if(handles.size()>1)target=handles[1];}
    if(target){for(auto& request:device_requests_)if(request.handle==handle)request.handle=target;}
    else (void)cancel_device_requests(memory,handle);
}
bool WindowsServices::cancel_device_requests(GuestMemory& memory,std::uint64_t handle,std::uint64_t thread,std::uint64_t overlapped){
    std::vector<DeviceRequest> cancelled;
    std::erase_if(device_requests_,[&](const DeviceRequest& request){
        // handle 為 0 時不比對 handle（執行緒結束時取消該執行緒的全部裝置要求）；佇列 handle 不會是 0。
        if((handle && request.handle!=handle) || (thread && request.thread!=thread) || (overlapped && request.overlapped!=overlapped))return false;
        cancelled.push_back(request);return true;});
    for(const auto& request:cancelled){
        PendingFileIo io;io.kind=PendingFileIo::Kind::Read;io.handle=request.handle;io.thread=request.thread;io.overlapped=request.overlapped;
        io.event=request.event;io.notify=true;io.result={0,995};
        try{complete_file_io(memory,io,file_io_status(995));}catch(const MemoryFault&){} // 客體已釋放 OVERLAPPED：略過寫入
    }
    return !cancelled.empty();
}
void WindowsServices::complete_file_io(GuestMemory& memory,PendingFileIo& io,std::uint32_t status) {
    const auto unit=x86_?4U:8U;const auto bits=static_cast<std::uint8_t>(unit*8);
    const auto file=files_.find(io.handle);
    // 宿主複製可能在 CloseHandle 返回後才停止；完成埠繫結屬於要求，不能隨 handle 消失。
    const auto completion_port=io.copy?io.copy->completion_port:file==files_.end()?0:file->second.completion_port;
    const auto completion_key=io.copy?io.copy->completion_key:file==files_.end()?0:file->second.completion_key;
    const auto completion_modes=io.copy?io.copy->completion_modes:file==files_.end()?0:file->second.completion_modes;
    const bool silent=io.kind==PendingFileIo::Kind::ProviderChange && !runtime_.network.startups;
    io.done = true;
    if(!silent)set_file_io_signaled(io.handle, true);
    if (!silent && io.routine && (io.notify || !io.result.error || io.result.error == 234)) {
        const auto thread = threads_.items.find(io.thread);
        if (thread != threads_.items.end() && thread->second.status != ThreadStatus::Exited &&
            !thread->second.terminating) {
            auto arguments=io.native_iosb
                ? std::vector<std::uint64_t>{io.native_context,io.native_iosb,0}
                : std::vector<std::uint64_t>{io.result.error,io.result.bytes,io.overlapped};
            if(io.kind==PendingFileIo::Kind::ProviderChange)arguments.push_back(0); // Winsock 完成常式的 dwFlags。
            thread->second.apcs.push_back({io.routine,std::move(arguments)});
            threads_.yield = true;
        }
    }
    // count 只借用至初次呼叫返回；ERROR_IO_PENDING 後只能發布到持續存活的
    // OVERLAPPED／IOSB。呼叫端可立即重用 count 所在的堆疊或配置。
    if (io.count_pointer && !io.notify)
        memory.store(GuestAddress{io.count_pointer}, 32, io.result.bytes);
    if (io.overlapped || io.native_iosb) {
        if (io.overlapped) {
            memory.store(GuestAddress{io.overlapped}, bits, status);
            memory.store(GuestAddress{io.overlapped + unit}, bits, io.result.bytes);
        }
        if (io.native_iosb) {
            memory.store(GuestAddress{io.native_iosb}, bits, status);
            memory.store(GuestAddress{io.native_iosb + unit}, bits, io.result.bytes);
        }
        if (!silent && io.event) {
            const auto event = runtime_.wait_objects.find(io.event & ~UINT64_C(1));
            if (event != runtime_.wait_objects.end())
                runtime_.wait_state(event->second).set_signal(true);
        }
        // 同步失敗的要求不會再排入 IOCP；已回 ERROR_IO_PENDING 的要求則須交付錯誤／取消封包。
        if (!silent && !io.routine && completion_port && !(io.event & 1) &&
            (io.notify || !io.result.error || io.result.error == 234) &&
            (io.notify || io.result.error || !(completion_modes & 1))) {
            const auto port = runtime_.completion_ports.find(completion_port);
            if (port != runtime_.completion_ports.end())
                port->second.packets.push_back({completion_key,
                                                io.native_iosb ? io.native_context : io.overlapped,
                                                status, io.result.bytes});
        }
    }
}
void WindowsServices::poll_file_io(GuestMemory &memory, bool scheduler_poll) {
    if (pending_file_io_.empty())
        return;
    startup_profile::Scope measurement("io", "file_poll");
    const auto wake = scheduler_poll && runtime_.host_clock ? mapping_wake() : nullptr;
    // 在檢查完成條件之前擷取 epoch；檢查途中發生的通知留待下一輪處理。
    const auto epoch = wake ? wake->snapshot() : 0;
    std::optional<std::uint64_t> config_generation;
    std::uint32_t config_error=0;
    for (auto &io : pending_file_io_) {
        if (io.done)
            continue;
        static constexpr const char *kind_names[]{"connect", "read", "write", "transact", "flush", "lock", "directory", "comm_event", "copy", "provider_change"};
        idle_cost::Lap cost("file_io", kind_names[static_cast<unsigned>(io.kind)]); // 診斷：依待命 I/O 種類累計
        const auto file = files_.find(io.handle);
        if (wake && !io.result.error && file != files_.end() && file->second.pipe) {
            if (io.attempted && io.result.pending && io.pipe_wake_epoch == epoch &&
                runtime_.clock_ticks < io.pipe_poll_deadline)
                continue;
            io.pipe_wake_epoch = epoch;
            // 正常連接、讀寫、關閉都會通知；未正常關閉的對端仍在 50 ms 內重新查驗。
            io.pipe_poll_deadline =
                runtime_.clock_ticks > UINT64_MAX - 500000 ? UINT64_MAX : runtime_.clock_ticks + 500000;
        }
        struct Progress {
            PendingFileIo &io;
            ~Progress() {
                if(io.copy)return; // 複製以實際讀／寫計數回填，不再重複計為 Other。
                const auto kind = io.kind == PendingFileIo::Kind::Read    ? process_io::Kind::Read
                                  : io.kind == PendingFileIo::Kind::Write ? process_io::Kind::Write
                                                                          : process_io::Kind::Other;
                const auto bytes =
                    io.kind == PendingFileIo::Kind::Transact
                        ? io.input_transferred + std::max<std::uint64_t>(io.transferred, io.result.bytes)
                    : io.kind == PendingFileIo::Kind::Write
                        ? std::max({io.input_transferred, io.transferred, static_cast<std::uint64_t>(io.result.bytes)})
                        : std::max<std::uint64_t>(io.transferred, io.result.bytes);
                process_io::progress(kind, bytes, io.attempted && (io.done || bytes > 0), io.io_recorded,
                                     io.io_accounted);
            }
        } progress{io};
        if(io.copy){
            io.attempted=true;
            const auto forced_error=io.result.error;
            if(forced_error){io.copy->cancel.store(true,std::memory_order_relaxed);if(io.copy->worker.joinable())io.copy->worker.join();}
            if(file==files_.end())io.copy->cancel.store(true,std::memory_order_relaxed);
            if(!io.copy->done.load(std::memory_order_acquire)){io.result={0,0,true};continue;}
            if(!io.io_recorded){process_io::record(io.copy->accounting);io.io_recorded=true;}
            io.result={static_cast<std::uint32_t>(io.copy->result.bytes),forced_error?forced_error:io.copy->result.error};
            if(io.result.bytes){
                for(const auto [handle,offset]:{std::pair{io.source_handle,io.source_offset},std::pair{io.handle,io.offset}}){
                    const auto entry=files_.find(handle);if(entry==files_.end() || !(entry->second.mode&0x30U))continue;
                    auto& position=runtime_.win_file_positions.at(entry->second.object);const auto guard=position.lock();position=offset+io.result.bytes;
                }
                if(file!=files_.end() && file->second.native)file->second.metadata=file->second.native->information().metadata;
            }
        }
        if (!io.copy && !io.result.error && (file == files_.end() || (io.kind == PendingFileIo::Kind::Directory || io.kind == PendingFileIo::Kind::ProviderChange ? false
                                                          : io.flush                              ? !file->second.native
                                                          : io.kind == PendingFileIo::Kind::Lock ? !file->second.native
                                                          : io.hid                               ? !file->second.hid
                                                          : io.serial                            ? !file->second.serial
                                                                                                 : !file->second.pipe)))
            io.result = {0, 995};
        if(io.copy) { /* 結果已由上方完成的宿主複製要求取得。 */ }
        else if(!io.result.error && io.kind==PendingFileIo::Kind::ProviderChange){
            // 同一輪只讀一次沙箱登錄檔。客體持續執行時也限制背景讀取頻率。
            if(registry_io_busy_ || (scheduler_poll && runtime_.clock_ticks<io.pipe_poll_deadline))continue;
            if(!config_generation){
                config_generation.emplace();
                config_error=load_provider_generation(*config_generation);
            }
            io.result={0,config_error,!config_error && *config_generation==io.provider_generation};
            io.pipe_poll_deadline=runtime_.clock_ticks+500000;
        }
        else if (!io.result.error && io.flush) {
            // 宿主工作執行緒完成 fsync 後以 release 發布結果；未完成前維持 pending，不阻塞排程器。
            io.attempted = true;
            io.result = io.flush->done.load(std::memory_order_acquire) ? PipeResult{0, io.flush->error}
                                                                          : PipeResult{0, 0, true};
        } else if (!io.result.error && io.kind == PendingFileIo::Kind::Lock) {
            io.attempted = true;
            std::uint32_t error=0;
            if(runtime_.network.external_io){(void)mapping_session();error=filesystem_.publish_shared_file(*file->second.native);}
            if(!error)error = file->second.native->lock_range(io.offset, io.length, io.exclusive, false,io.lock_key);
            io.result = {0, error == 33 && !io.immediate ? 0U : error, error == 33 && !io.immediate};
        } else if (!io.result.error && io.kind == PendingFileIo::Kind::Directory) {
            io.attempted = true;
            io.result = read_directory_notification(io, memory);
        } else if (!io.result.error && io.hid) {
            io.attempted = true;
            io.result = poll_hid_io(io, memory);
        } else if (!io.result.error && io.serial) {
            io.attempted = true;
            io.result = file->second.serial->poll(*io.serial);
            io.transferred = io.serial->position;
            if (!io.result.pending)
                try {
                    if (io.kind == PendingFileIo::Kind::Read && io.result.bytes)
                        memory.write(GuestAddress{io.output}, std::span(io.serial->data).first(io.result.bytes));
                } catch (const MemoryFault &) {
                    io.result = {0, 998};
                }
        } else if (!io.result.error) {
            io.attempted = true;
            auto &endpoint = *file->second.pipe;
            if (io.kind == PendingFileIo::Kind::Connect)
                io.result = endpoint.connect();
            else if (io.kind == PendingFileIo::Kind::Flush)
                io.result = endpoint.flush();
            else if (io.kind == PendingFileIo::Kind::Transact) {
                std::vector<std::uint8_t> input(io.transaction ? 0 : io.input_size), output(io.output_size);
                if (!io.transaction)
                    memory.read(GuestAddress{io.input}, input);
                io.result = endpoint.transact(input, output, io.transaction);
                // Transaction 在整則要求排入共用佇列後才公開；累計已提交 bytes，回覆只追加進度。
                if (io.transaction)
                    io.input_transferred = io.input_size;
                if (!io.result.pending && (!io.result.error || io.result.error == 234))
                    memory.write(GuestAddress{io.output}, std::span(output).first(io.result.bytes));
            } else {
                if ((io.kind == PendingFileIo::Kind::Write || io.kind == PendingFileIo::Kind::Transact) &&
                    !io.written) {
                    std::vector<std::uint8_t> data(io.pipe_write.end ? 0 : io.input_size);
                    if (!io.pipe_write.end)
                        memory.read(GuestAddress{io.input}, data);
                    io.result = endpoint.write(data, io.immediate, &io.pipe_write);
                    io.input_transferred = std::max<std::uint64_t>(io.input_transferred, io.result.bytes);
                    io.written = !io.result.pending && !io.result.error;
                }
                if (io.kind == PendingFileIo::Kind::Read || (io.kind == PendingFileIo::Kind::Transact && io.written)) {
                    // 待命讀取先走無鎖提示；每個時間片都會輪詢，命中時不配置清零緩衝區、不取 session 鎖。
                    if (endpoint.read_would_block())
                        io.result = {0, 0, true};
                    else {
                        std::vector<std::uint8_t> data(io.output_size);
                        io.result = endpoint.read(data, (file->second.pipe_mode & 2) != 0);
                        if (!io.result.pending && (!io.result.error || io.result.error == 234)) {
                            io.transferred = io.result.bytes;
                            try {
                                memory.write(GuestAddress{io.output}, std::span(data).first(io.result.bytes));
                            } catch (const MemoryFault &) {
                                io.result = {0, 998};
                            }
                        }
                    }
                }
            }
        }
        if(io.result.pending && io.kind==PendingFileIo::Kind::Read && file!=files_.end() && file->second.pipe && file->second.pipe->mailslot()){
            if(runtime_.clock_ticks>=io.mailslot_deadline)io.result={0,121};
            else io.pipe_poll_deadline=std::min(io.pipe_poll_deadline,io.mailslot_deadline);
        }
        if (io.result.pending && io.immediate && io.kind != PendingFileIo::Kind::Lock)
            io.result = {0, io.kind == PendingFileIo::Kind::Connect ? 536U : 232U};
        if (io.result.pending)
            continue;
        if (io.serial && io.kind == PendingFileIo::Kind::CommEvent)
            try {
                memory.store(GuestAddress{io.output}, 32, io.result.error ? 0U : io.serial->events);
            } catch (const MemoryFault &) {
                io.result = {0, 998};
            }
        complete_file_io(memory,io,io.kind==PendingFileIo::Kind::Lock && io.result.error==33?0xc0000055U:file_io_status(io.result.error));
        if(handle_transfers_ && file!=files_.end() && file->second.pipe)detail::transfer_pipe_completed(*handle_transfers_);
        if (io.native_scratch) {
            (void)free_heap(memory, io.native_scratch, threads_.items.at(io.thread).context);
            io.native_scratch = 0;
        }
    }
    std::erase_if(pending_file_io_,
                  [](const auto &io) { return (io.overlapped || io.native_iosb) && !io.blocking && io.notify && io.done; });
}
// worker 上的 PeekNamedPipe：管線的跨程序 session 鎖可能被其他程序（Steam 用戶端的全表存活掃描等）持有數十至數百毫秒，
// 在協調者（持獨占映射鎖）等待時所有客體執行緒都停住。偷看不消耗資料也不改佇列，只讀控制代碼表（建立與關閉在協調者、
// 持獨占映射鎖）與管線共享頁，等鎖時只停住呼叫者。管線錯誤要設 LastError，交回協調者重做（偷看可重做）。
// I/O 次數記帳只在協調者路徑累計。回傳 false 表示交回協調者。
bool WindowsServices::pipe_peek_worker(GuestState& state,GuestMemory& memory,const WindowsServiceDescriptor& service){
    const WindowsCall arg(state,memory,service);
    const auto file=files_.find(arg(0));if(file==files_.end() || !file->second.pipe || file->second.pipe->mailslot())return false;
    const auto capacity=static_cast<std::uint32_t>(arg(2));if(capacity>output_limit)return false;
    for(unsigned i=3;i<6;++i)if(arg(i))memory.check(GuestAddress{arg(i)},4,Access::Write);
    const auto count=arg(1)?capacity:0U;memory.check(GuestAddress{arg(1)},count,Access::Write);
    std::vector<std::uint8_t> data(count);std::uint32_t available{},remaining{};
    const auto pipe=file->second.pipe;const bool message=pipe->message_type();
    // 管線 session 鎖（跨程序 flock 與程序內分段鎖）可能被其他程序或執行緒持有：等待與讀取共享頁期間放開映射讀鎖，否則協調者
    // 取寫鎖要排空這段（FH6 首次駛入新區域時排空 PeekNamedPipe 讀者平均約 2.5 ms、單圈合計約 2.3 秒，第二圈只有 0.2 秒）。
    // 偷看不改佇列；管線物件由 shared_ptr 保住，放開後不再使用控制代碼表。重新取鎖後重新核對輸出頁（期間映射可能改變），
    // 不通過就交回協調者重做。X64ARM_PIPE_PEEK_UNLOCKED=0 恢復持鎖偷看（對照、診斷）。
    static const bool unlocked_peek=[] {const auto* value=std::getenv("X64ARM_PIPE_PEEK_UNLOCKED");return !value || std::string_view(value)!="0";}();
    PipeResult io;
    if(auto* const guard=unlocked_peek?detail::worker_mapping_guard():nullptr;guard && guard->owns_lock()){
        guard->unlock();
        try{io=pipe->read(data,message,true,&available,&remaining);}catch(...){guard->lock();throw;}
        guard->lock();
        for(unsigned i=0;i<6;++i){
            const auto value=arg(i);if(value<0x10000)continue;
            if(value>UINT64_MAX-4095 || memory.is_copy_on_write(GuestAddress{value}) || memory.is_copy_on_write(GuestAddress{value+4095}))return false;
        }
        for(unsigned i=3;i<6;++i)if(arg(i))memory.check(GuestAddress{arg(i)},4,Access::Write);
        memory.check(GuestAddress{arg(1)},count,Access::Write);
    }else io=pipe->read(data,message,true,&available,&remaining);
    if(io.error)return false;
    memory.write(GuestAddress{arg(1)},std::span(data).first(io.bytes));
    if(arg(3))memory.store(GuestAddress{arg(3)},32,io.bytes);
    if(arg(4))memory.store(GuestAddress{arg(4)},32,available);
    if(arg(5))memory.store(GuestAddress{arg(5)},32,remaining);
    arg.return_to(state,1);return true;
}
// worker 上的管線同步 ReadFile／WriteFile：非 overlapped、位元組讀取模式的管線端點，讀取時已有資料、寫入時佇列有空間才在 worker 完成；
// 會阻塞、訊息模式、錯誤、NtReadFile／NtWriteFile 被客體改寫等都交回協調者（尚未改任何狀態，可重做）。
// 呼叫端另須排除「同步 I/O 阻塞後恢復」的執行緒（wait.kind==FileIo，結果由協調者交付）。
// 仁王主執行緒與 Steam 用戶端的管線通訊每秒約 115 組（兩寫兩讀），原本每次全停。I/O 次數記帳只在協調者路徑累計（同 PeekNamedPipe）。
bool WindowsServices::pipe_io_worker(GuestState& state,GuestMemory& memory,bool writing){
    const WindowsCall arg(state,memory,{"kernel32.dll",writing?"WriteFile":"ReadFile",5});
    const auto handle=arg(0),buffer=arg(1),count_pointer=arg(3);const auto count=static_cast<std::uint32_t>(arg(2));
    if(arg(4) || !count_pointer || !buffer || !count || count>4096)return false;
    const auto found=files_.find(handle);if(found==files_.end())return false;
    const auto& file=found->second;
    if(!file.pipe || file.serial || file.hid || file.usb || file.completion_port || !file.io_signaled || (file.pipe_mode&3U))return false;
    if(!(file.access&(writing?0x40000002U:0x80000001U)))return false;
    if(static const char* const read_trace=std::getenv("X64ARM_TRACE_FILE_READ");read_trace && *read_trace)return false;
    if(native_file_entry(memory,writing?"NtWriteFile":"NtReadFile").second)return false;
    if(memory.is_copy_on_write(GuestAddress{count_pointer}) || memory.is_copy_on_write(GuestAddress{count_pointer+3}))return false;
    memory.check(GuestAddress{count_pointer},4,Access::Write);
    std::vector<std::uint8_t> data(count);std::uint32_t transferred=0;
    if(writing){
        memory.read(GuestAddress{buffer},data);bool accepted=false;
        const auto io=file.pipe->write_if_room(data,accepted);if(!accepted)return false;
        transferred=io.bytes;
    }else{
        if(memory.is_copy_on_write(GuestAddress{buffer}) || memory.is_copy_on_write(GuestAddress{buffer+count-1}))return false;
        memory.check(GuestAddress{buffer},count,Access::Write);
        if(file.pipe->read_would_block())return false;
        const auto io=file.pipe->read(data,false);if(io.pending || io.error)return false;
        memory.write(GuestAddress{buffer},std::span(data).first(io.bytes));transferred=io.bytes;
    }
    memory.store(GuestAddress{count_pointer},32,transferred);
    arg.return_to(state,1);return true;
}
// worker 上的同步 ReadFile：一般本機檔案、非 overlapped、目的範圍為整段私人可寫 backing 時，以 pread 直接讀進客體記憶體。
// 協調者路徑（含協調者本地版）每次持獨占映射鎖做宿主磁碟讀取（Control 載入時每次約 1 ms），期間其他 vCPU 的服務都要等。
// 控制代碼表、檔案位置表與位元組範圍鎖只在協調者持獨占映射鎖時變更，worker 持共用映射鎖讀取；同一檔案物件的游標以分段鎖序列化。
// 不改變 handle 訊號（只收已在訊號狀態者，同步讀取前後皆為訊號）、不記 I/O 次數（同 PeekNamedPipe）。
// 標準串流、主控台、通訊端、裝置、管線類、完成埠、目錄、跨程序共用游標、NtReadFile 被客體改寫與任何錯誤都交回協調者重做。
// worker 讀檔的目的範圍：私人可寫 backing 優先；否則逐頁取原生視窗（含零複製 GPU 上傳堆積等引擎持有的共用區段，
// 見 collect_native_segments），相鄰頁合併後依序 pread。FH6 串流素材直接讀進上傳堆積，原本整段交回協調者在獨占映射鎖下讀取。
// 回傳 false 表示目的範圍不可直接寫入（尚未寫入任何資料）或宿主讀取錯誤（可能已寫入部分資料，由呼叫端交回完整路徑重做）。
namespace {
enum class WorkerRead {Done,Target,Error};
WorkerRead worker_read_into(GuestMemory& memory,const HostFile& file,std::uint64_t buffer,std::size_t extent,std::uint64_t offset,
                            std::size_t& transferred,bool& shared){
    thread_local NativeSegments segments;segments.clear();transferred=0;shared=false;
    if(const auto span=memory.native_private_span(GuestAddress{buffer},extent,2);!span.empty())segments.emplace_back(span.data(),span.size());
    else if(collect_native_segments(memory,buffer,extent,2,segments))shared=true;
    else return WorkerRead::Target;
    for(const auto& [data,size]:segments){
        std::size_t done=0;
        while(done<size){
            const auto io=file.read(std::span<std::uint8_t>(data+done,size-done),offset+transferred,0);
            if(io.error)return WorkerRead::Error;
            if(!io.bytes)return WorkerRead::Done;
            done+=static_cast<std::size_t>(io.bytes);transferred+=static_cast<std::size_t>(io.bytes);
        }
    }
    return WorkerRead::Done;
}
// 以下供鎖外讀檔使用。持映射讀鎖做磁碟讀取時（FH6 行駛中每秒約 25 次、每次約 0.7 ms），協調者要等它放開才能取得寫鎖，
// 其餘 vCPU 又排在協調者之後，等於全部停住。改為鎖內確認目的範圍與保留檔案位置、鎖外讀進宿主暫存、再分段取鎖搬進客體。
// X64ARM_FILE_READ_UNLOCKED=0 恢復持鎖讀取（對照、診斷）。
constexpr std::size_t unlocked_read_chunk=std::size_t{1}<<20;   // 單次宿主讀取
constexpr std::size_t unlocked_store_piece=std::size_t{64}<<10; // 單次持鎖搬移（首次觸頁也只有十餘頁）
std::shared_lock<detail::ParallelMappingLock>* unlocked_read_guard() noexcept {
    static const bool enabled=[] {const auto* value=std::getenv("X64ARM_FILE_READ_UNLOCKED");return !value || std::string_view(value)!="0";}();
    auto* const guard=enabled?detail::worker_mapping_guard():nullptr;
    return guard && guard->owns_lock()?guard:nullptr;
}
bool worker_target(GuestMemory& memory,std::uint64_t buffer,std::size_t extent,NativeSegments& segments){
    segments.clear();
    if(const auto span=memory.native_private_span(GuestAddress{buffer},extent,2);!span.empty()){segments.emplace_back(span.data(),span.size());return true;}
    return collect_native_segments(memory,buffer,extent,2,segments);
}
// 位元組範圍鎖已在映射鎖內核對（HostFile::read 會讀 locks_，那份清單只在獨占映射鎖下變更），鎖外直接以描述元讀取；
// 描述元由呼叫端持有的 HostFile 參照保住。回傳 false 為宿主錯誤；短讀（檔尾）以 transferred 表示。
bool unlocked_read(const HostFile& file,std::span<std::uint8_t> bytes,std::uint64_t offset,std::size_t& transferred) noexcept {
    transferred=0;const int descriptor=file.transfer_descriptor();if(descriptor<0)return false;
    while(transferred<bytes.size()){
        ssize_t size;do{size=::pread(descriptor,bytes.data()+transferred,bytes.size()-transferred,static_cast<off_t>(offset+transferred));}while(size<0 && errno==EINTR);
        process_io::record(process_io::Kind::Read,size<0?0:static_cast<std::uint64_t>(size));
        if(size<0)return false;
        if(!size)break;
        transferred+=static_cast<std::size_t>(size);
    }
    return true;
}
// 整段讀進客體：進入與返回時都持有 guard。回傳 false 時可能已寫入前段（同步讀取完成前緩衝內容本來就未定），由完整路徑重做。
bool unlocked_read_into(GuestMemory& memory,std::shared_lock<detail::ParallelMappingLock>& guard,const HostFile& file,
                        std::uint64_t buffer,std::size_t extent,std::uint64_t offset,std::size_t& transferred){
    thread_local NativeSegments segments;transferred=0;
    if(!extent)return true;
    const auto staging=file_read_prefetch::staging().prepare(std::min(extent,unlocked_read_chunk));
    if(staging.empty())return false;
    while(transferred<extent){
        const auto length=std::min(extent-transferred,unlocked_read_chunk);std::size_t got=0;
        guard.unlock();
        const bool read=unlocked_read(file,staging.first(length),offset+transferred,got);
        guard.lock();
        if(!read)return false;
        for(std::size_t done=0;done<got;){
            // 段與段之間讓出映射鎖。最後一段沿用已持有的鎖，直接進入完成流程或下輪讀取。
            if(done){guard.unlock();guard.lock();}
            const auto piece=std::min(got-done,unlocked_store_piece);
            if(!worker_target(memory,buffer+transferred+done,piece,segments))return false;
            const auto* source=staging.data()+done;
            for(const auto& [data,size]:segments){std::memcpy(data,source,size);source+=size;}
            done+=piece;
        }
        transferred+=got;
        if(got<length)break;
    }
    return true;
}
}
bool WindowsServices::file_read_worker(GuestState& state,GuestMemory& memory){
    const WindowsCall arg(state,memory,{"kernel32.dll","ReadFile",5});
    const auto handle=arg(0),buffer=arg(1),count_pointer=arg(3),overlapped=arg(4);const auto count=static_cast<std::uint32_t>(arg(2));
    // overlapped：只做鎖外預讀（見 file_read_prefetch.hpp），一律回傳 false 交回協調者完成；任何不確定都不預讀。
    // X64ARM_FILE_READ_PREFETCH=0 關閉（對照、診斷）。
    if(overlapped){
        static const bool prefetch=[] {const auto* value=std::getenv("X64ARM_FILE_READ_PREFETCH");return !value || std::string_view(value)!="0";}();
        const auto reject=[](file_read_prefetch::Outcome outcome){file_read_prefetch::note(outcome);return false;};
        if(!prefetch || !count || (handle>=0x100 && handle<=0x102) || console_handle(handle) || runtime_.network.sockets.contains(handle) ||
           kernel_device_handle(handle))return reject(file_read_prefetch::WorkerRejected);
        const auto found=files_.find(handle);if(found==files_.end())return reject(file_read_prefetch::WorkerRejected);
        const auto& file=found->second;
        if(!file.native || file.pipe || file.serial || file.hid || file.usb || file.completion_port ||
           (file.metadata.attributes&0x10U) || !(file.access&(0x80000000U|1U)) || file.native->null_device())return reject(file_read_prefetch::WorkerRejected);
        if(static const char* const read_trace=std::getenv("X64ARM_TRACE_FILE_READ");read_trace && *read_trace)return false;
        if(native_file_entry(memory,"NtReadFile").second)return reject(file_read_prefetch::WorkerRejected);
        // OVERLAPPED：Offset／OffsetHigh 在兩個指標寬欄位之後，hEvent 再其後（低位元為「不送完成埠」旗標）；事件須為本程序的事件物件，
        // 否則完整路徑會報錯，不可先寫入緩衝。
        const unsigned unit=x86_?4U:8U;
        const auto offset=static_cast<std::uint64_t>(memory.load(GuestAddress{overlapped+2*unit},64));
        const auto event=static_cast<std::uint64_t>(memory.load(GuestAddress{overlapped+(x86_?16U:24U)},x86_?32:64))&~UINT64_C(1);
        if(event){const auto object=runtime_.wait_objects.find(event);
            if(object==runtime_.wait_objects.end() || object->second.kind!=WaitObject::Kind::Event)return reject(file_read_prefetch::WorkerEvent);}
        const auto size=file.native->current_size();
        const auto extent=static_cast<std::size_t>(std::min<std::uint64_t>(count,size>offset?size-offset:0));
        if(!extent || file.native->validate_io(offset,count,false,0))return reject(file_read_prefetch::WorkerExtent);
        std::size_t transferred=0;bool shared=false;std::shared_ptr<const std::uint8_t[]> bounce;
        auto* const unlocked=unlocked_read_guard();const auto native=file.native;const auto object=file.object;
        auto read=WorkerRead::Target;
        if(unlocked){
            thread_local NativeSegments segments;
            if(worker_target(memory,buffer,extent,segments))
                read=unlocked_read_into(memory,*unlocked,*native,buffer,extent,offset,transferred)?WorkerRead::Done:WorkerRead::Error;
        }else read=worker_read_into(memory,*native,buffer,extent,offset,transferred,shared);
        if(read==WorkerRead::Error)return reject(file_read_prefetch::WorkerError);
        if(read==WorkerRead::Target){
            // 目的範圍不可直接寫入（寫入時複製、可執行、宿主更新頁、與其他位址別名等）：讀進宿主暫存，協調者完成時以一般客體寫入
            // 搬入（保留寫入時複製、程式碼失效等完整語義），協調者只做記憶體複製、不在獨占鎖下讀磁碟。FH6 載入畫面約四分之三的
            // overlapped 讀取屬此類。暫存上限 8 MiB；同一 worker 的暫存在協調者用完後重複使用。
            auto& spare=file_read_prefetch::staging();
            const auto bytes=spare.prepare(extent);
            if(bytes.empty())return reject(file_read_prefetch::WorkerTarget);
            transferred=0;
            if(unlocked){
                // 之後只登錄預讀紀錄並交回協調者，不再碰客體或服務狀態，不必重新取鎖。
                unlocked->unlock();
                if(!unlocked_read(*native,bytes,offset,transferred))return reject(file_read_prefetch::WorkerError);
            }else while(transferred<extent){
                const auto io=native->read(bytes.subspan(transferred),offset+transferred,0);
                if(io.error)return reject(file_read_prefetch::WorkerError);
                if(!io.bytes)break;
                transferred+=static_cast<std::size_t>(io.bytes);
            }
            bounce=spare.share();file_read_prefetch::note(file_read_prefetch::WorkerBounce);
        }
        if(shared)file_read_prefetch::note(file_read_prefetch::WorkerShared);
        file_read_prefetch::note(file_read_prefetch::WorkerPut);
        file_read_prefetch::put(this,x86_?state.fs_base:state.gs_base,
            {handle,buffer,overlapped,offset,object,native.get(),count,static_cast<std::uint32_t>(transferred),std::move(bounce)});
        return false;
    }
    if(!count_pointer || (handle>=0x100 && handle<=0x102) || console_handle(handle) || runtime_.network.sockets.contains(handle) ||
       kernel_device_handle(handle))return false;
    const auto found=files_.find(handle);if(found==files_.end())return false;
    const auto& file=found->second;
    if(!file.native || file.pipe || file.serial || file.hid || file.usb || file.completion_port || !file.io_signaled ||
       (file.metadata.attributes&0x10U) || !(file.access&(0x80000000U|1U)) || file.native->null_device())return false;
    if(static const char* const read_trace=std::getenv("X64ARM_TRACE_FILE_READ");read_trace && *read_trace)return false;
    if(native_file_entry(memory,"NtReadFile").second)return false;
    const auto position=runtime_.win_file_positions.find(file.object);
    if(position==runtime_.win_file_positions.end() || position->second.identity())return false;
    // 輸出計數位置：4 位元組私人可寫，且不與讀取範圍重疊（重疊時讀取結果與計數的先後由完整路徑決定）。
    const auto counter=memory.native_private_span(GuestAddress{count_pointer},4,2);if(counter.empty())return false;
    static std::array<std::mutex,64> cursors;
    std::unique_lock cursor(cursors[(file.object^(file.object>>6))&63U]);
    const auto guard=position->second.lock();
    const auto offset=static_cast<std::uint64_t>(position->second);const auto size=file.native->current_size();
    const auto extent=static_cast<std::size_t>(std::min<std::uint64_t>(count,size>offset?size-offset:0));
    if(extent && count_pointer<buffer+extent && buffer<count_pointer+4)return false;
    if(file.native->validate_io(offset,count,false,0))return false;
    std::size_t transferred=0;bool shared=false;
    if(auto* const unlocked=extent?unlocked_read_guard():nullptr){
        thread_local NativeSegments segments;
        if(!worker_target(memory,buffer,extent,segments))return false;
        // 先把檔案位置移到本次範圍之後再放鎖：同一檔案物件的下一次讀寫從那裡接續，等同排在本次之後。游標鎖不可跨過重新取得映射鎖
        //（其他 worker 持映射讀鎖等游標鎖時會與等候中的寫者互等），因此在放開映射鎖前放開。
        const auto native=file.native;const auto object=file.object;const auto reserved=offset+extent;
        position->second=reserved;cursor.unlock();
        const auto settle=[&](std::uint64_t value){
            const std::lock_guard again(cursors[(object^(object>>6))&63U]);
            const auto entry=runtime_.win_file_positions.find(object);
            if(entry!=runtime_.win_file_positions.end() && static_cast<std::uint64_t>(entry->second)==reserved)entry->second=value;
        };
        const bool done=unlocked_read_into(memory,*unlocked,*native,buffer,extent,offset,transferred);
        const auto output=done?memory.native_private_span(GuestAddress{count_pointer},4,2):std::span<std::uint8_t>{};
        if(output.empty()){settle(offset);return false;}
        if(transferred!=extent)settle(offset+transferred);
        const auto bytes=static_cast<std::uint32_t>(transferred);std::memcpy(output.data(),&bytes,4);
        arg.return_to(state,1);return true;
    }
    if(extent && worker_read_into(memory,*file.native,buffer,extent,offset,transferred,shared)!=WorkerRead::Done)return false;
    position->second=offset+transferred;
    const auto bytes=static_cast<std::uint32_t>(transferred);std::memcpy(counter.data(),&bytes,4);
    arg.return_to(state,1);return true;
}
// SubmitIoRing 的鎖外預讀：環中的讀取原本在協調者持獨占映射鎖（或全體靜止）時逐筆同步執行，讀到尚未快取的內容時其他 vCPU 的服務
// 全部要等到宿主磁碟讀完。改為先取走佇列前段連續的讀取，放開映射鎖完成宿主讀取，再由同一次呼叫的收尾產生完成項目與通知。
// 取走後其他執行緒再提交同一個環也不會重做這些作業。遇到寫入、註冊、取消、清除、參數錯誤或不支援的檔案就停止，
// 之後的作業仍依提交順序由提交流程執行；讀取失敗的作業放回佇列前端，由提交流程重做並回報。進入與返回時都持有 guard。
void WindowsServices::ioring_submit_prefetch(GuestState& state,GuestMemory& memory,std::shared_lock<detail::ParallelMappingLock>& guard){
    if(x86_ || !file_read_prefetch::ring_enabled() || !guard.owns_lock())return;
    const auto teb=state.gs_base,handle=state.reg(Gpr::Rcx);
    using NativeFile=std::remove_cvref_t<decltype(files_.begin()->second.native)>;
    struct Planned {IoRingEntry entry;std::uint64_t address{};std::size_t extent{},staged{};bool direct{};NativeFile file;};
    std::vector<Planned> plan;std::shared_ptr<const std::uint8_t[]> staging;std::span<std::uint8_t> bytes;
    {
        const std::lock_guard lock(file_read_prefetch::ring_mutex());
        const auto found=io_rings_.find(handle);
        if(const auto previous=io_ring_prefetches_.find(teb);previous!=io_ring_prefetches_.end()){
            if(io_rings_.contains(previous->second.ring))return; // 上一次取走的讀取還沒有收尾，由這次提交先處理。
            io_ring_prefetches_.erase(previous);
        }
        if(found==io_rings_.end())return;
        auto& ring=found->second;std::size_t staged=0;thread_local NativeSegments segments;
        const auto room=ring.completion>ring.completions.size()?ring.completion-ring.completions.size():0;
        for(const auto& entry:ring.pending){
            if(plan.size()>=room)break;
            const auto accept=[&]{
                if(entry.op!=1)return false;
                Planned item;item.entry=entry;item.address=entry.buffer;
                auto file=entry.file;
                if(entry.file_kind){if(entry.file_kind!=1 || entry.file>=ring.files.size())return false;file=ring.files[entry.file];}
                if(entry.buffer_kind){
                    if(entry.buffer_kind!=1 || entry.buffer_index>=ring.buffers.size())return false;
                    const auto& [base,length]=ring.buffers[entry.buffer_index];
                    if(std::uint64_t{entry.buffer_offset}+entry.bytes>length)return false;
                    item.address=base+entry.buffer_offset;
                }
                const auto target=files_.find(file);if(target==files_.end())return false;
                const auto& source=target->second;
                if(!source.native || source.pipe || source.serial || source.hid || source.usb || (source.metadata.attributes&0x10U) ||
                   !(source.access&(0x80000000U|1U)) || source.native->null_device() || source.native->transfer_descriptor()<0 ||
                   source.native->validate_io(entry.offset,entry.bytes,false,0))return false;
                try{memory.check(GuestAddress{item.address},entry.bytes,Access::Write);}catch(const MemoryFault&){return false;}
                const auto size=source.native->current_size();
                item.extent=static_cast<std::size_t>(std::min<std::uint64_t>(entry.bytes,size>entry.offset?size-entry.offset:0));
                item.direct=!item.extent || worker_target(memory,item.address,item.extent,segments);
                if(!item.direct){
                    if(item.extent>file_read_prefetch::Staging::limit-staged)return false;
                    item.staged=staged;staged+=item.extent;
                }
                item.file=source.native;plan.push_back(std::move(item));return true;
            };
            if(!accept()){file_read_prefetch::note(file_read_prefetch::RingStopped);break;}
        }
        if(staged){
            auto& spare=file_read_prefetch::staging();bytes=spare.prepare(staged);staging=spare.share();
            if(bytes.empty())plan.erase(std::find_if(plan.begin(),plan.end(),[](const auto& item){return !item.direct;}),plan.end());
        }
        if(plan.empty())return;
        ring.pending.erase(ring.pending.begin(),ring.pending.begin()+static_cast<std::ptrdiff_t>(plan.size()));
    }
    IoRingPrefetch result{handle};
    const auto settle=[&]{
        const std::lock_guard lock(file_read_prefetch::ring_mutex());
        if(const auto ring=io_rings_.find(handle);ring!=io_rings_.end() && result.reads.size()<plan.size()){
            std::vector<IoRingEntry> rest;
            for(auto i=result.reads.size();i<plan.size();++i)rest.push_back(plan[i].entry);
            ring->second.pending.insert(ring->second.pending.begin(),rest.begin(),rest.end());
        }
        if(!result.reads.empty())io_ring_prefetches_.insert_or_assign(teb,std::move(result));
    };
    try{
        for(const auto& item:plan){
            std::size_t transferred=0;
            if(item.direct){
                if(!unlocked_read_into(memory,guard,*item.file,item.address,item.extent,item.entry.offset,transferred))break;
            }else{
                guard.unlock();
                const bool read=unlocked_read(*item.file,bytes.subspan(item.staged,item.extent),item.entry.offset,transferred);
                guard.lock();
                if(!read)break;
                file_read_prefetch::note(file_read_prefetch::RingBounce);
            }
            result.reads.push_back({item.entry,item.address,static_cast<std::uint32_t>(transferred),
                item.direct?nullptr:std::shared_ptr<const std::uint8_t[]>(staging,staging.get()+item.staged)});
            file_read_prefetch::note(file_read_prefetch::RingRead);
        }
    }catch(...){settle();throw;}
    settle();
}
std::optional<std::uint32_t> WindowsServices::invoke_file_lock(GuestState& state,GuestMemory& memory,const WindowsServiceDescriptor& service) {
    const WindowsCall arg(state,memory,service);const auto symbol=service.symbol;
    const bool native=symbol.starts_with("Nt"),unlock=symbol=="NtUnlockFile" || symbol=="UnlockFile" || symbol=="UnlockFileEx";
    const bool simple=symbol=="LockFile" || symbol=="UnlockFile";
    const auto unit=x86_?4U:8U;const auto bits=static_cast<std::uint8_t>(unit*8);
    const auto u32=[&](unsigned i){return static_cast<std::uint32_t>(arg(i));};
    const auto status=[](std::uint32_t error){return error==33?0xc0000055U:file_io_status(error);};
    const auto finish=[&](std::uint32_t error)->std::optional<std::uint32_t>{
        const auto value=native?status(error):error?0U:1U;
        if(native)threads_.items.at(threads_.current).last_native_status=value;else if(error)last_error_=error;
        arg.return_to(state,value);return std::nullopt;
    };
    try {
        const auto iosb=native?arg(unlock?1:4):0,overlap=native || simple?0:arg(unlock?4:5);
        // 恢復原要求的完成結果優先於 handle 查詢，保留關閉中的同步取消。
        if(!unlock && !simple){const auto previous=std::find_if(pending_file_io_.begin(),pending_file_io_.end(),[&](const auto& io){
            return io.kind==PendingFileIo::Kind::Lock && io.blocking && io.thread==threads_.current && io.handle==arg(0) && io.overlapped==overlap && io.native_iosb==iosb;
        });
            if(previous!=pending_file_io_.end()){
                if(!previous->done)throw HostCallFault("檔案鎖尚未完成卻恢復執行緒");
                const auto error=previous->result.error;pending_file_io_.erase(previous);threads_.items.at(threads_.current).wait={};return finish(error);
            }
        }
        if(native){if(!iosb)return finish(998);memory.check(GuestAddress{iosb},unit*2,Access::Write);}
        const auto file=files_.find(arg(0));if(file==files_.end())return finish(6);
        if(!file->second.native || (file->second.metadata.attributes&0x10U))return finish(native?1:simple?6:87);
        if(!(file->second.access&0xc0000003U))return finish(5);
        PendingFileIo io;io.kind=PendingFileIo::Kind::Lock;io.handle=arg(0);io.thread=threads_.current;io.overlapped=overlap;io.native_iosb=iosb;
        if(native){
            io.offset=memory.load(GuestAddress{arg(unlock?2:5)},64);io.length=memory.load(GuestAddress{arg(unlock?3:6)},64);io.lock_key=u32(unlock?4:7);
            if(!unlock){io.event=arg(1);io.routine=arg(2);io.native_context=arg(3);io.immediate=static_cast<std::uint8_t>(arg(8))!=0;io.exclusive=static_cast<std::uint8_t>(arg(9))!=0;}
        }else if(simple){
            io.offset=std::uint64_t{u32(1)}|(std::uint64_t{u32(2)}<<32);io.length=std::uint64_t{u32(3)}|(std::uint64_t{u32(4)}<<32);io.immediate=true;io.exclusive=true;
        }else{
            if(!overlap || u32(unlock?1:2) || (!unlock && (u32(1)&~3U)))return finish(87);
            memory.check(GuestAddress{overlap},x86_?20:32,Access::Write);io.offset=memory.load(GuestAddress{overlap+unit*2},64);
            io.length=std::uint64_t{u32(unlock?2:3)}|(std::uint64_t{u32(unlock?3:4)}<<32);
            if(!unlock){io.event=memory.load(GuestAddress{overlap+(x86_?16:24)},bits);io.immediate=(u32(1)&1U)!=0;io.exclusive=(u32(1)&2U)!=0;}
        }
        if(!io.length || io.offset>INT64_MAX || io.length>UINT64_MAX-io.offset)return finish(87);
        if(unlock || simple){
            std::uint32_t error=0;if(runtime_.network.external_io){(void)mapping_session();error=filesystem_.publish_shared_file(*file->second.native);}
            if(!error)error=file->second.native->lock_range(io.offset,io.length,io.exclusive,unlock,io.lock_key);
            if(native){memory.store(GuestAddress{iosb},bits,status(error));memory.store(GuestAddress{iosb+unit},bits,0);set_file_io_signaled(io.handle,true);}
            return finish(error);
        }
        io.blocking=(file->second.mode&0x30U)!=0;
        const auto event_handle=native?io.event:io.event&~UINT64_C(1);
        if(event_handle){const auto event=runtime_.wait_objects.find(event_handle);if(event==runtime_.wait_objects.end() || event->second.kind!=WaitObject::Kind::Event)return finish(6);}
        if(io.routine && file->second.completion_port)return finish(87);
        if(pending_file_io_.size()>=1024 || (io.routine && threads_.items.at(threads_.current).apcs.size()+static_cast<std::size_t>(std::count_if(pending_file_io_.begin(),pending_file_io_.end(),[&](const auto& p){return p.thread==io.thread && p.routine;}))>=1024))return finish(8);
        if(std::any_of(pending_file_io_.begin(),pending_file_io_.end(),[&](const auto& p){return (overlap && p.overlapped==overlap) || (iosb && p.native_iosb==iosb);}))return finish(87);
        const auto block=native?iosb:overlap;memory.store(GuestAddress{block},bits,0x103);memory.store(GuestAddress{block+unit},bits,0);
        if(event_handle)runtime_.wait_objects.at(event_handle).set_signal(false);
        set_file_io_signaled(io.handle,false);pending_file_io_.push_back(io);poll_file_io(memory);
        const auto current=std::find_if(pending_file_io_.begin(),pending_file_io_.end(),[&](const auto& p){return p.kind==PendingFileIo::Kind::Lock && p.handle==io.handle && p.thread==io.thread && p.overlapped==overlap && p.native_iosb==iosb;});
        if(current==pending_file_io_.end())throw HostCallFault("檔案鎖缺少共用完成要求");
        if(current->done){const auto error=current->result.error;pending_file_io_.erase(current);return finish(error);}
        if(!io.blocking){current->notify=true;if(native){threads_.items.at(threads_.current).last_native_status=0x103;arg.return_to(state,0x103);return std::nullopt;}return finish(997);}
        auto& thread=threads_.items.at(threads_.current);thread.status=ThreadStatus::Waiting;thread.wait={};thread.wait.kind=ThreadWaitKind::FileIo;thread.wait.handles={io.handle};schedule(state,memory);return std::nullopt;
    }catch(const MemoryFault&){return finish(998);}catch(const std::bad_alloc&){return finish(8);}
}
// CallNamedPipe：開啟、忙碌時等待一次、切換訊息讀取模式、交易、關閉。每一步都走既有服務，阻塞與跨程序語義沿用同一份實作。
std::optional<std::uint32_t> WindowsServices::invoke_call_named_pipe(GuestState& entry_state,GuestMemory& entry_memory,const WindowsServiceDescriptor& service){
    return service_callback::invoke<std::optional<std::uint32_t>>(
        this,threads_.current,entry_state,entry_memory,"CallNamedPipe",
        [this](GuestState& state,GuestMemory& memory,std::uint64_t target,std::vector<std::uint64_t> args,std::uint64_t id){
            start_callbacks(state,memory,{{target,std::move(args)}},Continuation::NestedResult,id);
        },
        [this,service](GuestState& state,GuestMemory& memory)->service_callback::Task<std::optional<std::uint32_t>>{
            const WindowsCall call(state,memory,service);
            const auto done=[&](std::uint32_t value){call.return_to(state,value);return std::optional<std::uint32_t>{};};
            const bool wide=service.symbol.ends_with('W');
            const auto invalid=x86_?UINT64_C(0xffffffff):UINT64_MAX;
            const auto name=call(0),input=call(1),output=call(3),read=call(5);
            const auto input_size=static_cast<std::uint32_t>(call(2)),output_size=static_cast<std::uint32_t>(call(4)),timeout=static_cast<std::uint32_t>(call(6));
            const auto create=resolve("kernel32.dll",wide?"CreateFileW":"CreateFileA").value;
            auto pipe=co_await service_callback::call_value(create,{name,0xc0000000U,0,0,3,0x80,0});
            if(pipe==invalid){
                (void)co_await service_callback::call(resolve("kernel32.dll",wide?"WaitNamedPipeW":"WaitNamedPipeA").value,{name,timeout});
                pipe=co_await service_callback::call_value(create,{name,0xc0000000U,0,0,3,0x80,0});
                if(pipe==invalid)co_return done(0);
            }
            const auto close=resolve("kernel32.dll","CloseHandle").value;
            const auto scratch=allocate_heap(memory,4);
            if(!scratch){(void)co_await service_callback::call(close,{pipe});last_error_=8;co_return done(0);}
            memory.store(GuestAddress{scratch},32,2);// PIPE_READMODE_MESSAGE | PIPE_WAIT
            const auto set_mode=co_await service_callback::call(resolve("kernel32.dll","SetNamedPipeHandleState").value,{pipe,scratch,0,0});
            auto error=last_error_;(void)free_heap(memory,scratch,state);
            std::uint32_t result=0;
            if(static_cast<std::uint32_t>(set_mode)){
                result=static_cast<std::uint32_t>(co_await service_callback::call(resolve("kernel32.dll","TransactNamedPipe").value,{pipe,input,input_size,output,output_size,read,0}));
                error=last_error_;
            }
            (void)co_await service_callback::call(close,{pipe});
            last_error_=error;
            co_return done(result);
        });
}
// 16 位元時代留下的檔案 API，全部組合自 Win32 檔案入口，不另立一套檔案語義。HFILE 是 32 位元，失敗回 HFILE_ERROR（-1）。
std::optional<std::uint32_t> WindowsServices::invoke_legacy_file(GuestState& entry_state,GuestMemory& entry_memory,const WindowsServiceDescriptor& service){
    return service_callback::invoke<std::optional<std::uint32_t>>(
        this,threads_.current,entry_state,entry_memory,"LegacyFile",
        [this](GuestState& state,GuestMemory& memory,std::uint64_t target,std::vector<std::uint64_t> args,std::uint64_t id){
            start_callbacks(state,memory,{{target,std::move(args)}},Continuation::NestedResult,id);
        },
        [this,service](GuestState& state,GuestMemory& memory)->service_callback::Task<std::optional<std::uint32_t>>{
            const WindowsCall call(state,memory,service);
            const auto symbol=service.symbol;
            constexpr std::uint32_t hfile_error=UINT32_MAX;
            const auto done=[&](std::uint32_t value){call.return_to(state,value);return std::optional<std::uint32_t>{};};
            const auto invalid=x86_?UINT64_C(0xffffffff):UINT64_MAX;
            const auto api=[&](std::string_view name){return resolve("kernel32.dll",name).value;};
            // OF_* 的存取與共用模式對應 CreateFile；相容模式視同不拒絕共用。OF_CREATE 建立的新檔一律可讀寫。
            const auto open_file=[&](std::uint64_t name,std::uint32_t mode,std::uint32_t creation){
                const std::uint32_t access=creation==2?0xc0000000U:(mode&3U)==1U?0x40000000U:(mode&3U)==2U?0xc0000000U:0x80000000U;
                std::uint32_t share=3;
                switch(mode&0x70U){case 0x10U:share=0;break;case 0x20U:share=1;break;case 0x30U:share=2;break;default:break;}
                return service_callback::call_value(api("CreateFileA"),{name,access,share,0,creation,0x80,0});
            };
            if(symbol=="_lclose")co_return done(static_cast<std::uint32_t>(co_await service_callback::call(api("CloseHandle"),{call(0)}))?0U:hfile_error);
            if(symbol=="_llseek")co_return done(static_cast<std::uint32_t>(co_await service_callback::call(api("SetFilePointer"),{call(0),call(1),0,call(2)})));
            if(symbol=="_lopen" || symbol=="_lcreat"){
                const auto opened=symbol=="_lopen"?co_await open_file(call(0),static_cast<std::uint32_t>(call(1)),3):
                    co_await service_callback::call_value(api("CreateFileA"),{call(0),0xc0000000U,3,0,2,static_cast<std::uint32_t>(call(1))&7U,0});
                co_return done(opened==invalid?hfile_error:static_cast<std::uint32_t>(opened));
            }
            if(symbol=="_lread" || symbol=="_hread" || symbol=="_lwrite" || symbol=="_hwrite"){
                const bool writing=symbol.ends_with("write");
                const auto size=static_cast<std::uint32_t>(call(2));
                // 寫入 0 位元組的語義是把檔案截斷在目前位置。
                if(writing && !size)co_return done(static_cast<std::uint32_t>(co_await service_callback::call(api("SetEndOfFile"),{call(0)}))?0U:hfile_error);
                const auto scratch=allocate_heap(memory,4);
                if(!scratch){last_error_=8;co_return done(hfile_error);}
                const auto succeeded=static_cast<std::uint32_t>(co_await service_callback::call(api(writing?"WriteFile":"ReadFile"),{call(0),call(1),size,scratch,0}));
                const auto error=last_error_;const auto moved=static_cast<std::uint32_t>(memory.load(GuestAddress{scratch},32));
                (void)free_heap(memory,scratch,state);last_error_=error;
                co_return done(succeeded?moved:hfile_error);
            }
            // OpenFile：OFSTRUCT 為 cBytes、fFixedDisk、nErrCode(2)、Reserved1(2)、Reserved2(2)、szPathName[128]，共 136 位元組。
            // OF_PROMPT 對應的「找不到檔案」對話框不顯示（等同 SEM_NOOPENFILEERRORBOX），直接回報失敗；OF_CANCEL 只影響該對話框。
            const auto info=call(1);const auto mode=static_cast<std::uint32_t>(call(2));
            if(!info){last_error_=87;co_return done(hfile_error);}
            constexpr std::uint32_t of_parse=0x100,of_delete=0x200,of_verify=0x400,of_create=0x1000,of_exist=0x4000,of_reopen=0x8000;
            const auto path=info+8;constexpr std::uint32_t path_size=128;
            memory.check(GuestAddress{info},136,Access::Write);
            memory.store(GuestAddress{info},8,136);memory.store(GuestAddress{info+2},16,0);
            const auto name=mode&of_reopen?path:call(0);
            if(!name){last_error_=87;memory.store(GuestAddress{info+2},16,87);co_return done(hfile_error);}
            const auto fail=[&]{memory.store(GuestAddress{info+2},16,last_error_);return done(hfile_error);};
            if(mode&of_parse){
                (void)co_await service_callback::call(api("GetFullPathNameA"),{name,path_size,path,0});
                const auto drive=static_cast<std::uint32_t>(co_await service_callback::call(api("GetDriveTypeA"),{path}));
                memory.store(GuestAddress{info+1},8,drive!=2?1:0);// DRIVE_REMOVABLE 以外視為固定磁碟
                co_return done(0);
            }
            std::uint64_t handle=0;
            if(mode&of_create){
                handle=co_await open_file(name,mode,2);
                if(handle==invalid)co_return fail();
                (void)co_await service_callback::call(api("GetFullPathNameA"),{name,path_size,path,0});
            }else{
                const auto length=static_cast<std::uint32_t>(co_await service_callback::call(api("SearchPathA"),{0,name,0,path_size,path,0}));
                if(!length || length>path_size){if(length>path_size)last_error_=206;co_return fail();}
                if(mode&of_delete){
                    if(!static_cast<std::uint32_t>(co_await service_callback::call(api("DeleteFileA"),{path})))co_return fail();
                    co_return done(1);
                }
                handle=co_await open_file(path,mode,3);
                if(handle==invalid)co_return fail();
                // Reserved1／Reserved2 保存開檔時的 DOS 日期時間，OF_VERIFY 依此判斷檔案是否變動。
                const auto scratch=allocate_heap(memory,12);
                if(!scratch){(void)co_await service_callback::call(api("CloseHandle"),{handle});last_error_=8;co_return fail();}
                (void)co_await service_callback::call(api("GetFileTime"),{handle,0,0,scratch});
                (void)co_await service_callback::call(api("FileTimeToDosDateTime"),{scratch,scratch+8,scratch+10});
                const auto date=memory.load(GuestAddress{scratch+8},16),time=memory.load(GuestAddress{scratch+10},16);
                (void)free_heap(memory,scratch,state);
                if((mode&of_verify) && (mode&of_reopen) && (memory.load(GuestAddress{info+4},16)!=date || memory.load(GuestAddress{info+6},16)!=time)){
                    (void)co_await service_callback::call(api("CloseHandle"),{handle});
                    last_error_=2;co_return fail();
                }
                memory.store(GuestAddress{info+4},16,date);memory.store(GuestAddress{info+6},16,time);
            }
            if(mode&of_exist){(void)co_await service_callback::call(api("CloseHandle"),{handle});co_return done(1);}
            co_return done(static_cast<std::uint32_t>(handle));
        });
}
std::uint32_t WindowsServices::open_mailslot(std::u16string path,std::uint32_t rights,std::uint32_t mode,
                                             CreationSecurity attributes,const MailslotInfo* create,std::uint64_t& result) try {
    auto node=mailslot::server(path);
    if(node.empty())return 123;
    if(node!=u"."){
        if(create)return 123;
        if(!mailslot::equal_ascii(node,guest_computer_name) && !mailslot::equal_ascii(node,u"localhost"))return 53;
        path.replace(2,node.size(),u".");
    }
    if(!runtime_.network.external_io)return 50;
    if(!file_table_has_room(files_.size()))return 8;
    if(rights&0x1000000U)return 1314;
    NamedPipe::Opened opened;
    if(create){
        auto bytes=object_security_descriptor(std::move(attributes.descriptor),true,true);
        opened=NamedPipe::create_mailslot(mapping_session(),path,create->quota,create->maximum,create->timeout,bytes);
        rights=security::mapped_access(rights,pipe_access_mapping);
    }else{
        opened=NamedPipe::open(mapping_session(),path,0,{},0,
            [&](const auto& stored){return object_security_access(stored,rights,pipe_access_mapping);});
        rights=opened.access;
    }
    if(opened.error)return opened.error;
    FileHandle file;file.pipe=std::move(opened.pipe);file.pipe_mode=2;file.mode=mode;
    file.access=rights;file.path=utf16_to_utf8(path);file.bytes=std::make_shared<const std::vector<std::uint8_t>>();
    const auto handle=runtime_.allocate_wait_handle();file.object=handle;
    try{
        runtime_.win_file_positions.emplace(handle,0);
        files_.emplace(handle,std::move(file));
        if(attributes.inherit)runtime_.handle_flags[handle]=1;
    }catch(...){files_.erase(handle);runtime_.win_file_positions.erase(handle);runtime_.handle_flags.erase(handle);throw;}
    result=handle;return 0;
}catch(const SecurityDescriptorError& e){return e.code;}catch(const std::bad_alloc&){return 8;}

std::optional<std::uint32_t> WindowsServices::invoke_file_io(GuestState &state, GuestMemory &memory,
                                                             const WindowsServiceDescriptor &service,const FileOpenArguments* arguments) {
    if(service.symbol=="CallNamedPipeA" || service.symbol=="CallNamedPipeW")return invoke_call_named_pipe(state,memory,service);
    if(service.symbol=="OpenFile" || service.symbol=="_lopen" || service.symbol=="_lcreat" || service.symbol=="_lclose" || service.symbol=="_lread" || service.symbol=="_hread" || service.symbol=="_lwrite" || service.symbol=="_hwrite" || service.symbol=="_llseek")return invoke_legacy_file(state,memory,service);
    if(service.symbol=="LockFile" || service.symbol=="UnlockFile" || service.symbol=="LockFileEx" || service.symbol=="UnlockFileEx")return invoke_file_lock(state,memory,service);
    if(service.symbol=="GetOverlappedResult" || service.symbol=="GetOverlappedResultEx")return invoke_overlapped_result(state,memory,service);
    const WindowsCall frame(state, memory, service);
    if(service.symbol=="CancelIo" || service.symbol=="CancelIoEx")
        if(const auto value=invoke_native_file_io(state,memory,service)){frame.return_to(state,*value);return std::nullopt;}
    const auto arg=[&](unsigned i){return arguments?arguments->at(i):frame(i);};
    const auto symbol = service.symbol;
    const auto u32 = [&](unsigned i) { return static_cast<std::uint32_t>(arg(i)); };
    const unsigned unit = x86_ ? 4 : 8;
    const std::uint8_t bits = x86_ ? 32 : 64;
    std::uint64_t result = 0;
    const auto fail = [&](std::uint32_t error) {
        last_error_ = error;
        result = 0;
    };
    const auto text = [&]() {
        return symbol.ends_with('W') ? read_utf16(memory, GuestAddress{arg(0)}, 256)
                                     : ansi_to_utf16(read_ansi(memory, arg(0), 256));
    };
    if ((symbol == "CancelIo" || symbol == "CancelIoEx") && runtime_.network.sockets.contains(arg(0)))
        return invoke_network_extension(state, memory, service);
    if(symbol.starts_with("CreateMailslot")){
        std::uint32_t error{};
        try{
            const auto path=symbol.ends_with('W')?read_utf16(memory,GuestAddress{arg(0)},32768):ansi_to_utf16(read_ansi(memory,arg(0),32768));
            MailslotInfo create;create.maximum=u32(1);create.timeout=u32(2)==UINT32_MAX?INT64_MAX:-std::int64_t{u32(2)}*10000;
            error=open_mailslot(path,0x1f0189U,0,read_security_attributes(memory,arg(3),x86_),&create,result);
        }catch(const MemoryFault&){error=998;}catch(const SecurityDescriptorError& e){error=e.code;}
        if(error){last_error_=error;result=x86_?UINT32_MAX:UINT64_MAX;}
    }else if(symbol=="GetMailslotInfo" || symbol=="SetMailslotInfo"){
        const auto file=files_.find(arg(0));MailslotInfo info;
        if(file==files_.end())fail(6);
        else if(!file->second.pipe || !file->second.pipe->mailslot() || !file->second.pipe->server())fail(1);
        else if(symbol=="SetMailslotInfo"){
            if(!(file->second.access&0x100U))fail(5);
            else if(const auto error=file->second.pipe->set_mailslot_timeout(u32(1)==UINT32_MAX?INT64_MAX:-std::int64_t{u32(1)}*10000))fail(error);
            else result=1;
        }else if(!(file->second.access&0x80U))fail(5);
        else if(const auto error=file->second.pipe->mailslot_info(info))fail(error);
        else try{
            const auto milliseconds=(info.timeout==-1 || info.timeout==INT64_MAX)?UINT32_MAX:static_cast<std::uint32_t>(std::min<std::uint64_t>(
                (info.timeout<0?0U-static_cast<std::uint64_t>(info.timeout):static_cast<std::uint64_t>(info.timeout))/10000,UINT32_MAX-1));
            std::array<std::uint32_t,4> values{info.maximum,info.next_size,info.messages,milliseconds};
            for(unsigned i=0;i<values.size();++i)if(arg(i+1))memory.check(GuestAddress{arg(i+1)},4,Access::Write);
            for(unsigned i=0;i<values.size();++i)if(arg(i+1))memory.store(GuestAddress{arg(i+1)},32,values[i]);
            result=1;
        }catch(const MemoryFault&){fail(998);}
    }else if (symbol == "CreatePipe") {
        if (!arg(0) || !arg(1))
            fail(87);
        else if (!runtime_.network.external_io)
            fail(50);
        else if (!file_table_has_room(files_.size(), 2))
            fail(8);
        else {
            const auto first = runtime_.allocate_wait_handle(), second = runtime_.allocate_wait_handle();
            try {
                memory.check(GuestAddress{arg(0)}, unit, Access::Write);
                memory.check(GuestAddress{arg(1)}, unit, Access::Write);
                const auto attributes = read_security_attributes(memory, arg(2), x86_, true);
                const auto descriptor = object_security_descriptor(attributes.descriptor, true, true);
                auto pair = NamedPipe::anonymous(mapping_session(), u32(3), descriptor);
                if (pair.error)
                    fail(pair.error);
                else {
                    const auto insert = [&](std::uint64_t id, std::shared_ptr<NamedPipe> endpoint,
                                            std::uint32_t access) {
                        FileHandle file;
                        file.pipe = std::move(endpoint);
                        file.bytes = std::make_shared<const std::vector<std::uint8_t>>();
                        file.access = access;
                        file.mode = 0x20;
                        file.object = id;
                        files_.emplace(id, std::move(file));
                        runtime_.win_file_positions.emplace(id, 0);
                        runtime_.handle_flags[id] = attributes.inherit ? 1U : 0U;
                    };
                    insert(first, std::move(pair.read), 0x120089U);
                    insert(second, std::move(pair.write), 0x120116U);
                    memory.store(GuestAddress{arg(0)}, bits, first);
                    memory.store(GuestAddress{arg(1)}, bits, second);
                    result = 1;
                }
            } catch (const SecurityDescriptorError &error) {
                fail(error.code);
            } catch (const MemoryFault &) {
                fail(998);
            } catch (const std::bad_alloc &) {
                fail(8);
            }
            if (!result)
                for (const auto id : {first, second}) {
                    files_.erase(id);
                    runtime_.win_file_positions.erase(id);
                    runtime_.handle_flags.erase(id);
                }
        }
        if (!result)
            trace_pipe_create_failure(process_id(), symbol, last_error_, files_.size());
    } else if (symbol.starts_with("CreateNamedPipe") || symbol.starts_with("CreateFile")) {
        const bool server = symbol.starts_with("CreateNamedPipe");
        NamedPipe::Opened opened;
        bool inherit{};
        std::uint32_t rights{};
        try {
            auto attributes = read_security_attributes(memory, arg(server ? 7 : 3), x86_, server);
            inherit = attributes.inherit;
            constexpr auto mapping = pipe_access_mapping;
            rights = server ? ((u32(1) & 1U ? mapping[0] : 0U) | (u32(1) & 2U ? mapping[1] : 0U) | 0x100000U |
                               (u32(1) & 0x10c0000U))
                            : u32(1);
            if (!arg(0) || (server && (!(u32(1) & 3) || !u32(3) || u32(3) > 255)))
                opened.error = 87;
            else if (!runtime_.network.external_io)
                opened.error = 50;
            else if (!file_table_has_room(files_.size()))
                opened.error = 8;
            else if (server && (u32(1) & ~0xc10c0003U))
                opened.error = 87;
            else if (rights & 0x1000000U)
                opened.error = 1314;
            else if (!server && (u32(4) != 3 || arg(6) || (u32(1) & ~0xf31f01ffU) || (u32(5) & ~0x401f0080U)))
                opened.error = 50;
            else {
                if (server) {
                    auto &sd = attributes.descriptor;
                    if (!(sd.control & 4U)) {
                        initialize_tokens();
                        sd.control |= 4;
                        sd.data[3] = default_pipe_acl(runtime_.token_objects.at(effective_token_id()).owner);
                    }
                    const auto bytes = object_security_descriptor(std::move(sd), true, true);
                    opened = NamedPipe::create(
                        mapping_session(), text(), u32(1) & 3, u32(2), u32(3), u32(4), u32(5), u32(6),
                        (u32(1) & 0x80000) != 0, 0x2000, 1, UINT32_MAX, bytes,
                        [&](const auto &stored) { return object_security_access(stored, rights | 4U, mapping); });
                } else {
                    auto [context, error] = pipe_client_token(u32(5));
                    if (error)
                        opened.error = error;
                    else
                        opened = NamedPipe::open(
                            mapping_session(), text(), 0, context,
                            runtime_.token_objects.at(effective_token_id()).integrity,
                            [&](const auto &stored) { return object_security_access(stored, rights, mapping); });
                }
            }
        } catch (const SecurityDescriptorError &error) {
            opened.error = error.code;
        } catch (const MemoryFault &) {
            opened.error = 998;
        } catch (const std::bad_alloc &) {
            opened.error = 8;
        }
        if (opened.error) {
            trace_pipe_create_failure(process_id(), symbol, opened.error, files_.size());
            last_error_ = opened.error;
            result = x86_ ? UINT32_MAX : UINT64_MAX;
        } else {
            FileHandle file;
            file.pipe = std::move(opened.pipe);
            file.bytes = std::make_shared<const std::vector<std::uint8_t>>();
            file.access = server ? rights : opened.access;
            file.mode = (u32(server ? 1 : 5) & 0x40000000) ? 0 : 0x20;
            file.pipe_mode = server ? u32(2) & 3 : 0;
            result = runtime_.allocate_wait_handle();
            file.object = result;
            files_.emplace(result, std::move(file));
            runtime_.handle_flags[result] = inherit ? 1 : 0;
        }
    } else if (symbol.starts_with("WaitNamedPipe")) {
        auto &thread = threads_.items.at(threads_.current);
        std::uint32_t timeout = 0;
        const auto error = NamedPipe::available(mapping_session(), text(), timeout);
        if (!error) {
            result = 1;
            thread.wait = {};
        } else if (error != 231) {
            fail(error);
            thread.wait = {};
        } else if (thread.wait.kind == ThreadWaitKind::FileIo && thread.wait.timed_out) {
            fail(121);
            thread.wait = {};
        } else {
            thread.wait = {};
            thread.wait.kind = ThreadWaitKind::FileIo;
            thread.wait.handles = {0};
            thread.wait.deadline = u32(1) == UINT32_MAX
                                       ? UINT64_MAX
                                       : runtime_.clock_ticks + std::uint64_t{u32(1) ? u32(1) : timeout} * 10000;
            thread.status = ThreadStatus::Waiting;
            schedule(state, memory);
            return std::nullopt;
        }
    } else {
        const auto file = files_.find(arg(0));
        const bool generic = symbol == "GetOverlappedResult" || symbol == "CancelIo" ||
                             symbol == "CancelIoEx";
        const bool serial_operation = symbol == "ReadFile" || symbol == "WriteFile" || symbol == "ReadFileEx" ||
                                      symbol == "WriteFileEx" || symbol == "FlushFileBuffers" ||
                                      symbol == "WaitCommEvent";
        if (file == files_.end() || (symbol == "WaitCommEvent" && !file->second.serial) ||
            (!file->second.pipe && !((file->second.serial || file->second.hid) && serial_operation) && !generic))
            fail(6);
        else if(file->second.pipe && file->second.pipe->mailslot() && symbol.find("NamedPipe")!=symbol.npos)fail(1);
        else if (symbol == "GetNamedPipeClientProcessId" || symbol == "GetNamedPipeServerProcessId") {
            if (!arg(1))
                fail(87);
            else {
                std::uint32_t pid{};
                const auto error = file->second.pipe->process_id(symbol == "GetNamedPipeClientProcessId", pid);
                if (error)
                    fail(error);
                else {
                    memory.store(GuestAddress{arg(1)}, 32, pid);
                    result = 1;
                }
            }
        } else if (symbol == "GetNamedPipeClientSessionId" || symbol == "GetNamedPipeServerSessionId") {
            // 虛擬 Windows 只有一個互動工作階段（與 WTSGetActiveConsoleSessionId 相同）；先確認另一端已連線。
            std::uint32_t pid{};
            if (!arg(1))
                fail(87);
            else if (const auto error = file->second.pipe->process_id(symbol == "GetNamedPipeClientSessionId", pid))
                fail(error);
            else {
                memory.store(GuestAddress{arg(1)}, 32, 1);
                result = 1;
            }
        } else if (symbol == "GetNamedPipeClientComputerNameA" || symbol == "GetNamedPipeClientComputerNameW") {
            // 管道只在本機虛擬環境內連線：用戶端在本機時依 Windows 回 ERROR_PIPE_LOCAL。
            std::uint32_t pid{};
            if (const auto error = file->second.pipe->process_id(true, pid))
                fail(error);
            else
                fail(229);
        } else if (symbol == "SetNamedPipeHandleState") {
            const auto mode =
                arg(1) ? static_cast<std::uint32_t>(memory.load(GuestAddress{arg(1)}, 32)) : file->second.pipe_mode;
            if ((mode & ~3U) || ((mode & 2) && !(file->second.pipe->information().mode & 4)))
                fail(87);
            else if (arg(2) || arg(3))
                fail(50);
            else {
                file->second.pipe_mode = mode;
                result = 1;
            }
        } else if (symbol == "GetNamedPipeInfo" || symbol.starts_with("GetNamedPipeHandleState")) {
            const auto info = file->second.pipe->information();
            const bool flags = symbol == "GetNamedPipeInfo";
            const std::array values{
                flags ? info.mode | (file->second.pipe->server() ? 1U : 0U) : file->second.pipe_mode,
                flags ? info.output_size : info.instances, flags ? info.input_size : 0U, flags ? info.maximum : 0U};
            if (!flags && arg(5))
                fail(50);
            else {
                for (unsigned i = 1; i < 5; ++i)
                    if (arg(i))
                        memory.check(GuestAddress{arg(i)}, 4, Access::Write);
                for (unsigned i = 1; i < 5; ++i)
                    if (arg(i))
                        memory.store(GuestAddress{arg(i)}, 32, values[i - 1]);
                result = 1;
            }
        } else if (symbol == "PeekNamedPipe") {
            if (u32(2) > output_limit)
                fail(87);
            else {
                for (unsigned i = 3; i < 6; ++i)
                    if (arg(i))
                        memory.check(GuestAddress{arg(i)}, 4, Access::Write);
                const auto count = arg(1) ? u32(2) : 0;
                memory.check(GuestAddress{arg(1)}, count, Access::Write);
                std::vector<std::uint8_t> data(count);
                std::uint32_t available{}, remaining{};
                const auto io = file->second.pipe->read(data, file->second.pipe->message_type(), true,
                                                        &available, &remaining);
                process_io::record(process_io::Kind::Other, io.bytes);
                if (io.error)
                    fail(io.error);
                else {
                    memory.write(GuestAddress{arg(1)}, std::span(data).first(io.bytes));
                    if (arg(3))
                        memory.store(GuestAddress{arg(3)}, 32, io.bytes);
                    if (arg(4))
                        memory.store(GuestAddress{arg(4)}, 32, available);
                    if (arg(5))
                        memory.store(GuestAddress{arg(5)}, 32, remaining);
                    result = 1;
                }
            }
        } else if (symbol == "DisconnectNamedPipe") {
            const auto error = file->second.pipe->disconnect();
            if (error)
                fail(error);
            else {
                cancel_file_io(memory, arg(0));
                result = 1;
            }
        } else if (symbol == "CancelIo" || symbol == "CancelIoEx") {
            const bool extended = symbol == "CancelIoEx";
            const auto handles = device_object_handles(arg(0)); // 裝置要求屬於裝置物件：經同一物件任何一個 handle（含複本）發出的都算
            const auto present = std::any_of(pending_file_io_.begin(), pending_file_io_.end(), [&](const auto &io) {
                return io.handle == arg(0) && !io.done &&
                       (extended ? (!arg(1) || arg(1) == io.overlapped || arg(1) == io.native_iosb) : io.thread == threads_.current);
            }) || std::any_of(device_requests_.begin(), device_requests_.end(), [&](const auto &request) {
                return std::find(handles.begin(), handles.end(), request.handle) != handles.end() &&
                       (extended ? (!arg(1) || arg(1) == request.overlapped) : request.thread == threads_.current);
            });
            if (!present && extended)
                fail(1168);
            else {
                for (const auto other : handles)
                    if (other != arg(0))
                        (void)cancel_device_requests(memory, other, extended ? 0 : threads_.current, extended ? arg(1) : 0);
                cancel_file_io(memory, arg(0), extended ? 0 : threads_.current, extended ? arg(1) : 0);
                result = 1;
            }
        } else if (symbol == "ConnectNamedPipe" || symbol == "ReadFile" || symbol == "WriteFile" ||
                   symbol == "ReadFileEx" || symbol == "WriteFileEx" || symbol == "TransactNamedPipe" ||
                   symbol == "FlushFileBuffers" || symbol == "WaitCommEvent") {
            const auto previous = std::find_if(pending_file_io_.begin(), pending_file_io_.end(), [&](const auto &io) {
                return (!io.overlapped || io.blocking) && io.kind != PendingFileIo::Kind::Lock &&
                       io.thread == threads_.current && io.handle == arg(0);
            });
            if (previous != pending_file_io_.end()) {
                // 同步 I/O 阻塞後恢復的執行緒：結果與等待狀態由完整路徑交付。
                if (local_plain_service_)
                    throw LocalServiceRefused{};
                if (!previous->done)
                    throw HostCallFault("管道尚未完成卻恢復執行緒");
                const auto completed = previous->result;
                pending_file_io_.erase(previous);
                threads_.items.at(threads_.current).wait = {};
                if (completed.error)
                    fail(completed.error);
                else
                    result = 1;
            } else {
                PendingFileIo io;
                io.handle = arg(0);
                io.thread = threads_.current;
                if(service.family=="internal-nt-file"){
                    io.native_iosb=arg(6);io.native_context=arg(7);io.routine=arg(8);
                }
                io.hid = file->second.hid != nullptr;
                if (symbol == "ConnectNamedPipe") {
                    io.kind = PendingFileIo::Kind::Connect;
                    io.overlapped = arg(1);
                } else if (symbol == "FlushFileBuffers")
                    io.kind = PendingFileIo::Kind::Flush;
                else if (symbol == "WaitCommEvent") {
                    io.kind = PendingFileIo::Kind::CommEvent;
                    io.output = arg(1);
                    io.output_size = 4;
                    io.overlapped = arg(2);
                } else if (symbol == "TransactNamedPipe") {
                    io.kind = PendingFileIo::Kind::Transact;
                    io.input = arg(1);
                    io.input_size = u32(2);
                    io.output = arg(3);
                    io.output_size = u32(4);
                    io.count_pointer = arg(5);
                    io.overlapped = arg(6);
                } else {
                    const bool extended = symbol.ends_with("Ex"), writing = symbol.starts_with("Write");
                    io.kind = writing ? PendingFileIo::Kind::Write : PendingFileIo::Kind::Read;
                    io.count_pointer = extended ? 0 : arg(3);
                    io.overlapped = arg(extended ? 3 : 4);
                    if(!io.native_iosb)io.routine = extended ? arg(4) : 0;
                    if (writing) {
                        io.input = arg(1);
                        io.input_size = u32(2);
                    } else {
                        io.output = arg(1);
                        io.output_size = u32(2);
                    }
                }
                io.immediate = (file->second.pipe_mode & 1) && io.kind != PendingFileIo::Kind::Flush;
                const bool reading = io.kind == PendingFileIo::Kind::Read || io.kind == PendingFileIo::Kind::Transact,
                           writing = io.kind == PendingFileIo::Kind::Write || io.kind == PendingFileIo::Kind::Transact;
                std::uint32_t error = 0;
                if(file->second.pipe && file->second.pipe->mailslot() && io.kind==PendingFileIo::Kind::Read){
                    MailslotInfo info;
                    if(!file->second.pipe->mailslot_info(info)){
                        const auto now=runtime_.clock_ticks;
                        const auto absolute=info.timeout>0 && info.timeout!=INT64_MAX?runtime_.system_filetime():0;
                        const auto interval=info.timeout<0?0U-static_cast<std::uint64_t>(info.timeout):
                            static_cast<std::uint64_t>(info.timeout)>absolute?static_cast<std::uint64_t>(info.timeout)-absolute:0;
                        io.mailslot_deadline=info.timeout==-1 || info.timeout==INT64_MAX || interval>UINT64_MAX-now?UINT64_MAX:now+interval;
                    }
                }
                if (pending_file_io_.size()>=1024)
                    error = 8;
                else if (file->second.serial && (io.kind == PendingFileIo::Kind::CommEvent && !io.output))
                    error = 87;
                else if (file->second.serial && io.kind == PendingFileIo::Kind::CommEvent &&
                         std::any_of(pending_file_io_.begin(), pending_file_io_.end(), [&](const auto &other) {
                             return !other.done && other.kind == PendingFileIo::Kind::CommEvent &&
                                    files_.contains(other.handle) &&
                                    files_.at(other.handle).object == file->second.object;
                         }))
                    error = 87;
                else if ((file->second.serial || file->second.hid) && !(file->second.mode & 0x30) && !io.overlapped &&
                         io.kind != PendingFileIo::Kind::Flush)
                    error = 87;
                else if (symbol.ends_with("Ex") &&
                         (!io.routine || !io.overlapped || (file->second.mode & 0x30) || file->second.completion_port))
                    error = 87;
                else if (io.routine &&
                         (threads_.items.at(threads_.current).apcs.size() +
                              static_cast<std::size_t>(std::count_if(
                                  pending_file_io_.begin(), pending_file_io_.end(),
                                  [&](const auto &p) { return p.thread == threads_.current && p.routine; })) >=
                          1024))
                    error = 8;
                else if ((reading && !(file->second.access & 0x80000001)) ||
                         (writing && !(file->second.access & 0x40000002)))
                    error = 5;
                else if (io.kind == PendingFileIo::Kind::Transact && !(file->second.pipe_mode & 2))
                    error = 87;
                else if ((reading || writing) && !io.overlapped && !io.count_pointer)
                    error = 87;
                else if (io.input_size > output_limit || io.output_size > output_limit)
                    error = 87;
                else if (io.overlapped && std::any_of(pending_file_io_.begin(), pending_file_io_.end(),
                                                      [&](const auto &p) { return p.overlapped == io.overlapped; }))
                    error = 87;
                if (!error && io.overlapped) {
                    memory.check(GuestAddress{io.overlapped}, x86_ ? 20 : 32, Access::Write);
                    io.event = io.routine && !io.native_iosb ? 0 : memory.load(GuestAddress{io.overlapped + (x86_ ? 16 : 24)}, bits);
                    const auto e = runtime_.wait_objects.find(io.event & ~UINT64_C(1));
                    if ((io.event & ~UINT64_C(1)) &&
                        (e == runtime_.wait_objects.end() || e->second.kind != WaitObject::Kind::Event))
                        error = 6;
                    else if (file->second.serial && io.kind == PendingFileIo::Kind::CommEvent &&
                             !(file->second.mode & 0x30) &&
                             (!(io.event & ~UINT64_C(1)) || e == runtime_.wait_objects.end() ||
                              !e->second.manual_reset))
                        error = 87;
                }
                if (!error && io.kind == PendingFileIo::Kind::Connect) {
                    const auto connected = file->second.pipe->connect();
                    if (!connected.pending)
                        error = connected.error ? connected.error : 535;
                }
                if (error)
                    fail(error);
                else {
                    if (io.count_pointer) {
                        memory.check(GuestAddress{io.count_pointer}, 4, Access::Write);
                        memory.store(GuestAddress{io.count_pointer}, 32, 0);
                    }
                    memory.check(GuestAddress{io.input}, io.input_size, Access::Read);
                    memory.check(GuestAddress{io.output}, io.output_size, Access::Write);
                    if (io.hid)
                        io.blocking =
                            !io.overlapped || (file->second.mode & 0x30) || io.kind == PendingFileIo::Kind::Flush;
                    // NtReadFile／NtWriteFile 一律帶內部的 OVERLAPPED；以同步模式開啟的管道仍要等到完成才返回，不可回 STATUS_PENDING。
                    if (io.native_iosb && file->second.pipe && (file->second.mode & 0x30))
                        io.blocking = true;
                    if (file->second.serial) {
                        std::vector<std::uint8_t> data(io.kind == PendingFileIo::Kind::Read ? io.output_size
                                                                                            : io.input_size);
                        if (io.input_size)
                            memory.read(GuestAddress{io.input}, data);
                        io.serial = file->second.serial->transfer(
                            io.kind == PendingFileIo::Kind::Read        ? SerialTransfer::Kind::Read
                            : io.kind == PendingFileIo::Kind::Write     ? SerialTransfer::Kind::Write
                            : io.kind == PendingFileIo::Kind::CommEvent ? SerialTransfer::Kind::Event
                                                                        : SerialTransfer::Kind::Flush,
                            std::move(data));
                        io.blocking =
                            !io.overlapped || (file->second.mode & 0x30) || io.kind == PendingFileIo::Kind::Flush;
                    }
                    if (io.overlapped) {
                        memory.store(GuestAddress{io.overlapped}, bits, 0x103);
                        memory.store(GuestAddress{io.overlapped + unit}, bits, 0);
                        if (io.event & ~UINT64_C(1))
                            runtime_.wait_objects.at(io.event & ~UINT64_C(1)).set_signal(false);
                    }
                    set_file_io_signaled(io.handle, false);
                    pending_file_io_.push_back(io);
                    try {
                        poll_file_io(memory);
                    } catch (...) {
                        // 協調者本地服務失敗時會還原後由完整路徑重做：其他待命 I/O 的客體緩衝故障不可留下這筆尚未嘗試的要求，
                        // 否則會重複排入。這筆已完成就不能重做（資料已送出或取走），照常回報結果。
                        if (!local_plain_service_)
                            throw;
                        const auto own = std::find_if(pending_file_io_.begin(), pending_file_io_.end(), [&](const auto &p) {
                            return p.handle == io.handle && p.thread == io.thread && p.overlapped == io.overlapped;
                        });
                        if (own == pending_file_io_.end() || !(own->done || own->attempted)) {
                            if (own != pending_file_io_.end())
                                pending_file_io_.erase(own);
                            throw LocalServiceRefused{};
                        }
                    }
                    const auto current =
                        std::find_if(pending_file_io_.begin(), pending_file_io_.end(), [&](const auto &p) {
                            return p.handle == io.handle && p.thread == io.thread && p.overlapped == io.overlapped;
                        });
                    if (current->done) {
                        const auto completed = current->result;
                        pending_file_io_.erase(current);
                        if (completed.error && !(io.routine && !io.native_iosb && completed.error == 234))
                            fail(completed.error);
                        else {
                            result = 1;
                            if (completed.error)
                                last_error_ = completed.error;
                        }
                    } else if (io.overlapped && !io.blocking) {
                        current->notify = true;
                        if (io.routine && !io.native_iosb)
                            result = 1;
                        else
                            fail(997);
                    } else {
                        // 協調者本地只收立即可完成的同步管道讀寫；其他端點搶先取走資料或占滿佇列才會到這裡，這時尚未傳輸任何位元組，
                        // 撤回要求後由完整路徑重做並登記等待。
                        if (local_plain_service_ && !current->pipe_write.end) {
                            pending_file_io_.erase(current);
                            set_file_io_signaled(io.handle, true);
                            throw LocalServiceRefused{};
                        }
                        auto &thread = threads_.items.at(threads_.current);
                        thread.status = ThreadStatus::Waiting;
                        thread.wait = {};
                        thread.wait.kind = ThreadWaitKind::FileIo;
                        thread.wait.handles = {io.handle};
                        schedule(state, memory);
                        return std::nullopt;
                    }
                }
            }
        } else
            fail(50);
    }
    frame.return_to(state, result);
    return std::nullopt;
}
} // namespace x64arm
