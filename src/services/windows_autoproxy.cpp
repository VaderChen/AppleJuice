#include "ansi_codepage.hpp"
#include "x64arm/windows_services.hpp"
#include "x64arm/unicode.hpp"
#include "sandbox_certificate_roots.hpp"
#include "winhttp_async.hpp"
#include <algorithm>
#include <map>
#include <mutex>
#include <vector>

namespace x64arm {
std::uint64_t WindowsServices::queue_http_callback(const GuestState& state,GuestMemory& memory,std::uint64_t handle,std::uint32_t status,std::span<const std::uint8_t> information,std::uint64_t context,bool ready){
    const auto found=runtime_.http.handles.find(handle);
    if(found==runtime_.http.handles.end() || !found->second.callback)return 0;
    if(found->second.inet?!context:!(found->second.callback_flags&status))return 0;
    if(registered_waits_.size()>=64)throw std::bad_alloc{};
    // callback 使用共用工作執行緒；宿主 PAC 執行緒不會直接進入客體程式碼。
    // 狀態回呼會在應用程式的回呼內繼續呼叫 WinHTTP 與解析回應，堆疊比照執行緒池的預設大小。
    const auto worker=acquire_wait_worker(state,memory,1024*1024);if(!worker)throw std::bad_alloc{};
    std::uint64_t payload=0,id=0;
    try{
        if(!information.empty()){
            payload=allocate_heap(memory,information.size());if(!payload)throw std::bad_alloc{};
            memory.write(GuestAddress{payload},information);
        }
        id=next_registered_wait_++;RegisteredWait wait;
        wait.worker=worker;wait.armed=false;wait.closing=true;wait.work_item=true;
        wait.callback_batch={{found->second.callback,{handle,context,status,payload,information.size()}}};
        if(payload)wait.callback_storage.push_back(payload);
        registered_waits_.emplace(id,std::move(wait));wait_workers_[worker]=id;
        std::vector<std::uint64_t> dependencies;
        // WinINet 與 WinHTTP 非同步 handle：同一個 handle 的回呼逐一執行，順序依放行先後。
        // 預先排入、還在等結果的回呼不擋住後來的通知；它在結果到齊時才排到當時已放行的回呼之後（poll_autoproxy 的 release）。
        if(ready && (found->second.inet || found->second.asynchronous))
            for(const auto& [previous,operation]:http_callbacks_)if(operation.handle==handle && operation.ready)dependencies.push_back(previous);
        http_callbacks_.emplace(id,HttpCallbackOperation{handle,std::move(dependencies),ready});
        auto& thread=threads_.items.at(worker);thread.status=ThreadStatus::Waiting;thread.wait={};thread.wait.kind=ThreadWaitKind::RegisteredWait;
        return id;
    }catch(...){if(id){http_callbacks_.erase(id);registered_waits_.erase(id);}if(payload)free_heap(memory,payload,state);wait_workers_[worker]=0;throw;}
}
void WindowsServices::poll_autoproxy(GuestMemory& memory){
    const unsigned unit=x86_?4:8;
    // 預先排入的回呼在結果到齊時放行：排在同一個 handle 已放行、尚未執行完的回呼之後。
    const auto release=[&](std::uint64_t id){
        const auto pending=http_callbacks_.find(id);if(pending==http_callbacks_.end() || pending->second.ready)return;
        pending->second.dependencies.clear();
        for(const auto& [other,operation]:http_callbacks_)if(other!=id && operation.handle==pending->second.handle && operation.ready)pending->second.dependencies.push_back(other);
        pending->second.ready=true;
    };
    for(auto& [handle,resolver]:proxy_resolvers_){
        if(!resolver.task || !resolver.task->done())continue;
        resolver.result=resolver.task->take();resolver.task.reset();resolver.completed=true;
        const auto pending=http_callbacks_.find(resolver.callback_wait);
        const auto registered=registered_waits_.find(resolver.callback_wait);
        if(pending==http_callbacks_.end() || registered==registered_waits_.end())continue;
        auto& wait=registered->second;const auto owner=runtime_.http.handles.find(handle);
        const auto status=resolver.result.error?0x200000U:0x1000000U;
        if(owner==runtime_.http.handles.end() || !owner->second.callback || !(owner->second.callback_flags&status))wait.callback_batch.clear();
        else {
            auto& callback=wait.callback_batch.front();callback.target=owner->second.callback;
            callback.arguments[2]=status;callback.arguments[4]=resolver.result.error?2*unit:0;
            if(resolver.result.error){memory.store(GuestAddress{callback.arguments[3]},x86_?32:64,6);memory.store(GuestAddress{callback.arguments[3]+unit},32,resolver.result.error);}
            else callback.arguments[3]=0;
        }
        release(resolver.callback_wait);
    }
    // WinHTTP 非同步請求（winhttp_async.hpp）：poll_http_io 已取回傳輸結果，把預先排入的回呼改成實際狀態並放行。
    for(auto it=winhttp_async::requests().begin();it!=winhttp_async::requests().end();){
        auto& operation=it->second;const auto owner=runtime_.http.handles.find(it->first);
        if(owner==runtime_.http.handles.end()){it=winhttp_async::requests().erase(it);continue;}
        if(operation.finished){
            const auto status=operation.error?winhttp_async::status_request_error:winhttp_async::status_headers_available;
            const auto pending=http_callbacks_.find(operation.callback_wait);
            const auto registered=registered_waits_.find(operation.callback_wait);
            if(pending!=http_callbacks_.end() && registered!=registered_waits_.end()){
                auto& wait=registered->second;
                if(!owner->second.callback || !(owner->second.callback_flags&status))wait.callback_batch.clear();
                else if(!wait.callback_batch.empty()){
                    auto& callback=wait.callback_batch.front();callback.target=owner->second.callback;callback.arguments[2]=status;
                    if(operation.error){
                        // WINHTTP_ASYNC_RESULT{dwResult=API_RECEIVE_RESPONSE, dwError}
                        memory.store(GuestAddress{callback.arguments[3]},x86_?32:64,winhttp_async::api_receive_response);
                        memory.store(GuestAddress{callback.arguments[3]+unit},32,operation.error);callback.arguments[4]=2*unit;
                    }else{callback.arguments[3]=0;callback.arguments[4]=0;}
                }
                release(operation.callback_wait);
            }
            operation={};
        }
        ++it;
    }
    // WebSocket 非同步操作（winhttp_async.hpp）：poll_http_io 已確定結果；接收的資料寫回呼叫端緩衝區，再把預先排入的回呼改成實際狀態並放行。
    for(auto it=winhttp_async::websockets().begin();it!=winhttp_async::websockets().end();){
        const auto owner=runtime_.http.handles.find(it->first);
        if(owner==runtime_.http.handles.end()){it=winhttp_async::websockets().erase(it);continue;}
        for(const auto index:winhttp_async::websocket_notify_order){
            auto& operation=it->second[index];if(!operation.finished)continue;
            auto error=operation.error;
            // 呼叫端在完成前釋放了緩衝區：這次接收以 ERROR_NOACCESS 結束。
            if(!error && index==1 && !operation.data.empty()){try{memory.write(GuestAddress{operation.buffer},operation.data);}catch(const MemoryFault&){error=998;}}
            const auto status=error?winhttp_async::status_request_error:winhttp_async::websocket_completion(index);
            const auto registered=registered_waits_.find(operation.callback_wait);
            if(http_callbacks_.contains(operation.callback_wait) && registered!=registered_waits_.end()){
                auto& wait=registered->second;
                if(!owner->second.callback || !(owner->second.callback_flags&status))wait.callback_batch.clear();
                else if(!wait.callback_batch.empty()){
                    auto& callback=wait.callback_batch.front();callback.target=owner->second.callback;callback.arguments[2]=status;
                    const auto information=callback.arguments[3];
                    if(error){
                        // WINHTTP_WEB_SOCKET_ASYNC_RESULT{AsyncResult{dwResult=0, dwError}, Operation}
                        memory.store(GuestAddress{information},x86_?32:64,0);memory.store(GuestAddress{information+unit},32,error);
                        memory.store(GuestAddress{information+2*unit},32,index);callback.arguments[4]=3*unit;
                    }else if(index<2){
                        // WINHTTP_WEB_SOCKET_STATUS{dwBytesTransferred, eBufferType}
                        memory.store(GuestAddress{information},32,index==1?operation.data.size():operation.length);
                        memory.store(GuestAddress{information+4},32,operation.type);callback.arguments[4]=8;
                    }else{callback.arguments[3]=0;callback.arguments[4]=0;}
                }
                release(operation.callback_wait);
            }
            operation={};
        }
        ++it;
    }
    for(auto it=http_callbacks_.begin();it!=http_callbacks_.end();){
        const auto registered=registered_waits_.find(it->first);
        if(registered==registered_waits_.end()){it=http_callbacks_.erase(it);continue;}
        auto& wait=registered->second;
        if(it->second.ready && !wait.ready && !wait.active && std::none_of(it->second.dependencies.begin(),it->second.dependencies.end(),[&](auto dependency){return registered_waits_.contains(dependency);})){
            wait.ready=true;threads_.items.at(wait.worker).status=ThreadStatus::Runnable;
        }
        ++it;
    }
}
void WindowsServices::close_http_callbacks(GuestState& state,GuestMemory& memory,std::uint64_t handle){
    if(const auto resolver=proxy_resolvers_.find(handle);resolver!=proxy_resolvers_.end()){
        if(resolver->second.task)resolver->second.task->cancel();proxy_resolvers_.erase(resolver);
    }
    std::vector<std::uint64_t> dependencies;
    for(auto it=http_callbacks_.begin();it!=http_callbacks_.end();){
        if(it->second.handle!=handle){++it;continue;}
        const auto registered=registered_waits_.find(it->first);
        if(registered!=registered_waits_.end() && registered->second.active){dependencies.push_back(it->first);++it;continue;}
        if(registered!=registered_waits_.end()){
            for(const auto pointer:registered->second.callback_storage)free_heap(memory,pointer,state);
            registered->second.callback_storage.clear();release_registered_wait(it->first);
        }
        it=http_callbacks_.erase(it);
    }
    const unsigned unit=x86_?4:8;std::vector<std::uint8_t> bytes(unit);
    for(unsigned i=0;i<unit;++i)bytes[i]=static_cast<std::uint8_t>(handle>>(i*8));
    const auto found=runtime_.http.handles.find(handle);if(found==runtime_.http.handles.end())return;
    if(!found->second.inet && found->second.kind==HttpHandle::Kind::Session && runtime_.network.external_io){
        for(auto& [token,pending]:autoproxy_){(void)token;if(pending.session==handle)pending.task->cancel();}
        const auto birth=process_identity_birth();
        close_native_autoproxy_session({mapping_session(),birth?birth:UINT64_MAX-process_id(),handle});
    }
    // WinHTTP 非同步請求還在等待回應時關閉：先通知該操作已取消（REQUEST_ERROR），HANDLE_CLOSING 排在其後。
    if(const auto operation=winhttp_async::requests().find(handle);operation!=winhttp_async::requests().end() && operation->second.waiting){
        std::vector<std::uint8_t> result(2*unit);result[0]=static_cast<std::uint8_t>(winhttp_async::api_receive_response);
        for(unsigned i=0;i<4;++i)result[unit+i]=static_cast<std::uint8_t>(winhttp_async::error_operation_cancelled>>(i*8));
        operation->second={};
        if(const auto canceled=queue_http_callback(state,memory,handle,winhttp_async::status_request_error,result,found->second.context))dependencies.push_back(canceled);
    }
    // WebSocket 的非同步操作還沒通知就關閉 handle：每個操作各通知一次取消（WINHTTP_WEB_SOCKET_ASYNC_RESULT），HANDLE_CLOSING 排在其後。
    if(const auto sockets=winhttp_async::websockets().find(handle);sockets!=winhttp_async::websockets().end()){
        const auto operations=std::move(sockets->second);winhttp_async::websockets().erase(sockets);
        for(const auto index:winhttp_async::websocket_notify_order){
            if(!operations[index].active)continue;
            std::vector<std::uint8_t> result(3*unit);result[2*unit]=static_cast<std::uint8_t>(index);
            for(unsigned i=0;i<4;++i)result[unit+i]=static_cast<std::uint8_t>(winhttp_async::error_operation_cancelled>>(i*8));
            if(const auto canceled=queue_http_callback(state,memory,handle,winhttp_async::status_request_error,result,found->second.context))dependencies.push_back(canceled);
        }
    }
    if(const auto closing=queue_http_callback(state,memory,handle,found->second.inet?70U:0x800U,bytes,found->second.context)){
        auto& required=http_callbacks_.at(closing).dependencies;required.insert(required.end(),dependencies.begin(),dependencies.end());
    }
}
std::optional<std::uint32_t> WindowsServices::invoke_autoproxy(GuestState& state,GuestMemory& memory,const WindowsServiceDescriptor& service){
    const auto symbol=service.symbol;
#include "jsproxy_autoproxy.inc"
    if(symbol=="InternetInitializeAutoProxyDll" || symbol=="DeleteWpadCacheForNetworks"){
        // WinINet 的自動代理狀態與 WinHTTP 共用同一份宿主快取（偵測結果、已下載的指令碼）。
        // InternetInitializeAutoProxyDll(dwReserved)：重新載入代理設定，清除全部快取，下次查詢重新偵測與下載。
        // DeleteWpadCacheForNetworks(WPAD_CACHE_DELETE)：0 清除目前網路、1 清除全部網路的 WPAD 偵測結果。
        using namespace autoproxy;
        const WindowsCall arg(state,memory,service);
        const auto finish=[&](std::uint32_t error){if(error)last_error_=error;arg.return_to(state,error?0:1);return std::optional<std::uint32_t>{};};
        const bool wpad=symbol=="DeleteWpadCacheForNetworks";const auto value=static_cast<std::uint32_t>(arg(0));
        if(wpad && value>1)return finish(87);
        if(!runtime_.network.external_io)return finish(50);
        try{return finish(reset_native_autoproxy(mapping_session(),reset_service|(wpad?(value?reset_all_wpad:reset_current_wpad):reset_all)));}
        catch(const std::bad_alloc&){return finish(8);}
    }
    if(symbol=="WinHttpResetAutoProxy"){
        using namespace autoproxy;
        const WindowsCall arg(state,memory,service);
        const auto finish=[&](std::uint32_t result){arg.return_to(state,result);return std::optional<std::uint32_t>{};};
        const auto session=runtime_.http.handles.find(arg(0));
        if(session==runtime_.http.handles.end())return finish(6);
        if(session->second.inet || session->second.kind!=HttpHandle::Kind::Session)return finish(12018);
        const auto flags=static_cast<std::uint32_t>(arg(1));const auto operations=flags&reset_all;
        constexpr auto supported=reset_all|reset_notification|reset_service|reset_resolvers;
        constexpr auto specific=reset_state|reset_current_wpad|reset_all_wpad|reset_scripts;
        if(!(flags&reset_service) || (flags&~supported) || (operations!=reset_all && (operations&~specific)) ||
           (!operations && !(flags&(reset_notification|reset_resolvers))))return finish(87);
        if(!runtime_.network.external_io)return finish(50);
        try{return finish(reset_native_autoproxy(mapping_session(),flags));}
        catch(const std::bad_alloc&){return finish(8);}
    }
    if(symbol!="WinHttpGetProxyForUrl" && symbol!="WinHttpDetectAutoProxyConfigUrl" && symbol!="DetectAutoProxyUrl"){
        const WindowsCall arg(state,memory,service);const unsigned unit=x86_?4:8;const std::uint8_t bits=x86_?32:64;
        struct Error{std::uint32_t code;};std::uint64_t result=0;
        const bool setter=symbol=="WinHttpSetStatusCallback",free_result=symbol.starts_with("WinHttpFreeProxyResult");
        const bool extended_result=symbol=="WinHttpGetProxyResultEx" || symbol=="WinHttpFreeProxyResultEx";
        const bool extended_request=symbol=="WinHttpGetProxyForUrlEx2";
        const unsigned result_size=extended_result?4*unit:2*unit;
        const auto fail=[&](std::uint32_t code){
            // 新增的 DWORD 入口直接回傳錯誤碼。既有入口保留原本 last-error 行為。
            if(!extended_request && !extended_result)last_error_=code;
            result=setter?(x86_?UINT32_MAX:UINT64_MAX):code;
        };
        try{
            if(free_result){
                if(arg(0)){
                    memory.check(GuestAddress{arg(0)},result_size,Access::Write);
                    const auto pointer=memory.load(GuestAddress{arg(0)+unit},bits);
                    if(pointer){const auto owned=proxy_result_allocations_.find(pointer);if(owned==proxy_result_allocations_.end() || !owned->second)throw Error{87};free_heap(memory,pointer,state);proxy_result_allocations_.erase(owned);}
                    memory.fill(GuestAddress{arg(0)},0,result_size);
                }
            }else{
                const auto found=runtime_.http.handles.find(arg(0));if(found==runtime_.http.handles.end())throw Error{6};auto& handle=found->second;
                if(setter){
                    if(handle.inet || arg(3))throw Error{87};if(arg(1))memory.check(GuestAddress{arg(1)},1,Access::Execute);
                    result=handle.callback;handle.callback=arg(1);handle.callback_flags=static_cast<std::uint32_t>(arg(2));
                }else if(symbol=="WinHttpCreateProxyResolver"){
                    if(handle.kind!=HttpHandle::Kind::Session || !handle.asynchronous || handle.inet)throw Error{12018};
                    if(!arg(1))throw Error{87};memory.check(GuestAddress{arg(1)},unit,Access::Write);
                    if(runtime_.http.handles.size()>=4096)throw Error{8};
                    HttpHandle resolver;resolver.kind=HttpHandle::Kind::Resolver;resolver.parent=arg(0);resolver.input=handle.input;resolver.asynchronous=true;
                    resolver.callback=handle.callback;resolver.callback_flags=handle.callback_flags;resolver.context=handle.context;
                    const auto id=runtime_.http.next++;runtime_.http.handles.emplace(id,std::move(resolver));proxy_resolvers_.emplace(id,ProxyResolver{});
                    memory.store(GuestAddress{arg(1)},bits,id);
                }else{
                    if(handle.kind!=HttpHandle::Kind::Resolver)throw Error{12018};auto& resolver=proxy_resolvers_.at(arg(0));
                    if(symbol.starts_with("WinHttpGetProxyResult")){
                        if(!resolver.completed || resolver.task)throw Error{12019};if(resolver.result.error)throw Error{resolver.result.error};
                        if(!arg(1))throw Error{87};memory.check(GuestAddress{arg(1)},result_size,Access::Write);
                        const auto& entries=resolver.result.entries;const unsigned stride=x86_?20:32,host_offset=x86_?12:16,port_offset=x86_?16:24;
                        std::vector<std::uint8_t> bytes(entries.size()*stride);
                        const auto put=[&](std::size_t at,std::uint64_t value,unsigned width){for(unsigned i=0;i<width;++i)bytes.at(at+i)=static_cast<std::uint8_t>(value>>(8*i));};
                        std::vector<std::size_t> hosts(entries.size());
                        for(std::size_t i=0;i<entries.size();++i){
                            const auto& entry=entries[i];const auto at=i*stride;put(at,entry.proxy?1:0,4);put(at+4,entry.bypass?1:0,4);put(at+8,entry.scheme,4);put(at+port_offset,entry.port,2);
                            if(!entry.host.empty()){hosts[i]=bytes.size();const auto host=utf16_bytes(utf8_to_utf16(entry.host));bytes.insert(bytes.end(),host.begin(),host.end());}
                        }
                        const auto base=bytes.empty()?0:allocate_heap(memory,bytes.size());if(!bytes.empty() && !base)throw Error{8};
                        try{
                            for(std::size_t i=0;i<hosts.size();++i)if(hosts[i])put(i*stride+host_offset,base+hosts[i],unit);
                            if(base){memory.write(GuestAddress{base},bytes);proxy_result_allocations_.emplace(base,bytes.size());}
                            // 預設路由上由原生 PAC 解析，沒有 Windows 的偵測控制代碼或介面綁定。
                            memory.fill(GuestAddress{arg(1)},0,result_size);
                            memory.store(GuestAddress{arg(1)},32,entries.size());memory.store(GuestAddress{arg(1)+unit},bits,base);
                        }catch(...){if(base){proxy_result_allocations_.erase(base);free_heap(memory,base,state);}throw;}
                    }else if(symbol=="WinHttpGetProxyForUrlEx" || extended_request){
                        if(resolver.task)throw Error{12019};if(!arg(1) || !arg(2))throw Error{87};memory.check(GuestAddress{arg(2)},x86_?24:32,Access::Read);
                        if(extended_request && static_cast<std::uint32_t>(arg(3))){
                            if(!arg(4))throw Error{87};
                            // Windows 的不透明介面選擇資料尚未有可映射的宿主契約。
                            throw Error{50};
                        }
                        AutoProxyInput input;input.http.timeouts=handle.input.timeouts;
                        input.target_url=utf16_to_utf8(read_utf16(memory,GuestAddress{arg(1)}));
                        input.flags=static_cast<std::uint32_t>(memory.load(GuestAddress{arg(2)},32));input.detect_flags=static_cast<std::uint32_t>(memory.load(GuestAddress{arg(2)+4},32));const auto script=memory.load(GuestAddress{arg(2)+8},bits);
                        if(input.flags&~0x1d000fU)throw Error{50};
                        if(!(input.flags&3) || ((input.flags&12)==12) || (input.flags&1?(!input.detect_flags || (input.detect_flags&~3U)):input.detect_flags!=0) || (input.flags&2?!script:script!=0) || memory.load(GuestAddress{arg(2)+8+unit},bits) || memory.load(GuestAddress{arg(2)+8+2*unit},32))throw Error{87};
                        input.script_url=script?utf16_to_utf8(read_utf16(memory,GuestAddress{script})):std::string{};
                        input.auto_logon=memory.load(GuestAddress{arg(2)+12+2*unit},32)!=0;
                        // PAC 下載與其他 WinHTTP 請求共用沙箱信任根（自動偵測得到的 URL 也一樣帶入）。
                        if(assign_sandbox_certificate_roots(filesystem_,input.http.certificate_roots,input.script_url.starts_with("https:")))throw Error{12175};
                        if(!handle.callback || !(handle.callback_flags&0x1200000U))throw Error{87};
                        if(!runtime_.network.external_io)throw HostCallFault("比較模式不執行自動代理外部查詢");
                        input.cache.directory=mapping_session();
                        auto task=start_native_autoproxy(std::move(input));if(!task)throw Error{50};
                        const auto context=arg(extended_request?5:3);
                        const auto callback=queue_http_callback(state,memory,arg(0),0x1200000U,std::vector<std::uint8_t>(2*unit),context,false);
                        resolver.task=std::move(task);resolver.completed=false;resolver.result={};resolver.callback_wait=callback;resolver.context=context;handle.context=context;result=997;
                    }else throw HostCallFault("尚未實作非同步代理服務："+std::string(symbol));
                }
            }
        }catch(const Error& error){fail(error.code);}
        catch(const MemoryFault&){fail(87);}
        catch(const std::bad_alloc&){fail(8);}
        arg.return_to(state,result);return std::nullopt;
    }
    // DetectAutoProxyUrl(pszAutoProxyUrl, cchAutoProxyUrl, dwDetectFlags)：WinINet 的 WPAD 偵測，結果以 ANSI 寫入呼叫端緩衝區
    // （PROXY_AUTO_DETECT_TYPE_DHCP 1、DNS_A 2，與 WinHTTP 的偵測旗標相同）。
    const WindowsCall arg(state,memory,service);const bool inet_detect=service.symbol=="DetectAutoProxyUrl";
    const bool discover=service.symbol=="WinHttpDetectAutoProxyConfigUrl" || inet_detect;
    const auto token=UINT64_MAX-threads_.current;const unsigned unit=x86_?4:8;const std::uint8_t bits=x86_?32:64;std::uint64_t result=0,allocated=0;
    struct Error {std::uint32_t code;};
    const auto text=[&](std::uint64_t at){return utf16_to_utf8(read_utf16(memory,GuestAddress{at}));};
    const auto allocate=[&](const std::string& text){const auto bytes=utf16_bytes(utf8_to_utf16(text));const auto pointer=allocate_heap(memory,bytes.size());if(!pointer)throw Error{8};try{memory.write(GuestAddress{pointer},bytes);gui_.global_memory.emplace(pointer,GuiGlobalMemory{pointer,bytes.size(),0,0,false});}catch(...){free_heap(memory,pointer,state);throw;}return pointer;};
    try{
        const auto output=arg(inet_detect?0:discover?1:3);if(!output)throw Error{87};
        const auto capacity=inet_detect?static_cast<std::uint32_t>(arg(1)):0U;if(inet_detect && !capacity)throw Error{87};
        memory.check(GuestAddress{output},inet_detect?capacity:discover?unit:3*unit,Access::Write);
        auto pending=autoproxy_.find(token);
        if(pending==autoproxy_.end()){
            AutoProxyInput input;input.discovery_only=discover;
            if(discover){input.detect_flags=static_cast<std::uint32_t>(arg(inet_detect?2:0));if(!input.detect_flags || (input.detect_flags&~3U))throw Error{87};memory.store(GuestAddress{output},inet_detect?8:bits,0);}
            else{
                const auto session=runtime_.http.handles.find(arg(0));if(session==runtime_.http.handles.end())throw Error{6};if(session->second.kind!=HttpHandle::Kind::Session)throw Error{12018};
                if(!arg(1) || !arg(2))throw Error{87};memory.check(GuestAddress{arg(2)},x86_?24:32,Access::Read);
                input.flags=static_cast<std::uint32_t>(memory.load(GuestAddress{arg(2)},32));input.detect_flags=static_cast<std::uint32_t>(memory.load(GuestAddress{arg(2)+4},32));const auto script=memory.load(GuestAddress{arg(2)+8},bits);
                constexpr std::uint32_t supported=0x1f000f;
                if(input.flags&~supported)throw Error{50};
                if(!(input.flags&3) || ((input.flags&12)==12) || ((input.flags&0x30000U)==0x30000U) || (input.flags&1?(!input.detect_flags || (input.detect_flags&~3U)):input.detect_flags!=0) || (input.flags&2?!script:script!=0) || memory.load(GuestAddress{arg(2)+8+unit},bits) || memory.load(GuestAddress{arg(2)+8+2*unit},32))throw Error{87};
                input.target_url=text(arg(1));input.script_url=script?text(script):std::string{};input.http.timeouts=session->second.input.timeouts;
                input.auto_logon=memory.load(GuestAddress{arg(2)+12+2*unit},32)!=0;
                if(assign_sandbox_certificate_roots(filesystem_,input.http.certificate_roots,input.script_url.starts_with("https:")))throw Error{12175};
                if(!(input.flags&0x20000U)){
                    const auto birth=process_identity_birth();input.cache.process=birth?birth:UINT64_MAX-process_id();input.cache.session=arg(0);
                }
            }
            if(!runtime_.network.external_io)throw HostCallFault("比較模式不執行自動代理外部查詢");
            input.cache.directory=mapping_session();
            auto task=start_native_autoproxy(std::move(input));if(!task)throw Error{50};pending=autoproxy_.emplace(token,PendingAutoProxy{discover?0:arg(0),std::move(task)}).first;
        }
        if(pending->second.session && !runtime_.http.handles.contains(pending->second.session))throw Error{12017};
        if(!pending->second.task->done()){
            auto& thread=threads_.items.at(threads_.current);thread.status=ThreadStatus::Waiting;thread.wait={};thread.wait.kind=ThreadWaitKind::Http;thread.wait.handles={token};schedule(state,memory);return std::nullopt;
        }
        auto proxy=pending->second.task->take();autoproxy_.erase(pending);if(proxy.error)throw Error{proxy.error};
        if(!discover && proxy.proxy.empty() && !proxy.entries.empty() && std::all_of(proxy.entries.begin(),proxy.entries.end(),[](const auto& entry){return entry.proxy;}))throw Error{12178};
        if(inet_detect){
            auto bytes=utf16_to_ansi(utf8_to_utf16(proxy.script_url));if(bytes.empty())throw Error{12180};
            if(bytes.size()+1>capacity)throw Error{122};
            bytes.push_back(0);memory.write(GuestAddress{output},std::span(reinterpret_cast<const std::uint8_t*>(bytes.data()),bytes.size()));
            arg.return_to(state,1);return std::nullopt;
        }
        const auto pointer=discover?allocate(proxy.script_url):proxy.proxy.empty()?0:allocate(proxy.proxy);allocated=pointer;
        if(discover)memory.store(GuestAddress{output},bits,pointer);
        else{memory.write(GuestAddress{output},std::vector<std::uint8_t>(3*unit));memory.store(GuestAddress{output},32,pointer?3:1);memory.store(GuestAddress{output+unit},bits,pointer);}
        result=1;
    }catch(const Error& error){autoproxy_.erase(token);last_error_=error.code;}
    catch(const MemoryFault&){autoproxy_.erase(token);last_error_=87;}
    catch(const std::bad_alloc&){autoproxy_.erase(token);last_error_=8;}
    if(!result && allocated){gui_.global_memory.erase(allocated);free_heap(memory,allocated,state);}
    arg.return_to(state,result);return std::nullopt;
}
}
