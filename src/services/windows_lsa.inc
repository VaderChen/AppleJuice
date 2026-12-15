// advapi32 LSA 原則（由 windows_security.cpp 的安全性服務引入，位於 symbol 以 "Lsa" 開頭的分支）：函式回傳 NTSTATUS，不寫 LastError。
// 原則 handle 依存取權開啟：任何使用者都可取得 POLICY_VIEW_LOCAL_INFORMATION、POLICY_LOOKUP_NAMES 與讀取控制，系統管理員權杖才有 POLICY_ALL_ACCESS；
// 泛用權限依 LSA 原則的對應表展開，MAXIMUM_ALLOWED 取得可用的全部權限。查詢結果以程序堆積配置，一次 LsaFreeMemory 釋放整份輸出。
// 帳戶權限存於沙箱登錄（見 with_rights）。帳戶與 SID 互查共用 LookupAccountName／LookupAccountSid 的帳戶表；網域 SID 為帳戶 SID 去掉最後一個子授權。本機不屬於任何網域（工作群組 WORKGROUP），沒有信任網域。
{
    constexpr std::uint32_t status_success=0,status_some_not_mapped=0x107,status_none_mapped=0xc0000073U,status_access_denied=0xc0000022U,status_invalid_handle=0xc0000008U,
        status_invalid_parameter=0xc000000dU,status_no_memory=0xc0000017U,status_no_such_privilege=0xc0000060U,status_no_more_entries=0x8000001aU,status_invalid_info_class=0xc0000003U,
        status_not_implemented=0xc0000002U,status_unsuccessful=0xc0000001U,status_not_supported=0xc00000bbU;
    constexpr std::uint32_t view_local=0x1,view_audit=0x2,lookup_names=0x800,create_account=0x10,all_access=0xf0fff,read_control=0x20000;
    const unsigned unit=x86_?4U:8U;const auto bits=static_cast<std::uint8_t>(unit*8);const unsigned string_size=x86_?8U:16U;
    initialize_tokens();
    const auto& primary=runtime_.token_objects.at(1).user.sid;
    // 輸出區塊：結構、字串與 SID 依序放在同一塊堆積記憶體，指標於配置後換成絕對位址。
    struct Block {std::vector<std::uint8_t> bytes;std::vector<std::pair<std::size_t,std::size_t>> pointers;
        std::size_t reserve(std::size_t size,std::size_t align){bytes.resize((bytes.size()+align-1)/align*align);const auto at=bytes.size();bytes.resize(at+size);return at;}
        void set(std::size_t at,std::uint64_t value,unsigned size){for(unsigned i=0;i<size;++i)bytes[at+i]=static_cast<std::uint8_t>(value>>(8*i));}};
    const auto data=[&](Block& block,std::span<const std::uint8_t> value){const auto at=block.reserve(value.size(),4);std::copy(value.begin(),value.end(),block.bytes.begin()+static_cast<std::ptrdiff_t>(at));return at;};
    const auto string=[&](Block& block,std::size_t at,std::u16string_view text){
        if(text.empty())return;const auto bytes=utf16_bytes(std::u16string(text));
        block.set(at,text.size()*2,2);block.set(at+2,bytes.size(),2);block.pointers.push_back({at+(x86_?4U:8U),data(block,bytes)});};
    const auto sid_pointer=[&](Block& block,std::size_t at,std::span<const std::uint8_t> sid){if(!sid.empty())block.pointers.push_back({at,data(block,sid)});};
    const auto commit=[&](Block& block)->std::uint64_t{
        if(block.bytes.empty())block.bytes.resize(unit);const auto base=allocate_heap(memory,block.bytes.size());if(!base)throw std::bad_alloc{};
        for(const auto& [at,target]:block.pointers)block.set(at,base+target,unit);memory.write(GuestAddress{base},block.bytes);return base;};
    const auto store_pointer=[&](std::uint64_t address,std::uint64_t value){memory.store(GuestAddress{address},bits,value);};
    const auto read_string=[&](std::uint64_t address){
        const auto length=memory.load(GuestAddress{address},16),capacity=memory.load(GuestAddress{address+2},16),buffer=memory.load(GuestAddress{address+(x86_?4U:8U)},bits);
        if((length&1) || length>capacity || (length && !buffer))throw SecurityDescriptorError{87};return read_utf16_counted(memory,GuestAddress{buffer},static_cast<std::size_t>(length/2));};
    const auto policy=[&](std::uint64_t handle,std::uint32_t required)->std::optional<std::uint32_t>{
        const auto found=lsa_policies_.find(handle);if(found==lsa_policies_.end())return status_invalid_handle;if((found->second&required)!=required)return status_access_denied;return std::nullopt;};
    // 參照網域清單：LSA_REFERENCED_DOMAIN_LIST {ULONG Entries; PLSA_TRUST_INFORMATION Domains}，LSA_TRUST_INFORMATION {LSA_UNICODE_STRING Name; PSID Sid}。
    struct Domain {std::u16string name;security::Bytes sid;};std::vector<Domain> domains;
    const auto domain_index=[&](std::u16string_view name,std::span<const std::uint8_t> sid)->std::int32_t{
        for(std::size_t i=0;i<domains.size();++i)if(same_name(utf16_to_utf8(domains[i].name),utf16_to_utf8(name)) && domains[i].sid.size()==sid.size() && std::equal(sid.begin(),sid.end(),domains[i].sid.begin()))return static_cast<std::int32_t>(i);
        domains.push_back({std::u16string(name),{sid.begin(),sid.end()}});return static_cast<std::int32_t>(domains.size()-1);};
    const auto domain_of=[&](const security::AccountIdentity& account)->std::int32_t{
        // SidTypeDomain（3）本身就是網域；其他帳戶的網域 SID 去掉最後一個子授權。
        auto sid=account.sid;if(account.type!=3 && sid.size()>=12 && sid[1]){--sid[1];sid.resize(sid.size()-4);}
        return domain_index(utf8_to_utf16(std::string(account.type==3?account.name:account.domain)),sid);};
    const auto domain_list=[&]{
        Block block;const auto header=block.reserve(unit*2,unit);block.set(header,domains.size(),4);
        if(!domains.empty()){const auto entry=string_size+unit;const auto array=block.reserve(domains.size()*entry,unit);block.pointers.push_back({header+unit,array});
            for(std::size_t i=0;i<domains.size();++i){string(block,array+i*entry,domains[i].name);sid_pointer(block,array+i*entry+string_size,domains[i].sid);}}
        return commit(block);};
    const auto mapped_status=[](std::size_t mapped,std::size_t count){return mapped==count?status_success:mapped?status_some_not_mapped:status_none_mapped;};
    // 帳戶權限：沙箱登錄 HKLM\SECURITY\Policy\Accounts\<SID> 的 Rights（REG_MULTI_SZ）。尚未修改過時使用 Windows 的預設指派，
    // 第一次修改時把整份指派寫入；讀取與修改都在同一個登錄交易內完成，其他程序立即看到結果。權限變更在下次登入的權杖生效，不改變現有權杖。
    struct LsaStatus {std::uint32_t code;};
    using Rights=std::map<std::string,std::set<std::string>>;
    const std::u16string accounts_root=std::u16string(1,u'\2')+u"\\security\\policy\\accounts";
    constexpr std::array<std::string_view,10> logon_rights{"SeInteractiveLogonRight","SeNetworkLogonRight","SeBatchLogonRight","SeServiceLogonRight","SeRemoteInteractiveLogonRight",
        "SeDenyInteractiveLogonRight","SeDenyNetworkLogonRight","SeDenyBatchLogonRight","SeDenyServiceLogonRight","SeDenyRemoteInteractiveLogonRight"};
    const auto canonical_right=[&](std::string_view name)->std::optional<std::string>{
        for(const auto candidate:privilege_names)if(same_name(name,candidate))return std::string(candidate);
        for(const auto candidate:logon_rights)if(same_name(name,candidate))return std::string(candidate);
        return std::nullopt;};
    const auto default_rights=[]{
        static constexpr std::pair<std::string_view,std::string_view> table[]{
            {"S-1-1-0","SeChangeNotifyPrivilege SeNetworkLogonRight"},
            {"S-1-5-19","SeAssignPrimaryTokenPrivilege SeAuditPrivilege SeChangeNotifyPrivilege SeCreateGlobalPrivilege SeImpersonatePrivilege SeIncreaseQuotaPrivilege SeSystemtimePrivilege SeTimeZonePrivilege"},
            {"S-1-5-20","SeAssignPrimaryTokenPrivilege SeAuditPrivilege SeChangeNotifyPrivilege SeCreateGlobalPrivilege SeImpersonatePrivilege SeIncreaseQuotaPrivilege"},
            {"S-1-5-6","SeCreateGlobalPrivilege SeImpersonatePrivilege"},
            {"S-1-5-32-544","SeBackupPrivilege SeBatchLogonRight SeChangeNotifyPrivilege SeCreateGlobalPrivilege SeCreatePagefilePrivilege SeCreateSymbolicLinkPrivilege SeDebugPrivilege "
             "SeDelegateSessionUserImpersonatePrivilege SeImpersonatePrivilege SeIncreaseBasePriorityPrivilege SeIncreaseQuotaPrivilege SeIncreaseWorkingSetPrivilege SeInteractiveLogonRight "
             "SeLoadDriverPrivilege SeManageVolumePrivilege SeNetworkLogonRight SeProfileSingleProcessPrivilege SeRemoteInteractiveLogonRight SeRemoteShutdownPrivilege SeRestorePrivilege "
             "SeSecurityPrivilege SeShutdownPrivilege SeSystemEnvironmentPrivilege SeSystemProfilePrivilege SeSystemtimePrivilege SeTakeOwnershipPrivilege SeTimeZonePrivilege SeUndockPrivilege"},
            {"S-1-5-32-545","SeChangeNotifyPrivilege SeIncreaseWorkingSetPrivilege SeInteractiveLogonRight SeNetworkLogonRight SeShutdownPrivilege SeTimeZonePrivilege SeUndockPrivilege"},
            {"S-1-5-32-551","SeBackupPrivilege SeBatchLogonRight SeChangeNotifyPrivilege SeInteractiveLogonRight SeNetworkLogonRight SeRestorePrivilege SeShutdownPrivilege"},
            {"S-1-5-32-555","SeRemoteInteractiveLogonRight"},{"S-1-5-32-559","SeBatchLogonRight"},{"S-1-5-80-0","SeServiceLogonRight"}};
        Rights rights;for(const auto& [sid,list]:table){auto& set=rights[std::string(sid)];std::size_t at=0;
            while(at<list.size()){const auto end=list.find(' ',at);set.insert(std::string(list.substr(at,end==list.npos?list.npos:end-at)));if(end==list.npos)break;at=end+1;}}
        return rights;};
    // 在登錄交易內讀出指派；modify 回傳 true 時寫回並提交。
    const auto with_rights=[&](bool writing,const auto& modify){
        if(!registry_file_.empty() && !runtime_.network.external_io)throw HostCallFault("比較模式不允許持久登錄檔 I/O");
        RegistryTransaction transaction(runtime_.registry,registry_file_,&registry_store_cache_,!writing);if(transaction.error)throw LsaStatus{status_unsuccessful};
        auto& keys=runtime_.registry.keys;Rights rights;
        if(!keys.contains(accounts_root))rights=default_rights();
        else for(const auto& [key,values]:keys){
            if(key.size()<=accounts_root.size()+1 || !key.starts_with(accounts_root+u"\\") || key.find(u'\\',accounts_root.size()+1)!=key.npos)continue;
            auto sid=utf16_to_utf8(key.substr(accounts_root.size()+1));if(!sid.empty())sid[0]='S';
            const auto value=values.find(u"rights");if(value==values.end() || value->second.type!=7)continue;
            std::set<std::string> set;std::u16string item;const auto& bytes=value->second.bytes;
            for(std::size_t i=0;i+1<bytes.size();i+=2){const auto c=static_cast<char16_t>(bytes[i]|(bytes[i+1]<<8));if(c){item+=c;continue;}if(item.empty())break;set.insert(utf16_to_utf8(item));item.clear();}
            if(!set.empty())rights[sid]=std::move(set);
        }
        if(!modify(rights) || !writing){if(writing)transaction.unchanged();return;}
        const auto before=runtime_.registry;
        try{
            for(auto it=keys.begin();it!=keys.end();)it=it->first==accounts_root || it->first.starts_with(accounts_root+u"\\")?keys.erase(it):std::next(it);
            for(const auto& parent:{std::u16string(1,u'\2')+u"\\security",std::u16string(1,u'\2')+u"\\security\\policy",accounts_root})keys.try_emplace(parent);
            for(const auto& [sid,set]:rights){if(set.empty())continue;std::vector<std::uint8_t> bytes;
                for(const auto& right:set){const auto text=utf16_bytes(utf8_to_utf16(right));bytes.insert(bytes.end(),text.begin(),text.end());}bytes.push_back(0);bytes.push_back(0);
                auto name=utf8_to_utf16(sid);for(auto& c:name)if(c>=u'A' && c<=u'Z')c=static_cast<char16_t>(c+32);
                keys[accounts_root+u"\\"+name][u"rights"]=RegistryValue{7,std::move(bytes),u"Rights"};}
            if(transaction.commit()){runtime_.registry=before;throw LsaStatus{status_unsuccessful};}
        }catch(...){runtime_.registry=before;throw;}};
    // 原則設定存於沙箱登錄 HKLM\SECURITY\Policy 的值：稽核（x64arm_auditpolicy：模式＋59 個子類別）、主要網域（polprdmn／polprdms）、帳戶網域（polacdmn／polacdms）、
    // DNS 網域（poldnddn、poldndmn、poldntrn、poldndmg、poldndms）。沒有寫過的值沿用工作群組預設。
    const std::u16string policy_root=std::u16string(1,u'\2')+u"\\security\\policy";
    const auto read_policy=[&](std::u16string_view name)->std::optional<RegistryValue>{
        RegistryTransaction transaction(runtime_.registry,registry_file_,&registry_store_cache_,true);if(transaction.error)throw LsaStatus{status_unsuccessful};
        const auto key=runtime_.registry.keys.find(policy_root);if(key==runtime_.registry.keys.end())return std::nullopt;
        const auto value=key->second.find(std::u16string(name));if(value==key->second.end())return std::nullopt;return value->second;};
    const auto write_policy=[&](const std::vector<std::pair<std::u16string,RegistryValue>>& values){
        if(!registry_file_.empty() && !runtime_.network.external_io)throw HostCallFault("比較模式不允許持久登錄檔 I/O");
        RegistryTransaction transaction(runtime_.registry,registry_file_,&registry_store_cache_,false);if(transaction.error)throw LsaStatus{status_unsuccessful};
        const auto before=runtime_.registry;
        try{
            for(const auto& parent:{std::u16string(1,u'\2')+u"\\security",policy_root})runtime_.registry.keys.try_emplace(parent);
            for(const auto& [name,value]:values){if(value.type)runtime_.registry.keys[policy_root][name]=value;else runtime_.registry.keys[policy_root].erase(name);}
            if(transaction.commit()){runtime_.registry=before;throw LsaStatus{status_unsuccessful};}
        }catch(...){runtime_.registry=before;throw;}};
    const auto text_value=[&](std::u16string_view name,std::u16string_view fallback){
        const auto value=read_policy(name);if(!value || value->type!=1)return std::u16string(fallback);std::u16string out;
        for(std::size_t i=0;i+1<value->bytes.size();i+=2){const auto c=static_cast<char16_t>(static_cast<unsigned>(value->bytes[i])|static_cast<unsigned>(value->bytes[i+1])<<8);if(!c)break;out.push_back(c);}return out;};
    const auto binary_value=[&](std::u16string_view name,std::span<const std::uint8_t> fallback){const auto value=read_policy(name);return value && value->type==3?value->bytes:security::Bytes(fallback.begin(),fallback.end());};
    // 稽核原則物件的安全描述元（AuditSetSecurity 寫入 x64arm_auditsecurity）；未設定時擁有者與群組為 SYSTEM，只有 SYSTEM 具有 AUDIT_GENERIC_ALL。
    const auto audit_security=[&]{
        const auto stored=binary_value(u"x64arm_auditsecurity",{});
        if(!stored.empty())try{return security::parse_relative_descriptor(stored);}catch(const SddlError&){}
        return security::parse_relative_descriptor(sddl_descriptor("O:SYG:SYD:(A;;0xf007f;;;SY)"));};
    // 稽核入口的存取條件（ntsecapi.h）：已啟用 SeSecurityPrivilege，或稽核物件的 DACL 授予全部所需的 AUDIT_* 權限；
    // AUDIT_GENERIC_READ／WRITE／EXECUTE／ALL 依 ntsecapi.h 對應。失敗時為 ERROR_ACCESS_DENIED。
    const auto audit_access=[&](std::uint32_t required){
        const auto& token=runtime_.token_objects.at(effective_token_id());if(token.has_privilege(8,true))return true;
        constexpr security::AccessMapping audit_mapping{0x2005aU,0x20025U,0x20000U,0xf007fU};
        return (security::token_acl_access(token,audit_security(),required,audit_mapping)&required)==required;};
    const auto sz=[&](std::u16string_view display,std::u16string_view text){return RegistryValue{1,utf16_bytes(std::u16string(text)),std::u16string(display)};};
    const auto binary=[&](std::u16string_view display,std::span<const std::uint8_t> bytes){return RegistryValue{bytes.empty()?0U:3U,security::Bytes(bytes.begin(),bytes.end()),std::u16string(display)};};
    // 稽核子類別：{0CCE9xxx-69AE-11D9-BED3-505054503030}，類別 {6997984x-797A-11D9-BED3-505054503030}（系統、登入／登出、物件存取、特殊權限使用、詳細追蹤、
    // 原則變更、帳戶管理、目錄服務存取、帳戶登入，與舊式 POLICY_AUDIT_EVENT_TYPE 同序）。
    static constexpr std::array<std::pair<std::uint16_t,std::uint8_t>,59> audit_subcategories{{
        {0x9210,0},{0x9211,0},{0x9212,0},{0x9213,0},{0x9214,0},
        {0x9215,1},{0x9216,1},{0x9217,1},{0x9218,1},{0x9219,1},{0x921a,1},{0x921b,1},{0x921c,1},{0x9243,1},{0x9247,1},{0x9249,1},
        {0x921d,2},{0x921e,2},{0x921f,2},{0x9220,2},{0x9221,2},{0x9222,2},{0x9223,2},{0x9224,2},{0x9225,2},{0x9226,2},{0x9227,2},{0x9244,2},{0x9245,2},{0x9246,2},
        {0x9228,3},{0x9229,3},{0x922a,3},{0x922b,4},{0x922c,4},{0x922d,4},{0x922e,4},{0x9248,4},{0x924a,4},
        {0x922f,5},{0x9230,5},{0x9231,5},{0x9232,5},{0x9233,5},{0x9234,5},{0x9235,6},{0x9236,6},{0x9237,6},{0x9238,6},{0x9239,6},{0x923a,6},
        {0x923b,7},{0x923c,7},{0x923d,7},{0x923e,7},{0x923f,8},{0x9240,8},{0x9241,8},{0x9242,8}}};
    const auto audit_guid=[&](std::uint32_t data1,std::uint16_t data2){std::array<std::uint8_t,16> id{};for(unsigned i=0;i<4;++i)id[i]=static_cast<std::uint8_t>(data1>>(8*i));
        id[4]=static_cast<std::uint8_t>(data2);id[5]=static_cast<std::uint8_t>(data2>>8);id[6]=0xd9;id[7]=0x11;id[8]=0xbe;id[9]=0xd3;id[10]=0x50;id[11]=0x50;id[12]=0x54;id[13]=0x50;id[14]=0x30;id[15]=0x30;return id;};
    const auto load_audit=[&]{std::array<std::uint32_t,60> words{};const auto bytes=binary_value(u"x64arm_auditpolicy",{});
        if(bytes.size()==words.size()*4)for(std::size_t i=0;i<words.size();++i)words[i]=static_cast<std::uint32_t>(bytes[i*4])|static_cast<std::uint32_t>(bytes[i*4+1])<<8|static_cast<std::uint32_t>(bytes[i*4+2])<<16|static_cast<std::uint32_t>(bytes[i*4+3])<<24;return words;};
    const auto save_audit=[&](const std::array<std::uint32_t,60>& words){security::Bytes bytes(words.size()*4);for(std::size_t i=0;i<words.size();++i)for(unsigned b=0;b<4;++b)bytes[i*4+b]=static_cast<std::uint8_t>(words[i]>>(8*b));
        write_policy({{u"x64arm_auditpolicy",binary(u"X64ARM_AuditPolicy",bytes)}});};
    // 稽核類別與子類別的英文名稱（與 auditpol 相同，依上表順序）。
    static constexpr std::array<std::u16string_view,9> audit_category_names{u"System",u"Logon/Logoff",u"Object Access",u"Privilege Use",u"Detailed Tracking",
        u"Policy Change",u"Account Management",u"DS Access",u"Account Logon"};
    static constexpr std::array<std::u16string_view,59> audit_subcategory_names{u"Security State Change",u"Security System Extension",u"System Integrity",u"IPsec Driver",u"Other System Events",u"Logon",u"Logoff",u"Account Lockout",u"IPsec Main Mode",u"IPsec Quick Mode",u"IPsec Extended Mode",u"Special Logon",u"Other Logon/Logoff Events",u"Network Policy Server",u"User / Device Claims",u"Group Membership",u"File System",u"Registry",u"Kernel Object",u"SAM",u"Certification Services",u"Application Generated",u"Handle Manipulation",u"File Share",u"Filtering Platform Packet Drop",u"Filtering Platform Connection",u"Other Object Access Events",u"Detailed File Share",u"Removable Storage",u"Central Policy Staging",u"Sensitive Privilege Use",u"Non Sensitive Privilege Use",u"Other Privilege Use Events",u"Process Creation",u"Process Termination",u"DPAPI Activity",u"RPC Events",u"Plug and Play Events",u"Token Right Adjusted Events",u"Audit Policy Change",u"Authentication Policy Change",u"Authorization Policy Change",u"MPSSVC Rule-Level Policy Change",u"Filtering Platform Policy Change",u"Other Policy Change Events",u"User Account Management",u"Computer Account Management",u"Security Group Management",u"Distribution Group Management",u"Application Group Management",u"Other Account Management Events",u"Directory Service Access",u"Directory Service Changes",u"Directory Service Replication",u"Detailed Directory Service Replication",u"Credential Validation",u"Kerberos Service Ticket Operations",u"Other Account Logon Events",u"Kerberos Authentication Service"};
    const auto read_guid=[&](std::uint64_t address){std::array<std::uint8_t,16> id{};memory.read(GuestAddress{address},id);return id;};
    const auto subcategory_index=[&](std::span<const std::uint8_t> id)->std::size_t{
        for(std::size_t i=0;i<audit_subcategories.size();++i){const auto expected=audit_guid(0x0cce0000U|audit_subcategories[i].first,0x69ae);if(std::equal(expected.begin(),expected.end(),id.begin()))return i;}
        return audit_subcategories.size();};
    const auto category_index=[&](std::span<const std::uint8_t> id)->unsigned{
        for(unsigned i=0;i<9;++i){const auto expected=audit_guid(0x69979848U+i,0x797a);if(std::equal(expected.begin(),expected.end(),id.begin()))return i;}return 9U;};
    // 個別使用者稽核原則：HKLM\SECURITY\Policy 的 x64arm_peruser_<小寫 SID>，59 個子類別各 1 位元組的 PER_USER_* 旗標。
    const std::u16string per_user_prefix=u"x64arm_peruser_";
    const auto per_user_name=[&](const security::Bytes& sid){auto name=per_user_prefix+utf8_to_utf16(sid_string(sid));for(auto& c:name)if(c>=u'A' && c<=u'Z')c=static_cast<char16_t>(c+32);return name;};
    const auto load_per_user=[&](const security::Bytes& sid)->std::optional<security::Bytes>{
        const auto value=read_policy(per_user_name(sid));if(!value || value->type!=3 || value->bytes.size()!=audit_subcategories.size())return std::nullopt;return value->bytes;};
    const auto per_user_sids=[&]{
        std::vector<security::Bytes> list;RegistryTransaction transaction(runtime_.registry,registry_file_,&registry_store_cache_,true);if(transaction.error)throw LsaStatus{status_unsuccessful};
        const auto key=runtime_.registry.keys.find(policy_root);if(key==runtime_.registry.keys.end())return list;
        for(const auto& [name,value]:key->second){
            if(!name.starts_with(per_user_prefix) || value.type!=3 || value.bytes.size()!=audit_subcategories.size())continue;
            auto text=utf16_to_utf8(name.substr(per_user_prefix.size()));if(!text.empty())text[0]='S';
            try{list.push_back(sddl_sid(text));}catch(const SddlError&){}catch(const std::invalid_argument&){}
        }
        return list;};
    // 原則變更通知：LsaRegisterPolicyChangeNotification 的事件依類別（1 稽核、2 帳戶網域、4 DNS 網域）設定為有訊號。
    const auto notify_policy=[&](std::uint32_t information){for(const auto& [kind,event]:lsa_notifications_)if(kind==information)(void)nested_service(state,memory,"kernel32.dll","SetEvent",{event});};
    std::uint32_t audit_error=0;
    std::uint32_t access_audit_error=0;
    const auto read_rights=[&](std::uint64_t address,std::uint32_t count){
        std::vector<std::string> list;for(std::uint32_t i=0;i<count;++i){const auto name=utf16_to_utf8(read_string(address+i*string_size));const auto right=canonical_right(name);if(!right)throw LsaStatus{status_no_such_privilege};list.push_back(*right);}
        return list;};
    // LSA_ENUMERATION_INFORMATION {PSID Sid} 陣列。
    const auto sid_array=[&](const std::vector<std::string>& sids){Block block;const auto array=block.reserve(std::max<std::size_t>(sids.size(),1)*unit,unit);
        for(std::size_t i=0;i<sids.size();++i)sid_pointer(block,array+i*unit,sddl_sid(sids[i]));return commit(block);};
    std::uint32_t status=status_success;
    try {
    if(symbol=="LsaNtStatusToWinError")status=lsa_winerror(u32(0));
    else if(symbol=="LsaOpenPolicy"){
        // (SystemName, ObjectAttributes, DesiredAccess, PolicyHandle)：只接受本機名稱。
        if(!arg(1) || !arg(3))status=status_invalid_parameter;
        else {
            memory.check(GuestAddress{arg(1)},x86_?24:48,Access::Read);memory.check(GuestAddress{arg(3)},unit,Access::Write);
            const auto system=arg(0)?read_string(arg(0)):std::u16string{};const auto name=utf16_to_utf8(system);
            if(!system.empty() && name!="." && !same_name(name,"X64ARM") && !same_name(name,"\\\\X64ARM"))status=status_not_supported;
            else {
                const auto& token=runtime_.token_objects.at(effective_token_id());const auto administrators=sddl_sid("BA");
                const bool admin=token_sid_matches(token,administrators,false) && (!token.restriction_check || token_sid_matches(token,administrators,false,true));
                const std::uint32_t allowed=admin?all_access:(view_local|lookup_names|read_control);
                auto requested=u32(2);
                if(requested&0x80000000U)requested=(requested&~0x80000000U)|0x20006U;if(requested&0x40000000U)requested=(requested&~0x40000000U)|0x207f8U;
                if(requested&0x20000000U)requested=(requested&~0x20000000U)|0x20801U;if(requested&0x10000000U)requested=(requested&~0x10000000U)|all_access;
                const bool maximum=(requested&0x02000000U)!=0;requested&=~0x02000000U;
                if(requested&~allowed)status=status_access_denied;
                else {if(lsa_policies_.size()>=4096)throw std::bad_alloc{};const auto handle=next_lsa_policy_++;lsa_policies_[handle]=maximum?allowed:requested;store_pointer(arg(3),handle);}
            }
        }
    }else if(symbol=="LsaClose")status=lsa_policies_.erase(arg(0))?status_success:status_invalid_handle;
    else if(symbol=="LsaFreeMemory")status=!arg(0) || free_heap(memory,arg(0),state)?status_success:status_unsuccessful;
    else if(symbol=="LsaAddAccountRights" || symbol=="LsaRemoveAccountRights"){
        // LsaAddAccountRights(Policy, AccountSid, UserRights, Count)；LsaRemoveAccountRights(Policy, AccountSid, AllRights, UserRights, Count)。
        // 修改需要 POLICY_LOOKUP_NAMES 與 POLICY_CREATE_ACCOUNT（只有系統管理員權杖取得）；未知權限名稱整批不變並回傳 STATUS_NO_SUCH_PRIVILEGE。
        const bool add=symbol=="LsaAddAccountRights";const auto rights_at=arg(add?2:3);const auto count=u32(add?3:4);const bool all=!add && (arg(2)&0xff)!=0;
        if(const auto denied=policy(arg(0),lookup_names|create_account))status=*denied;
        else if(!arg(1) || (!all && count && !rights_at) || count>1024)status=status_invalid_parameter;
        else {
            const auto sid=sid_string(read_sid(memory,arg(1)));const auto list=all?std::vector<std::string>{}:read_rights(rights_at,count);
            with_rights(true,[&](Rights& rights){
                if(add){if(list.empty())return false;auto& set=rights[sid];for(const auto& right:list)set.insert(right);return true;}
                const auto found=rights.find(sid);if(found==rights.end())throw LsaStatus{0xc0000034U};
                if(all)rights.erase(found);else{for(const auto& right:list)found->second.erase(right);if(found->second.empty())rights.erase(found);}
                return true;});
        }
    }else if(symbol=="LsaEnumerateAccountRights"){
        // (Policy, AccountSid, PLSA_UNICODE_STRING* UserRights, PULONG Count)：只列直接指派給此 SID 的權限；沒有任何權限時回傳 STATUS_OBJECT_NAME_NOT_FOUND。
        if(const auto denied=policy(arg(0),lookup_names))status=*denied;
        else if(!arg(1) || !arg(2) || !arg(3))status=status_invalid_parameter;
        else {
            memory.check(GuestAddress{arg(2)},unit,Access::Write);memory.check(GuestAddress{arg(3)},4,Access::Write);store_pointer(arg(2),0);memory.store(GuestAddress{arg(3)},32,0);
            const auto sid=sid_string(read_sid(memory,arg(1)));std::set<std::string> assigned;
            with_rights(false,[&](Rights& rights){if(const auto found=rights.find(sid);found!=rights.end())assigned=found->second;return false;});
            if(assigned.empty())status=0xc0000034U;
            else {Block block;const auto array=block.reserve(assigned.size()*string_size,unit);std::size_t i=0;for(const auto& right:assigned)string(block,array+(i++)*string_size,utf8_to_utf16(right));
                store_pointer(arg(2),commit(block));memory.store(GuestAddress{arg(3)},32,assigned.size());}
        }
    }else if(symbol=="LsaEnumerateAccountsWithUserRight" || symbol=="LsaEnumerateAccounts"){
        // LsaEnumerateAccountsWithUserRight(Policy, UserRight（NULL 為任一權限）, Buffer**, Count*)；LsaEnumerateAccounts(Policy, EnumerationContext*, Buffer**, PreferedMaximumLength, Count*)。
        // 輸出 LSA_ENUMERATION_INFORMATION 陣列；沒有符合的帳戶時回傳 STATUS_NO_MORE_ENTRIES。
        const bool with_right=symbol=="LsaEnumerateAccountsWithUserRight";const auto buffer=arg(2),count_out=arg(with_right?3:4);
        if(const auto denied=policy(arg(0),with_right?(lookup_names|view_local):view_local))status=*denied;
        else if(!buffer || !count_out || (!with_right && !arg(1)))status=status_invalid_parameter;
        else {
            memory.check(GuestAddress{buffer},unit,Access::Write);memory.check(GuestAddress{count_out},4,Access::Write);store_pointer(buffer,0);memory.store(GuestAddress{count_out},32,0);
            std::optional<std::string> right;if(with_right && arg(1)){right=canonical_right(utf16_to_utf8(read_string(arg(1))));if(!right)throw LsaStatus{status_no_such_privilege};}
            std::vector<std::string> sids;with_rights(false,[&](Rights& rights){for(const auto& [sid,set]:rights)if(!right || set.contains(*right))sids.push_back(sid);return false;});
            // LsaEnumerateAccounts 依列舉內容續傳；本實作一次傳回其餘全部帳戶。
            std::size_t start=0;if(!with_right){start=static_cast<std::size_t>(memory.load(GuestAddress{arg(1)},32));if(start<sids.size())sids.erase(sids.begin(),sids.begin()+static_cast<std::ptrdiff_t>(start));else sids.clear();}
            if(sids.empty())status=status_no_more_entries;
            else {store_pointer(buffer,sid_array(sids));memory.store(GuestAddress{count_out},32,sids.size());if(!with_right)memory.store(GuestAddress{arg(1)},32,start+sids.size());}
        }
    }else if(symbol=="LsaLookupNames" || symbol=="LsaLookupNames2"){
        // LsaLookupNames(Policy, Count, Names, ReferencedDomains**, LSA_TRANSLATED_SID**)；LsaLookupNames2 多一個 Flags 參數並回傳 LSA_TRANSLATED_SID2（含完整 SID）。
        const bool second=symbol.ends_with('2');const unsigned shift=second?1U:0U;const std::uint32_t count=u32(1+shift);const auto names=arg(2+shift),domains_out=arg(3+shift),sids_out=arg(4+shift);
        if(const auto denied=policy(arg(0),lookup_names))status=*denied;
        else if(!domains_out || !sids_out || (count && !names) || count>20480)status=status_invalid_parameter;
        else {
            memory.check(GuestAddress{domains_out},unit,Access::Write);memory.check(GuestAddress{sids_out},unit,Access::Write);store_pointer(domains_out,0);store_pointer(sids_out,0);
            Block block;const std::size_t entry=second?(x86_?16U:24U):12U;const auto array=block.reserve(std::max<std::size_t>(count,1)*entry,unit);std::size_t mapped=0;
            for(std::uint32_t i=0;i<count;++i){
                const auto at=array+i*entry;const auto name=utf16_to_utf8(read_string(names+i*string_size));const auto account=resolve_account(name,primary);
                if(!account){block.set(at,8,4);block.set(at+(second?unit*2:8),0xffffffffU,4);continue;}
                ++mapped;const auto index=domain_of(*account);block.set(at,account->type,4);
                if(second){sid_pointer(block,at+unit,account->sid);block.set(at+unit*2,static_cast<std::uint32_t>(index),4);}
                else{const auto& sid=account->sid;std::uint32_t rid=0xffffffffU;if(account->type!=3 && sid[1]){rid=0;for(unsigned k=0;k<4;++k)rid|=std::uint32_t{sid[sid.size()-4+k]}<<(8*k);}block.set(at+4,rid,4);block.set(at+8,static_cast<std::uint32_t>(index),4);}
            }
            const auto sids=commit(block),list=domain_list();store_pointer(sids_out,sids);store_pointer(domains_out,list);status=mapped_status(mapped,count);
        }
    }else if(symbol=="LsaLookupSids" || symbol=="LsaLookupSids2"){
        // (Policy, Count, PSID* Sids, ReferencedDomains**, LSA_TRANSLATED_NAME** Names)：無法對應的 SID 以 SID 字串為名稱、SidTypeUnknown、DomainIndex -1。
        // LsaLookupSids2 在 Policy 之後多一個 LookupOptions：LSA_LOOKUP_DISALLOW_CONNECTED_ACCOUNT_INTERNET_SID 0x80000000、LSA_LOOKUP_PREFER_INTERNET_NAMES 0x40000000；
        // sandbox 沒有連線帳戶（網際網路身分），兩者都不改變結果，其他位元為 STATUS_INVALID_PARAMETER。
        const unsigned shift=symbol.ends_with('2')?1U:0U;const auto count=u32(1+shift);const auto sids_in=arg(2+shift),domains_out=arg(3+shift),names_out=arg(4+shift);
        if(const auto denied=policy(arg(0),lookup_names))status=*denied;
        else if((shift && (u32(1)&~0xc0000000U)) || !domains_out || !names_out || (count && !sids_in) || count>20480)status=status_invalid_parameter;
        else {
            memory.check(GuestAddress{domains_out},unit,Access::Write);memory.check(GuestAddress{names_out},unit,Access::Write);store_pointer(domains_out,0);store_pointer(names_out,0);
            Block block;const std::size_t entry=x86_?16U:32U;const auto array=block.reserve(std::max<std::size_t>(count,1)*entry,unit);std::size_t mapped=0;
            for(std::uint32_t i=0;i<count;++i){
                const auto at=array+i*entry;const auto sid=read_sid(memory,memory.load(GuestAddress{sids_in+i*unit},bits));const auto account=resolve_account(sid,primary);
                if(!account){block.set(at,8,4);string(block,at+unit,utf8_to_utf16(sid_string(sid)));block.set(at+unit+string_size,0xffffffffU,4);continue;}
                ++mapped;block.set(at,account->type,4);string(block,at+unit,utf8_to_utf16(std::string(account->name)));block.set(at+unit+string_size,static_cast<std::uint32_t>(domain_of(*account)),4);
            }
            const auto names=commit(block),list=domain_list();store_pointer(names_out,names);store_pointer(domains_out,list);status=mapped_status(mapped,count);
        }
    }else if(symbol=="LsaLookupPrivilegeName" || symbol=="LsaLookupPrivilegeDisplayName"){
        // LsaLookupPrivilegeName(Policy, PLUID, PLSA_UNICODE_STRING*)；LsaLookupPrivilegeDisplayName(Policy, PLSA_UNICODE_STRING Name, PLSA_UNICODE_STRING*, PSHORT LanguageReturned)。
        const bool display=symbol.ends_with("DisplayName");
        if(const auto denied=policy(arg(0),lookup_names))status=*denied;
        else if(!arg(1) || !arg(2) || (display && !arg(3)))status=status_invalid_parameter;
        else {
            std::size_t index=privilege_names.size();
            if(display){const auto name=utf16_to_utf8(read_string(arg(1)));index=static_cast<std::size_t>(std::find_if(privilege_names.begin(),privilege_names.end(),[&](const auto candidate){return same_name(name,candidate);})-privilege_names.begin());}
            else{const auto luid=memory.load(GuestAddress{arg(1)},64);if(luid>=2 && luid<2+privilege_names.size())index=static_cast<std::size_t>(luid-2);}
            if(index>=privilege_names.size())status=status_no_such_privilege;
            else {Block block;const auto at=block.reserve(string_size,unit);string(block,at,utf8_to_utf16(std::string(display?privilege_display_names[index]:privilege_names[index])));
                memory.check(GuestAddress{arg(2)},unit,Access::Write);store_pointer(arg(2),commit(block));if(display)memory.store(GuestAddress{arg(3)},16,0x409);}
        }
    }else if(symbol=="LsaQueryInformationPolicy"){
        // 稽核事件（2，需 POLICY_VIEW_AUDIT_INFORMATION）、主要網域（3）、帳戶網域（5）、伺服器角色（6）、DNS 網域（12）、本機帳戶網域（14）。
        const auto information=u32(1);const std::uint32_t required=information==2?view_audit:view_local;
        if(const auto denied=policy(arg(0),required))status=*denied;
        else if(!arg(2))status=status_invalid_parameter;
        else {
            memory.check(GuestAddress{arg(2)},unit,Access::Write);Block block;auto machine=primary;if(machine.size()>=12 && machine[1]){--machine[1];machine.resize(machine.size()-4);}
            switch(information){
            case 2:{
                // AuditingMode＋各類別選項（子類別設定的聯集，POLICY_AUDIT_EVENT_SUCCESS 1／FAILURE 2）。
                const auto words=load_audit();const auto at=block.reserve(unit*3,unit);const auto options=block.reserve(9*4,4);block.pointers.push_back({at+unit,options});block.set(at,words[0]?1:0,1);block.set(at+unit*2,9,4);
                for(std::size_t i=0;i<audit_subcategories.size();++i){const auto slot=options+audit_subcategories[i].second*4U;block.set(slot,(block.bytes[slot]|words[i+1])&3U,4);}
                break;}
            case 3:{const auto at=block.reserve(string_size+unit,unit);string(block,at,text_value(u"polprdmn",u"WORKGROUP"));const auto sid=binary_value(u"polprdms",{});sid_pointer(block,at+string_size,sid);break;}
            case 5:{const auto at=block.reserve(string_size+unit,unit);string(block,at,text_value(u"polacdmn",u"X64ARM"));const auto sid=binary_value(u"polacdms",machine);sid_pointer(block,at+string_size,sid);break;}
            case 14:{const auto at=block.reserve(string_size+unit,unit);string(block,at,u"X64ARM");sid_pointer(block,at+string_size,machine);break;}
            case 6:{const auto at=block.reserve(4,4);block.set(at,3,4);break;}
            case 12:{const auto at=block.reserve(string_size*3+16+unit,unit);string(block,at,text_value(u"poldnddn",u"WORKGROUP"));string(block,at+string_size,text_value(u"poldndmn",u""));
                string(block,at+string_size*2,text_value(u"poldntrn",u""));const auto guid=binary_value(u"poldndmg",{});if(guid.size()==16)std::copy(guid.begin(),guid.end(),block.bytes.begin()+static_cast<std::ptrdiff_t>(at+string_size*3));
                const auto sid=binary_value(u"poldndms",{});sid_pointer(block,at+string_size*3+16,sid);break;}
            default:status=information>=1 && information<=16?status_invalid_parameter:status_invalid_info_class;break;}
            if(status==status_success)store_pointer(arg(2),commit(block));
        }
    }else if(symbol=="LsaSetInformationPolicy"){
        // (PolicyHandle, InformationClass, Buffer)：稽核事件（2，需 POLICY_SET_AUDIT_REQUIREMENTS）、主要網域（3）、帳戶網域（5）、DNS 網域（12）（需 POLICY_TRUST_ADMIN）。
        // 舊式稽核選項套用到該類別的全部子類別：POLICY_AUDIT_EVENT_NONE（4）清除，SUCCESS／FAILURE 設定，0 不變。寫入後觸發對應的原則變更通知。
        const auto information=u32(1);const std::uint32_t required=information==2?0x100U:0x8U;
        if(information!=2 && information!=3 && information!=5 && information!=12)status=information>=1 && information<=16?status_invalid_parameter:status_invalid_info_class;
        else if(const auto denied=policy(arg(0),required))status=*denied;
        else if(!arg(2))status=status_invalid_parameter;
        else if(information==2){
            const auto mode=memory.load(GuestAddress{arg(2)},8),options=memory.load(GuestAddress{arg(2)+unit},bits),count=memory.load(GuestAddress{arg(2)+unit*2},32);
            if(count>9 || (count && !options))status=status_invalid_parameter;
            else {auto words=load_audit();words[0]=mode?1U:0U;
                for(std::uint32_t category=0;category<count;++category){const auto value=static_cast<std::uint32_t>(memory.load(GuestAddress{options+category*4},32));if(!value)continue;
                    for(std::size_t i=0;i<audit_subcategories.size();++i)if(audit_subcategories[i].second==category)words[i+1]=(value&4U)?0U:(value&3U);}
                save_audit(words);notify_policy(1);}
        }else {
            const auto sid_at=[&](std::uint64_t pointer)->security::Bytes{if(!pointer)return {};const auto count=memory.load(GuestAddress{pointer+1},8);if(memory.load(GuestAddress{pointer},8)!=1 || count>15)throw SecurityDescriptorError{87};
                security::Bytes sid(8+count*4);memory.read(GuestAddress{pointer},sid);return sid;};
            if(information==3)write_policy({{u"polprdmn",sz(u"PolPrDmN",read_string(arg(2)))},{u"polprdms",binary(u"PolPrDmS",sid_at(memory.load(GuestAddress{arg(2)+string_size},bits)))}});
            else if(information==5){const auto name=read_string(arg(2));if(name.empty())throw LsaStatus{status_invalid_parameter};
                write_policy({{u"polacdmn",sz(u"PolAcDmN",name)},{u"polacdms",binary(u"PolAcDmS",sid_at(memory.load(GuestAddress{arg(2)+string_size},bits)))}});}
            else {security::Bytes guid(16);memory.read(GuestAddress{arg(2)+string_size*3},guid);
                write_policy({{u"poldnddn",sz(u"PolDnDDN",read_string(arg(2)))},{u"poldndmn",sz(u"PolDnDmN",read_string(arg(2)+string_size))},{u"poldntrn",sz(u"PolDnTrN",read_string(arg(2)+string_size*2))},
                    {u"poldndmg",binary(u"PolDnDmG",guid)},{u"poldndms",binary(u"PolDnDmS",sid_at(memory.load(GuestAddress{arg(2)+string_size*3+16},bits)))}});}
            notify_policy(information==5?2U:4U);
        }
    }else if(symbol=="AuditQuerySystemPolicy" || symbol=="AuditSetSystemPolicy"){
        // AuditQuerySystemPolicy(pSubCategoryGuids, dwPolicyCount, ppAuditPolicy)／AuditSetSystemPolicy(pAuditPolicy, dwPolicyCount)：需啟用 SeSecurityPrivilege
        // 或稽核物件授予 AUDIT_QUERY_SYSTEM_POLICY／AUDIT_SET_SYSTEM_POLICY。
        // AUDIT_POLICY_INFORMATION {子類別 GUID, AuditingInformation, 類別 GUID}（36 位元組）；設定時 NONE（4）清除、0 不變、SUCCESS／FAILURE 設定。輸出以 AuditFree 釋放。
        const bool query=symbol=="AuditQuerySystemPolicy";const auto count=u32(1);
        const auto index_of=[&](std::span<const std::uint8_t> id)->std::size_t{for(std::size_t i=0;i<audit_subcategories.size();++i){const auto expected=audit_guid(0x0cce0000U|audit_subcategories[i].first,0x69ae);
            if(std::equal(expected.begin(),expected.end(),id.begin()))return i;}return audit_subcategories.size();};
        if(!audit_access(query?0x2U:0x1U))audit_error=5; // AUDIT_QUERY_SYSTEM_POLICY／AUDIT_SET_SYSTEM_POLICY
        else if(!arg(0) || !count || (query && !arg(2)))audit_error=87;
        else {
            auto words=load_audit();const unsigned stride=query?16U:36U;std::vector<std::size_t> indices;
            for(std::uint32_t i=0;i<count && !audit_error;++i){std::array<std::uint8_t,16> id{};memory.read(GuestAddress{arg(0)+i*stride},id);const auto index=index_of(id);if(index>=audit_subcategories.size())audit_error=87;else indices.push_back(index);}
            if(!audit_error && query){
                Block block;const auto at=block.reserve(36*indices.size(),4);
                for(std::size_t i=0;i<indices.size();++i){const auto index=indices[i];const auto sub=audit_guid(0x0cce0000U|audit_subcategories[index].first,0x69ae),category=audit_guid(0x69979848U+audit_subcategories[index].second,0x797a);
                    std::copy(sub.begin(),sub.end(),block.bytes.begin()+static_cast<std::ptrdiff_t>(at+i*36));block.set(at+i*36+16,words[index+1],4);std::copy(category.begin(),category.end(),block.bytes.begin()+static_cast<std::ptrdiff_t>(at+i*36+20));}
                memory.check(GuestAddress{arg(2)},unit,Access::Write);store_pointer(arg(2),commit(block));
            }else if(!audit_error){
                for(std::uint32_t i=0;i<count;++i){const auto value=static_cast<std::uint32_t>(memory.load(GuestAddress{arg(0)+i*36+16},32));if(value&~7U){audit_error=87;break;}if(value)words[indices[i]+1]=(value&4U)?0U:(value&3U);}
                if(!audit_error){save_audit(words);notify_policy(1);}
            }
        }
    }else if(symbol=="AuditEnumerateCategories" || symbol=="AuditEnumerateSubCategories" || symbol.starts_with("AuditLookup") || symbol=="AuditEnumeratePerUserPolicy" ||
             symbol=="AuditQueryPerUserPolicy" || symbol=="AuditSetPerUserPolicy" || symbol.starts_with("AuditComputeEffectivePolicyBy") ||
             symbol.starts_with("AuditQueryGlobalSacl") || symbol.starts_with("AuditSetGlobalSacl") || symbol=="AuditQuerySecurity" || symbol=="AuditSetSecurity"){
        // 稽核原則的其餘入口（ntsecapi.h），回傳 BOOLEAN、失敗時設定 LastError（見本分支之後的收尾）。輸出除全域 SACL（LocalAlloc）外都以 AuditFree 釋放。
        const auto security_privilege=[&]{return runtime_.token_objects.at(effective_token_id()).has_privilege(8,true);}; // SeSecurityPrivilege
        // AUDIT_POLICY_INFORMATION 陣列：{子類別 GUID, AuditingInformation, 類別 GUID}，每筆 36 位元組。
        const auto policy_output=[&](std::uint64_t out,const std::vector<std::size_t>& indices,const auto& value_of){
            Block block;const auto at=block.reserve(36*indices.size(),4);
            for(std::size_t i=0;i<indices.size();++i){
                const auto index=indices[i];const auto sub=audit_guid(0x0cce0000U|audit_subcategories[index].first,0x69ae),category=audit_guid(0x69979848U+audit_subcategories[index].second,0x797a);
                std::copy(sub.begin(),sub.end(),block.bytes.begin()+static_cast<std::ptrdiff_t>(at+i*36));block.set(at+i*36+16,value_of(index),4);
                std::copy(category.begin(),category.end(),block.bytes.begin()+static_cast<std::ptrdiff_t>(at+i*36+20));
            }
            memory.check(GuestAddress{out},unit,Access::Write);store_pointer(out,commit(block));};
        const auto subcategory_list=[&](std::uint64_t address,std::uint32_t count,unsigned stride)->std::optional<std::vector<std::size_t>>{
            std::vector<std::size_t> indices;
            for(std::uint32_t i=0;i<count;++i){const auto index=subcategory_index(read_guid(address+std::uint64_t{i}*stride));if(index>=audit_subcategories.size())return std::nullopt;indices.push_back(index);}
            return indices;};
        try{
            if(symbol=="AuditEnumerateCategories" || symbol=="AuditEnumerateSubCategories"){
                // AuditEnumerateCategories(GUID** ppAuditCategoriesArray, PULONG pCountReturned)；
                // AuditEnumerateSubCategories(const GUID* pAuditCategoryGuid, BOOLEAN bRetrieveAllSubCategories, GUID** ppAuditSubCategoriesArray, PULONG pCountReturned)。不需要權限。
                const bool sub=symbol=="AuditEnumerateSubCategories";const auto out=arg(sub?2:0),count_out=arg(sub?3:1);
                std::vector<std::array<std::uint8_t,16>> list;
                if(!out || !count_out)audit_error=87;
                else if(!sub)for(unsigned i=0;i<9;++i)list.push_back(audit_guid(0x69979848U+i,0x797a));
                else{
                    const bool all=(arg(1)&0xffU)!=0;const auto category=all?0U:arg(0)?category_index(read_guid(arg(0))):9U;
                    if(category>=9)audit_error=87;
                    else for(const auto& [code,owner]:audit_subcategories)if(all || owner==category)list.push_back(audit_guid(0x0cce0000U|code,0x69ae));
                }
                if(!audit_error){
                    Block block;const auto at=block.reserve(16*list.size(),4);
                    for(std::size_t i=0;i<list.size();++i)std::copy(list[i].begin(),list[i].end(),block.bytes.begin()+static_cast<std::ptrdiff_t>(at+i*16));
                    memory.check(GuestAddress{out},unit,Access::Write);memory.check(GuestAddress{count_out},4,Access::Write);
                    store_pointer(out,commit(block));memory.store(GuestAddress{count_out},32,list.size());
                }
            }else if(symbol.starts_with("AuditLookupCategoryName") || symbol.starts_with("AuditLookupSubCategoryName")){
                // (const GUID*, LPSTR*／LPWSTR*)：英文名稱。
                const bool sub=symbol.starts_with("AuditLookupSub"),wide=symbol.ends_with('W');
                if(!arg(0) || !arg(1))audit_error=87;
                else{
                    const auto id=read_guid(arg(0));std::u16string_view name;
                    if(sub){const auto index=subcategory_index(id);if(index<audit_subcategories.size())name=audit_subcategory_names[index];}
                    else if(const auto index=category_index(id);index<9)name=audit_category_names[index];
                    if(name.empty())audit_error=87;
                    else{
                        security::Bytes bytes;
                        if(wide){bytes=utf16_bytes(std::u16string(name));bytes.push_back(0);bytes.push_back(0);}else{for(const auto c:name)bytes.push_back(static_cast<std::uint8_t>(c));bytes.push_back(0);}
                        Block block;const auto at=block.reserve(bytes.size(),2);std::copy(bytes.begin(),bytes.end(),block.bytes.begin()+static_cast<std::ptrdiff_t>(at));
                        memory.check(GuestAddress{arg(1)},unit,Access::Write);store_pointer(arg(1),commit(block));
                    }
                }
            }else if(symbol=="AuditLookupCategoryGuidFromCategoryId"){
                // (POLICY_AUDIT_EVENT_TYPE AuditCategoryId, GUID* pAuditCategoryGuid)：AuditCategorySystem 0～AuditCategoryAccountLogon 8。
                const auto id=u32(0);if(id>=9 || !arg(1))audit_error=87;else{const auto guid=audit_guid(0x69979848U+id,0x797a);memory.write(GuestAddress{arg(1)},guid);}
            }else if(symbol=="AuditLookupCategoryIdFromCategoryGuid"){
                // (const GUID* pAuditCategoryGuid, PPOLICY_AUDIT_EVENT_TYPE pAuditCategoryId)
                if(!arg(0) || !arg(1))audit_error=87;else if(const auto index=category_index(read_guid(arg(0)));index>=9)audit_error=87;else memory.store(GuestAddress{arg(1)},32,index);
            }else if(symbol=="AuditEnumeratePerUserPolicy"){
                // (PPOLICY_AUDIT_SID_ARRAY*)：POLICY_AUDIT_SID_ARRAY {ULONG UsersCount; PSID* UserSidArray}。需要 SeSecurityPrivilege 或 AUDIT_ENUMERATE_USERS。
                if(!audit_access(0x10U))audit_error=5;else if(!arg(0))audit_error=87;
                else{
                    const auto sids=per_user_sids();Block block;const auto header=block.reserve(unit*2,unit);block.set(header,sids.size(),4);
                    if(!sids.empty()){const auto array=block.reserve(unit*sids.size(),unit);block.pointers.push_back({header+unit,array});for(std::size_t i=0;i<sids.size();++i)sid_pointer(block,array+i*unit,sids[i]);}
                    memory.check(GuestAddress{arg(0)},unit,Access::Write);store_pointer(arg(0),commit(block));
                }
            }else if(symbol=="AuditQueryPerUserPolicy" || symbol=="AuditSetPerUserPolicy" || symbol.starts_with("AuditComputeEffectivePolicyBy")){
                // AuditQueryPerUserPolicy(PSID, const GUID*, ULONG, PAUDIT_POLICY_INFORMATION*)：沒有該使用者的原則時 ERROR_FILE_NOT_FOUND。
                // AuditSetPerUserPolicy(PSID, PCAUDIT_POLICY_INFORMATION, ULONG)：PER_USER_POLICY_UNCHANGED 0 不變、PER_USER_AUDIT_NONE 0x10 清除，
                // 其他為 SUCCESS／FAILURE 的 INCLUDE／EXCLUDE 組合（同一結果不可同時 INCLUDE 與 EXCLUDE）；全部清除後移除該使用者的原則。
                // AuditComputeEffectivePolicyBySid／ByToken(PSID｜HANDLE, const GUID*, ULONG, PAUDIT_POLICY_INFORMATION*)：系統原則加上個別使用者的 INCLUDE、
                // 再去掉 EXCLUDE，以 POLICY_AUDIT_EVENT_SUCCESS 1／FAILURE 2 回報。權杖需要 TOKEN_QUERY。
                // 需要 SeSecurityPrivilege，或稽核物件授予 AUDIT_SET_USER_POLICY（設定）、AUDIT_QUERY_USER_POLICY（查詢）、
                // AUDIT_QUERY_SYSTEM_POLICY 與 AUDIT_QUERY_USER_POLICY（計算）。以 SID 指定時必須是既有的使用者帳戶（ERROR_NO_SUCH_USER）；
                // 群組 SID 不支援個別使用者原則（ERROR_INVALID_PARAMETER）。
                const bool set=symbol=="AuditSetPerUserPolicy",by_token=symbol=="AuditComputeEffectivePolicyByToken";
                const auto count=u32(2);const std::uint64_t list_at=arg(1),out=set?0U:arg(3);
                const std::uint32_t required=set?0x4U:symbol=="AuditQueryPerUserPolicy"?0x8U:0xaU;
                if(!audit_access(required))audit_error=5;
                else if(!arg(0) || !list_at || !count || (!set && !out))audit_error=87;
                else{
                    const auto sid=by_token?token_handle_object(arg(0),8).user.sid:security::read_sid(memory,arg(0));
                    const auto account=by_token?std::optional<security::AccountIdentity>{}:resolve_account(std::span<const std::uint8_t>(sid),primary);
                    const auto indices=subcategory_list(list_at,count,set?36U:16U);
                    if(!by_token && !account)audit_error=1317;
                    else if(!by_token && account->type!=1)audit_error=87;
                    else if(!indices)audit_error=87;
                    else if(set){
                        auto flags=load_per_user(sid).value_or(security::Bytes(audit_subcategories.size(),0));
                        for(std::uint32_t i=0;i<count && !audit_error;++i){
                            const auto value=static_cast<std::uint32_t>(memory.load(GuestAddress{list_at+std::uint64_t{i}*36+16},32));
                            if((value&~0x1fU) || (value&3U)==3U || (value&12U)==12U)audit_error=87;else if(value)flags[(*indices)[i]]=static_cast<std::uint8_t>((value&0x10U)?0U:value);
                        }
                        if(!audit_error){
                            const auto name=per_user_name(sid);const bool any=std::any_of(flags.begin(),flags.end(),[](std::uint8_t value){return value!=0;});
                            write_policy({{name,any?RegistryValue{3,flags,name}:RegistryValue{}}});notify_policy(1);
                        }
                    }else if(symbol=="AuditQueryPerUserPolicy"){
                        const auto flags=load_per_user(sid);
                        if(!flags)audit_error=2;else policy_output(out,*indices,[&](std::size_t index){return std::uint32_t{(*flags)[index]};});
                    }else{
                        const auto words=load_audit();const auto flags=load_per_user(sid).value_or(security::Bytes(audit_subcategories.size(),0));
                        policy_output(out,*indices,[&](std::size_t index){
                            const auto system=words[index+1];const auto user=flags[index];
                            const bool success=((system&1U) || (user&1U)) && !(user&2U),failure=((system&2U) || (user&4U)) && !(user&8U);
                            return (success?1U:0U)|(failure?2U:0U);});
                    }
                }
            }else if(symbol.starts_with("AuditQueryGlobalSacl") || symbol.starts_with("AuditSetGlobalSacl")){
                // AuditQueryGlobalSaclA／W(ObjectTypeName, PACL*)、AuditSetGlobalSaclA／W(ObjectTypeName, PACL)：物件類型只有 "File" 與 "Key"（不分大小寫）；
                // SACL 只能含稽核 ACE，NULL 移除。查詢結果以 LocalAlloc 配置，沒有設定時輸出 NULL。需要 SeSecurityPrivilege。
                const bool wide=symbol.ends_with('W'),query=symbol.starts_with("AuditQuery");
                // 只需比對 "File"／"Key"：最多讀 5 個字元單位，較長或含非 ASCII 字元即判定不符（不丟宿主例外）。
                std::string type;
                if(arg(0))for(unsigned i=0;i<5;++i){
                    const auto c=static_cast<std::uint32_t>(memory.load(GuestAddress{arg(0)+i*(wide?2U:1U)},wide?16:8));if(!c)break;
                    if(i==4 || c>=0x80U){type.clear();break;}type.push_back(static_cast<char>(c));}
                const bool file=same_name(type,"File"),key=same_name(type,"Key");
                if(!security_privilege())audit_error=5;
                else if(!file && !key)audit_error=87;
                else{
                    const std::u16string value_name=file?u"x64arm_globalsacl_file":u"x64arm_globalsacl_key";
                    if(query){
                        if(!arg(1))audit_error=87;
                        else{
                            memory.check(GuestAddress{arg(1)},unit,Access::Write);const auto stored=binary_value(value_name,{});std::uint64_t pointer=0;
                            if(!stored.empty()){pointer=allocate_heap(memory,stored.size());if(!pointer)throw std::bad_alloc{};memory.write(GuestAddress{pointer},stored);runtime_.local_allocations.insert(pointer);}
                            store_pointer(arg(1),pointer);
                        }
                    }else{
                        security::Bytes bytes;
                        if(arg(1)){const auto acl=security::read_acl(memory,arg(1));for(const auto& ace:security::acl_entries(acl.bytes))if(security::ace_base_kind(ace[0])!=2)throw SddlError{87};bytes=acl.bytes;}
                        write_policy({{value_name,bytes.empty()?RegistryValue{}:RegistryValue{3,bytes,value_name}}});
                    }
                }
            }else{
                // AuditQuerySecurity(SECURITY_INFORMATION, PSECURITY_DESCRIPTOR*)／AuditSetSecurity(SECURITY_INFORMATION, PSECURITY_DESCRIPTOR)：稽核原則物件的
                // 安全描述元，存於 x64arm_auditsecurity（未設定時見 audit_security）。只支援 DACL_SECURITY_INFORMATION 與 SACL_SECURITY_INFORMATION，
                // 其他位元忽略，兩者皆無為 ERROR_INVALID_PARAMETER。呼叫端一律需要 SeSecurityPrivilege（ERROR_ACCESS_DENIED）。查詢結果是自我相對格式，以 AuditFree 釋放。
                const auto information=u32(0)&0xcU;const bool query=symbol=="AuditQuerySecurity";
                auto current=audit_security();
                if(!information)audit_error=87;
                else if(!security_privilege())audit_error=5;
                else if(!arg(1))audit_error=87;
                else if(query){
                    const auto bytes=security::relative_descriptor(security::select_descriptor(current,information));
                    Block block;const auto at=block.reserve(bytes.size(),4);std::copy(bytes.begin(),bytes.end(),block.bytes.begin()+static_cast<std::ptrdiff_t>(at));
                    memory.check(GuestAddress{arg(1)},unit,Access::Write);store_pointer(arg(1),commit(block));
                }else{
                    const auto input=security::read_descriptor(memory,arg(1),x86_,true);
                    constexpr std::uint16_t dacl_bits=4U|8U|0x100U|0x400U|0x1000U,sacl_bits=16U|32U|0x200U|0x800U|0x2000U;
                    const auto take=[&](std::size_t part,std::uint16_t bits_mask){current.data[part]=input.data[part];current.control=static_cast<std::uint16_t>((current.control&~bits_mask)|(input.control&bits_mask));};
                    if(information&4U)take(3,dacl_bits);
                    if(information&8U)take(2,sacl_bits);
                    write_policy({{u"x64arm_auditsecurity",RegistryValue{3,security::relative_descriptor(current),u"X64ARM_AuditSecurity"}}});
                }
            }
        }catch(const SddlError& error){audit_error=error.code?error.code:87U;}
    }else if(symbol=="AuditFree"){if(arg(0))(void)free_heap(memory,arg(0),state);
    }else if(symbol=="LsaGetUserName"){
        // (PUNICODE_STRING* UserName, PUNICODE_STRING* DomainName)：目前有效權杖的使用者。
        if(!arg(0))status=status_invalid_parameter;
        else {
            const auto& sid=runtime_.token_objects.at(effective_token_id()).user.sid;const auto account=resolve_account(sid,primary);
            const auto user=account?utf8_to_utf16(std::string(account->name)):utf8_to_utf16(sid_string(sid)),domain=account?utf8_to_utf16(std::string(account->domain)):std::u16string{};
            const auto one=[&](std::u16string_view text){Block block;const auto at=block.reserve(string_size,unit);string(block,at,text);return commit(block);};
            memory.check(GuestAddress{arg(0)},unit,Access::Write);if(arg(1))memory.check(GuestAddress{arg(1)},unit,Access::Write);
            store_pointer(arg(0),one(user));if(arg(1))store_pointer(arg(1),one(domain));
        }
    }else if(symbol=="LsaEnumerateTrustedDomains" || symbol=="LsaEnumerateTrustedDomainsEx"){
        // (Policy, EnumerationContext*, Buffer**, PreferedMaximumLength, CountReturned*)：工作群組電腦沒有信任網域。
        if(const auto denied=policy(arg(0),view_local))status=*denied;
        else if(!arg(1) || !arg(2) || !arg(4))status=status_invalid_parameter;
        else {store_pointer(arg(2),0);memory.store(GuestAddress{arg(4)},32,0);status=status_no_more_entries;}
    }else if(symbol=="LsaRegisterPolicyChangeNotification" || symbol=="LsaUnregisterPolicyChangeNotification"){
        // (InformationClass 1～8, NotificationEventHandle)：本程序登記；原則變更由 LsaSetInformationPolicy 等寫入觸發。
        const auto information=u32(0);const auto key=std::pair<std::uint32_t,std::uint64_t>{information,arg(1)};
        if(information<1 || information>8)status=status_invalid_parameter;
        else if(symbol.starts_with("LsaRegister")){const auto event=runtime_.wait_objects.find(arg(1));
            if(event==runtime_.wait_objects.end() || event->second.kind!=WaitObject::Kind::Event)status=status_invalid_handle;else lsa_notifications_.insert(key);}
        else status=lsa_notifications_.erase(key)?status_success:status_invalid_handle;
    }else if(access_audit_service(symbol)){
#include "windows_access_audit.inc"
    }else if(symbol=="LsaQueryTrustedDomainInfo" || symbol=="LsaQueryTrustedDomainInfoByName" || symbol=="LsaOpenTrustedDomainByName" ||
             symbol=="LsaSetTrustedDomainInformation" || symbol=="LsaSetTrustedDomainInfoByName" || symbol=="LsaDeleteTrustedDomain" || symbol=="LsaCreateTrustedDomainEx"){
        // 信任網域物件：工作群組電腦沒有任何信任網域，也不是網域控制站。
        // Query(Policy, Sid／Name, InformationClass 1～13, Buffer**) 需要 POLICY_VIEW_LOCAL_INFORMATION；Open(Policy, Name, DesiredAccess, Handle*)；
        // Set(Policy, Sid／Name, InformationClass, Buffer)、Delete(Policy, Sid)、CreateEx(Policy, Info, AuthInfo, DesiredAccess, Handle*) 需要 POLICY_TRUST_ADMIN。
        constexpr std::uint32_t object_name_not_found=0xc0000034U,directory_service_required=0xc00002b1U;
        const bool query=symbol.starts_with("LsaQuery"),open=symbol.starts_with("LsaOpen"),create=symbol.starts_with("LsaCreate"),remove=symbol.starts_with("LsaDelete");
        const bool by_name=symbol.ends_with("ByName");
        if(const auto denied=policy(arg(0),query || open?view_local:0x8U))status=*denied;
        else if(!arg(1) || ((query || open || create) && !arg(create?4:3)) || (!query && !open && !create && !remove && !arg(3)))status=status_invalid_parameter;
        else if((query || (!open && !create && !remove)) && (u32(2)<1 || u32(2)>13))status=status_invalid_info_class;
        else{
            if(query || open || create)store_pointer(arg(create?4:3),0);
            if(by_name || create)(void)read_string(arg(1)); // 驗證 LSA_UNICODE_STRING（CreateEx 的第一個欄位是 Name）
            status=create?directory_service_required:object_name_not_found;
        }
    }else if(symbol=="LsaStorePrivateData" || symbol=="LsaRetrievePrivateData"){
        // LsaStorePrivateData(Policy, KeyName, PrivateData｜NULL＝刪除) 需要 POLICY_CREATE_SECRET 0x20；
        // LsaRetrievePrivateData(Policy, KeyName, PrivateData**) 需要 POLICY_GET_PRIVATE_INFORMATION 0x4，輸出以 LsaFreeMemory 釋放。
        // 資料以沙箱的機器範圍資料保護金鑰加密後，存於沙箱登錄 HKLM\SECURITY\Policy 的值 x64arm_secret_<名稱>。
        constexpr std::uint32_t object_name_not_found=0xc0000034U;const bool storing=symbol=="LsaStorePrivateData";
        if(const auto denied=policy(arg(0),storing?0x20U:0x4U))status=*denied;
        else if(!arg(1) || (!storing && !arg(2)))status=status_invalid_parameter;
        else{
            if(!storing)store_pointer(arg(2),0);
            auto key=read_string(arg(1));if(key.empty() || key.size()>256)throw LsaStatus{status_invalid_parameter};
            for(auto& c:key)if(c>=u'A' && c<=u'Z')c=static_cast<char16_t>(c+32);
            const auto value_name=u"x64arm_secret_"+key;const auto existing=read_policy(value_name);
            if(storing && !arg(2)){if(!existing)status=object_name_not_found;else write_policy({{value_name,RegistryValue{}}});}
            else if(storing){
                const auto length=memory.load(GuestAddress{arg(2)},16),buffer=memory.load(GuestAddress{arg(2)+(x86_?4U:8U)},bits);
                if(length && !buffer)throw LsaStatus{status_invalid_parameter};
                std::vector<std::uint8_t> plain(static_cast<std::size_t>(length));if(length)memory.read(GuestAddress{buffer},plain);
                try{write_policy({{value_name,RegistryValue{3,protect_sandbox_data(private_key_context(),plain,u"LSA private data",true),value_name}}});}
                catch(const DataProtectionError&){status=status_unsuccessful;}
            }else if(!existing)status=object_name_not_found;
            else{
                try{
                    const auto plain=unprotect_sandbox_data(private_key_context(),existing->bytes).bytes;if(plain.size()>0xfffeU)throw LsaStatus{status_unsuccessful};
                    Block block;block.reserve(string_size,unit);block.set(0,plain.size(),2);block.set(2,plain.size(),2);
                    if(!plain.empty())block.pointers.push_back({x86_?4U:8U,data(block,plain)});
                    store_pointer(arg(2),commit(block));
                }catch(const DataProtectionError&){status=status_unsuccessful;}
            }
        }
    }else if(symbol.starts_with("Authz")){
#include "windows_authz.inc"
    }else status=status_not_implemented;
    }catch(const LsaStatus& failure){status=failure.code;}catch(const SecurityDescriptorError&){status=status_invalid_parameter;}catch(const MemoryFault&){status=0xc0000005U;}catch(const std::bad_alloc&){status=status_no_memory;}
    // Audit*／Authz* 回傳 BOOLEAN／BOOL 並設定 LastError；例外對應：記憶體存取錯誤 998、記憶體不足 8、參數錯誤 87、其他 1。
    if(symbol.starts_with("Audit") || symbol.starts_with("Authz")){
        if(status!=status_success && !audit_error)audit_error=status==0xc0000005U?998U:status==status_no_memory?8U:status==status_invalid_parameter?87U:1U;
        if(audit_error)last_error_=audit_error;result=symbol=="AuditFree"?0U:audit_error?0U:1U;}
    else if(access_audit_service(symbol) && !symbol.starts_with("Nt") && !symbol.starts_with("Zw")){
        // 存取檢查／稽核警示的 Win32 版回 BOOL：失敗時 LastError 為 NTSTATUS 對應的 Win32 錯誤。
        if(status){last_error_=static_cast<std::uint32_t>(nested_service(state,memory,"ntdll.dll","RtlNtStatusToDosError",{status}));result=0;}
        else{if(access_audit_error)last_error_=access_audit_error;result=1;}}
    else result=status;
}
