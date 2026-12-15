// iphlpapi 其餘公開入口（由 iphelper_extras.inc 的 invoke_iphelper_extras 引入，沿用同一份 NetworkConfiguration）：
// - GetIpErrorString(IP_STATUS, Buffer, Size*)：IP_STATUS（0、11001～11050、11255）的英文說明（與引擎的系統訊息同語言）。*Size 為緩衝區位元組數
//   （不含結尾 NUL）；不足或 Buffer 為 NULL 時回所需大小與 ERROR_INSUFFICIENT_BUFFER，未知代碼 ERROR_MR_MID_NOT_FOUND。
// - ResolveNeighbor(SOCKADDR*, PhysicalAddress, Length*)：以 GetBestInterfaceEx 選出介面後交給 ResolveIpNetEntry2（與 SendARP 共用鄰居快取），
//   緩衝不足回 ERROR_BUFFER_OVERFLOW 與所需長度。
// - Create／Delete／LookupPersistent{Tcp,Udp}PortReservation：持久連接埠保留存在沙箱登錄
//   HKLM\SYSTEM\CurrentControlSet\Services\Tcpip\Parameters\PersistentPortReservations（值名「tcp|udp-起始-數量」、REG_QWORD 權杖）。
//   StartPort 為網路位元組順序；建立與刪除需要提升權限的系統管理員；與既有保留重疊回 ERROR_SHARING_VIOLATION，找不到 ERROR_NOT_FOUND。
//   限制：保留不會阻止宿主程式繫結這些連接埠，也不支援 SIO_ASSOCIATE_PORT_RESERVATION。
// - DisableMediaSense／RestoreMediaSense：程序內的停用參照計數（宿主的媒體感應不受影響）。依文件，DisableMediaSense 的請求要到對應的
//   RestoreMediaSense 才完成：pHandle 與 pOverlapped 都有值時回 ERROR_IO_PENDING，OVERLAPPED.Internal 維持 STATUS_PENDING、hEvent 不觸發；
//   否則同步呼叫的執行緒等待到 RestoreMediaSense。RestoreMediaSense 依呼叫順序完成最前面一筆停用請求，本身立即完成（有 OVERLAPPED 時
//   觸發其 hEvent 並回 ERROR_IO_PENDING），回報剩餘參照數；沒有停用中的請求時回 ERROR_INVALID_PARAMETER。
// - GetSessionCompartmentId／SetSessionCompartmentId：沙箱只有預設網路區間（NET_IF_COMPARTMENT_ID_PRIMARY＝1），與執行緒區間入口一致。
// - GetNetworkInformation／SetNetworkInformation：網路 GUID 與 MIB_IF_ROW2.NetworkGuid 相同（由閘道推導）；名稱預設「Network」「Network 2」…，
//   可由系統管理員以 SetNetworkInformation 改寫並存在 HKLM\SOFTWARE\Microsoft\Windows NT\CurrentVersion\NetworkList\Profiles\{GUID} 的 ProfileName。
// - GetTeredoPort／NotifyTeredoPortChange：宿主沒有 Teredo 用戶端，GetTeredoPort 回 ERROR_NOT_READY；通知註冊後連接埠不會改變，
//   InitialNotification 時送一次 Port 0、MibInitialNotification，以 CancelMibChangeNotify2 取消。
// - NhpAllocateAndGetInterfaceInfoFromStack：IP_INTERFACE_NAME_INFO（44 位元組）陣列由指定 heap 配置，bOrder 依介面索引排序。
// - 封包篩選 API（fltdefs.h 的 Pf*；x86 匯出名稱為 _PfCreateInterface@24 等，由別名表轉到這裡）：Windows Vista／Server 2008（"Longhorn"）起
//   移除了 IP 篩選驅動程式，這些函式依文件一律回 ERROR_CALL_NOT_SUPPORTED，不讀寫任何參數；替代介面是 Windows 篩選平台（fwpuclnt）。
//   引擎呈現的是 Windows 10 以後的系統，因此不另做一套不會真正篩選宿主流量的篩選器（那會讓呼叫端誤以為封包已被阻擋）。
// （實際的攔截在 iphelper_extras.inc 的 try 開頭，早於 Statistics 等名稱片段分支。）
if(name=="GetIpErrorString" || name=="ResolveNeighbor" || name.find("PersistentTcpPortReservation")!=name.npos || name.find("PersistentUdpPortReservation")!=name.npos ||
   name=="DisableMediaSense" || name=="RestoreMediaSense" || name=="GetSessionCompartmentId" || name=="SetSessionCompartmentId" ||
   name=="GetNetworkInformation" || name=="SetNetworkInformation" || name=="GetTeredoPort" || name=="NotifyTeredoPortChange" || name=="NhpAllocateAndGetInterfaceInfoFromStack"){
    const auto bits=static_cast<std::uint8_t>(unit*8);
    const auto admin=[&]{initialize_tokens();return elevated_administrator(runtime_.token_objects.at(effective_token_id()));};
    if(name=="GetIpErrorString"){
        static constexpr std::pair<std::uint32_t,std::u16string_view> messages[]{
            {0,u"Success."},{11001,u"Buffer too small."},{11002,u"Destination net unreachable."},{11003,u"Destination host unreachable."},
            {11004,u"Destination protocol unreachable."},{11005,u"Destination port unreachable."},{11006,u"No resources."},{11007,u"Bad option specified."},
            {11008,u"Hardware error."},{11009,u"Packet needs to be fragmented but DF set."},{11010,u"Request timed out."},{11011,u"Bad request."},
            {11012,u"Bad route."},{11013,u"TTL expired in transit."},{11014,u"TTL expired during reassembly."},{11015,u"Parameter problem."},
            {11016,u"Source quench received."},{11017,u"Option too big."},{11018,u"Bad destination."},{11019,u"Address deleted."},
            {11020,u"Specified MTU change."},{11021,u"MTU change."},{11022,u"Unloaded."},{11023,u"Address added."},{11024,u"Media connected."},
            {11025,u"Media disconnected."},{11026,u"Adapter bound."},{11027,u"Adapter unbound."},{11028,u"Device does not exist."},
            {11029,u"Duplicate address."},{11030,u"Interface metric changed."},{11031,u"Security filter reconfigured."},{11032,u"Negotiating IPSEC."},
            {11033,u"Wake-on-LAN capability changed."},{11034,u"Duplicate IP address."},{11035,u"No further sends."},
            {11040,u"Destination unreachable."},{11041,u"Time exceeded."},{11042,u"Bad header."},{11043,u"Unrecognized next header."},
            {11044,u"ICMP error."},{11045,u"Destination scope mismatch."},{11050,u"General failure."},{11255,u"Pending."}};
        if(!arg(2))return finish(87);
        const auto code=d(0);const auto found=std::find_if(std::begin(messages),std::end(messages),[&](const auto& item){return item.first==code;});
        if(found==std::end(messages))return finish(317); // ERROR_MR_MID_NOT_FOUND
        const auto required=static_cast<std::uint32_t>(found->second.size()*2);
        const auto capacity=static_cast<std::uint32_t>(memory.load(GuestAddress{arg(2)},32));
        if(!arg(1) || capacity<required){memory.store(GuestAddress{arg(2)},32,required);return finish(122);}
        memory.write(GuestAddress{arg(1)},utf16_bytes(found->second));memory.store(GuestAddress{arg(2)},32,required);return finish(0);
    }
    if(name=="ResolveNeighbor"){
        if(!arg(0) || !arg(1) || !arg(2))return finish(87);
        const auto family=static_cast<std::uint16_t>(memory.load(GuestAddress{arg(0)},16));if(family!=2 && family!=23)return finish(87);
        const auto capacity=static_cast<std::uint32_t>(memory.load(GuestAddress{arg(2)},32));
        GuestScratch scratch(*this,memory,state);const auto row=scratch.allocate(88),cell=scratch.allocate(4);if(!row || !cell)return finish(8);
        memory.fill(GuestAddress{row},0,88);std::vector<std::uint8_t> address(family==2?16U:28U);memory.read(GuestAddress{arg(0)},address);memory.write(GuestAddress{row},address);
        memory.store(GuestAddress{cell},32,0);
        if(const auto error=static_cast<std::uint32_t>(nested_service(state,memory,"iphlpapi.dll","GetBestInterfaceEx",{row,cell})))return finish(error);
        memory.store(GuestAddress{row+28},32,memory.load(GuestAddress{cell},32)); // MIB_IPNET_ROW2.InterfaceIndex
        if(const auto error=static_cast<std::uint32_t>(nested_service(state,memory,"iphlpapi.dll","ResolveIpNetEntry2",{row,0})))return finish(error);
        const auto length=std::min<std::uint32_t>(static_cast<std::uint32_t>(memory.load(GuestAddress{row+72},32)),32);
        memory.store(GuestAddress{arg(2)},32,length);
        if(capacity<length)return finish(111); // ERROR_BUFFER_OVERFLOW
        std::vector<std::uint8_t> physical(length);memory.read(GuestAddress{row+40},physical);memory.write(GuestAddress{arg(1)},physical);return finish(0);
    }
    // 沙箱登錄（64 位元檢視）的輔助：開啟／建立機碼、讀寫與刪除值。
    const std::uint64_t local_machine=x86_?0x80000002ULL:0xffffffff80000002ULL; // HKEY_LOCAL_MACHINE（x64 為符號延伸的指標值）
    const auto open_key=[&](GuestScratch& scratch,std::u16string_view path,bool create,std::uint32_t access,std::uint32_t& error)->std::uint64_t{
        const auto subkey=scratch.text(path),cell=scratch.allocate(unit);if(!subkey || !cell){error=8;return 0;}
        memory.store(GuestAddress{cell},bits,0);
        error=static_cast<std::uint32_t>(create?nested_service(state,memory,"advapi32.dll","RegCreateKeyExW",{local_machine,subkey,0,0,0,access|0x100U,0,cell,0})
                                              :nested_service(state,memory,"advapi32.dll","RegOpenKeyExW",{local_machine,subkey,0,access|0x100U,cell}));
        return error?0:memory.load(GuestAddress{cell},bits);};
    const auto close_key=[&](std::uint64_t key){if(key)(void)nested_service(state,memory,"advapi32.dll","RegCloseKey",{key});};
    if(name.find("PortReservation")!=name.npos){
        const std::u16string_view key_path=u"SYSTEM\\CurrentControlSet\\Services\\Tcpip\\Parameters\\PersistentPortReservations";
        const std::u16string protocol=name.find("Tcp")!=name.npos?u"tcp":u"udp";
        const auto start=static_cast<std::uint32_t>(((d(0)&0xffU)<<8)|((d(0)>>8)&0xffU)),count=d(1)&0xffffU;
        const bool create=name.starts_with("Create"),remove=name.starts_with("Delete");
        if(!start || !count || start+count-1U>65535U || (!remove && !arg(2)))return finish(87);
        if(!remove)memory.check(GuestAddress{arg(2)},8,Access::Write);
        if((create || remove) && !admin())return finish(5);
        GuestScratch scratch(*this,memory,state);std::uint32_t error=0;
        const auto key=open_key(scratch,key_path,create,create?0x2001fU:remove?0x20003U:0x20019U,error); // KEY_ALL_ACCESS 的讀寫子集／KEY_READ
        if(!key)return finish(error==2?1168U:error);
        // 列舉同協定的保留：值名「協定-起始-數量」。
        struct Reservation{std::u16string value;std::uint32_t start{},count{};std::uint64_t token{};};
        std::vector<Reservation> existing;
        const auto value_name=scratch.allocate(2*64),data=scratch.allocate(8),name_size=scratch.allocate(4),data_size=scratch.allocate(4),type=scratch.allocate(4);
        if(!value_name || !data || !name_size || !data_size || !type){close_key(key);return finish(8);}
        for(std::uint32_t index=0;index<4096;++index){
            memory.store(GuestAddress{name_size},32,64);memory.store(GuestAddress{data_size},32,8);
            const auto status=static_cast<std::uint32_t>(nested_service(state,memory,"advapi32.dll","RegEnumValueW",{key,index,value_name,name_size,0,type,data,data_size}));
            if(status==259)break;if(status==234)continue;if(status){close_key(key);return finish(status);}
            const auto text=read_utf16(memory,GuestAddress{value_name},63);
            if(memory.load(GuestAddress{type},32)!=11 || !text.starts_with(protocol+u"-"))continue;
            const auto rest=text.substr(protocol.size()+1);const auto dash=rest.find(u'-');if(dash==rest.npos)continue;
            const auto number=[](std::u16string_view digits)->std::uint32_t{std::uint32_t v=0;if(digits.empty() || digits.size()>5)return 0;for(const auto c:digits){if(c<u'0' || c>u'9')return 0;v=v*10+static_cast<std::uint32_t>(c-u'0');}return v;};
            Reservation item{text,number(rest.substr(0,dash)),number(rest.substr(dash+1)),memory.load(GuestAddress{data},64)};
            if(item.start && item.count)existing.push_back(std::move(item));
        }
        const auto exact=std::find_if(existing.begin(),existing.end(),[&](const Reservation& item){return item.start==start && item.count==count;});
        std::uint32_t result=0;
        if(create){
            if(std::any_of(existing.begin(),existing.end(),[&](const Reservation& item){return item.start<start+count && start<item.start+item.count;}))result=32; // ERROR_SHARING_VIOLATION
            else{
                std::uint64_t token=0;while(!token)arc4random_buf(&token,sizeof(token));
                const auto label=scratch.text(protocol+u"-"+utf8_to_utf16(std::to_string(start))+u"-"+utf8_to_utf16(std::to_string(count)));
                if(!label)result=8;
                else{memory.store(GuestAddress{data},64,token);result=static_cast<std::uint32_t>(nested_service(state,memory,"advapi32.dll","RegSetValueExW",{key,label,0,11,data,8}));}
                if(!result)memory.store(GuestAddress{arg(2)},64,token);
            }
        }else if(exact==existing.end())result=1168;
        else if(remove){const auto label=scratch.text(exact->value);result=label?static_cast<std::uint32_t>(nested_service(state,memory,"advapi32.dll","RegDeleteValueW",{key,label})):8U;}
        else memory.store(GuestAddress{arg(2)},64,exact->token);
        close_key(key);return finish(result);
    }
    if(name=="DisableMediaSense" || name=="RestoreMediaSense"){
        const bool disable=name=="DisableMediaSense";
        const auto overlapped=disable?arg(1):arg(0);const bool asynchronous=disable?(arg(0) && arg(1)):arg(0)!=0;
        std::uint64_t event=0;
        if(asynchronous){
            // hEvent 的低位元是「不投遞到完成連接埠」標記，比對事件前遮除；請求開始時事件重設為無訊號（與 I/O 管理員相同）。
            event=memory.load(GuestAddress{overlapped+2U*unit+8U},bits)&~UINT64_C(1);if(!event)return finish(87);
            const auto object=runtime_.wait_objects.find(event);
            if(object==runtime_.wait_objects.end() || object->second.kind!=WaitObject::Kind::Event)return finish(6);
            memory.check(GuestAddress{overlapped},2U*unit,Access::Write);
            if(disable)memory.check(GuestAddress{arg(0)},unit,Access::Write); // 先確認 pHandle 可寫，失敗時不留下任何副作用
            object->second.set_signal(false);
        }
        if(disable){
            if(!asynchronous){
                // 同步：建立程序內的手動重設事件，呼叫執行緒經 kernel32 WaitForSingleObject 等到 RestoreMediaSense 觸發後關閉。
                // 續行完成後原 API 會重新進入一次取回結果，重播時不再登錄請求。
                std::uint64_t wait_event=0;
                if(!service_callback::completed(this,threads_.current,service.symbol,state)){
                    if(media_sense_requests_.size()>=UINT32_MAX)return finish(8);
                    if(arg(0))memory.store(GuestAddress{arg(0)},bits,0); // 先寫 pHandle：不可寫時尚未建立事件或登錄請求
                    wait_event=nested_service(state,memory,"kernel32.dll","CreateEventW",{0,1,0,0});if(!wait_event)return finish(8);
                    media_sense_requests_.push_back({0,wait_event});
                }
                return nested_continuation(state,memory,service.symbol,[this,service,wait_event](GuestState& s,GuestMemory& m)->service_callback::Task<std::optional<std::uint32_t>>{
                    const WindowsCall call(s,m,service);
                    (void)co_await service_callback::call(resolve("kernel32.dll","WaitForSingleObject").value,{wait_event,0xffffffffU});
                    (void)nested_service(s,m,"kernel32.dll","CloseHandle",{wait_event});
                    call.return_to(s,0);co_return std::optional<std::uint32_t>{};
                });
            }
            if(media_sense_requests_.size()>=UINT32_MAX)return finish(8);
            memory.store(GuestAddress{overlapped},bits,0x103);memory.store(GuestAddress{overlapped+unit},bits,0); // Internal＝STATUS_PENDING、InternalHigh＝0
            media_sense_requests_.push_back({overlapped,event});memory.store(GuestAddress{arg(0)},bits,0);
            return finish(997); // ERROR_IO_PENDING：等 RestoreMediaSense 完成
        }
        if(media_sense_requests_.empty())return finish(87);
        if(arg(1))memory.check(GuestAddress{arg(1)},4,Access::Write); // 先確認 pdwEnableCount 可寫，再完成請求
        const auto request=media_sense_requests_.front();media_sense_requests_.erase(media_sense_requests_.begin());
        if(request.overlapped){
            // 完成先前的非同步停用：Internal＝STATUS_SUCCESS、InternalHigh＝0，再觸發其 hEvent。
            try{memory.store(GuestAddress{request.overlapped},bits,0);memory.store(GuestAddress{request.overlapped+unit},bits,0);}catch(const MemoryFault&){}
        }
        (void)nested_service(state,memory,"kernel32.dll","SetEvent",{request.event}); // 同步者由等待中的執行緒自行關閉事件
        if(arg(1))memory.store(GuestAddress{arg(1)},32,media_sense_requests_.size());
        if(!asynchronous)return finish(0);
        memory.store(GuestAddress{overlapped},bits,0);memory.store(GuestAddress{overlapped+unit},bits,0);
        (void)nested_service(state,memory,"kernel32.dll","SetEvent",{event});return finish(997); // ERROR_IO_PENDING
    }
    if(name=="GetSessionCompartmentId"){arg.return_to(state,1);return std::nullopt;}
    if(name=="SetSessionCompartmentId")return finish(d(1)==1U?0U:87U);
    if(name=="GetTeredoPort"){if(!arg(0))return finish(87);memory.check(GuestAddress{arg(0)},2,Access::Write);return finish(21);} // ERROR_NOT_READY
    if(name=="NotifyTeredoPortChange"){
        // (Callback, CallerContext, InitialNotification, NotificationHandle*)
        if(!arg(0) || !arg(3))return finish(87);
        memory.check(GuestAddress{arg(3)},unit,Access::Write);memory.check(GuestAddress{arg(0)},1,Access::Execute);
        if(mib_notifications_.size()>=256)return finish(8);
        MibNotification n;n.kind=4;n.callback=arg(0);n.context=arg(1);
        if((arg(2)&0xff)!=0)n.pending.push_back({3,{}}); // Port 0、MibInitialNotification
        const auto handle=next_mib_notification_++;mib_notifications_.emplace(handle,std::move(n));
        memory.store(GuestAddress{arg(3)},bits,handle);return finish(0);
    }
    if(name=="NhpAllocateAndGetInterfaceInfoFromStack"){
        // (IP_INTERFACE_NAME_INFO** ppTable, PDWORD pdwCount, BOOL bOrder, HANDLE hHeap, DWORD dwFlags)
        if(!arg(0) || !arg(1) || !arg(3))return finish(87);
        memory.check(GuestAddress{arg(0)},unit,Access::Write);memory.check(GuestAddress{arg(1)},4,Access::Write);
        memory.store(GuestAddress{arg(0)},bits,0);memory.store(GuestAddress{arg(1)},32,0);
        auto* c=config();if(!c)return finish(232);
        std::vector<const NetworkInterface*> items;for(const auto& item:c->interfaces)items.push_back(&item);
        if(d(2))std::stable_sort(items.begin(),items.end(),[](const auto* a,const auto* b){return a->index<b->index;});
        if(items.empty())return finish(0);
        std::vector<std::uint8_t> table(items.size()*44);
        for(std::size_t i=0;i<items.size();++i){
            const auto& item=*items[i];auto* row=table.data()+i*44;
            const auto put=[&](unsigned at,std::uint32_t value){for(unsigned b=0;b<4;++b)row[at+b]=static_cast<std::uint8_t>(value>>(8*b));};
            put(0,item.index);put(4,item.type);row[8]=1; // IF_CONNECTION_DEDICATED
            row[9]=static_cast<std::uint8_t>(item.type==24?1:item.type==131?3:2); // IF_ACCESS_LOOPBACK／POINT_TO_POINT／BROADCAST
            const auto guid=interface_guid(item);std::copy(guid.begin(),guid.end(),row+12);std::copy(guid.begin(),guid.end(),row+28);
        }
        const auto block=allocate_heap(memory,table.size(),arg(3));if(!block)return finish(8);
        memory.write(GuestAddress{block},table);
        memory.store(GuestAddress{arg(0)},bits,block);memory.store(GuestAddress{arg(1)},32,static_cast<std::uint32_t>(items.size()));return finish(0);
    }
    // GetNetworkInformation／SetNetworkInformation：目前連線網路（依介面順序）→ 預設名稱。
    if(!arg(0))return finish(87);
    std::array<std::uint8_t,16> wanted{};memory.read(GuestAddress{arg(0)},wanted);
    auto* c=config();if(!c)return finish(232);
    std::vector<std::array<std::uint8_t,16>> networks;
    for(const auto& item:c->interfaces){const auto guid=network_guid(item);if(guid!=std::array<std::uint8_t,16>{} && std::find(networks.begin(),networks.end(),guid)==networks.end())networks.push_back(guid);}
    const auto position=std::find(networks.begin(),networks.end(),wanted);
    if(wanted==std::array<std::uint8_t,16>{} || position==networks.end())return finish(1168);
    const auto profile=u"SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion\\NetworkList\\Profiles\\"+guid_text(wanted);
    GuestScratch scratch(*this,memory,state);std::uint32_t error=0;
    if(name=="SetNetworkInformation"){
        // (NetworkGuid, CompartmentId, NetworkName)
        if(d(1)!=1U && d(1)!=0U)return finish(87);
        if(!arg(2))return finish(87);
        const auto text=read_utf16(memory,GuestAddress{arg(2)},257);if(text.empty() || text.size()>256)return finish(87);
        if(!admin())return finish(5);
        const auto key=open_key(scratch,profile,true,0x20006U,error);if(!key)return finish(error); // KEY_SET_VALUE｜KEY_CREATE_SUB_KEY
        const auto value=scratch.text(u"ProfileName");const auto data=scratch.text(text);
        const auto status=value && data?static_cast<std::uint32_t>(nested_service(state,memory,"advapi32.dll","RegSetValueExW",{key,value,0,1,data,(text.size()+1)*2})):8U;
        close_key(key);return finish(status);
    }
    // (NetworkGuid, CompartmentId*, SiteId*, NetworkName, Length 字元數)
    const auto index=static_cast<std::size_t>(position-networks.begin());
    std::u16string network_name=index?u"Network "+utf8_to_utf16(std::to_string(index+1)):std::u16string(u"Network");
    if(const auto key=open_key(scratch,profile,false,0x20019U,error)){
        const auto value=scratch.text(u"ProfileName"),data=scratch.allocate(2*257),size=scratch.allocate(4),type=scratch.allocate(4);
        if(value && data && size && type){
            memory.store(GuestAddress{size},32,2*257);
            if(!nested_service(state,memory,"advapi32.dll","RegQueryValueExW",{key,value,0,type,data,size}) && memory.load(GuestAddress{type},32)==1){
                auto stored=read_utf16(memory,GuestAddress{data},256);if(!stored.empty())network_name=std::move(stored);}
        }
        close_key(key);
    }
    if(arg(1)){memory.check(GuestAddress{arg(1)},4,Access::Write);memory.store(GuestAddress{arg(1)},32,1);}
    if(arg(2)){memory.check(GuestAddress{arg(2)},4,Access::Write);memory.store(GuestAddress{arg(2)},32,1);} // 預設的站台範圍區域 1
    if(arg(3)){
        if(d(4)<network_name.size()+1)return finish(122);
        memory.write(GuestAddress{arg(3)},utf16_bytes(network_name));
    }
    return finish(0);
}
