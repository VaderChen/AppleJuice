#include "x64arm/windows_services.hpp"
#include "monotonic_clock.hpp"
#include "parallel_mapping_lock.hpp"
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
    for(const auto pointer:wait.callback_storage)free_heap(memory,pointer,state);
    wait.callback_storage.clear();
    if(wait.device_owner)finish_device_notification(state,memory,wait.device_owner);
    if(wait.mib_owner)finish_mib_notification(state,memory,wait.mib_owner);
    const bool closing=wait.closing;
    settle_registered_wait(handle);
    if(closing)start_pending_work_items(state,memory);
    schedule(state,memory);return std::nullopt;
}
void WindowsServices::settle_registered_wait(std::uint64_t handle){
    auto& wait=registered_waits_.at(handle);wait.active=false;
    if(wait.closing){release_registered_wait(handle);return;}
    wait.armed=!(wait.flags&8U);
    wait.deadline=wait.armed?runtime_.clock_ticks+std::min(wait.interval_ticks,UINT64_MAX-runtime_.clock_ticks):UINT64_MAX;
    auto& worker=threads_.items.at(wait.worker);worker.status=ThreadStatus::Waiting;worker.wait={};worker.wait.kind=ThreadWaitKind::RegisteredWait;worker.wait.deadline=wait.deadline;
}
std::map<std::uint64_t,WindowsServices::RegisteredWait>::iterator WindowsServices::local_registered_wait(std::uint64_t thread){
    // X64ARM_LOCAL_REGISTERED_WAIT=0 恢復全停（對照）。
    static const bool enabled=[] {const auto* value=std::getenv("X64ARM_LOCAL_REGISTERED_WAIT");return !value || std::string_view(value)!="0";}();
    const auto none=registered_waits_.end();
    if(!enabled)return none;
    const auto worker=wait_workers_.find(thread);
    if(worker==wait_workers_.end() || !worker->second)return none;
    const auto found=registered_waits_.find(worker->second);
    if(found==none || found->second.worker!=thread)return none;
    const auto& wait=found->second;
    // 效能計數、裝置與位址通知、ETW、電源與藍牙的項目另有自己的續行或要釋放客體記憶體，留在完整路徑。
    if(wait.perflib_operation || wait.pdh_query || wait.etw_operation || wait.device_owner || wait.mib_owner || wait.power_owner ||
       wait.bluetooth_delivery || !wait.callback_storage.empty())return none;
    return found;
}
#ifdef X64ARM_HOST_SERVICES_RESIDENT_BLOCK
// 執行緒池與 RegisterWaitForSingleObject 的回呼返回：重新武裝（或釋放一次性項目）後這條執行緒回到等待，與阻塞服務相同只換掉或停駐自己的
// slot，不停其他客體。XAudio2 每個音訊量子的混音、計時器佇列與執行緒池工作都走這裡，原本每次返回都全停。
bool WindowsServices::resident_registered_return(GuestState& state,GuestMemory& memory,std::span<GuestState* const> active,GuestState*& replacement,int* outcome){
    const auto key=resident_context_key(state);const bool current=key==threads_.current;
    const auto found=threads_.items.find(key);
    if(found==threads_.items.end() || found->second.teb!=(x86_?state.fs_base:state.gs_base) || (!current && &found->second.context!=&state))return false;
    auto& thread=found->second;
    if(thread.status!=ThreadStatus::Runnable || thread.suspended || !resident_block_parking())return false;
    const auto plain=[&](const CallbackFrame& frame){
        return frame.continuation==Continuation::RegisteredWait && frame.index+1==frame.callbacks.size() && !frame.gui_erase_window &&
            frame.shell_deliveries.empty() && !frame.loader_notification_lock && !frame.unwind_target;
    };
    const auto& frames=current?runtime_.callbacks:thread.callbacks;
    if(frames.empty() || !plain(frames.back()))return false;
    const auto registration=local_registered_wait(key);
    if(registration==registered_waits_.end())return false;
    const auto& entry=registration->second;
    if(!entry.active || entry.ready ||
       (entry.pool_instance && !entry.pool_cleanup && !threadpool_instance_plain(entry.pool_instance)))return false;
    if(!resident_peer_running(state,active)){if(outcome)*outcome=1;return false;}
    const detail::ParallelMappingLock::StateWriter mapping_guard{detail::parallel_mapping_mutex()};
    retired(memory,0);
    {
        auto& callbacks=current?runtime_.callbacks:thread.callbacks;
        const auto processor=state.processor_id;const auto tsc=state.tsc;
        state=callbacks.back().saved;callbacks.pop_back();
        // 框架保存的是進入回呼時的處理器編號；期間可能已換過 slot。
        state.processor_id=processor;state.tsc=std::max(state.tsc,tsc)+1;state.rep_compare={};
    }
    resident_service_requests_.erase(key);
    const auto handle=registration->first;auto& wait=registration->second;const bool closing=wait.closing;
    if(wait.pool_instance)wait.pool_cleanup=true;
    settle_registered_wait(handle);
    thread.parallel_slice_deadline=0;
    if(closing){
        // 這條執行緒已閒置：排隊的工作項目與執行緒池工作直接由它接手。
        if(!pending_work_items_.empty() || threadpool_)(void)dispatch_pool_callbacks(memory);
        // 前一批回呼執行期間才排入的 wave／XAudio 回呼：同一時間只派送一批，收尾時要在這裡接著派送。XAudio 的 Work 服務完成後引擎就可以
        // 再排下一份 Work，若剛好落在這條執行緒收尾之前，該引擎從此是忙碌狀態、不再回報混音期限，沒有其他人會派送。
        if(wave_dispatch_pending() && dispatch_wave_callbacks(memory,true))notify_concurrency_changed();
        // 等這個項目完成的執行緒（UnregisterWaitEx、WaitForThreadpool*Callbacks、完成事件）；會寫客體輸出的等待種類留給下一次解析。
        struct Scope{bool& flag;bool saved;~Scope(){flag=saved;}} scope{resolve_state_only_,std::exchange(resolve_state_only_,true)};
        (void)resolve_thread_waits(memory,ThreadWakeScope::All);
    }else if(wait.armed){
        // 回呼執行期間目標又已發訊：立即接著派送，不等下一次等待解析。
        const auto target=runtime_.wait_objects.find(wait.target);
        if(target!=runtime_.wait_objects.end() && runtime_.wait_state(target->second).signaled()){
            struct Scope{Scope(){detail::registered_poll_resident=true;}~Scope(){detail::registered_poll_resident=false;}} scope;
            poll_registered_waits(memory);
        }
    }
    return release_waiting_slot(state,memory,active,replacement,outcome);
}
// 沒有其他 slot 在運算時不停駐：全停不影響任何人，完整排程的閒置分支才有外部事件的監看。
bool WindowsServices::resident_peer_running(const GuestState& state,std::span<GuestState* const> active) const {
    return std::any_of(active.begin(),active.end(),[&](const GuestState* context){
        if(context==&state)return false;
        const auto other=threads_.items.find(resident_context_key(*context));
        return other!=threads_.items.end() && other->second.status==ThreadStatus::Runnable && !other->second.suspended;});
}
bool WindowsServices::release_waiting_slot(GuestState& state,GuestMemory& memory,std::span<GuestState* const> active,GuestState*& replacement,int* outcome){
    const auto key=resident_context_key(state);const bool current=key==threads_.current;
    if(threads_.items.at(key).status==ThreadStatus::Runnable){replacement=&state;return true;}
    auto* best=select_resident_replacement(active,state.processor_id,key);
    if(!best){
        if(current)park_resident_current(state,memory);
        replacement=nullptr;if(outcome)*outcome=3;return true;
    }
    if(current){switch_resident_current(state,memory,resident_context_key(best->context));replacement=&state;return true;}
    replacement=&best->context;return true;
}
// WaitForThreadpool*Callbacks（不取消待執行者）還有未完成的回呼：登記完成等待後換手或停駐。喚醒後從同一入口重新檢查。
bool WindowsServices::resident_threadpool_wait(GuestState& state,GuestMemory& memory,std::span<GuestState* const> active,GuestState*& replacement,int* outcome){
    const auto key=resident_context_key(state);const auto found=threads_.items.find(key);
    if(!local_signal_callbacks() || !resident_block_parking() || found==threads_.items.end() || found->second.teb!=(x86_?state.fs_base:state.gs_base) ||
       (key!=threads_.current && &found->second.context!=&state) || found->second.status!=ThreadStatus::Runnable || found->second.suspended)return false;
    const auto& frames=key==threads_.current?runtime_.callbacks:found->second.callbacks;
    if(!frames.empty() && frames.back().continuation==Continuation::NativeOperation)return false;
    std::uint64_t handle{};
    try{
        const WindowsCall arg(state,memory,2);handle=arg(0);
        if(static_cast<std::uint32_t>(arg(1)))return false;
    }catch(...){return false;}
    if(!threadpool_callbacks_pending(handle))return false;
    if(!resident_peer_running(state,active)){if(outcome)*outcome=1;return false;}
    const detail::ParallelMappingLock::StateWriter mapping_guard{detail::parallel_mapping_mutex()};
    retired(memory,0);
    (void)dispatch_pool_callbacks(memory);
    auto& thread=found->second;thread.status=ThreadStatus::Waiting;thread.wait={};thread.wait.kind=ThreadWaitKind::ThreadpoolCompletion;thread.wait.handles={handle};
    thread.parallel_slice_deadline=0;resident_service_requests_.erase(key);
    return release_waiting_slot(state,memory,active,replacement,outcome);
}
#endif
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
namespace {
// X64ARM_LOCAL_POOL_DISPATCH=0 恢復「回呼只由完整排程派送」（對照）。
bool local_pool_dispatch() noexcept {
    static const bool enabled=[] {const auto* value=std::getenv("X64ARM_LOCAL_POOL_DISPATCH");return !value || std::string_view(value)!="0";}();
    return enabled;
}
}
bool WindowsServices::dispatch_pool_callbacks(GuestMemory& memory){
    if(!local_pool_dispatch() || !runtime_.host_clock)return false;
    callback_poll_ticks_=detail::monotonic_ticks();callback_poll_hint_=false;callback_wake_.checked=0;
    struct Scope{bool saved{std::exchange(detail::registered_poll_resident,true)};~Scope(){detail::registered_poll_resident=saved;}} scope;
    const auto before=next_registered_wait_;
    poll_timer_queues(memory);poll_threadpool(memory);
    if(!pending_work_items_.empty())if(const auto current=threads_.items.find(threads_.current);current!=threads_.items.end())start_pending_work_items(current->second.context,memory);
    if(next_registered_wait_==before)return false;
    notify_concurrency_changed();return true;
}
void WindowsServices::dispatch_signaled_callbacks(GuestMemory& memory){
    {
        struct Scope{bool saved{std::exchange(detail::registered_poll_resident,true)};~Scope(){detail::registered_poll_resident=saved;}} scope;
        poll_registered_waits(memory);
    }
    if(threadpool_waits_used_)(void)dispatch_pool_callbacks(memory);
    notify_concurrency_changed();
}
bool WindowsServices::pool_dispatch_ready(std::uint64_t now){
    if(!local_pool_dispatch() || !runtime_.host_clock || (queue_timers_.empty() && !threadpool_ && pending_work_items_.empty()))return false;
    // 沒有期限到期或剛提交的項目時，每 0.5 ms 至多走訪一次（目標由 worker 直接發訊者沒有通知）。
    if(!callback_poll_hint_ && callback_wake_.next>now && now-callback_poll_ticks_<5000)return false;
    callback_poll_ticks_=now;callback_poll_hint_=false;
    const bool idle=!pool_workers_full() && idle_wait_worker_available(std::max(UINT64_C(65536),runtime_.image.stack_size));
    if(idle && !pending_work_items_.empty() && pool_work_runnable()<std::max(1U,runtime_.processor_count))return callback_poll_hint_=true;
    if(idle)for(const auto& [handle,timer]:queue_timers_){(void)handle;if(!timer.closing && !timer.expired && !(timer.multimedia && (timer.flags&0x30U)) && timer.deadline<=now)return callback_poll_hint_=true;}
    return callback_poll_hint_=threadpool_dispatch_due(now,true); // 保留提示，鎖下直接派送。
}
bool WindowsServices::local_signal_callbacks() const noexcept {return local_pool_dispatch() && runtime_.host_clock;}
bool WindowsServices::local_pool_service(const WindowsServiceDescriptor& service,const GuestState& state,GuestMemory& memory) const {
    if(!local_pool_dispatch() || !runtime_.host_clock || service.family!="kernel32.dll")return false;
    const auto name=service.symbol;
    if(name=="QueueUserWorkItem" || name=="CreateTimerQueueTimer" || name=="ChangeTimerQueueTimer")return true;
    // 取消登錄與刪除計時器：沒有執行中的回呼、不必等待，也不以事件回報完成。等待結束後重新進入者只清除等待。
    if(name=="UnregisterWait" || name=="UnregisterWaitEx" || name=="DeleteTimerQueueTimer"){
        try{
            const WindowsCall arg(state,memory,service);const auto caller=threads_.items.find(resident_context_key(state));
            if(caller==threads_.items.end())return false;
            const bool timer=name=="DeleteTimerQueueTimer";const auto completion=name=="UnregisterWait"?0:arg(timer?2:1);
            if(completion && completion!=(x86_?UINT32_MAX:UINT64_MAX))return false;
            if(timer){
                const auto item=queue_timers_.find(arg(1));
                return item==queue_timers_.end()?caller->second.wait.kind==ThreadWaitKind::TimerQueueCompletion:!item->second.outstanding && !item->second.closing && !item->second.multimedia;
            }
            const auto item=registered_waits_.find(arg(0));
            return item==registered_waits_.end()?caller->second.wait.kind==ThreadWaitKind::RegisteredWaitCompletion:!item->second.active && !item->second.closing;
        }catch(...){return false;}
    }
    if(name.find("Threadpool")==std::string_view::npos)return false;
    if(name=="SubmitThreadpoolWork" || name=="TrySubmitThreadpoolCallback" || name=="SetThreadpoolTimer" || name=="SetThreadpoolTimerEx" || name=="SetThreadpoolWait" ||
       name=="IsThreadpoolTimerSet" || name=="StartThreadpoolIo" || name=="CancelThreadpoolIo" || name=="CreateThreadpoolWork" || name=="CreateThreadpoolTimer" ||
       name=="CreateThreadpoolWait" || name=="CloseThreadpoolWork" || name=="CloseThreadpoolTimer" || name=="CloseThreadpoolWait")return true;
    // 沒有未完成的回呼時立即返回；要等待或取消者由完整路徑登記等待。
    if(name=="WaitForThreadpoolWorkCallbacks" || name=="WaitForThreadpoolTimerCallbacks" || name=="WaitForThreadpoolWaitCallbacks"){
        try{const WindowsCall arg(state,memory,service);return !static_cast<std::uint32_t>(arg(1)) && !threadpool_callbacks_pending(arg(0));}
        catch(...){return false;}
    }
    return false;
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
