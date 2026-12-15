// qwave（qos2.h，Quality Windows Audio/Video Experience）：程序內的 QoS 流量表，標記直接套用到宿主 socket（invoke_network 開頭引入）。
// - QOSCreateHandle 只接受 QOS_VERSION 1.0；handle 是登錄在檔案表的裝置物件（"\\Device\\QoS\\序號"），可交給 GetOverlappedResult、
//   CreateIoCompletionPort 與等待函式；完成時寫入 OVERLAPPED、觸發 hEvent，綁有完成連接埠且 hEvent 低位元未設時投遞完成封包
//   （同步成功並設了 FILE_SKIP_COMPLETION_PORT_ON_SUCCESS 時不投遞）。以 QOSCloseHandle 關閉；客體直接 CloseHandle 後，QoS 狀態在下次使用時清除。
//   限制：CancelIo／CancelIoEx 不認得 qWAVE 的請求，取消請用 QOSCancel。
// - QOSAddSocketToFlow：FlowId 為 0 時建立新流量，否則加入既有流量（流量型別須相同）。每個 socket 只能屬於一個流量。未連線的 socket 須提供
//   DestAddr（位址族須與 socket 相同）。標記依文件的流量型別對照：DSCP 0／0x08／0x28／0x28／0x38／0x38、802.1p 0／1／5／5／7／7。
//   宿主以 SO_NET_SERVICE_TYPE 選擇對應的服務類別（決定 Wi-Fi WMM 存取類別），並以 IP_TOS／IPV6_TCLASS 寫入與 Windows 相同的 DSCP。
//   標記套用到整個 socket（不區分 DestAddr 以外的目的地）；宿主沒有封包排程器，QOSSetOutgoingRate 的頻寬只記錄並由 QOSQueryFlow 回報，不做整形。
// - QOSSetOutgoingDSCPValue 需要提升權限的系統管理員（ERROR_ACCESS_DENIED）。移除 socket 或關閉 handle 時恢復 Best Effort 與 DSCP 0。
// - QOSQueryFlowFundamentals：TCP 流量回報宿主 TCP_CONNECTION_INFO 的平滑 RTT（微秒）；沒有路徑探測，頻寬估計一律未設定；
//   完全沒有資料時回 ERROR_NO_DATA。QOS_NON_ADAPTIVE_FLOW 的流量不提供網路資料（ERROR_NOT_SUPPORTED）。
// - QOSNotifyFlow：沒有路徑探測，壅塞／可用頻寬通知不會因網路狀況完成；非同步請求維持 STATUS_PENDING，直到 QOSCancel、移除流量或關閉 handle
//   以 STATUS_CANCELLED 完成；同步請求在等待中的執行緒上等到同樣的取消，回 ERROR_OPERATION_ABORTED。
// - QOSStartTrackingClient／QOSStopTrackingClient：記錄追蹤中的目的位址（只比對位址，不比對連接埠）。
if(service.family=="qwave.dll"){
    const WindowsCall arg(state,memory,service);const auto& symbol=service.symbol;
    const unsigned unit=x86_?4U:8U;const auto bits=static_cast<std::uint8_t>(unit*8);const auto d=[&](unsigned i){return static_cast<std::uint32_t>(arg(i));};
    const auto finish=[&](std::uint32_t error){if(error)last_error_=error;arg.return_to(state,error?0:1);return std::optional<std::uint32_t>{};};
    struct Flow{std::uint32_t type{};std::vector<std::uint64_t> sockets;bool adaptive{true},dscp_set{},rate_set{};std::uint32_t dscp{},shaping{},reason{};std::uint64_t bandwidth{};};
    struct Notify{std::uint64_t overlapped{},event{};std::uint32_t flow{};bool skip_port{};};
    struct Handle{std::string path;std::map<std::uint32_t,Flow> flows;std::uint32_t next{1};std::vector<std::vector<std::uint8_t>> clients;std::vector<Notify> pending;};
    static std::mutex guard;static std::map<const WindowsServices*,std::map<std::uint64_t,Handle>> tables;
    static constexpr std::uint8_t dscp_by_type[]{0x00,0x08,0x28,0x28,0x38,0x38},l2_by_type[]{0,1,5,5,7,7};
#ifdef SO_NET_SERVICE_TYPE
    static constexpr int service_by_type[]{NET_SERVICE_TYPE_BE,NET_SERVICE_TYPE_BK,NET_SERVICE_TYPE_RV,NET_SERVICE_TYPE_AV,NET_SERVICE_TYPE_VO,NET_SERVICE_TYPE_VO};
#endif
    // 把流量的標記寫到宿主 socket；socket 已關閉時略過。restore 時恢復預設（Best Effort、DSCP 0）。
    const auto mark=[&](std::uint64_t socket,const Flow* flow){
        const auto found=runtime_.network.sockets.find(socket);if(found==runtime_.network.sockets.end())return;
        const int fd=found->second->descriptor;const auto type=flow?flow->type:0U;
#ifdef SO_NET_SERVICE_TYPE
        const int kind=service_by_type[type];(void)::setsockopt(fd,SOL_SOCKET,SO_NET_SERVICE_TYPE,&kind,sizeof(kind));
#endif
        const int tos=static_cast<int>((flow?(flow->dscp_set?flow->dscp:dscp_by_type[type]):0U)<<2);
#ifdef IPV6_TCLASS
        if(found->second->family==AF_INET6)(void)::setsockopt(fd,IPPROTO_IPV6,IPV6_TCLASS,&tos,sizeof(tos));
        else
#endif
        (void)::setsockopt(fd,IPPROTO_IP,IP_TOS,&tos,sizeof(tos));
    };
    // OVERLAPPED｛Internal, InternalHigh, Offset/Pointer, hEvent｝：hEvent 低位元是「不送完成連接埠」旗標。
    // 完成後的檔案物件狀態：handle 回到有訊號，依完成連接埠關聯投遞封包（與檔案 I/O 完成相同的規則）。
    const auto post=[&](std::uint64_t handle,std::uint64_t overlapped,bool skip_port,std::uint32_t status,std::uint64_t bytes){
        const auto file=files_.find(handle);if(file==files_.end())return;
        set_file_io_signaled(handle,true);
        if(skip_port || !file->second.completion_port || (!status && (file->second.completion_modes&1U)))return;
        if(const auto port=runtime_.completion_ports.find(file->second.completion_port);port!=runtime_.completion_ports.end())
            port->second.packets.push_back({file->second.completion_key,overlapped,status,bytes});
    };
    std::vector<Notify> cancelled;bool handle_alive=true; // handle_alive：檔案物件仍是這個 QOS handle（可更新訊號與投遞封包）
    const auto complete_cancelled=[&]{
        for(const auto& item:cancelled){
            if(item.overlapped){try{memory.store(GuestAddress{item.overlapped},bits,0xC0000120U);memory.store(GuestAddress{item.overlapped+unit},bits,0);}catch(const MemoryFault&){}}
            if(item.event)(void)nested_service(state,memory,"kernel32.dll","SetEvent",{item.event});
            if(item.overlapped && handle_alive)post(arg(0),item.overlapped,item.skip_port,0xC0000120U,0); // STATUS_CANCELLED
        }
    };
    // 同步完成帶 OVERLAPPED 的請求：Internal＝STATUS_SUCCESS、InternalHigh＝輸出位元組數，再觸發事件。
    const auto complete_now=[&](std::uint64_t overlapped,std::uint64_t bytes){
        if(!overlapped)return;memory.store(GuestAddress{overlapped},bits,0);memory.store(GuestAddress{overlapped+unit},bits,bytes);
        const auto raw=memory.load(GuestAddress{overlapped+2U*unit+8U},bits);
        if(const auto event=raw&~std::uint64_t{1})(void)nested_service(state,memory,"kernel32.dll","SetEvent",{event});
        post(arg(0),overlapped,(raw&1U)!=0,0,bytes);
    };
    // 同步 QOSNotifyFlow 在呼叫執行緒上等到取消；續行完成後原 API 會重新進入一次取回結果（不再檢查已關閉的 handle 或已移除的流量）。
    const auto wait_cancel=[&](std::uint64_t wait_event){
        return nested_continuation(state,memory,service.symbol,[this,service,wait_event](GuestState& s,GuestMemory& m)->service_callback::Task<std::optional<std::uint32_t>>{
            const WindowsCall call(s,m,service);
            (void)co_await service_callback::call(resolve("kernel32.dll","WaitForSingleObject").value,{wait_event,0xffffffffU});
            (void)nested_service(s,m,"kernel32.dll","CloseHandle",{wait_event});
            last_error_=995;call.return_to(s,0);co_return std::optional<std::uint32_t>{}; // ERROR_OPERATION_ABORTED
        });
    };
    if(symbol=="QOSNotifyFlow" && !arg(6) && service_callback::completed(this,threads_.current,service.symbol,state))return wait_cancel(0);
    try{
        if(symbol=="QOSCreateHandle"){ // (PQOS_VERSION, PHANDLE)
            if(!arg(0) || !arg(1))return finish(87);
            if(memory.load(GuestAddress{arg(0)},16)!=1 || memory.load(GuestAddress{arg(0)+2},16)!=0)return finish(87);
            memory.check(GuestAddress{arg(1)},unit,Access::Write);
            if(!file_table_has_room(files_.size()))return finish(8);
            static std::atomic<std::uint64_t> serial{0};
            FileHandle file;file.bytes=std::make_shared<const std::vector<std::uint8_t>>();file.path=file.key="\\Device\\QoS\\"+std::to_string(++serial);
            file.access=0x1f01ffU;file.sharing=7;file.mode=0; // 可重疊 I/O
            const auto handle=runtime_.allocate_wait_handle();file.object=handle;const auto path=file.path;
            // 與其他檔案物件相同登錄目前位置：一般檔案 API（ReadFile、SetFilePointer 等）以 .at() 取用，缺少時會中止引擎。
            runtime_.win_file_positions.emplace(handle,0);
            try{files_.emplace(handle,std::move(file));const std::lock_guard lock(guard);Handle created;created.path=path;tables[this].insert_or_assign(handle,std::move(created));}
            catch(...){files_.erase(handle);runtime_.win_file_positions.erase(handle);throw;}
            memory.store(GuestAddress{arg(1)},bits,handle);return finish(0);
        }
        std::unique_lock lock(guard);auto& table=tables[this];
        // 其他 QOS handle 若已以 CloseHandle 關閉（或值已屬別的物件），先清除殘留表項：恢復其 socket 標記並取消其待決通知；
        // 否則它們仍佔用 socket，新 handle 加入同一 socket 會被唯一性檢查擋下。這些通知只完成 OVERLAPPED／事件，不投遞封包。
        {
            std::vector<Notify> stale;
            for(auto other=table.begin();other!=table.end();){
                const auto file=files_.find(other->first);
                if(other->first==arg(0) || (file!=files_.end() && file->second.path==other->second.path)){++other;continue;}
                for(const auto& [id,flow]:other->second.flows)for(const auto socket:flow.sockets)mark(socket,nullptr);
                stale.insert(stale.end(),other->second.pending.begin(),other->second.pending.end());other=table.erase(other);
            }
            if(!stale.empty()){lock.unlock();cancelled=std::move(stale);handle_alive=false;complete_cancelled();cancelled.clear();handle_alive=true;lock.lock();}
        }
        const auto found=table.find(arg(0));if(found==table.end())return finish(6);auto& qos=found->second;
        // 客體以 CloseHandle 關閉（或控制代碼值已被重用）時，清除殘留的 QoS 狀態。
        if(const auto file=files_.find(arg(0));file==files_.end() || file->second.path!=qos.path){
            for(const auto& [id,flow]:qos.flows)for(const auto socket:flow.sockets)mark(socket,nullptr);
            cancelled=std::move(qos.pending);table.erase(found);lock.unlock();
            handle_alive=false; // handle 已關閉或屬於別的物件，不更新其訊號也不投遞封包
            complete_cancelled();return finish(6);
        }
        const auto cancel_flow=[&](std::uint32_t id){
            for(auto item=qos.pending.begin();item!=qos.pending.end();){if(item->flow==id){cancelled.push_back(*item);item=qos.pending.erase(item);}else ++item;}
        };
        if(symbol=="QOSCloseHandle"){
            for(const auto& [id,flow]:qos.flows)for(const auto socket:flow.sockets)mark(socket,nullptr);
            cancelled=std::move(qos.pending);table.erase(found);lock.unlock();
            // 關閉時取消的請求仍完成並投遞封包，之後才關閉檔案物件。
            complete_cancelled();(void)nested_service(state,memory,"kernel32.dll","CloseHandle",{arg(0)});return finish(0);
        }
        if(symbol=="QOSAddSocketToFlow"){ // (handle, Socket, DestAddr, TrafficType, Flags, PQOS_FLOWID)
            if(!arg(5) || d(3)>5 || (d(4)&~0x2U))return finish(87);
            memory.check(GuestAddress{arg(5)},4,Access::Write);
            const auto socket=runtime_.network.sockets.find(arg(1));if(socket==runtime_.network.sockets.end())return finish(10038); // WSAENOTSOCK
            const auto& native=*socket->second;
            if((native.family!=AF_INET && native.family!=AF_INET6) || (native.type!=SOCK_STREAM && native.type!=SOCK_DGRAM))return finish(50);
            if(arg(2)){
                const auto family=static_cast<std::uint32_t>(memory.load(GuestAddress{arg(2)},16));
                if(family!=(native.family==AF_INET6?23U:2U))return finish(87);
                memory.check(GuestAddress{arg(2)},family==23U?28U:16U,Access::Read);
            }else{
                sockaddr_storage peer{};socklen_t size=sizeof(peer);
                if(::getpeername(native.descriptor,reinterpret_cast<sockaddr*>(&peer),&size)!=0)return finish(87); // 未連線又沒有目的位址
            }
            // 每個 socket 只能屬於一個流量（含同程序其他 QOS handle 的流量），否則關閉其中一個 handle 會清掉另一個流量的標記。
            for(const auto& [other_handle,other]:table)for(const auto& [id,flow]:other.flows)if(std::find(flow.sockets.begin(),flow.sockets.end(),arg(1))!=flow.sockets.end())return finish(87);
            auto requested=static_cast<std::uint32_t>(memory.load(GuestAddress{arg(5)},32));
            if(requested){
                const auto flow=qos.flows.find(requested);if(flow==qos.flows.end())return finish(1168); // ERROR_NOT_FOUND
                if(flow->second.type!=d(3))return finish(87);
                flow->second.sockets.push_back(arg(1));mark(arg(1),&flow->second);return finish(0);
            }
            if(qos.next==0)return finish(8);
            requested=qos.next++;auto& flow=qos.flows[requested];flow.type=d(3);flow.adaptive=!(d(4)&0x2U);flow.sockets.push_back(arg(1));
            mark(arg(1),&flow);memory.store(GuestAddress{arg(5)},32,requested);return finish(0);
        }
        if(symbol=="QOSRemoveSocketFromFlow"){ // (handle, Socket, FlowId, Flags)
            if(d(3))return finish(87);
            auto flow=qos.flows.end();
            if(d(2))flow=qos.flows.find(d(2));
            else if(arg(1)){for(auto item=qos.flows.begin();item!=qos.flows.end();++item)if(std::find(item->second.sockets.begin(),item->second.sockets.end(),arg(1))!=item->second.sockets.end()){flow=item;break;}}
            else return finish(87);
            if(flow==qos.flows.end())return finish(1168);
            auto& sockets=flow->second.sockets;
            if(arg(1)){
                const auto socket=std::find(sockets.begin(),sockets.end(),arg(1));if(socket==sockets.end())return finish(1168);
                sockets.erase(socket);mark(arg(1),nullptr);
            }else{for(const auto socket:sockets)mark(socket,nullptr);sockets.clear();}
            if(sockets.empty()){cancel_flow(flow->first);qos.flows.erase(flow);}
            lock.unlock();complete_cancelled();return finish(0);
        }
        if(symbol=="QOSSetFlow"){ // (handle, FlowId, Operation, Size, Buffer, Flags, Overlapped)
            if(d(5) || !arg(4))return finish(87);
            const auto flow=qos.flows.find(d(1));if(flow==qos.flows.end())return finish(1168);
            const auto operation=d(2),size=d(3);
            if(operation==0){
                if(size<4)return finish(87);const auto type=static_cast<std::uint32_t>(memory.load(GuestAddress{arg(4)},32));if(type>5)return finish(87);
                flow->second.type=type;
            }else if(operation==1){ // QOS_FLOWRATE_OUTGOING｛UINT64 Bandwidth; QOS_SHAPING; QOS_FLOWRATE_REASON｝
                if(size<16)return finish(87);
                const auto shaping=static_cast<std::uint32_t>(memory.load(GuestAddress{arg(4)+8},32)),reason=static_cast<std::uint32_t>(memory.load(GuestAddress{arg(4)+12},32));
                if(shaping>2 || reason>4)return finish(87);
                flow->second.bandwidth=memory.load(GuestAddress{arg(4)},64);flow->second.shaping=shaping;flow->second.reason=reason;flow->second.rate_set=true;
            }else if(operation==2){
                if(size<4)return finish(87);const auto dscp=static_cast<std::uint32_t>(memory.load(GuestAddress{arg(4)},32));if(dscp>63)return finish(87);
                initialize_tokens();if(!elevated_administrator(runtime_.token_objects.at(effective_token_id())))return finish(5);
                flow->second.dscp=dscp;flow->second.dscp_set=true;
            }else return finish(87);
            for(const auto socket:flow->second.sockets)mark(socket,&flow->second);
            lock.unlock();complete_now(arg(6),0);return finish(0);
        }
        if(symbol=="QOSQueryFlow"){ // (handle, FlowId, Operation, PULONG Size, Buffer, Flags, Overlapped)
            if((d(5)&~0x1U) || !arg(3))return finish(87);
            const auto flow=qos.flows.find(d(1));if(flow==qos.flows.end())return finish(1168);
            const auto operation=d(2);if(operation>2)return finish(87);
            const std::uint32_t needed=operation==0?40U:16U;
            if(!arg(4) || static_cast<std::uint32_t>(memory.load(GuestAddress{arg(3)},32))<needed){memory.store(GuestAddress{arg(3)},32,needed);return finish(122);}
            std::vector<std::uint8_t> out(needed);
            const auto put32=[&](std::size_t at,std::uint32_t value){for(int i=0;i<4;++i)out[at+static_cast<std::size_t>(i)]=static_cast<std::uint8_t>(value>>(8*i));};
            const auto put64=[&](std::size_t at,std::uint64_t value){for(int i=0;i<8;++i)out[at+static_cast<std::size_t>(i)]=static_cast<std::uint8_t>(value>>(8*i));};
            if(operation==0){
                // QOS_FLOW_FUNDAMENTALS｛BOOL BottleneckSet; UINT64 Bottleneck; BOOL AvailableSet; UINT64 Available; BOOL RTTSet; UINT32 RTT｝（8 位元組對齊）
                if(!flow->second.adaptive)return finish(50);
                bool rtt=false;
#ifdef TCP_CONNECTION_INFO
                for(const auto socket:flow->second.sockets){
                    const auto native=runtime_.network.sockets.find(socket);if(native==runtime_.network.sockets.end() || native->second->type!=SOCK_STREAM)continue;
                    tcp_connection_info info{};socklen_t size=sizeof(info);
                    if(::getsockopt(native->second->descriptor,IPPROTO_TCP,TCP_CONNECTION_INFO,&info,&size)==0 && info.tcpi_srtt){
                        put32(32,1);put32(36,info.tcpi_srtt*1000U);rtt=true;break;
                    }
                }
#endif
                if(!rtt)return finish(232); // ERROR_NO_DATA：沒有路徑資料
            }else if(operation==1){ // QOS_PACKET_PRIORITY
                const auto& value=flow->second;
                put32(0,value.dscp_set?value.dscp:dscp_by_type[value.type]);put32(4,0);put32(8,l2_by_type[value.type]);put32(12,0);
            }else{ // QOS_FLOWRATE_OUTGOING
                if(!flow->second.rate_set)return finish(1168);
                put64(0,flow->second.bandwidth);put32(8,flow->second.shaping);put32(12,flow->second.reason);
            }
            memory.write(GuestAddress{arg(4)},out);memory.store(GuestAddress{arg(3)},32,needed);
            lock.unlock();complete_now(arg(6),needed);return finish(0);
        }
        if(symbol=="QOSNotifyFlow"){ // (handle, FlowId, Operation, PULONG Size, Buffer, Flags, Overlapped)
            if(d(5) || d(2)>2)return finish(87);
            const auto flow=qos.flows.find(d(1));if(flow==qos.flows.end())return finish(1168);
            if(!flow->second.adaptive)return finish(50);
            if(d(2)==2){ // QOSNotifyAvailable：完成時輸出 UINT64 可用頻寬
                if(!arg(3))return finish(87);
                if(!arg(4) || static_cast<std::uint32_t>(memory.load(GuestAddress{arg(3)},32))<8U){memory.store(GuestAddress{arg(3)},32,8);return finish(122);}
            }
            if(qos.pending.size()>=4096)return finish(8);
            if(const auto overlapped=arg(6)){
                memory.check(GuestAddress{overlapped},2U*unit+8U+unit,Access::Write);
                memory.store(GuestAddress{overlapped},bits,0x103);memory.store(GuestAddress{overlapped+unit},bits,0); // STATUS_PENDING
                const auto raw=memory.load(GuestAddress{overlapped+2U*unit+8U},bits);
                qos.pending.push_back({overlapped,raw&~std::uint64_t{1},d(1),(raw&1U)!=0});set_file_io_signaled(arg(0),false);return finish(997);
            }
            // 同步：建立手動重設事件登錄為等待者，等到取消（關閉 handle 或移除流量）。
            lock.unlock();
            const auto wait_event=nested_service(state,memory,"kernel32.dll","CreateEventW",{0,1,0,0});if(!wait_event)return finish(8);
            lock.lock();
            const auto again=tables[this].find(arg(0));
            if(again==tables[this].end() || !again->second.flows.contains(d(1))){lock.unlock();(void)nested_service(state,memory,"kernel32.dll","CloseHandle",{wait_event});return finish(995);}
            again->second.pending.push_back({0,wait_event,d(1)});lock.unlock();
            return wait_cancel(wait_event);
        }
        if(symbol=="QOSCancel"){ // (handle, Overlapped)
            if(!arg(1))return finish(87);
            const auto item=std::find_if(qos.pending.begin(),qos.pending.end(),[&](const Notify& value){return value.overlapped==arg(1);});
            if(item==qos.pending.end())return finish(1168);
            cancelled.push_back(*item);qos.pending.erase(item);lock.unlock();complete_cancelled();return finish(0);
        }
        if(symbol=="QOSEnumerateFlows"){ // (handle, PULONG Size, Buffer)：QOS_FLOWID 陣列
            if(!arg(1))return finish(87);
            const auto needed=static_cast<std::uint32_t>(qos.flows.size()*4U);
            if((needed && !arg(2)) || static_cast<std::uint32_t>(memory.load(GuestAddress{arg(1)},32))<needed){memory.store(GuestAddress{arg(1)},32,needed);return finish(122);}
            std::uint64_t at=arg(2);for(const auto& [id,flow]:qos.flows){memory.store(GuestAddress{at},32,id);at+=4;}
            memory.store(GuestAddress{arg(1)},32,needed);return finish(0);
        }
        if(symbol=="QOSStartTrackingClient" || symbol=="QOSStopTrackingClient"){ // (handle, PSOCKADDR DestAddr, Flags)
            if(!arg(1) || d(2))return finish(87);
            const auto family=static_cast<std::uint32_t>(memory.load(GuestAddress{arg(1)},16));if(family!=2U && family!=23U)return finish(87);
            std::vector<std::uint8_t> key(family==2U?4U:16U);memory.read(GuestAddress{arg(1)+(family==2U?4U:8U)},key);key.insert(key.begin(),static_cast<std::uint8_t>(family));
            const auto item=std::find(qos.clients.begin(),qos.clients.end(),key);
            if(symbol=="QOSStartTrackingClient"){if(item==qos.clients.end()){if(qos.clients.size()>=4096)return finish(8);qos.clients.push_back(std::move(key));}return finish(0);}
            if(item==qos.clients.end())return finish(1168);
            qos.clients.erase(item);return finish(0);
        }
        return finish(50);
    }catch(const MemoryFault&){return finish(998);}
     catch(const std::bad_alloc&){return finish(8);}
}
