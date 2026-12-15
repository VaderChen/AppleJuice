// netapi32／wkscli 的網域加入與電腦名稱管理（lmjoin.h）、工作站使用者設定（NetWkstaUserSetInfo）、Netlogon 控制與樹系信任資訊
// （lmaccess.h、dsgetdc.h）。在 invoke_netapi 的本機伺服器檢查之後展開（NetWkstaUserSetInfo 第一個引數是保留參數，
// DsMergeForestTrustInformationW 第一個引數是網域名稱，兩者不做伺服器檢查）。
// - 工作群組／主要網域與 LSA 共用 HKLM\SECURITY\Policy（primary_domain_policy.hpp）：NetJoinDomain 加入工作群組改寫名稱，
//   NetGetJoinInformation、DsRoleGetPrimaryDomainInformation、NetWkstaGetInfo 讀回。LsaSetInformationPolicy 寫入網域 SID 時視為網域成員。
// - 虛擬電腦沒有可連線的網域控制站：需要網域控制站的作業（加入網域、查詢可加入的 OU、刪除或更名網域中的電腦帳戶）回 ERROR_NO_SUCH_DOMAIN，
//   與 DsGetDcName 一致；Netlogon 服務沒有執行，它的 RPC（I_NetLogonControl*、DsGetForestTrustInformationW）回 RPC_S_UNKNOWN_IF，
//   與工作群組電腦上的 nltest 相同。
// - 電腦名稱：新名稱寫入 Tcpip\Parameters 的 NV Hostname／NV Domain 與 ComputerName\ComputerName，與 SetComputerNameEx 相同在重新開機後生效；
//   替代 DNS 名稱存於 Tcpip\Parameters 的 AlternateComputerNames（REG_MULTI_SZ）。都經 RegSetKeyValueW／RegGetValueW，沿用登錄 ACL。
//   需要系統管理員的入口先核對已提升的 Administrators 權杖（token_elevation.hpp），否則回 ERROR_ACCESS_DENIED。
// - 寫入主機名稱的入口與 SetComputerNameEx、I_NetNameValidate 共用名稱規則（computer_name_rules.hpp）：DNS 主機名稱與 SetComputerNameEx(ComputerNamePhysicalDnsHostname)
//   相同判定，完整 DNS 名稱各標籤同一規則；由主機名稱轉出的 NetBIOS 名稱也須符合 SetComputerName 的規則。NetValidateName(NetSetupDnsMachine) 與
//   替代名稱入口則以 DnsValidateName_W 判定，保留 DNS_ERROR_NON_RFC_NAME／INVALID_NAME_CHAR／NUMERIC_NAME 等回傳碼（替代名稱不轉成主機名稱，接受非 RFC 名稱）。
// - 主要網域改變後與 LsaSetInformationPolicy 相同，設定 LsaRegisterPolicyChangeNotification(PolicyNotifyDnsDomainInformation) 登記的事件。
{
    constexpr std::uint32_t setup_already_joined=2691,setup_not_joined=2692,invalid_workgroup=2695,invalid_computername=1210,bad_name=123,
        duplicate_name=52,name_not_found=1168,invalid_flags=1004,unknown_interface=1717,non_rfc_name=9556;
    // DnsValidateName_W（DnsNameHostnameFull 2、DnsNameHostnameLabel 3）讀取客體字串；字串過長的 std::invalid_argument 由 invoke_netapi 轉成 ERROR_INVALID_PARAMETER。
    const auto dns_status=[&](std::uint64_t name_at,std::uint32_t format){return static_cast<std::uint32_t>(nested_service(state,memory,"dnsapi.dll","DnsValidateName_W",{name_at,format}));};
    const auto administrator=[&]{return elevated_administrator(runtime_.token_objects.at(effective_token_id()));};
    const auto domain_state=[&](primary_domain::Info& info){return primary_domain::read(runtime_.registry,registry_file_,&registry_store_cache_,info);};
    const auto persistent_write_allowed=[&]{if(!registry_file_.empty() && !runtime_.network.external_io)throw HostCallFault("比較模式不允許持久登錄檔 I/O");};
    // 與 windows_lsa.inc 的 notify_policy(4) 相同的通知契約。
    const auto notify_domain_change=[&](std::uint32_t error){
        if(!error)for(const auto& [kind,event]:lsa_notifications_)if(kind==4)(void)nested_service(state,memory,"kernel32.dll","SetEvent",{event});
        return error;};
    const auto domain_name_valid=[&](const std::u16string& text){return computer_name::netbios_domain(text) || computer_name::dns(text,true);};
    const auto dns_trimmed=[&](std::u16string text){if(!text.empty() && text.back()==u'.')text.pop_back();return text;};
    const std::u16string tcpip=u"SYSTEM\\CurrentControlSet\\Services\\Tcpip\\Parameters",computer_key=u"SYSTEM\\CurrentControlSet\\Control\\ComputerName\\ComputerName";
    // DNS 主機名稱（第一個標籤）：NV Hostname 與由它轉成大寫、最多 15 字元的 NetBIOS 名稱（與 SetComputerNameEx(ComputerNamePhysicalDnsHostname) 相同）。
    const auto set_hostname=[&](GuestScratch& scratch,const std::u16string& host)->std::uint32_t{
        auto converted=host.substr(0,15);for(auto& c:converted)c=static_cast<char16_t>(u_toupper(c));
        if(!computer_name::dns(host,false) || !computer_name::netbios(converted))return invalid_computername;
        if(const auto error=write_machine_value(scratch,tcpip,u"NV Hostname",1,host))return error;
        return write_machine_value(scratch,computer_key,u"ComputerName",1,converted);};
    if(name=="NetValidateName"){
        // (lpServer, lpName, lpAccount, lpPassword, NameType)：NetSetupMachine 1、NetSetupWorkgroup 2、NetSetupDomain 3、NetSetupNonExistentDomain 4、
        // NetSetupDnsMachine 5。沒有 NetBIOS 名稱服務可檢查重複名稱；既有網域一律找不到網域控制站。
        const auto type=u32(4);if(!arg(1) || type<1 || type>5)return finish(invalid_parameter);
        const auto text=wide_text(arg(1));
        switch(type){
        case 1:return finish(computer_name::netbios(text)?nerr_success:invalid_computername);
        case 2:return finish(computer_name::netbios_domain(text)?nerr_success:invalid_workgroup);
        case 5:{const auto status=dns_status(arg(1),3);return finish(status==bad_name?invalid_computername:status);}
        default:if(!domain_name_valid(text))return finish(bad_name);return finish(type==3?no_such_domain:nerr_success);
        }
    }
    if(name=="NetJoinDomain"){
        // (lpServer, lpDomain, lpAccountOU, lpAccount, lpPassword, fJoinOptions)：NETSETUP_JOIN_DOMAIN（1）加入網域，否則 lpDomain 為工作群組名稱。
        // lpDomain 可為「網域\網域控制站」。網域成員要先 NetUnjoinDomain 才能改加入工作群組；NETSETUP_DOMAIN_JOIN_IF_JOINED（0x20）允許直接改加入其他網域。
        if(!arg(1))return finish(invalid_parameter);
        const auto target=wide_text(arg(1));const bool join_domain=(u32(5)&1U)!=0;
        if(!administrator())return finish(access_denied);
        primary_domain::Info current;if(const auto error=domain_state(current))return finish(error);
        if(current.member() && !(join_domain && (u32(5)&0x20U)))return finish(setup_already_joined);
        if(join_domain)return finish(domain_name_valid(target.substr(0,target.find(u'\\')))?no_such_domain:bad_name);
        if(!computer_name::netbios_domain(target))return finish(invalid_workgroup);
        persistent_write_allowed();return finish(notify_domain_change(primary_domain::set_workgroup(runtime_.registry,registry_file_,&registry_store_cache_,target)));
    }
    if(name=="NetUnjoinDomain"){
        // (lpServer, lpAccount, lpPassword, fUnjoinOptions)：NETSETUP_ACCT_DELETE（4）要停用網域中的電腦帳戶；離開網域後回到工作群組 WORKGROUP。
        if(!administrator())return finish(access_denied);
        primary_domain::Info current;if(const auto error=domain_state(current))return finish(error);
        if(!current.member())return finish(setup_not_joined);
        if(u32(3)&4U)return finish(no_such_domain);
        persistent_write_allowed();return finish(notify_domain_change(primary_domain::set_workgroup(runtime_.registry,registry_file_,&registry_store_cache_,u"WORKGROUP")));
    }
    if(name=="NetRenameMachineInDomain"){
        // (lpServer, lpNewMachineName, lpAccount, lpPassword, fRenameOptions)：只適用網域成員；NETSETUP_ACCT_CREATE（2）要更名網域中的電腦帳戶。
        // 新名稱為 DNS 主機名稱，NULL 表示本機名稱不變。
        if(!administrator())return finish(access_denied);
        primary_domain::Info current;if(const auto error=domain_state(current))return finish(error);
        if(!current.member())return finish(setup_not_joined);
        if(u32(4)&2U)return finish(no_such_domain);
        if(!arg(1))return finish(nerr_success);
        GuestScratch scratch(*this,memory,state);return finish(set_hostname(scratch,dns_trimmed(wide_text(arg(1)))));
    }
    if(name=="NetGetJoinableOUs"){
        // (lpServer, lpDomain, lpAccount, lpPassword, OUCount, OUs)：要向網域的網域控制站查詢。
        if(!arg(1) || !arg(4) || !arg(5))return finish(invalid_parameter);
        memory.check(GuestAddress{arg(4)},4,Access::Write);memory.check(GuestAddress{arg(5)},unit,Access::Write);
        memory.store(GuestAddress{arg(4)},32,0);memory.store(GuestAddress{arg(5)},width,0);
        return finish(domain_name_valid(wide_text(arg(1)))?no_such_domain:bad_name);
    }
    if(name=="NetAddAlternateComputerName" || name=="NetRemoveAlternateComputerName" || name=="NetSetPrimaryComputerName"){
        // (Server, Name, DomainAccount, DomainAccountPassword, Reserved)：Name 為完整 DNS 名稱，Reserved 必須為 0。目前的主要名稱為作用中的
        // DNS 完整名稱（GetComputerNameEx(ComputerNameDnsFullyQualified)）；替代名稱不分大小寫比較，結尾的點不保存。沒有網域控制站，不更新網域中的電腦物件。
        if(!arg(1) || u32(4))return finish(invalid_parameter);
        const auto requested=dns_trimmed(wide_text(arg(1)));const auto key=folded(requested);
        // 主要名稱會成為主機名稱與 NetBIOS 名稱，套用共用規則；替代名稱只存在清單中，與 DnsValidateName_W(DnsNameHostnameFull) 相同接受非 RFC 名稱。
        const auto format_ok=[&]{if(name=="NetSetPrimaryComputerName")return computer_name::dns(requested,true);
            const auto status=dns_status(arg(1),2);return !status || status==non_rfc_name;};
        if(name!="NetRemoveAlternateComputerName" && !format_ok())return finish(bad_name);
        if(!administrator())return finish(access_denied);
        GuestScratch scratch(*this,memory,state);std::vector<std::u16string> names;
        if(const auto error=read_machine_list(scratch,tcpip,u"AlternateComputerNames",names))return finish(error);
        const auto found=std::find_if(names.begin(),names.end(),[&](const auto& item){return folded(item)==key;});
        if(name=="NetAddAlternateComputerName"){
            if(key==folded(std::u16string(guest_computer_name)) || found!=names.end())return finish(duplicate_name);
            names.push_back(requested);return finish(write_machine_list(scratch,tcpip,u"AlternateComputerNames",names));
        }
        if(name=="NetRemoveAlternateComputerName"){
            // 清單中已有的名稱一律可移除；不在清單中時才依格式區分 ERROR_INVALID_NAME 與 ERROR_NOT_FOUND。
            if(found==names.end())return finish(format_ok()?name_not_found:bad_name);
            names.erase(found);return finish(write_machine_list(scratch,tcpip,u"AlternateComputerNames",names));
        }
        // NetSetPrimaryComputerName：第一個標籤成為下次開機的主機名稱（同時更新 NetBIOS 名稱），其餘成為主要 DNS 尾碼（沒有時清空）；
        // 新的主要名稱若在替代名稱清單中就移出。
        const auto dot=requested.find(u'.');
        if(const auto error=set_hostname(scratch,requested.substr(0,dot)))return finish(error);
        if(const auto error=write_machine_value(scratch,tcpip,u"NV Domain",1,dot==requested.npos?std::u16string{}:requested.substr(dot+1)))return finish(error);
        if(found!=names.end()){names.erase(found);if(const auto error=write_machine_list(scratch,tcpip,u"AlternateComputerNames",names))return finish(error);}
        return finish(nerr_success);
    }
    if(name=="NetEnumerateComputerNames"){
        // (Server, NameType, Reserved, EntryCount, ComputerNames)：NetPrimaryComputerName 0、NetAlternateComputerNames 1、NetAllComputerNames 2；
        // 輸出為 LPWSTR 陣列，字串接在陣列之後，整塊以 NetApiBufferFree 釋放；沒有名稱時為 NULL。
        const auto type=u32(1);if(type>2 || u32(2) || !arg(3) || !arg(4))return finish(invalid_parameter);
        memory.check(GuestAddress{arg(3)},4,Access::Write);memory.check(GuestAddress{arg(4)},unit,Access::Write);
        memory.store(GuestAddress{arg(3)},32,0);memory.store(GuestAddress{arg(4)},width,0);
        std::vector<Record> records;if(type!=1)records.push_back(Record{std::u16string(guest_computer_name)});
        if(type!=0){
            GuestScratch scratch(*this,memory,state);std::vector<std::u16string> names;
            if(const auto error=read_machine_list(scratch,tcpip,u"AlternateComputerNames",names))return finish(error);
            for(auto& item:names)records.push_back(Record{std::move(item)});
        }
        if(records.empty())return finish(nerr_success);
        memory.store(GuestAddress{arg(4)},width,build(records));memory.store(GuestAddress{arg(3)},32,static_cast<std::uint32_t>(records.size()));
        return finish(nerr_success);
    }
    if(name=="NetWkstaUserSetInfo"){
        // (reserved, level, buf, parm_err)：只能設定其他網域（WKSTA_USER_INFO_1 的 wkui1_oth_domains 或 WKSTA_USER_INFO_1101），內容為以空白分隔的
        // NetBIOS 網域名稱；存於 LanmanWorkstation\Parameters 的 OtherDomains（REG_MULTI_SZ），NetWkstaUserGetInfo 讀回。名稱無效時 parm_err 為
        // WKSTA_OTH_DOMAINS_PARMNUM（101）。寫入 HKLM 沿用登錄 ACL。
        if(arg(0))return finish(invalid_parameter);
        const auto level=u32(1);if(level!=1 && level!=1101)return finish(invalid_level);if(!arg(2))return finish(invalid_parameter);
        // 成員為 NULL 表示不變更（空字串才是清空）。
        const auto domains_at=memory.load(GuestAddress{level==1?arg(2)+2*unit:arg(2)},width);if(!domains_at)return finish(nerr_success);
        const auto text=wide_text(domains_at);
        std::vector<std::u16string> domains;
        for(std::size_t at=0;at<text.size();){
            if(text[at]==u' '){++at;continue;}
            auto end=text.find(u' ',at);if(end==text.npos)end=text.size();
            const auto item=text.substr(at,end-at);at=end;
            if(!computer_name::netbios_domain(item)){
                if(arg(3)){memory.check(GuestAddress{arg(3)},4,Access::Write);memory.store(GuestAddress{arg(3)},32,101);}
                return finish(invalid_parameter);
            }
            if(std::none_of(domains.begin(),domains.end(),[&](const auto& known){return folded(known)==folded(item);}))domains.push_back(item);
        }
        GuestScratch scratch(*this,memory,state);return finish(write_machine_list(scratch,workstation_parameters,u"OtherDomains",domains));
    }
    if(name=="I_NetLogonControl" || name=="I_NetLogonControl2"){
        // (ServerName, FunctionCode, QueryLevel, [Data,] Buffer)：Netlogon 服務沒有執行。
        const auto out=arg(name=="I_NetLogonControl2"?4:3);if(!out)return finish(invalid_parameter);
        memory.check(GuestAddress{out},unit,Access::Write);memory.store(GuestAddress{out},width,0);return finish(unknown_interface);
    }
    if(name=="DsGetForestTrustInformationW"){
        // (ServerName, TrustedDomainName, Flags, ForestTrustInfo)：DS_GFTI_UPDATE_TDO（1）是唯一旗標；由網域控制站的 Netlogon 提供。
        if(u32(2)&~1U)return finish(invalid_flags);if(!arg(3))return finish(invalid_parameter);
        memory.check(GuestAddress{arg(3)},unit,Access::Write);memory.store(GuestAddress{arg(3)},width,0);return finish(unknown_interface);
    }
    if(name=="DsMergeForestTrustInformationW"){
        // (DomainName, NewForestTrustInfo, OldForestTrustInfo, MergedForestTrustInfo)：純運算。LSA_FOREST_TRUST_INFORMATION {RecordCount, Entries}、
        // LSA_FOREST_TRUST_RECORD {Flags, ForestTrustType, Time, union}（x64 56 位元組、x86 40 位元組，union 自 +16）。合併規則：
        // - New 各記錄的 Flags 與 Time 一律忽略（文件規定）。New 的最上層名稱（TLN，型別 0）已在 Old 中就沿用 Old 的旗標與時間（保留系統管理員停用與
        //   衝突狀態），否則標成 LSA_TLN_DISABLED_NEW；Old 為 NULL 或沒有記錄時是第一次建立，旗標為 0。重複或空白的 TLN 只保留第一筆。
        // - TLN 排除（型別 1）取自 Old 與 New（Old 優先），只保留位於某個合併後 TLN 之下（子網域）者，重複者只保留一筆。
        // - 網域資訊（型別 2）依 SID 對應，沿用 Old 的停用旗標與時間；其他型別（二進位資料）照 New 複製，旗標與時間為 0。
        // 名稱不分大小寫比較、忽略結尾的點。輸出整塊以 NetApiBufferFree 釋放。
        if(!arg(0) || !arg(1) || !arg(3))return finish(invalid_parameter);
        memory.check(GuestAddress{arg(3)},unit,Access::Write);memory.store(GuestAddress{arg(3)},width,0);
        if(wide_text(arg(0)).empty())return finish(invalid_parameter);
        struct Invalid {};
        struct TrustRecord {std::uint32_t flags{},type{};std::uint64_t time{};std::u16string name,dns,netbios;std::vector<std::uint8_t> data;}; // data：SID 或二進位資料
        const unsigned string_size=x86_?8U:16U,trust_record_size=x86_?40U:56U;
        const auto read_string=[&](std::uint64_t at)->std::u16string{ // LSA_UNICODE_STRING {Length, MaximumLength, Buffer}
            const auto length=static_cast<std::uint32_t>(memory.load(GuestAddress{at},16));const auto buffer=memory.load(GuestAddress{at+unit},width);
            if(length%2 || length>0xfffcU || (length && !buffer))throw Invalid{};return length?read_utf16_counted(memory,GuestAddress{buffer},length/2):std::u16string{};}; // MaximumLength 要能容納結尾 NUL
        const auto read_bytes=[&](std::uint64_t at,std::size_t size){std::vector<std::uint8_t> bytes(size);if(size)memory.read(GuestAddress{at},bytes);return bytes;};
        const auto read_sid=[&](std::uint64_t at){
            if(!at)throw Invalid{};const auto revision=memory.load(GuestAddress{at},8),count=memory.load(GuestAddress{at+1},8);
            if(revision!=1 || count>15)throw Invalid{};return read_bytes(at,8+4*static_cast<std::size_t>(count));};
        const auto load_info=[&](std::uint64_t info){
            const auto count=static_cast<std::uint32_t>(memory.load(GuestAddress{info},32));const auto entries=memory.load(GuestAddress{info+unit},width);
            if(count>4000 || (count && !entries))throw Invalid{}; // MAX_RECORDS_IN_FOREST_TRUST_INFO
            std::vector<TrustRecord> records;
            for(std::uint32_t i=0;i<count;++i){
                const auto at=memory.load(GuestAddress{entries+std::uint64_t{i}*unit},width);if(!at)throw Invalid{};
                TrustRecord record;record.flags=static_cast<std::uint32_t>(memory.load(GuestAddress{at},32));record.type=static_cast<std::uint32_t>(memory.load(GuestAddress{at+4},32));
                record.time=memory.load(GuestAddress{at+8},64);const auto data=at+16;
                if(record.type<=1)record.name=read_string(data);
                else if(record.type==2){record.data=read_sid(memory.load(GuestAddress{data},width));record.dns=read_string(data+unit);record.netbios=read_string(data+unit+string_size);}
                else{
                    const auto length=static_cast<std::uint32_t>(memory.load(GuestAddress{data},32));const auto buffer=memory.load(GuestAddress{data+unit},width);
                    if(length>128*1024 || (length && !buffer))throw Invalid{}; // MAX_FOREST_TRUST_BINARY_DATA_SIZE
                    record.data=read_bytes(buffer,length);
                }
                records.push_back(std::move(record));
            }
            return records;};
        std::vector<TrustRecord> fresh,previous;
        try{fresh=load_info(arg(1));if(arg(2))previous=load_info(arg(2));}catch(const Invalid&){return finish(invalid_parameter);}
        const auto fold=[](std::u16string text){for(auto& c:text)c=static_cast<char16_t>(u_tolower(c));if(!text.empty() && text.back()==u'.')text.pop_back();return text;};
        const auto subordinate=[](const std::u16string& child,const std::u16string& parent){
            return child.size()>parent.size() && child.ends_with(parent) && child[child.size()-parent.size()-1]==u'.';};
        std::vector<TrustRecord> merged;std::vector<std::u16string> top_levels,exclusions;
        // 文件規定 New 各記錄的 Flags 與 Time 被忽略：取自 New 的記錄先清為 0，只有在 Old 找到對應記錄時沿用 Old 的值。
        const auto fresh_record=[](TrustRecord record){record.flags=0;record.time=0;return record;};
        for(const auto& record:fresh){
            if(record.type!=0)continue;const auto key=fold(record.name);
            if(key.empty() || std::find(top_levels.begin(),top_levels.end(),key)!=top_levels.end())continue;
            top_levels.push_back(key);auto item=fresh_record(record);
            const auto old=std::find_if(previous.begin(),previous.end(),[&](const auto& candidate){return candidate.type==0 && fold(candidate.name)==key;});
            if(old!=previous.end()){item.flags=old->flags;item.time=old->time;}
            else if(!previous.empty())item.flags=1U; // LSA_TLN_DISABLED_NEW
            merged.push_back(std::move(item));
        }
        const auto keep_exclusion=[&](const TrustRecord& record){
            const auto key=fold(record.name);
            if(key.empty() || std::find(exclusions.begin(),exclusions.end(),key)!=exclusions.end())return;
            if(std::none_of(top_levels.begin(),top_levels.end(),[&](const auto& top){return subordinate(key,top);}))return;
            exclusions.push_back(key);merged.push_back(record);};
        // Old 的排除記錄先收（同名時保留 Old 的旗標與時間），New 新增的排除記錄旗標與時間為 0。
        for(const auto& record:previous)if(record.type==1)keep_exclusion(record);
        for(const auto& record:fresh)if(record.type==1)keep_exclusion(fresh_record(record));
        for(const auto& record:fresh){
            if(record.type!=2)continue;auto item=fresh_record(record);
            const auto old=std::find_if(previous.begin(),previous.end(),[&](const auto& candidate){return candidate.type==2 && candidate.data==record.data;});
            if(old!=previous.end()){item.flags=old->flags;item.time=old->time;}
            merged.push_back(std::move(item));
        }
        for(const auto& record:fresh)if(record.type>2)merged.push_back(fresh_record(record));
        // 一整塊：標頭、記錄指標陣列、記錄（8 位元組對齊），之後是字串、SID 與二進位資料；指標在配置後依位移改寫。
        std::vector<std::uint8_t> block(2*unit);std::vector<std::pair<std::size_t,std::size_t>> fixups;
        const auto put=[&](std::size_t at,std::uint64_t value,unsigned bytes){for(unsigned i=0;i<bytes;++i)block[at+i]=static_cast<std::uint8_t>(value>>(i*8));};
        const auto align=[&](std::size_t to){block.resize((block.size()+to-1)/to*to);};
        const auto append=[&](std::size_t field,const std::vector<std::uint8_t>& bytes,std::size_t alignment){
            if(bytes.empty())return;align(alignment);fixups.emplace_back(field,block.size());block.insert(block.end(),bytes.begin(),bytes.end());};
        const auto string_field=[&](std::size_t at,const std::u16string& text){put(at,text.size()*2,2);put(at+2,text.size()*2+2,2);append(at+unit,utf16_bytes(text),2);};
        put(0,merged.size(),4);
        const auto array=block.size();block.resize(array+merged.size()*unit);if(!merged.empty())fixups.emplace_back(unit,array);
        align(8);const auto records_at=block.size();block.resize(records_at+merged.size()*trust_record_size);
        for(std::size_t i=0;i<merged.size();++i){
            const auto at=records_at+i*trust_record_size;const auto& record=merged[i];fixups.emplace_back(array+i*unit,at);
            put(at,record.flags,4);put(at+4,record.type,4);put(at+8,record.time,8);const auto data=at+16;
            if(record.type<=1)string_field(data,record.name);
            else if(record.type==2){append(data,record.data,4);string_field(data+unit,record.dns);string_field(data+unit+string_size,record.netbios);}
            else{put(data,record.data.size(),4);append(data+unit,record.data,1);}
        }
        const auto address=allocate_heap(memory,block.size());if(!address)return finish(8);
        for(const auto& [field,target]:fixups)put(field,address+target,unit);
        memory.write(GuestAddress{address},block);memory.store(GuestAddress{arg(3)},width,address);return finish(nerr_success);
    }
}
