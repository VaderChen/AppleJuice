#include "x64arm/windows_services.hpp"
#include <algorithm>

namespace x64arm {
std::span<const WindowsServiceDescriptor> registered_wait_service_descriptors(){
    static constexpr WindowsServiceDescriptor table[]{
        {"kernel32.dll","QueueUserWorkItem",3,0,0,0x4},{"kernel32.dll","RegisterWaitForSingleObject",6,0,0,0x30},{"kernel32.dll","RegisterWaitForSingleObjectEx",5,0,0,0x18},{"kernel32.dll","UnregisterWait",1},{"kernel32.dll","UnregisterWaitEx",2},
        {"kernel32.dll","CreateTimerQueue",0},{"kernel32.dll","CreateTimerQueueTimer",7,0,0,0x70},
        {"kernel32.dll","ChangeTimerQueueTimer",4,0,0,0xc},{"kernel32.dll","DeleteTimerQueueTimer",3},
        {"kernel32.dll","DeleteTimerQueueEx",2},{"kernel32.dll","DeleteTimerQueue",1},
        {"internal-threadpool","WaitDispatch",1},{"internal-threadpool","ThreadpoolCleanupGroupWait",1},
        {"internal-wnf","Deliver",1},
        {"ntdll.dll","NtCreateWnfStateName",7},{"ntdll.dll","ZwCreateWnfStateName",7},
        {"ntdll.dll","NtDeleteWnfStateName",1},{"ntdll.dll","ZwDeleteWnfStateName",1},
        {"ntdll.dll","NtQueryWnfStateNameInformation",5},{"ntdll.dll","ZwQueryWnfStateNameInformation",5},
        {"ntdll.dll","NtQueryWnfStateData",6},{"ntdll.dll","ZwQueryWnfStateData",6},
        {"ntdll.dll","NtUpdateWnfStateData",7},{"ntdll.dll","ZwUpdateWnfStateData",7},
        {"ntdll.dll","NtDeleteWnfStateData",2},{"ntdll.dll","ZwDeleteWnfStateData",2},
        {"ntdll.dll","RtlQueryWnfStateData",5,0x2},{"ntdll.dll","RtlQueryWnfStateDataWithExplicitScope",6,0x2},
        {"ntdll.dll","RtlPublishWnfStateData",5,0x1},{"ntdll.dll","RtlTestAndPublishWnfStateData",6,0x1},
        {"ntdll.dll","RtlSubscribeWnfStateChangeNotification",8,0x2},
        {"ntdll.dll","RtlUnsubscribeWnfStateChangeNotification",1},{"ntdll.dll","RtlUnsubscribeWnfNotificationWaitForCompletion",1},
        {"ntdll.dll","RtlAllocateWnfSerializationGroup",0},
        {"kernel32.dll","CreateThreadpoolCleanupGroup",0},{"kernel32.dll","CloseThreadpoolCleanupGroup",1},{"kernel32.dll","CloseThreadpoolCleanupGroupMembers",3},
        {"kernel32.dll","SetThreadpoolTimerEx",4,0,0,0xc},{"kernel32.dll","SetThreadpoolStackInformation",2},{"kernel32.dll","QueryThreadpoolStackInformation",2}
        ,{"kernel32.dll","CreateThreadpool",1},{"kernel32.dll","CloseThreadpool",1},
        {"kernel32.dll","SetThreadpoolThreadMaximum",2,0,0,0x2},{"kernel32.dll","SetThreadpoolThreadMinimum",2,0,0,0x2}
        ,{"kernel32.dll","CreateThreadpoolWork",3},{"kernel32.dll","SubmitThreadpoolWork",1},
        {"kernel32.dll","WaitForThreadpoolWorkCallbacks",2,0,0,0x2},{"kernel32.dll","CloseThreadpoolWork",1},
        {"kernel32.dll","CreateThreadpoolTimer",3},{"kernel32.dll","SetThreadpoolTimer",4,0,0,0xc},
        {"kernel32.dll","IsThreadpoolTimerSet",1},{"kernel32.dll","WaitForThreadpoolTimerCallbacks",2,0,0,0x2},{"kernel32.dll","CloseThreadpoolTimer",1},
        {"kernel32.dll","CreateThreadpoolWait",3},{"kernel32.dll","SetThreadpoolWait",3},
        {"kernel32.dll","WaitForThreadpoolWaitCallbacks",2,0,0,0x2},{"kernel32.dll","CloseThreadpoolWait",1},
        {"kernel32.dll","CreateThreadpoolIo",4},{"kernel32.dll","StartThreadpoolIo",1},{"kernel32.dll","CancelThreadpoolIo",1},
        {"kernel32.dll","WaitForThreadpoolIoCallbacks",2,0,0,0x2},{"kernel32.dll","CloseThreadpoolIo",1},
        {"kernel32.dll","BindIoCompletionCallback",3,0,0,0x4},{"internal-threadpool","CreateThreadpoolIoNative",4},
        {"kernel32.dll","TrySubmitThreadpoolCallback",3},{"kernel32.dll","CallbackMayRunLong",1},
        {"kernel32.dll","DisassociateCurrentThreadFromCallback",1},{"kernel32.dll","SetEventWhenCallbackReturns",2},
        {"kernel32.dll","ReleaseSemaphoreWhenCallbackReturns",3,0,0,0x4},{"kernel32.dll","ReleaseMutexWhenCallbackReturns",2},
        {"kernel32.dll","LeaveCriticalSectionWhenCallbackReturns",2},{"kernel32.dll","FreeLibraryWhenCallbackReturns",2}
    };return table;
}
#include "windows_wait_completion.inc"

void WindowsServices::release_registered_wait(std::uint64_t handle){
    const auto found=registered_waits_.find(handle);if(found==registered_waits_.end())return;
    const auto registration=found->second;auto& worker=threads_.items.at(registration.worker);
    if(registration.mf_queue)worker.work_deadline_boost=0;
    if(registration.bluetooth_delivery)finish_bluetooth_delivery(registration.bluetooth_delivery);
    if(worker.status!=ThreadStatus::Exited){worker.status=ThreadStatus::Waiting;worker.wait={};worker.wait.kind=ThreadWaitKind::RegisteredWait;}
    worker.impersonation_token=0;collect_tokens();
    wait_workers_[registration.worker]=0;registered_waits_.erase(found);
    if(registration.pool_instance)release_threadpool_instance(registration.pool_instance);
    if(const auto event=runtime_.wait_objects.find(registration.completion_event);event!=runtime_.wait_objects.end())event->second.set_signal(true);
    if(registration.timer_owner){
        const auto timer=queue_timers_.find(registration.timer_owner);
        if(timer!=queue_timers_.end() && timer->second.outstanding)--timer->second.outstanding;
        collect_timer_queues();
    }
}
namespace detail {
// 常駐等待解析在獨占映射鎖下推進已登錄等待時設定（見 resident_resolve_waits）：只判斷等待，不補啟動排隊的工作項目（會建立執行緒）。
thread_local bool registered_poll_resident=false;
}
void WindowsServices::poll_registered_waits(GuestMemory& memory){
    // 待執行的工作項目：執行中的項目若都阻塞在等待（不算可執行），這裡補啟動，避免排隊的項目永遠等不到完成事件。
    if(!pending_work_items_.empty() && !detail::registered_poll_resident)if(const auto current=threads_.items.find(threads_.current);current!=threads_.items.end())
        start_pending_work_items(current->second.context,memory);
    for(auto& [handle,wait]:registered_waits_){
        (void)handle;if(!wait.armed || wait.active || wait.ready || wait.closing)continue;
        auto& worker=threads_.items.at(wait.worker);bool signaled=false;
        const auto object=runtime_.wait_objects.find(wait.target);
        // 共用事件以 acquire 原子讀取探查。未發訊且尚未逾時不需進入命名空間鎖；
        // 真正消耗自動重設事件或決定逾時前，仍在鎖內重新檢查，避免多個 waiter 重複領取。
        if(object!=runtime_.wait_objects.end() && !runtime_.wait_state(object->second).signaled() && wait.deadline>runtime_.clock_ticks)continue;
        // 共用 event／號誌以原子操作取用、不取命名空間鎖（lock_free_wait_object）；已被其他等待者取走時視為未就緒。
        SharedEventLock lock(object!=runtime_.wait_objects.end() && !runtime_.lock_free_wait_object(object->second)?runtime_.wait_lock_descriptor(object->second):-1);
        if(object!=runtime_.wait_objects.end())signaled=runtime_.wait_state(object->second).signaled();
        else if(const auto id=thread_id(wait.target))signaled=threads_.items.at(id).status==ThreadStatus::Exited;
        else if(const auto result=process_signaled(wait.target))signaled=*result;
        if(signaled && object!=runtime_.wait_objects.end() && !runtime_.wait_state(object->second).consume_signal())signaled=false;
        if(!signaled && wait.deadline>runtime_.clock_ticks)continue;
        wait.timed_out=!signaled;wait.ready=true;wait.armed=false;
        worker.status=ThreadStatus::Runnable;
    }
}
std::optional<std::uint32_t> WindowsServices::resume_registered_wait(GuestState& state,GuestMemory& memory){
    const auto handle=wait_workers_.at(threads_.current);auto& wait=registered_waits_.at(handle);
    if(wait.pool_instance && !wait.pool_cleanup){
        if(cleanup_threadpool_callback(state,memory,wait.pool_instance))return std::nullopt;
        wait.pool_cleanup=true;
    }
    wait.active=false;
    for(const auto pointer:wait.callback_storage)free_heap(memory,pointer,state);
    wait.callback_storage.clear();
    if(wait.device_owner)finish_device_notification(state,memory,wait.device_owner);
    if(wait.mib_owner)finish_mib_notification(state,memory,wait.mib_owner);
    if(wait.closing){release_registered_wait(handle);start_pending_work_items(state,memory);}
    else {
        wait.armed=!(wait.flags&8U);
        wait.deadline=wait.armed?runtime_.clock_ticks+std::min(wait.interval_ticks,UINT64_MAX-runtime_.clock_ticks):UINT64_MAX;
        auto& worker=threads_.items.at(threads_.current);worker.status=ThreadStatus::Waiting;worker.wait={};worker.wait.kind=ThreadWaitKind::RegisteredWait;worker.wait.deadline=wait.deadline;
    }
    schedule(state,memory);return std::nullopt;
}
// 工作項目的併行上限（見 pending_work_items_）。X64ARM_POOL_WORK_QUEUE=0 恢復「每個工作項目立刻配一條執行緒、超過 64 個回失敗」。
static bool pool_work_queue_enabled() noexcept {
    static const bool enabled=[] {const auto* value=std::getenv("X64ARM_POOL_WORK_QUEUE");return !value || std::string_view(value)!="0";}();
    return enabled;
}
// 正在執行或等著上 vCPU 的工作項目數；阻塞在等待中的不算（Windows 的執行緒池在工作阻塞時會追加執行緒）。
unsigned WindowsServices::pool_work_runnable() const {
    unsigned count=0;
    for(const auto& [handle,wait]:registered_waits_){
        (void)handle;if(!wait.work_item)continue;
        const auto thread=threads_.items.find(wait.worker);
        if(thread!=threads_.items.end() && thread->second.status==ThreadStatus::Runnable)++count;
    }
    return count;
}
// 執行緒池名額（64 條）是否用完，供工作項目、計時器與各家族通知回呼共用。尚未就緒的 RegisterWaitForSingleObject 登錄只是
// 等待，不占名額：Chromium 的瀏覽器程序常駐六十多筆，計入時登錄會失敗（之後的通知永遠收不到），其他回呼也全部停擺。
bool WindowsServices::pool_workers_full() const {
    constexpr std::size_t limit=64;
    if(registered_waits_.size()<limit)return false;
    return static_cast<std::size_t>(std::count_if(registered_waits_.begin(),registered_waits_.end(),[](const auto& entry){
        const auto& wait=entry.second;return !wait.target || wait.ready || wait.active;}))>=limit;
}
// 是否有可重用的閒置工作執行緒（acquire_wait_worker 不必建立新執行緒）。
bool WindowsServices::idle_wait_worker_available(std::uint64_t stack) const {
    return std::any_of(wait_workers_.begin(),wait_workers_.end(),[&](const auto& entry){
        const auto thread=threads_.items.find(entry.first);
        return !entry.second && !threadpool_worker_reserved(entry.first) && thread!=threads_.items.end() && thread->second.status!=ThreadStatus::Exited && thread->second.stack_size>=stack;
    });
}
void WindowsServices::start_pending_work_items(const GuestState& state,GuestMemory& memory){
    const auto limit=std::max(1U,runtime_.processor_count);
    while(!pending_work_items_.empty() && !pool_workers_full() && pool_work_runnable()<limit){
        auto callback=std::move(pending_work_items_.front());pending_work_items_.pop_front();
        if(queue_pool_callback(state,memory,callback)){pending_work_items_.push_front(std::move(callback));break;}
    }
}
std::uint32_t WindowsServices::queue_pool_callback(const GuestState& state,GuestMemory& memory,GuestCallback callback){
    // 與 QueueUserWorkItem 相同的一次性工作項目；以 callback_batch 傳遞完整參數，完成後由 resume_registered_wait 釋放。
    if(pool_workers_full())return 8;
    const auto worker=acquire_wait_worker(state,memory,std::max(UINT64_C(65536),runtime_.image.stack_size));if(!worker)return last_error_?last_error_:8;
    const auto handle=next_registered_wait_++;RegisteredWait wait;wait.callback_batch.push_back(std::move(callback));wait.worker=worker;
    wait.armed=false;wait.ready=true;wait.closing=true;wait.work_item=true;registered_waits_.emplace(handle,std::move(wait));wait_workers_[worker]=handle;
    auto& thread=threads_.items.at(worker);thread.status=ThreadStatus::Runnable;thread.wait={};return 0;
}
std::optional<std::uint32_t> WindowsServices::invoke_registered_wait(GuestState& state,GuestMemory& memory,const WindowsServiceDescriptor& service){
    const auto name=service.symbol;
    if(service.family=="internal-wnf" || name.find("Wnf")!=std::string_view::npos)return invoke_wnf(state,memory,service);
    const WindowsCall arg(state,memory,service);
    if(name.find("Threadpool")!=std::string_view::npos || name=="BindIoCompletionCallback" || name.ends_with("WhenCallbackReturns") || name=="CallbackMayRunLong" || name=="DisassociateCurrentThreadFromCallback")return invoke_threadpool(state,memory,service);
    if(name.find("TimerQueue")!=std::string_view::npos)return invoke_timer_queue(state,memory,service);
    const auto finish=[&](std::uint64_t value,std::uint32_t error=0){if(error)last_error_=error;arg.return_to(state,value);return std::optional<std::uint32_t>{};};
    if(name=="WaitDispatch"){
        const auto handle=wait_workers_.at(threads_.current);auto& wait=registered_waits_.at(handle);
        if(!wait.ready || wait.active)throw HostCallFault("註冊等待 callback 狀態不一致");wait.active=true;wait.ready=false;
        if(wait.perflib_operation)return advance_perflib(state,memory,wait.perflib_operation);
        if(wait.pdh_query)return advance_pdh(state,memory,wait.pdh_query);
        if(!wait.callback && wait.callback_batch.empty())return resume_registered_wait(state,memory);
        if(!wait.callback_batch.empty()){start_callbacks(state,memory,wait.callback_batch,wait.etw_operation?Continuation::EtwCallback:Continuation::RegisteredWait,wait.etw_operation);return std::nullopt;}
        auto arguments=std::vector<std::uint64_t>{wait.parameter};if(!wait.work_item)arguments.push_back(wait.timed_out?1U:0U);
        start_callbacks(state,memory,{{wait.callback,std::move(arguments)}},Continuation::RegisteredWait);return std::nullopt;
    }
    if(name=="QueueUserWorkItem"){
        if(!arg(0))return finish(0,87);
        // 長工作／持續執行緒提示；WT_EXECUTEINIOTHREAD（1）在 Vista 之後不再使用（與 CreateTimerQueueTimer 相同接受並忽略）。不提供 impersonation 移交。
        if(arg(2)&~UINT64_C(0x91))return finish(0,50);
        memory.check(GuestAddress{arg(0)},1,Access::Execute);
        // 排入一律成功（與 Windows 相同）：可執行中的工作項目已達處理器數或 worker 表已滿時先排隊，否則立刻啟動。
        // FINAL FANTASY XIII 每秒排入約 800 個工作項目；原本同時開 64 條執行緒在 2 個 vCPU 上以 Sleep(0) 互相讓出（15 分鐘 1.99 億次），
        // 超過 64 個時 QueueUserWorkItem 還會失敗。
        if(pool_work_queue_enabled()){
            if(!pending_work_items_.empty() || pool_workers_full() || pool_work_runnable()>=std::max(1U,runtime_.processor_count)){
                pending_work_items_.push_back({arg(0),{arg(1)}});return finish(1);
            }
            if(const auto error=queue_pool_callback(state,memory,{arg(0),{arg(1)}})){
                if(error!=8)return finish(0,error);
                pending_work_items_.push_back({arg(0),{arg(1)}});
            }
            return finish(1);
        }
        if(const auto error=queue_pool_callback(state,memory,{arg(0),{arg(1)}}))return finish(0,error);
        return finish(1);
    }
    if(name=="RegisterWaitForSingleObject" || name=="RegisterWaitForSingleObjectEx"){
        // Ex 版本沒有輸出參數、直接回傳等待 handle（失敗為 NULL），其餘參數依序前移。
        const bool ex=name.ends_with("Ex");const auto a=[&](unsigned index){return arg(ex?index-1:index);};
        if((!ex && !arg(0))||!a(2))return finish(0,87);
        if(a(5)&~UINT64_C(0x9c))return finish(0,50); // 不宣告 impersonation／APC I/O worker 能力。
        const auto object=runtime_.wait_objects.find(a(1));
        if(object==runtime_.wait_objects.end() && !thread_id(a(1)) && !process_signaled(a(1)).has_value())return finish(0,6);
        if(object!=runtime_.wait_objects.end() && (object->second.kind==WaitObject::Kind::Mutex || !(object->second.access&0x100000)))return finish(0,87);
        if(thread_id(a(1)) && !(thread_access(a(1))&0x100000))return finish(0,5);
        if(!ex)memory.check(GuestAddress{arg(0)},x86_?4:8,Access::Write);memory.check(GuestAddress{a(2)},1,Access::Execute);
        // 登錄數量沒有上限（與 Windows 相同，等待執行緒依登錄數追加）：等待中的登錄不占執行緒池名額，見 pool_workers_full。
        const auto worker=acquire_wait_worker(state,memory,65536);if(!worker)return finish(0,last_error_);
        const auto handle=next_registered_wait_++;RegisteredWait wait;wait.target=a(1);wait.callback=a(2);wait.parameter=a(3);wait.worker=worker;
        const auto milliseconds=static_cast<std::uint32_t>(a(4));wait.flags=static_cast<std::uint32_t>(a(5));
        wait.interval_ticks=milliseconds==UINT32_MAX?UINT64_MAX:std::uint64_t{milliseconds}*10000;
        wait.deadline=runtime_.clock_ticks+std::min(wait.interval_ticks,UINT64_MAX-runtime_.clock_ticks);
        registered_waits_.emplace(handle,wait);wait_workers_[worker]=handle;
        auto& thread=threads_.items.at(worker);thread.status=ThreadStatus::Waiting;thread.wait={};thread.wait.kind=ThreadWaitKind::RegisteredWait;thread.wait.deadline=wait.deadline;
        if(ex)return finish(handle);
        memory.store(GuestAddress{arg(0)},x86_?32:64,handle);return finish(1);
    }
    auto& calling=threads_.items.at(threads_.current);
    if(calling.wait.kind==ThreadWaitKind::RegisteredWaitCompletion && !registered_waits_.contains(arg(0))){calling.wait={};return finish(1);}
    const auto found=registered_waits_.find(arg(0));if(found==registered_waits_.end())return finish(0,6);
    auto& wait=found->second;const auto completion=name=="UnregisterWaitEx"?arg(1):0;const bool blocking=completion==(x86_?UINT32_MAX:UINT64_MAX);
    if(completion && !blocking){const auto event=runtime_.wait_objects.find(completion);if(event==runtime_.wait_objects.end() || event->second.kind!=WaitObject::Kind::Event)return finish(0,6);}
    if(wait.closing)return finish(0,6);wait.closing=true;wait.armed=false;wait.completion_event=blocking?0:completion;
    if(!wait.active){release_registered_wait(arg(0));return finish(1);}
    if(blocking && wait.worker!=threads_.current){calling.status=ThreadStatus::Waiting;calling.wait={};calling.wait.kind=ThreadWaitKind::RegisteredWaitCompletion;calling.wait.handles={arg(0)};schedule(state,memory);return std::nullopt;}
    return finish(0,997);
}
}
