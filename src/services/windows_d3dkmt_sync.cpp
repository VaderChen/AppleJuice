// D3DKMT 同步物件家族（gdi32）：CreateSynchronizationObject(2)／OpenSynchronizationObject／DestroySynchronizationObject、
// SignalSynchronizationObjectFromCpu／WaitForSynchronizationObjectFromCpu，以及 keyed mutex（Create／Open／Destroy／Acquire／Release 與 2 版）。
// CPU 與 GPU 共用同步物件。monitored fence 提供 CPU 唯讀值；GPU 依原生佇列順序發布或等待，CPU 等待由 Win32 事件承接。
// 物件與共用 handle 只在本程序內有效。狀態放在 gui_（與 D3DKMT 裝置同處），句柄與 adapter／device 共用 D3DKMT handle 空間。
#include "x64arm/windows_services.hpp"
#include "service_callback_task.hpp"
#include "kmt_gpu_va_update.hpp"
#include "kmt_native_fence.hpp"
#include "kmt_present_data.hpp"
#include "kmt_render_buffers.hpp"
#include "kmt_render_km.hpp"
#include <algorithm>

namespace x64arm {
namespace {
constexpr std::uint32_t kmt_ok=0,kmt_timeout=0x102,kmt_invalid=0xc000000dU,kmt_no_memory=0xc0000017U,kmt_not_supported=0xc00000bbU;
std::uint32_t event_status(const RuntimeState& runtime,std::uint64_t handle){
    const auto event=runtime.wait_objects.find(handle);
    if(event==runtime.wait_objects.end())return 0xc0000008U;
    if(event->second.kind!=WaitObject::Kind::Event)return 0xc0000024U;
    return event->second.access&2U?kmt_ok:0xc0000022U;
}
}
std::span<const WindowsServiceDescriptor> d3dkmt_sync_service_descriptors(){
    static constexpr WindowsServiceDescriptor table[]{
        {"win32u.dll","NtGdiDdDDIWaitForIdle",1},{"win32u.dll","NtGdiDdDDIMarkDeviceAsError",1},
        {"gdi32.dll","D3DKMTRender",1},{"win32u.dll","NtGdiDdDDIRender",1},
        {"gdi32.dll","D3DKMTSubmitCommand",1},{"win32u.dll","NtGdiDdDDISubmitCommand",1},
        {"gdi32.dll","D3DKMTSubmitCommandToHwQueue",1},{"win32u.dll","NtGdiDdDDISubmitCommandToHwQueue",1},
        {"gdi32.dll","D3DKMTCreateSynchronizationObject",1},{"gdi32.dll","D3DKMTCreateSynchronizationObject2",1},
        {"gdi32.dll","D3DKMTOpenSynchronizationObject",1},{"gdi32.dll","D3DKMTDestroySynchronizationObject",1},
        {"gdi32.dll","D3DKMTSignalSynchronizationObjectFromCpu",1},{"gdi32.dll","D3DKMTWaitForSynchronizationObjectFromCpu",1},
        {"gdi32.dll","D3DKMTSignalSynchronizationObjectFromGpu",1},{"gdi32.dll","D3DKMTSignalSynchronizationObjectFromGpu2",1},
        {"gdi32.dll","D3DKMTWaitForSynchronizationObjectFromGpu",1},
        {"gdi32.dll","D3DKMTSubmitSignalSyncObjectsToHwQueue",1},{"gdi32.dll","D3DKMTSubmitWaitForSyncObjectsToHwQueue",1},
        {"gdi32.dll","D3DKMTSignalSynchronizationObject",1},{"gdi32.dll","D3DKMTSignalSynchronizationObject2",1},
        {"gdi32.dll","D3DKMTWaitForSynchronizationObject",1},{"gdi32.dll","D3DKMTWaitForSynchronizationObject2",1},
        {"gdi32.dll","D3DKMTCreateNativeFence",1},{"win32u.dll","NtDxgkCreateNativeFence",1},
        {"gdi32.dll","D3DKMTOpenNativeFenceFromNtHandle",1},{"win32u.dll","NtDxgkOpenNativeFenceFromNtHandle",1},
        {"gdi32.dll","D3DKMTGetNativeFenceLogDetail",1},{"win32u.dll","NtDxgkGetNativeFenceLogDetail",1},
        {"gdi32.dll","D3DKMTCreateKeyedMutex",1},{"gdi32.dll","D3DKMTCreateKeyedMutex2",1},{"gdi32.dll","D3DKMTOpenKeyedMutex",1},{"gdi32.dll","D3DKMTOpenKeyedMutex2",1},
        {"gdi32.dll","D3DKMTDestroyKeyedMutex",1},{"gdi32.dll","D3DKMTAcquireKeyedMutex",1},{"gdi32.dll","D3DKMTAcquireKeyedMutex2",1},
        {"gdi32.dll","D3DKMTReleaseKeyedMutex",1},{"gdi32.dll","D3DKMTReleaseKeyedMutex2",1},
    };return table;
}
std::uint32_t WindowsServices::kmt_open_sync_handle(std::uint64_t object,std::uint32_t device){
    const auto handle=gui_.next_kmt_sync+=4;
    auto& owners=gui_.kmt_sync_objects.at(object).alias_devices;
    owners.emplace(handle,device);
    try{gui_.kmt_sync_handles.emplace(handle,object);}
    catch(...){owners.erase(handle);throw;}
    return handle;
}
void WindowsServices::kmt_close_sync_handle(GuestMemory& memory,std::uint32_t handle){
    const auto object=gui_.kmt_sync_handles.at(handle);
    auto& sync=gui_.kmt_sync_objects.at(object);
    auto* fence=native_fence(sync);
    if(fence)fence->access.erase(handle);
    sync.alias_devices.erase(handle);gui_.kmt_sync_handles.erase(handle);
    if(std::any_of(gui_.kmt_sync_handles.begin(),gui_.kmt_sync_handles.end(),[&](const auto& item){return item.second==object;}))return;
    if(sync.cpu_address)memory.unmap(GuestAddress{sync.cpu_address},GuestMemory::guest_page_size);
    sync.cpu_address=0;
    if(fence)std::atomic_ref(*fence->monitored_value()).store(UINT64_MAX,std::memory_order_release);
    sync.closed=true;
    if(!sync.gpu_refs)gui_.kmt_sync_objects.erase(object);
    std::erase_if(gui_.kmt_sync_shared,[&](const auto& item){return item.second==object;});
    kmt_wake_waiters();
}
void WindowsServices::kmt_release_sync_ref(std::uint64_t object){
    const auto it=gui_.kmt_sync_objects.find(object);
    if(it!=gui_.kmt_sync_objects.end() && --it->second.gpu_refs==0 && it->second.closed)
        gui_.kmt_sync_objects.erase(it);
}
void WindowsServices::kmt_release_packet(const GuiState::KmtWaiter& w,bool completed){
    if(!w.packet.gate)return;
    for(const auto& [object,value]:w.targets)kmt_release_sync_ref(object);
    if(completed && !w.paging_update)mark_kmt_fence_log(w.packet,true);
    w.packet.gate->open();
}
void WindowsServices::kmt_cancel_queue(std::uint32_t id){
    std::erase_if(gui_.kmt_waiters,[&](const GuiState::KmtWaiter& w){
        if(std::find(w.queues.begin(),w.queues.end(),id)==w.queues.end())return false;
        kmt_release_packet(w);return true;
    });
    publish_gpu_signal_count();
}
bool WindowsServices::kmt_shared_waits(bool ready_only) const {
    if(const auto* history=kmt_present_data::history(dxcore_))for(const auto& [key,stream]:history->pending){
        if(stream.empty())continue;
        const auto& submission=stream.front();
        const auto it=gui_.kmt_sync_objects.find(submission.fence);
        if(it==gui_.kmt_sync_objects.end())continue;
        const auto* fence=native_fence(it->second);
        if(fence && fence->wake && (!ready_only || fence->value()>=submission.target))return true;
    }
    for(const auto& waiter:gui_.kmt_waiters){
        if(waiter.signal || waiter.mutex || waiter.paging_update)continue;
        if(ready_only && waiter.packet.gate && !waiter.packet.reached->load(std::memory_order_acquire))continue;
        for(const auto& [object,value]:waiter.targets){
            const auto it=gui_.kmt_sync_objects.find(object);
            if(it==gui_.kmt_sync_objects.end())continue;
            if(const auto* fence=native_fence(it->second);fence && fence->wake && (!ready_only || fence->value()>=value))
                return true;
        }
    }
    return false;
}
void WindowsServices::kmt_advance_present_history(){
    auto* history=kmt_present_data::history(dxcore_);
    if(!history)return;
    kmt_present_data::HistoryTokens ready;
    for(auto it=history->pending.begin();it!=history->pending.end();){
        auto& stream=it->second;
        const auto device=gui_.kmt_devices.find(it->first.first);
        const bool removed=device==gui_.kmt_devices.end() ||
            (device->second.gpu_failed && device->second.gpu_failed->load(std::memory_order_acquire));
        while(!stream.empty()){
            auto& submission=stream.front();
            const auto fence=gui_.kmt_sync_objects.find(submission.fence);
            if(!removed && fence!=gui_.kmt_sync_objects.end() && kmt_sync_value(fence->second)<submission.target)break;
            if(!removed && (!submission.fence || fence!=gui_.kmt_sync_objects.end())){
                if(auto* data=kmt_present_data::get(dxcore_,submission.resource))data->swap(submission.private_data);
                ready.splice(ready.end(),submission.tokens);
            }
            if(submission.fence)kmt_release_sync_ref(submission.fence);
            stream.pop_front();
            --history->pending_count;
        }
        if(stream.empty())it=history->pending.erase(it);
        else ++it;
    }
    history->publish(ready);
}
void WindowsServices::kmt_cancel_redirected_presents(std::uint32_t device){
    auto* history=kmt_present_data::history(dxcore_);
    if(!history)return;
    auto it=history->pending.lower_bound({device,0});
    while(it!=history->pending.end() && it->first.first==device){
        for(const auto& submission:it->second)if(submission.fence)kmt_release_sync_ref(submission.fence);
        history->pending_count-=it->second.size();
        it=history->pending.erase(it);
    }
    publish_gpu_signal_count();
}
void WindowsServices::publish_gpu_signal_count(){
    // 共用 fence 掛在既有 GPU 通知期限，活躍的 resident worker 也能收到跨程序訊號。
    std::atomic_ref(gpu_signal_count_).store(gpu_signals_.size()+kmt_shared_waits(false),std::memory_order_relaxed);
}
void WindowsServices::kmt_wake_waiters(){
    bool signaled;
    do{
        signaled=false;
        std::erase_if(gui_.kmt_waiters,[&](const GuiState::KmtWaiter& w){
            // 先取得 Metal 公布的就緒狀態，再讀取同一筆完成通知中的錯誤。
            const bool ready=!w.packet.gate || w.paging_update || w.packet.reached->load(std::memory_order_acquire);
            if(w.packet.failed && ready && w.packet.failed->load(std::memory_order_relaxed)){
                w.gpu_failed->store(true,std::memory_order_release);signaled=true;
            }
            if(w.gpu_failed && w.gpu_failed->load(std::memory_order_acquire)){
                if(w.notification)w.notification->set(true);
                kmt_release_packet(w);
                return true;
            }
            if(!ready)return false;
            if(w.paging_update){
                const auto update=std::static_pointer_cast<KmtGpuVaUpdate>(w.packet.gate);
                if(const auto previous=update->previous.lock();previous && !previous->finished)return false;
                auto& fence=gui_.kmt_sync_objects.at(w.targets.front().first);
                if(fence.value<w.targets.front().second)return false;
                if(apply_gpu_virtual_update(update->batch))w.gpu_failed->store(true,std::memory_order_release);
                else fence.set_value(std::max(fence.value,update->completion_value));
                signaled=true;
            }else if(w.signal){
                for(const auto& [object,value]:w.targets){
                    const auto it=gui_.kmt_sync_objects.find(object);
                    if(it==gui_.kmt_sync_objects.end())continue;
                    auto& target=it->second;
                    if(target.type==1)target.set_value(1);
                    else if(target.type==2)target.set_value(std::min(target.maximum,target.value+1));
                    else if(target.type==4)target.notification->set(true);
                    else kmt_signal_value(target,value,w.rewind);
                }
                signaled=true;
            }else if(w.mutex){
                const auto it=gui_.kmt_mutexes.find(w.mutex);
                if(it!=gui_.kmt_mutexes.end() && (it->second.owned || it->second.key!=w.key))return false;
            }else{
                std::size_t reached=0;
                for(const auto& [object,value]:w.targets){
                    const auto it=gui_.kmt_sync_objects.find(object);
                    if(it==gui_.kmt_sync_objects.end() || (it->second.closed && (!w.packet.gate || it->second.queue_owned)) ||
                       kmt_sync_value(it->second)>=value)++reached;
                }
                if(w.any?!reached:reached!=w.targets.size()){
                    if(w.packet.gate)mark_kmt_fence_log(w.packet,false);
                    return false;
                }
                if(w.packet.gate)for(const auto& [object,value]:w.targets){
                    const auto it=gui_.kmt_sync_objects.find(object);
                    if(it!=gui_.kmt_sync_objects.end() && it->second.type<=2)--it->second.value;
                }
            }
            if(w.notification)w.notification->set(true);
            kmt_release_packet(w,true);
            return true;
        });
    }while(signaled && !gui_.kmt_waiters.empty());
    for(const auto& [object,sync]:gui_.kmt_sync_objects){
        const auto* fence=native_fence(sync);
        if(!fence)continue;
        const auto current=fence->value();
        std::uint64_t monitored=UINT64_MAX;
        for(const auto& waiter:gui_.kmt_waiters){
            if(waiter.packet.gate || !waiter.notification || waiter.mutex)continue;
            for(const auto& [target,value]:waiter.targets)
                if(target==object && value>current)monitored=std::min(monitored,value-1);
        }
        std::atomic_ref(*fence->monitored_value()).store(monitored,std::memory_order_release);
    }
    kmt_advance_present_history();
    publish_gpu_signal_count();
}
std::optional<std::uint32_t> WindowsServices::invoke_d3dkmt_sync(GuestState& state,GuestMemory& memory,const WindowsServiceDescriptor& service){
    const auto name=service.symbol;
    const auto retain_event=[this](std::uint64_t event)->std::shared_ptr<SharedEvent>{
        auto& object=runtime_.wait_objects.at(event);
        if(!object.shared_event){InheritedHandle transfer;if(export_transfer_handle(event,transfer))return {};}
        return object.shared_event;
    };
    if(name=="NtGdiDdDDIWaitForIdle" || name=="D3DKMTWaitForSynchronizationObjectFromCpu" || name.starts_with("D3DKMTAcquireKeyedMutex"))
        return nested_continuation(state,memory,"D3DKMT 等待",[this,service,retain_event](GuestState& s,GuestMemory& m)->service_callback::Task<std::optional<std::uint32_t>>{
            const WindowsCall call(s,m,service);const auto p=call(0);const unsigned unit=x86_?4U:8U;const auto bits=static_cast<std::uint8_t>(unit*8);
            const auto finish=[&](std::uint32_t status){call.return_to(s,status);return std::optional<std::uint32_t>{};};
            if(!p)co_return finish(kmt_invalid);
            std::unique_lock<GraphicsMutex> graphics_lock(graphics_mutex());
            const auto make_event=[&]{return nested_service(s,m,"kernel32.dll","CreateEventW",{0,1,0,0});};
            if(service.symbol=="NtGdiDdDDIWaitForIdle")try{
                const auto handle=static_cast<std::uint32_t>(m.load(GuestAddress{p},32));
                const auto dev=gui_.kmt_devices.find(handle);
                if(dev==gui_.kmt_devices.end())co_return finish(kmt_invalid);
                auto& failed=dev->second.gpu_failed;
                if(failed && failed->load(std::memory_order_acquire))co_return finish(0xc00002b6U);
                std::vector<std::shared_ptr<void>> queues;
                for(const auto& [id,context]:dev->second.contexts){
                    if(!context.hardware)queues.push_back(context.native);
                    for(const auto& [queue_id,queue]:context.queues)queues.push_back(queue.native);
                }
                if(queues.empty())co_return finish(kmt_ok);
                if(!failed)failed=std::make_shared<std::atomic<bool>>(false);
                const auto failure=failed;
                GuiState::KmtWaiter waiter;
                waiter.gpu_failed=failure;
                gui_.kmt_waiters.reserve(gui_.kmt_waiters.size()+1);
                waiter.packet=enqueue_kmt_barrier(queues);
                if(!waiter.packet.gate)co_return finish(kmt_not_supported);
                // 只觀測各佇列先前工作的完成；後續提交仍可從另一條佇列解除先前的 fence 等待。
                waiter.packet.gate->open();
                const auto order=UINT64_C(0x8000000000000000)|gui_.next_kmt_object++;
                queue_gpu_signal(m,waiter.packet.reached,order,[this](GuestMemory&){kmt_wake_waiters();},false);
                const auto event=make_event();
                if(!event)co_return finish(kmt_no_memory);
                try{waiter.notification=retain_event(event);}
                catch(...){(void)nested_service(s,m,"kernel32.dll","CloseHandle",{event});throw;}
                if(!waiter.notification){
                    (void)nested_service(s,m,"kernel32.dll","CloseHandle",{event});co_return finish(kmt_no_memory);
                }
                // 每條原生佇列抵達提交時的界線即完成。關閉客體佇列不取消這個裝置層的通知。
                gui_.kmt_waiters.push_back(std::move(waiter));
                kmt_wake_waiters();
                graphics_lock.unlock();
                const auto wait=co_await service_callback::call(resolve("kernel32.dll","WaitForSingleObject").value,{event,UINT32_MAX});
                (void)nested_service(s,m,"kernel32.dll","CloseHandle",{event});
                graphics_lock.lock();
                if(failure->load(std::memory_order_acquire) || !gui_.kmt_devices.contains(handle))co_return finish(0xc00002b6U);
                co_return finish(wait==0?kmt_ok:kmt_invalid);
            }catch(const MemoryFault&){co_return finish(0xc0000005U);}
             catch(const std::bad_alloc&){co_return finish(kmt_no_memory);}
            if(service.symbol=="D3DKMTWaitForSynchronizationObjectFromCpu")try{
                // {hDevice, ObjectCount, ObjectHandleArray, FenceValueArray, hAsyncEvent, Flags(WaitAny)}：全部（或任一）fence 達到目標值即完成；
                // 有 hAsyncEvent 時立即返回，達到時設定該事件。
                const auto device=static_cast<std::uint32_t>(m.load(GuestAddress{p},32)),count=static_cast<std::uint32_t>(m.load(GuestAddress{p+4},32));
                const auto handles=m.load(GuestAddress{p+8},bits),values=m.load(GuestAddress{p+8+unit},bits),event=m.load(GuestAddress{p+8+2*unit},bits);
                const auto flags=m.load(GuestAddress{p+8+3*unit},32);
                if(flags>1)co_return finish(kmt_invalid);
                const bool any=flags!=0;
                if(event)if(const auto status=event_status(runtime_,event))co_return finish(status);
                if(!gui_.kmt_devices.contains(device) || !count || count>64 || !handles || !values)co_return finish(kmt_invalid);
                GuiState::KmtWaiter waiter;waiter.any=any;std::size_t reached=0;
                auto& failed=gui_.kmt_devices.at(device).gpu_failed;
                if(!failed)failed=std::make_shared<std::atomic<bool>>(false);
                auto failure=failed;waiter.gpu_failed=failure;
                if(failure->load(std::memory_order_acquire))co_return finish(0xc00002b6U);
                for(std::uint32_t i=0;i<count;++i){
                    const auto handle=static_cast<std::uint32_t>(m.load(GuestAddress{handles+i*4},32));const auto object=gui_.kmt_sync_handles.find(handle);
                    if(object==gui_.kmt_sync_handles.end())co_return finish(kmt_invalid);const auto& sync=gui_.kmt_sync_objects.at(object->second);
                    const auto owner=sync.handle_device(handle);
                    if((owner && owner!=device) || (sync.type!=3 && !kmt_monitored_fence(sync)))co_return finish(kmt_invalid);
                    if(!kmt_fence_access(sync,handle,KmtNativeFence::wait))co_return finish(0xc0000022U);
                    const auto target=m.load(GuestAddress{values+i*8},64);if(kmt_sync_value(sync)>=target)++reached;waiter.targets.emplace_back(object->second,target);
                }
                if(any?reached>0:reached==count){if(event)(void)nested_service(s,m,"kernel32.dll","SetEvent",{event});co_return finish(kmt_ok);}
                // fence 等待持有自己的事件參照，呼叫者關閉原 handle 後仍可喚醒同一物件。
                gui_.kmt_waiters.reserve(gui_.kmt_waiters.size()+1);
                const auto message=event?event:make_event();
                if(!message)co_return finish(kmt_no_memory);
                waiter.notification=retain_event(message);
                if(!waiter.notification){
                    if(!event)(void)nested_service(s,m,"kernel32.dll","CloseHandle",{message});
                    co_return finish(kmt_no_memory);
                }
                gui_.kmt_waiters.push_back(std::move(waiter));
                kmt_wake_waiters();
                if(!event){
                    graphics_lock.unlock();
                    (void)co_await service_callback::call(resolve("kernel32.dll","WaitForSingleObject").value,{message,UINT32_MAX});
                    (void)nested_service(s,m,"kernel32.dll","CloseHandle",{message});
                    if(failure->load(std::memory_order_acquire))co_return finish(0xc00002b6U);
                }
                co_return finish(kmt_ok);
            }catch(const MemoryFault&){co_return finish(0xc0000005U);}
             catch(const std::bad_alloc&){co_return finish(kmt_no_memory);}
            // AcquireKeyedMutex(2)：{hKeyedMutex, Key, pTimeout, FenceValue（輸出）[, 私有資料, 大小]}：mutex 以相同 key 釋放後才取得；
            // pTimeout 為 100 ns 單位（負值為相對、正值為絕對時間），NULL 為無限，逾時回 STATUS_TIMEOUT。
            const bool second=service.symbol.ends_with('2');const auto handle=static_cast<std::uint32_t>(m.load(GuestAddress{p},32));
            const auto key=m.load(GuestAddress{p+8},64),timeout_pointer=m.load(GuestAddress{p+16},bits);
            if(!gui_.kmt_mutex_handles.contains(handle))co_return finish(kmt_invalid);const auto mutex=gui_.kmt_mutex_handles.at(handle);
            // 期限以系統時間（100 ns）保存，被喚醒但又被其他持有者搶先時以剩餘時間繼續等待。
            std::optional<std::int64_t> deadline;
            if(timeout_pointer){const auto value=std::bit_cast<std::int64_t>(m.load(GuestAddress{timeout_pointer},64));
                const auto now=static_cast<std::int64_t>(runtime_.system_filetime());deadline=value<0?(value<now-INT64_MAX?INT64_MAX:now-value):value;}
            for(;;){
                auto found=gui_.kmt_mutexes.find(mutex);if(found==gui_.kmt_mutexes.end())co_return finish(kmt_invalid);auto& state_=found->second;
                if(!state_.owned && state_.key==key){
                    m.check(GuestAddress{p+24},8,Access::Write);
                    if(second){
                        const auto data=m.load(GuestAddress{p+32},bits);
                        const auto size=m.load(GuestAddress{p+32+unit},32);
                        if(size && !data)co_return finish(kmt_invalid);
                        if(data && size)m.write(GuestAddress{data},std::span(state_.private_data).first(std::min<std::size_t>(size,state_.private_data.size())));
                    }
                    m.store(GuestAddress{p+24},64,state_.fence);
                    state_.owned=true;state_.owner=handle;
                    co_return finish(kmt_ok);
                }
                std::uint32_t milliseconds=UINT32_MAX;
                if(deadline){const auto left=*deadline-static_cast<std::int64_t>(runtime_.system_filetime());
                    milliseconds=left<=0?0U:static_cast<std::uint32_t>(std::min<std::int64_t>(left/10000+(left%10000!=0),0xfffffffe));}
                if(!milliseconds)co_return finish(kmt_timeout);
                GuiState::KmtWaiter waiter;waiter.mutex=mutex;waiter.key=key;waiter.event=make_event();if(!waiter.event)co_return finish(kmt_no_memory);
                const auto own=waiter.event;waiter.notification=retain_event(own);
                if(!waiter.notification){(void)nested_service(s,m,"kernel32.dll","CloseHandle",{own});co_return finish(kmt_no_memory);}
                gui_.kmt_waiters.push_back(std::move(waiter));graphics_lock.unlock();
                const auto wait=static_cast<std::uint32_t>(co_await service_callback::call(resolve("kernel32.dll","WaitForSingleObject").value,{own,milliseconds}));
                graphics_lock.lock();
                std::erase_if(gui_.kmt_waiters,[&](const GuiState::KmtWaiter& item){return item.event==own;});(void)nested_service(s,m,"kernel32.dll","CloseHandle",{own});
                if(wait==kmt_timeout){
                    // 逾時與釋放可能同時發生：最後再檢查一次是否已可取得。
                    const auto again=gui_.kmt_mutexes.find(mutex);if(again==gui_.kmt_mutexes.end() || again->second.owned || again->second.key!=key)co_return finish(kmt_timeout);
                    deadline=static_cast<std::int64_t>(runtime_.system_filetime())+1;
                }
            }
        });
    const std::lock_guard graphics_lock(graphics_mutex());
    const WindowsCall arg(state,memory,service);const auto p=arg(0);const unsigned unit=x86_?4U:8U;const auto bits=static_cast<std::uint8_t>(unit*8);
    const auto finish=[&](std::uint32_t status){arg.return_to(state,status);return std::optional<std::uint32_t>{};};
    const auto handle_count=gui_.kmt_sync_handles.size()+gui_.kmt_mutex_handles.size();
    const auto new_handle=[&]{return gui_.next_kmt_sync+=4;};
    if(!p)return finish(kmt_invalid);
    if(name.ends_with("GetNativeFenceLogDetail"))try{
        const auto handle=static_cast<std::uint32_t>(memory.load(GuestAddress{p},32));
        if(!handle || memory.load(GuestAddress{p+4},32))return finish(kmt_invalid);
        for(const auto& [device_id,device]:gui_.kmt_devices)for(const auto& [context_id,context]:device.contexts){
            const auto queue=context.queues.find(handle);
            if(queue==context.queues.end())continue;
            if(device.gpu_failed && device.gpu_failed->load(std::memory_order_acquire))return finish(0xc00002b6U);
            const GuestAddress output{p+8};
            memory.check(output,88,Access::Write);
            const auto log=kmt_fence_log_details(queue->second.native);
            if(!log)return finish(kmt_not_supported);
            const std::array<std::uint64_t,11> data{std::uint64_t{log->wait_count}|(std::uint64_t{log->signal_count}<<32),
                log->wait_address,log->signal_address};
            memory.write(output,std::span(reinterpret_cast<const std::uint8_t*>(data.data()),sizeof(data)));
            return finish(kmt_ok);
        }
        return finish(kmt_invalid);
    }catch(const MemoryFault&){return finish(0xc0000005U);}
     catch(const std::bad_alloc&){return finish(kmt_no_memory);}
    if(name.ends_with("CreateNativeFence") || name.ends_with("OpenNativeFenceFromNtHandle"))try{
        using Fence=KmtNativeFence;
        const bool create=name.ends_with("CreateNativeFence");
        const auto word=[&](unsigned at){return static_cast<std::uint32_t>(memory.load(GuestAddress{p+at},32));};
        // CREATE 的 Info 與 OPEN 的 NativeFenceMapping 皆為八位元組對齊。
        constexpr unsigned info=8+Fence::private_size,create_mapping=info+24,open_mapping=24;
        constexpr unsigned mapping_size=56;
        const unsigned mapping_at=create?create_mapping:open_mapping;
        const auto device=word(create?0U:unit),affinity=word(create?info+8:unit+4);
        const auto selected=gui_.kmt_devices.find(device);
        if(selected==gui_.kmt_devices.end() || affinity>1)return finish(kmt_invalid);
        if(selected->second.gpu_failed && selected->second.gpu_failed->load(std::memory_order_acquire))return finish(0xc00002b6U);
        if(handle_count>=4096)return finish(kmt_no_memory);
        const auto flags=word(create?info+16:unit+8);
        constexpr unsigned share_mask=Fence::shared|Fence::nt_security;
        constexpr unsigned accepted=share_mask|Fence::no_signal|Fence::no_wait|Fence::no_gpu_access;
        if((flags&(Fence::no_signal|Fence::no_wait))==(Fence::no_signal|Fence::no_wait))return finish(kmt_invalid);
        if(flags&~accepted)return finish(kmt_not_supported);
        const unsigned output=create?4U:unit+12;
        memory.check(GuestAddress{p+output},4,Access::Write);
        memory.check(GuestAddress{p+mapping_at},mapping_size,Access::Write);

        std::shared_ptr<Fence> fence;
        auto access=kmt_native_access(flags);
        if(create){
            if(word(info+80) || word(info+112) || ((flags&share_mask) && (flags&share_mask)!=share_mask))return finish(kmt_invalid);
            if(word(info+12))return finish(word(info+12)==1?kmt_not_supported:kmt_invalid);
            fence=std::make_shared<Fence>();
            fence->flags=flags;
            memory.read(GuestAddress{p+8},fence->private_data);
            fence->object=gui_.next_kmt_object++;
            const auto value=memory.load(GuestAddress{p+info},64);
            if(flags&Fence::shared){
                if(const auto status=create_kmt_fence_section(memory,fence,value))return finish(status);
            }else if(flags&Fence::no_gpu_access){
                auto host=std::make_shared<std::array<std::uint64_t,2*Fence::page_size/8>>();
                fence->storage={host,{reinterpret_cast<std::uint8_t*>(host->data()),sizeof(*host)},0};
            }else{
                fence->storage=make_kmt_fence_storage(2*Fence::page_size);
                if(!fence->storage.owner)return finish(kmt_not_supported);
            }
            if(!(flags&Fence::shared)){
                std::construct_at(fence->current_value(),value);
                std::construct_at(fence->monitored_value(),UINT64_MAX);
                if(fence->storage.gpu_address)fence->monitor_address=fence->storage.gpu_address+Fence::page_size;
            }
        }else{
            std::uint32_t granted{};
            if(const auto status=open_kmt_fence_section(memory.load(GuestAddress{p},bits),fence,granted))return finish(status);
            if((flags&Fence::no_gpu_access) && !(fence->flags&Fence::no_gpu_access))return finish(kmt_not_supported);
            access&=granted;
            memory.check(GuestAddress{p+open_mapping+mapping_size},Fence::private_size,Access::Write);
        }

        // NT handle 持有儲存；最後一個 KMT handle 關閉時只解除該程序的 CPU view。
        const auto [slot,added]=gui_.kmt_sync_objects.try_emplace(fence->object);
        auto& sync=slot->second;
        const bool needs_view=added || sync.closed;
        std::uint64_t view=sync.cpu_address;
        std::uint32_t handle{};
        try{
            if(needs_view){
                // 直接建立唯讀共享頁，讓最大權限也不包含寫入。
                view=map_host_memory(memory,fence,fence->storage.memory.first(Fence::page_size),permission(Access::Read),false);
                if(!view)throw std::bad_alloc{};
            }
            handle=kmt_open_sync_handle(fence->object,device);
            fence->access.emplace(handle,access);
            const auto gpu=fence->storage.gpu_address;
            memory.fill(GuestAddress{p+mapping_at},0,mapping_size);
            memory.store(GuestAddress{p+mapping_at},bits,view);
            memory.store(GuestAddress{p+mapping_at+8},64,gpu);
            memory.store(GuestAddress{p+mapping_at+16},64,fence->monitor_address);
            if(!create)memory.write(GuestAddress{p+open_mapping+mapping_size},fence->private_data);
            memory.store(GuestAddress{p+output},32,handle);
            if(needs_view){
                sync.type=Fence::type;
                sync.backing=fence;
                sync.cpu_address=view;
                sync.gpu_address=fence->storage.gpu_address;
                sync.mapped_value=fence->current_value();
                sync.value=std::atomic_ref(*sync.mapped_value).load(std::memory_order_acquire);
                sync.closed=false;
            }
        }catch(...){
            if(handle){fence->access.erase(handle);sync.alias_devices.erase(handle);gui_.kmt_sync_handles.erase(handle);}
            if(added)gui_.kmt_sync_objects.erase(slot);
            if(needs_view && view)memory.unmap(GuestAddress{view},Fence::page_size);
            throw;
        }
        return finish(kmt_ok);
    }catch(const MemoryFault&){return finish(0xc0000005U);}
     catch(const std::bad_alloc&){return finish(kmt_no_memory);}
    try{
        if(name=="NtGdiDdDDIMarkDeviceAsError"){
            const auto device=gui_.kmt_devices.find(static_cast<std::uint32_t>(memory.load(GuestAddress{p},32)));
            const auto reason=memory.load(GuestAddress{p+4},32);
            if(device==gui_.kmt_devices.end() || (reason!=0x80000000U && reason!=0x80000006U))return finish(kmt_invalid);
            auto& failure=device->second.gpu_failed;
            if(!failure)failure=std::make_shared<std::atomic<bool>>(true);
            else failure->store(true,std::memory_order_release);
            kmt_wake_waiters();
            return finish(kmt_ok);
        }
#include "windows_d3dkmt_gpu_packets.inc"
#include "windows_d3dkmt_render.inc"
        if(name.starts_with("D3DKMTCreateSynchronizationObject")){
            // 一般版 {hDevice, Info{Type, union[64]}, hSyncObject}：只有 mutex（1）與 semaphore（2）；
            // 2 版 {hDevice, Info2{Type, Flags, union[64]（8 位元組對齊）, SharedHandle}, hSyncObject}：另含 fence（3）、CPU 通知（4）與 monitored fence（5）。
            // 週期性 monitored fence（6）由 VSync 推進且需 adapter／VidPn target，沙箱沒有對應的顯示時序來源，回 STATUS_NOT_SUPPORTED。
            const bool second=name.ends_with('2');const auto device=static_cast<std::uint32_t>(memory.load(GuestAddress{p},32));
            const auto info=p+(second?8U:4U);const auto type=static_cast<std::uint32_t>(memory.load(GuestAddress{info},32));const auto data=info+(second?8U:4U);
            if(!gui_.kmt_devices.contains(device) || !type || type>(second?6U:2U))return finish(kmt_invalid);
            if(type==6)return finish(kmt_not_supported);
            if(handle_count>=4096)return finish(kmt_no_memory);
            memory.check(GuestAddress{p+(second?88U:72U)},4,Access::Write);
            if(second)memory.check(GuestAddress{info+72},4,Access::Write);
            const auto sync_flags=second?memory.load(GuestAddress{info+4},32):0;
            const bool shared_object=(sync_flags&1U)!=0;
            GuiState::KmtSync sync;sync.type=type;sync.device=device;
            if(type==1)sync.value=memory.load(GuestAddress{data},32)!=0;
            else if(type==2){sync.maximum=memory.load(GuestAddress{data},32);sync.value=memory.load(GuestAddress{data+4},32);if(!sync.maximum || sync.value>sync.maximum)return finish(kmt_invalid);}
            else if(type==3 || type==5)sync.value=memory.load(GuestAddress{data},64);
            else {
                const auto event=memory.load(GuestAddress{data},bits);
                if(!event)return finish(kmt_invalid);
                if(const auto status=event_status(runtime_,event))return finish(status);
                sync.notification=retain_event(event);
                if(!sync.notification)return finish(kmt_no_memory);
            }
            if(type==5){
                memory.check(GuestAddress{data+8},unit,Access::Write);
                memory.check(GuestAddress{data+16},8,Access::Write);
                if(memory.load(GuestAddress{data+24},32)>1)return finish(kmt_invalid);
                auto native=make_kmt_fence_storage(GuestMemory::guest_page_size);
                if(!native.owner){
                    auto host=std::make_shared<std::array<std::uint64_t,GuestMemory::guest_page_size/8>>();
                    native={host,{reinterpret_cast<std::uint8_t*>(host->data()),sizeof(*host)},0};
                }
                sync.backing=native.owner;sync.mapped_value=std::construct_at(reinterpret_cast<std::uint64_t*>(native.memory.data()),sync.value);
                sync.gpu_address=native.gpu_address;
                sync.cpu_address=map_host_memory(memory,native.owner,native.memory);
                if(!sync.cpu_address)return finish(kmt_no_memory);
            }
            const auto object=gui_.next_kmt_object++;const auto handle=new_handle(),shared=shared_object?new_handle():0;
            try{
                if(sync.cpu_address)memory.protect(GuestAddress{sync.cpu_address},GuestMemory::guest_page_size,permission(Access::Read));
                gui_.kmt_sync_objects.emplace(object,sync);gui_.kmt_sync_handles.emplace(handle,object);
                if(shared)gui_.kmt_sync_shared.emplace(shared,object);
                if(sync.cpu_address){
                    memory.store(GuestAddress{data+8},bits,sync.cpu_address);memory.store(GuestAddress{data+16},64,sync.gpu_address);
                }
                if(second)memory.store(GuestAddress{info+72},32,shared);
                memory.store(GuestAddress{p+(second?88U:72U)},32,handle);
            }catch(...){
                gui_.kmt_sync_objects.erase(object);gui_.kmt_sync_handles.erase(handle);gui_.kmt_sync_shared.erase(shared);
                if(sync.cpu_address)memory.unmap(GuestAddress{sync.cpu_address},GuestMemory::guest_page_size);
                throw;
            }
            return finish(kmt_ok);
        }
        if(name=="D3DKMTOpenSynchronizationObject"){
            const auto shared=gui_.kmt_sync_shared.find(static_cast<std::uint32_t>(memory.load(GuestAddress{p},32)));if(shared==gui_.kmt_sync_shared.end())return finish(kmt_invalid);
            if(handle_count>=4096)return finish(kmt_no_memory);
            memory.check(GuestAddress{p+4},4,Access::Write);
            const auto handle=kmt_open_sync_handle(shared->second,0);memory.store(GuestAddress{p+4},32,handle);return finish(kmt_ok);
        }
        if(name=="D3DKMTDestroySynchronizationObject"){
            const auto found=gui_.kmt_sync_handles.find(static_cast<std::uint32_t>(memory.load(GuestAddress{p},32)));if(found==gui_.kmt_sync_handles.end())return finish(kmt_invalid);
            const auto object=found->second;
            if(gui_.kmt_sync_objects.at(object).queue_owned)return finish(kmt_invalid);
            kmt_close_sync_handle(memory,found->first);
            return finish(kmt_ok);
        }
        if(name=="D3DKMTSignalSynchronizationObjectFromCpu"){
            // {hDevice, ObjectCount, ObjectHandleArray, FenceValueArray, Flags}：fence 只往前推進，Flags.AllowFenceRewind（bit 2）允許倒回；
            // monitored fence 同步更新 CPU 可讀的值。
            const auto device=static_cast<std::uint32_t>(memory.load(GuestAddress{p},32)),count=static_cast<std::uint32_t>(memory.load(GuestAddress{p+4},32));
            const auto handles=memory.load(GuestAddress{p+8},bits),values=memory.load(GuestAddress{p+8+unit},bits);
            const auto flags=memory.load(GuestAddress{p+8+2*unit},32);
            if(flags&~UINT64_C(7))return finish(kmt_invalid);
            const bool rewind=(flags&4U)!=0;
            if(!gui_.kmt_devices.contains(device) || !count || count>64 || !handles || !values)return finish(kmt_invalid);
            const auto& failure=gui_.kmt_devices.at(device).gpu_failed;
            if(failure && failure->load(std::memory_order_acquire))return finish(0xc00002b6U);
            std::vector<std::pair<std::uint64_t,std::uint64_t>> updates;
            for(std::uint32_t i=0;i<count;++i){
                const auto found=gui_.kmt_sync_handles.find(static_cast<std::uint32_t>(memory.load(GuestAddress{handles+i*4},32)));if(found==gui_.kmt_sync_handles.end())return finish(kmt_invalid);
                const auto& sync=gui_.kmt_sync_objects.at(found->second);
                const auto owner=sync.handle_device(found->first);
                if((owner && owner!=device) || sync.queue_owned || (sync.type!=3 && !kmt_monitored_fence(sync)))return finish(kmt_invalid);
                if(!kmt_fence_access(sync,found->first,KmtNativeFence::signal))return finish(0xc0000022U);
                updates.emplace_back(found->second,memory.load(GuestAddress{values+i*8},64));
            }
            for(const auto& [object,value]:updates)kmt_signal_value(gui_.kmt_sync_objects.at(object),value,rewind);
            kmt_wake_waiters();return finish(kmt_ok);
        }
        if(name.starts_with("D3DKMTCreateKeyedMutex")){
            // {InitialValue, hSharedHandle（輸出）, hKeyedMutex（輸出）[, 私有資料, 大小, Flags]}：建立時即以 InitialValue 為 key 的釋放狀態。
            if(handle_count>=4096)return finish(kmt_no_memory);GuiState::KmtMutex mutex;mutex.key=memory.load(GuestAddress{p},64);
            bool nt_sharing=false;
            if(name.ends_with('2')){const auto data=memory.load(GuestAddress{p+16},bits);const auto size=static_cast<std::uint32_t>(memory.load(GuestAddress{p+16+unit},32));
                const auto flags=memory.load(GuestAddress{p+20+unit},32);
                if(flags&~1U)return finish(kmt_invalid);
                nt_sharing=(flags&1U)!=0;
                if(size>65536 || (size && !data))return finish(kmt_invalid);std::vector<std::uint8_t> bytes(size);if(size)memory.read(GuestAddress{data},bytes);mutex.private_data=std::move(bytes);}
            memory.check(GuestAddress{p+8},8,Access::Write);
            const auto object=gui_.next_kmt_object++;const auto shared=nt_sharing?0U:new_handle(),handle=new_handle();
            gui_.kmt_mutexes.emplace(object,std::move(mutex));if(shared)gui_.kmt_mutex_shared.emplace(shared,object);gui_.kmt_mutex_handles.emplace(handle,object);
            memory.store(GuestAddress{p+8},32,shared);memory.store(GuestAddress{p+12},32,handle);return finish(kmt_ok);
        }
        if(name.starts_with("D3DKMTOpenKeyedMutex")){
            const auto shared=gui_.kmt_mutex_shared.find(static_cast<std::uint32_t>(memory.load(GuestAddress{p},32)));if(shared==gui_.kmt_mutex_shared.end())return finish(kmt_invalid);
            if(handle_count>=4096)return finish(kmt_no_memory);
            memory.check(GuestAddress{p+4},4,Access::Write);
            // 2 版的私有資料是輸入：keyed mutex 尚無私有資料時才複製。
            if(name.ends_with('2')){const auto data=memory.load(GuestAddress{p+8},bits);const auto size=static_cast<std::uint32_t>(memory.load(GuestAddress{p+8+unit},32));
                if(size>65536 || (size && !data))return finish(kmt_invalid);auto& stored=gui_.kmt_mutexes.at(shared->second).private_data;
                if(stored.empty() && size){std::vector<std::uint8_t> initial(size);memory.read(GuestAddress{data},initial);stored=std::move(initial);}}
            const auto handle=new_handle();gui_.kmt_mutex_handles.emplace(handle,shared->second);memory.store(GuestAddress{p+4},32,handle);return finish(kmt_ok);
        }
        if(name=="D3DKMTDestroyKeyedMutex"){
            const auto found=gui_.kmt_mutex_handles.find(static_cast<std::uint32_t>(memory.load(GuestAddress{p},32)));if(found==gui_.kmt_mutex_handles.end())return finish(kmt_invalid);
            const auto object=found->second;const auto handle=found->first;gui_.kmt_mutex_handles.erase(found);
            auto& mutex=gui_.kmt_mutexes.at(object);if(mutex.owned && mutex.owner==handle)mutex.owned=false;
            if(std::none_of(gui_.kmt_mutex_handles.begin(),gui_.kmt_mutex_handles.end(),[&](const auto& item){return item.second==object;})){
                gui_.kmt_mutexes.erase(object);std::erase_if(gui_.kmt_mutex_shared,[&](const auto& item){return item.second==object;});}
            kmt_wake_waiters();return finish(kmt_ok);
        }
        if(name.starts_with("D3DKMTReleaseKeyedMutex")){
            // {hKeyedMutex, Key, FenceValue[, 私有資料, 大小]}：只有持有者可釋放；以新 key 釋放並喚醒等待該 key 的取得者。
            const auto found=gui_.kmt_mutex_handles.find(static_cast<std::uint32_t>(memory.load(GuestAddress{p},32)));if(found==gui_.kmt_mutex_handles.end())return finish(kmt_invalid);
            auto& mutex=gui_.kmt_mutexes.at(found->second);if(!mutex.owned || mutex.owner!=found->first)return finish(kmt_invalid);
            const auto key=memory.load(GuestAddress{p+8},64),fence=memory.load(GuestAddress{p+16},64);
            if(name.ends_with('2')){const auto data=memory.load(GuestAddress{p+24},bits);const auto size=static_cast<std::uint32_t>(memory.load(GuestAddress{p+24+unit},32));
                if(size>65536 || (size && !data))return finish(kmt_invalid);std::vector<std::uint8_t> bytes(size);if(size)memory.read(GuestAddress{data},bytes);mutex.private_data=std::move(bytes);}
            mutex.key=key;mutex.fence=fence;mutex.owned=false;mutex.owner=0;
            kmt_wake_waiters();return finish(kmt_ok);
        }
    }catch(const MemoryFault&){return finish(0xc0000005U);}
     catch(const std::bad_alloc&){return finish(kmt_no_memory);}
    throw HostCallFault("未知的 D3DKMT 同步服務");
}
}
