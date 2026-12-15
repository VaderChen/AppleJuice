// authz.dll（由 windows_lsa.inc 的 Authz 分支引入；與 Audit* 相同回傳 BOOL，失敗原因放在 audit_error 由 LSA 區塊尾端寫入 LastError）。
// - 資源管理員、用戶端內容、存取檢查結果、稽核事件與安全性事件來源都是 authz_objects_ 的物件，handle 為程序堆積的 16 位元組配置。
// - 用戶端內容保存一份虛擬權杖（使用者、群組、限制 SID、特殊權限），存取檢查直接交給共用的 security::access_check（與 AccessCheckByType 同一套
//   DACL 評估，含物件型別樹、PRINCIPAL_SELF、條件式 ACE 與限制權杖）。額外描述元的 DACL／SACL 依文件串接在主要描述元之後；
//   主要描述元沒有 DACL（NULL DACL）時整個物件為 NULL DACL。
// - 資源管理員的回呼（pfnDynamicAccessCheck、pfnComputeDynamicGroups、pfnFreeDynamicGroups）以客體同步呼叫執行：非條件式的回呼 ACE（9～12）
//   依 pfnDynamicAccessCheck 的結果轉成一般／物件 ACE 或移除；沒有回呼時維持原樣，由共用存取檢查略過。
// - 稽核：資源管理員沒有 AUTHZ_RM_FLAG_NO_AUDIT 時需要 SeAuditPrivilege。SACL 有符合的成功／失敗稽核 ACE、系統稽核原則的「應用程式產生」
//   子類別啟用對應結果、稽核事件沒有 AUTHZ_NO_SUCCESS_AUDIT／AUTHZ_NO_FAILURE_AUDIT 時，寫入 Security 記錄事件 4666（應用程式嘗試操作）。
// - 安全性事件來源存於沙箱登錄 HKLM\SYSTEM\CurrentControlSet\Services\EventLog\Security\<來源>（寫入沿用登錄 ACL）；AuthzReportSecurityEvent*
//   以來源名稱寫入 Security 記錄，事件 ID 為 dwAuditId，同樣受「應用程式產生」子類別控制。
{
    struct AzError {std::uint32_t code;};
    constexpr std::uint8_t az_manager=1,az_context=2,az_results=3,az_event=4,az_source=5;
    try {
    const auto az_object=[&](std::uint64_t handle,std::uint8_t kind)->AuthzObject&{
        const auto found=authz_objects_.find(handle);if(!handle || found==authz_objects_.end() || found->second.kind!=kind)throw AzError{6};return found->second;};
    const auto az_create=[&](AuthzObject value)->std::uint64_t{
        if(authz_objects_.size()>=65536)throw AzError{8};const auto handle=allocate_heap(memory,16);if(!handle)throw AzError{8};
        memory.write(GuestAddress{handle},std::array<std::uint8_t,16>{});authz_objects_[handle]=std::move(value);return handle;};
    const auto az_release=[&](std::uint64_t handle,std::uint8_t kind){(void)az_object(handle,kind);authz_objects_.erase(handle);(void)free_heap(memory,handle,state);};
    const auto az_out=[&](std::uint64_t address){if(!address)throw AzError{87};memory.check(GuestAddress{address},unit,Access::Write);};
    const auto az_text=[&](std::uint64_t address){return address?read_utf16(memory,GuestAddress{address},0x8000):std::u16string{};};
    const auto az_hex=[](std::uint64_t value){char buffer[24];std::snprintf(buffer,sizeof buffer,"0x%llx",static_cast<unsigned long long>(value));return utf8_to_utf16(buffer);};
    const auto az_effective=[&]()->const VirtualToken&{return runtime_.token_objects.at(effective_token_id());};
    // SID_AND_ATTRIBUTES 陣列（x64 每筆 16 位元組、x86 8 位元組）；群組屬性只接受 winnt.h 定義的 SE_GROUP_* 位元。
    const auto az_sid_list=[&](std::uint64_t address,std::uint32_t count){
        std::vector<TokenSid> list;if(count>1024 || (count && !address))throw AzError{87};const unsigned stride=x86_?8U:16U;
        constexpr std::uint32_t known=0x7fU|0x20000000U|0xc0000000U;
        for(std::uint32_t i=0;i<count;++i){
            const auto at=address+std::uint64_t{i}*stride;const auto pointer=memory.load(GuestAddress{at},bits);if(!pointer)throw AzError{87};
            const auto attributes=static_cast<std::uint32_t>(memory.load(GuestAddress{at+unit},32));if(attributes&~known)throw AzError{87};
            list.push_back({read_sid(memory,pointer),attributes});
        }
        return list;};
    const auto az_add_sids=[&](VirtualToken& token,const std::vector<TokenSid>& groups,const std::vector<TokenSid>& restricted){
        if(token.groups.size()+groups.size()>4096 || token.restricted.size()+restricted.size()>4096)throw AzError{8};
        token.groups.insert(token.groups.end(),groups.begin(),groups.end());
        if(!restricted.empty()){token.restricted.insert(token.restricted.end(),restricted.begin(),restricted.end());token.restriction_check=true;}};
    // 依 LSA 帳戶權限（with_rights）計算特殊權限：使用者與已啟用群組的權限聯集，不含登入權限；內容不能調整特殊權限，因此一律為啟用。
    const auto az_privileges=[&](const VirtualToken& token){
        std::set<std::uint64_t> luids;
        with_rights(false,[&](const Rights& rights){
            const auto collect=[&](const security::Bytes& sid){const auto found=rights.find(sid_string(sid));if(found==rights.end())return;
                for(const auto& name:found->second)for(std::size_t i=0;i<privilege_names.size();++i)if(privilege_names[i]==name)luids.insert(i+2);};
            collect(token.user.sid);for(const auto& group:token.groups)if((group.attributes&4U) && !(group.attributes&0x10U))collect(group.sid);
            return false;});
        std::vector<TokenPrivilege> list;for(const auto luid:luids)list.push_back({luid,3U});return list;};
    // 建立用戶端內容並執行資源管理員的 pfnComputeDynamicGroups(hContext, Args, PSID_AND_ATTRIBUTES*, PDWORD, PSID_AND_ATTRIBUTES*, PDWORD)；
    // 回傳的群組／限制 SID 加入內容後交給 pfnFreeDynamicGroups 釋放。回呼回傳 FALSE 時內容作廢，錯誤為回呼設定的 LastError。
    const auto az_new_context=[&](AuthzObject context,std::uint64_t manager_handle,std::uint64_t arguments,std::uint64_t out){
        az_out(out);const auto& manager=az_object(manager_handle,az_manager);
        const auto compute=manager.compute_groups,release_groups=manager.free_groups;
        context.kind=az_context;context.manager=manager_handle;context.dynamic_check=manager.dynamic_check;
        const auto handle=az_create(std::move(context));
        if(compute){
            const auto cells=allocate_heap(memory,32);if(!cells){az_release(handle,az_context);throw AzError{8};}
            memory.write(GuestAddress{cells},std::array<std::uint8_t,32>{});
            std::uint32_t error=0;
            try{
                if(!static_cast<std::uint32_t>(call_guest_nested(state,memory,compute,{handle,arguments,cells,cells+8,cells+16,cells+24}))){
                    error=static_cast<std::uint32_t>(nested_service(state,memory,"kernel32.dll","GetLastError",{}));if(!error)error=87;
                }else{
                    const auto groups=memory.load(GuestAddress{cells},bits),restricted=memory.load(GuestAddress{cells+16},bits);
                    std::vector<TokenSid> added,limits;
                    try{added=az_sid_list(groups,static_cast<std::uint32_t>(memory.load(GuestAddress{cells+8},32)));
                        limits=az_sid_list(restricted,static_cast<std::uint32_t>(memory.load(GuestAddress{cells+24},32)));}
                    catch(const AzError& failure){error=failure.code;}catch(const SecurityDescriptorError& failure){error=failure.code?failure.code:87;}
                    if(release_groups){if(groups)(void)call_guest_nested(state,memory,release_groups,{groups});if(restricted)(void)call_guest_nested(state,memory,release_groups,{restricted});}
                    // 回呼期間其他服務可能改動物件表：重新查詢。
                    if(!error){const auto found=authz_objects_.find(handle);if(found==authz_objects_.end())error=6;else az_add_sids(found->second.token,added,limits);}
                }
            }catch(...){(void)free_heap(memory,cells,state);if(authz_objects_.contains(handle))az_release(handle,az_context);throw;}
            (void)free_heap(memory,cells,state);
            if(error){if(authz_objects_.contains(handle))az_release(handle,az_context);throw AzError{error};}
        }
        memory.store(GuestAddress{out},bits,handle);};
    // 主要描述元加上額外描述元：擁有者與群組取自主要描述元；DACL 與 SACL 依序邏輯串接成 ACE 序列（額外描述元的 NULL ACL 視為空 ACL），
    // 不重新編碼成單一 ACL，因此不受單一 ACL 64 KiB／65535 筆的限制。主要描述元沒有 DACL 時整個物件為 NULL DACL，額外 DACL 不使用。
    struct AzDescriptor {security::SecurityDescriptor sd;std::vector<security::Bytes> dacl,sacl;bool null_dacl{true};};
    const auto az_descriptor=[&](std::uint64_t primary_sd,std::uint64_t optional,std::uint32_t count){
        if(!primary_sd)throw AzError{87};AzDescriptor result;result.sd=security::read_descriptor(memory,primary_sd,x86_,true);
        const auto& primary=result.sd;if(primary.data[0].empty())throw AzError{1338};
        if(count>256 || (count && !optional))throw AzError{87};
        result.null_dacl=!(primary.control&4U) || primary.data[3].empty();
        if(!result.null_dacl)result.dacl=security::acl_entries(primary.data[3]);
        if((primary.control&0x10U) && !primary.data[2].empty())result.sacl=security::acl_entries(primary.data[2]);
        for(std::uint32_t i=0;i<count;++i){
            const auto pointer=memory.load(GuestAddress{optional+std::uint64_t{i}*unit},bits);if(!pointer)throw AzError{87};
            const auto extra=security::read_descriptor(memory,pointer,x86_,true);
            if(!result.null_dacl && (extra.control&4U) && !extra.data[3].empty()){const auto more=security::acl_entries(extra.data[3]);result.dacl.insert(result.dacl.end(),more.begin(),more.end());}
            if((extra.control&0x10U) && !extra.data[2].empty()){const auto more=security::acl_entries(extra.data[2]);result.sacl.insert(result.sacl.end(),more.begin(),more.end());}
        }
        return result;};
    // 交給共用存取檢查的描述元：DACL 改由額外 ACE 序列提供（主要 DACL 換成空 ACL 標頭）；SACL 同樣以串接後的 ACE 序列（extra_sacl）提供
    // 條件式 ACE 的 @Resource 屬性，主要 SACL 清空，避免重新編碼成單一 ACL 而受 64 KiB 限制，並與稽核評估使用同一份資源屬性。
    const auto az_evaluated=[&](const AzDescriptor& descriptor){
        auto evaluated=descriptor.sd;
        if(!descriptor.null_dacl){evaluated.data[3]=security::encode_acl({},2);evaluated.control|=4U;}
        evaluated.data[2].clear();
        return evaluated;};
    // pfnDynamicAccessCheck(hContext, PACE_HEADER, pArgs, PBOOL pbAceApplicable)：回傳 ACE 是否適用；回呼回傳 FALSE 時以其 LastError 失敗。
    const auto az_dynamic=[&](const security::Bytes& entry,std::uint64_t context_handle,std::uint64_t function,std::uint64_t arguments){
        const auto copy=allocate_heap(memory,entry.size()+8);if(!copy)throw AzError{8};
        std::uint32_t applicable=0;std::uint64_t ok=0;
        try{memory.write(GuestAddress{copy},entry);memory.store(GuestAddress{copy+entry.size()},64,0);
            ok=call_guest_nested(state,memory,function,{context_handle,copy,arguments,copy+entry.size()});
            applicable=static_cast<std::uint32_t>(memory.load(GuestAddress{copy+entry.size()},32));}
        catch(...){(void)free_heap(memory,copy,state);throw;}
        (void)free_heap(memory,copy,state);
        if(!static_cast<std::uint32_t>(ok)){const auto error=static_cast<std::uint32_t>(nested_service(state,memory,"kernel32.dll","GetLastError",{}));throw AzError{error?error:87};}
        return applicable!=0;};
    // DACL 的非條件式回呼 ACE（9～12）：適用時轉成對應 ACE（9→0、10→1、11→5、12→6，去掉 SID 之後的應用資料），不適用時移除；
    // 沒有回呼時維持原樣，由共用存取檢查略過。
    const auto az_callbacks=[&](std::vector<security::Bytes>& dacl,std::uint64_t context_handle,std::uint64_t function,std::uint64_t arguments){
        if(!function)return;
        std::vector<security::Bytes> kept;kept.reserve(dacl.size());
        for(auto& entry:dacl){
            if(entry.size()<8 || entry[0]<9 || entry[0]>12 || (entry[1]&8U)){kept.push_back(std::move(entry));continue;}
            if(security::conditional::is_conditional(security::read_ace(entry).application)){kept.push_back(std::move(entry));continue;}
            std::size_t sid_at=8;if(entry[0]>=11){if(entry.size()<12)throw SddlError{1336};const auto object_flags=static_cast<unsigned>(entry[8]);sid_at=12+16*static_cast<std::size_t>(std::popcount(object_flags&3U));}
            if(entry.size()<sid_at+8)throw SddlError{1336};const auto sid_end=sid_at+8+4*std::size_t{entry[sid_at+1]};if(sid_end>entry.size())throw SddlError{1336};
            if(!az_dynamic(entry,context_handle,function,arguments))continue;
            entry.resize(sid_end);entry[0]=static_cast<std::uint8_t>(entry[0]==9?0:entry[0]==10?1:entry[0]==11?5:6);
            entry[2]=static_cast<std::uint8_t>(sid_end);entry[3]=static_cast<std::uint8_t>(sid_end>>8);kept.push_back(std::move(entry));
        }
        dacl=std::move(kept);};
    // AUTHZ_ACCESS_REQUEST {DesiredAccess, PrincipalSelfSid, ObjectTypeList, ObjectTypeListLength, OptionalArguments}（x64 依 8 位元組對齊）。
    struct AzRequest {std::uint32_t desired{};std::vector<std::uint8_t> self;std::vector<security::ObjectTypeNode> types;std::uint64_t arguments{};};
    const auto az_request=[&](std::uint64_t address){
        if(!address)throw AzError{87};AzRequest request;request.desired=static_cast<std::uint32_t>(memory.load(GuestAddress{address},32));
        if(request.desired&0xf0000000U)throw AzError{1360}; // ERROR_GENERIC_NOT_MAPPED：Authz 沒有泛用對應，資源管理員須先展開
        if(const auto self=memory.load(GuestAddress{address+unit},bits))request.self=read_sid(memory,self);
        const auto list=memory.load(GuestAddress{address+2*unit},bits);const auto count=static_cast<std::uint32_t>(memory.load(GuestAddress{address+3*unit},32));
        request.arguments=memory.load(GuestAddress{address+4*unit},bits);
        if(count>4096 || (count && !list))throw AzError{87};const unsigned stride=x86_?8U:16U;
        for(std::uint32_t i=0;i<count;++i){
            const auto at=list+std::uint64_t{i}*stride;security::ObjectTypeNode node;node.level=static_cast<std::uint16_t>(memory.load(GuestAddress{at},16));
            const auto guid=memory.load(GuestAddress{at+unit},bits);if(!guid)throw AzError{87};memory.read(GuestAddress{guid},std::span(node.type));
            if(node.level>4 || (i==0)!=(node.level==0) || (i && node.level>request.types.back().level+1))throw AzError{87};
            request.types.push_back(node);
        }
        return request;};
    // AUTHZ_ACCESS_REPLY {ResultListLength, GrantedAccessMask*, SaclEvaluationResults*, Error*}。
    struct AzReply {std::uint32_t count{};std::uint64_t granted{},sacl{},error{};};
    const auto az_reply=[&](std::uint64_t address){
        if(!address)throw AzError{87};AzReply reply;reply.count=static_cast<std::uint32_t>(memory.load(GuestAddress{address},32));
        reply.granted=memory.load(GuestAddress{address+unit},bits);reply.sacl=memory.load(GuestAddress{address+2*unit},bits);reply.error=memory.load(GuestAddress{address+3*unit},bits);
        return reply;};
    // 稽核：SACL 的成功／失敗稽核 ACE（2、7 與回呼版本 13、15）符合內容的 SID 與存取遮罩時產生稽核；Authz 沒有泛用對應，ACE 遮罩照原值比較。
    // 帶 ObjectType 的物件 ACE 只作用於物件型別清單中相同 GUID 的節點及其子樹（node 為空代表整個物件：清單中有該 GUID 即適用），找不到就略過。
    // 回呼 ACE：條件式（artx）評估為 TRUE 才適用（成員比對沿用權杖、@Resource 取自 SACL 的資源屬性 ACE）；非條件式交給 pfnDynamicAccessCheck，
    // 沒有回呼時不適用。
    // self：AUTHZ_ACCESS_REQUEST.PrincipalSelfSid，評估時取代稽核 ACE 中的 PRINCIPAL_SELF（S-1-5-10），與 DACL 的存取檢查相同。
    struct AzScope {std::uint64_t context{},function{},arguments{};std::span<const security::ObjectTypeNode> types;std::optional<std::size_t> node;
                    std::span<const std::uint8_t> self;};
    const auto az_sacl=[&](const std::vector<security::Bytes>& sacl,const VirtualToken& token,std::uint32_t mask,bool success,const AzScope& scope){
        std::vector<security::conditional::Claim> resources;bool resources_ready=false;
        for(const auto& entry:sacl){
            if(entry.size()<8)continue;const auto ace_type=entry[0];
            if((ace_type!=2 && ace_type!=7 && ace_type!=13 && ace_type!=15) || (entry[1]&8U) || !(entry[1]&(success?0x40U:0x80U)))continue;
            const auto ace=security::read_ace(entry);
            static constexpr std::array<std::uint8_t,12> principal_self{1,1,0,0,0,0,0,5,10,0,0,0};
            const bool self=!scope.self.empty() && std::equal(ace.sid.begin(),ace.sid.end(),principal_self.begin(),principal_self.end());
            if(!(ace.mask&mask) || !security::token_sid_matches(token,self?security::Bytes(scope.self.begin(),scope.self.end()):ace.sid,false))continue;
            if(ace.objects && (ace.objects->flags&1U)){
                const auto& nodes=scope.types;std::size_t found=nodes.size();
                for(std::size_t i=0;i<nodes.size();++i)if(nodes[i].type==ace.objects->type){found=i;break;}
                if(found==nodes.size())continue;
                if(scope.node){
                    const auto at=*scope.node;bool inside=at>=found && at<nodes.size();
                    for(std::size_t i=found+1;inside && i<=at;++i)if(nodes[i].level<=nodes[found].level)inside=false;
                    if(!inside)continue;
                }
            }
            if(ace_type==13 || ace_type==15){
                if(security::conditional::is_conditional(ace.application)){
                    if(!resources_ready){
                        resources_ready=true;
                        try{for(const auto& item:sacl){if(item.size()<8 || item[0]!=0x12 || (item[1]&8U))continue;
                                if(auto claim=security::conditional::resource_claim(security::read_ace(item).application))resources.push_back(std::move(*claim));}}
                        catch(const SecurityDescriptorError&){resources.clear();}
                    }
                    security::conditional::Context condition;
                    condition.member=[&](std::span<const std::uint8_t> candidate){return security::token_sid_matches(token,security::Bytes(candidate.begin(),candidate.end()),false);};
                    condition.resource=resources;
                    if(security::conditional::evaluate(ace.application,condition)!=security::conditional::Truth::True)continue;
                }else if(!scope.function || !az_dynamic(entry,scope.context,scope.function,scope.arguments))continue;
            }
            return true;
        }
        return false;};
    const auto az_policy=[&](bool success){
        const auto words=load_audit();
        for(std::size_t i=0;i<audit_subcategories.size();++i)if(audit_subcategories[i].first==0x9222)return (words[i+1]&(success?1U:2U))!=0;
        return false;};
    // 物件存取稽核（事件 4666，工作類別 12290「應用程式產生」）：使用者、資源管理員名稱、物件型別、名稱、操作、要求與授與的存取、附加資訊。
    const auto az_audit=[&](std::uint64_t event_handle,std::uint64_t manager_handle,const VirtualToken& token,bool success,std::uint32_t desired,std::uint32_t granted){
        if(!event_handle)return;const auto& event=az_object(event_handle,az_event);
        const auto manager=authz_objects_.find(manager_handle);
        if(manager!=authz_objects_.end() && (manager->second.flags&1U))return;
        if(event.flags&(success?1U:2U))return;if(!az_policy(success))return;
        const std::u16string manager_name=manager!=authz_objects_.end() && !manager->second.strings.empty()?manager->second.strings[0]:u"-";
        const auto field=[&](std::size_t i){return i<event.strings.size() && !event.strings[i].empty()?event.strings[i]:std::u16string(u"-");};
        const std::u16string values[]{utf8_to_utf16(sid_string(token.user.sid)),manager_name,field(1),field(2),field(0),az_hex(desired),az_hex(granted),field(3),field(4)};
        (void)security_audit_event(4666,success,12290,values,token.user.sid);};
    // 共用存取檢查：ResultListLength 為 1 時是整個物件的單一結果（AccessCheckByType），等於物件型別數時逐節點（ResultList）。
    // Authz 沒有泛用對應：DACL 允許／拒絕類 ACE（0、1、5、6、9～12）的泛用位元（0xf0000000）不展開成任何權限；0x1fffff 只作為 NULL DACL
    // 與 MAXIMUM_ALLOWED 的上限。
    const auto az_check=[&](const VirtualToken& token,const AzDescriptor& descriptor,std::uint64_t context_handle,std::uint64_t function,std::uint64_t manager_handle,
                            const AzRequest& request,const AzReply& reply,std::uint64_t event_handle){
        const std::size_t nodes=std::max<std::size_t>(request.types.size(),1);
        if((reply.count!=1 && reply.count!=nodes) || !reply.granted || !reply.error)throw AzError{87};
        memory.check(GuestAddress{reply.granted},std::size_t{reply.count}*4,Access::Write);memory.check(GuestAddress{reply.error},std::size_t{reply.count}*4,Access::Write);
        if(reply.sacl)memory.check(GuestAddress{reply.sacl},std::size_t{reply.count}*4,Access::Write);
        auto dacl=descriptor.dacl;
        if(!descriptor.null_dacl){
            az_callbacks(dacl,context_handle,function,request.arguments);
            for(auto& entry:dacl)if(entry.size()>=8 && (entry[0]<=1 || entry[0]==5 || entry[0]==6 || (entry[0]>=9 && entry[0]<=12)))entry[7]=static_cast<std::uint8_t>(entry[7]&0x0fU);
        }
        const auto sd=az_evaluated(descriptor);const std::span<const security::Bytes> extra(dacl),attributes(descriptor.sacl);
        constexpr security::AccessMapping mapping{0U,0U,0U,0x1fffffU};
        const auto results=reply.count==1?std::vector<security::AccessCheckResult>{security::access_check(token,sd,request.desired,mapping,request.types,request.self,{},extra,attributes)}
                                         :security::access_check_list(token,sd,request.desired,mapping,request.types,request.self,{},extra,attributes);
        for(std::size_t i=0;i<results.size();++i){
            const auto& item=results[i];const bool allowed=!item.error;
            memory.store(GuestAddress{reply.granted+i*4},32,allowed?item.granted:0U);
            memory.store(GuestAddress{reply.error+i*4},32,allowed?0U:item.error==1314U?1314U:5U);
            const AzScope scope{context_handle,function,request.arguments,request.types,reply.count==1?std::nullopt:std::optional<std::size_t>{i},request.self};
            const bool audit=az_sacl(descriptor.sacl,token,allowed?item.granted:request.desired,allowed,scope);
            if(reply.sacl)memory.store(GuestAddress{reply.sacl+i*4},32,audit?(allowed?1U:2U):0U);
            if(audit)az_audit(event_handle,manager_handle,token,allowed,request.desired,allowed?item.granted:0U);
        }};
    if(symbol=="AuthzInitializeResourceManager"){
        // (Flags, pfnDynamicAccessCheck, pfnComputeDynamicGroups, pfnFreeDynamicGroups, szResourceManagerName, phAuthzResourceManager)
        // AUTHZ_RM_FLAG_NO_AUDIT 1、INITIALIZE_UNDER_IMPERSONATION 2（以模擬權杖判斷特殊權限，否則為程序權杖）、NO_CENTRAL_ACCESS_POLICIES 4。
        const auto flags=u32(0);if(flags&~7U)throw AzError{87};az_out(arg(5));
        const auto& token=(flags&2U)?az_effective():runtime_.token_objects.at(1);
        if(!(flags&1U) && !token.has_privilege(21,true))throw AzError{1314};
        AuthzObject manager;manager.kind=az_manager;manager.flags=flags;manager.dynamic_check=arg(1);manager.compute_groups=arg(2);manager.free_groups=arg(3);
        manager.strings.push_back(az_text(arg(4)));if(manager.strings[0].size()>256)throw AzError{87};
        memory.store(GuestAddress{arg(5)},bits,az_create(std::move(manager)));
    }else if(symbol=="AuthzFreeResourceManager")az_release(arg(0),az_manager);
    else if(symbol=="AuthzFreeContext")az_release(arg(0),az_context);
    else if(symbol=="AuthzFreeHandle")az_release(arg(0),az_results);
    else if(symbol=="AuthzFreeAuditEvent")az_release(arg(0),az_event);
    else if(symbol=="AuthzInitializeContextFromToken" || symbol=="AuthzInitializeContextFromSid" || symbol=="AuthzInitializeContextFromAuthzContext"){
        // FromToken／FromSid：(Flags, TokenHandle｜UserSid, hRM, pExpirationTime, LUID Identifier, DynamicGroupArgs, phContext)；
        // FromAuthzContext：(Flags, hContext, pExpirationTime, LUID Identifier, DynamicGroupArgs, phNewContext)。
        const bool from_context=symbol.ends_with("AuthzContext");const unsigned shift=from_context?1U:0U;
        AuthzObject context;std::uint64_t manager=0;
        if(from_context){const auto& source=az_object(arg(1),az_context);context=source;manager=source.manager;}
        else if(symbol.ends_with("Token")){
            if(!arg(1))throw AzError{6};
            try{context.token=token_handle_object(arg(1),8);}catch(const SecurityDescriptorError& error){throw AzError{error.code==5?5U:6U};}
            manager=arg(2);
        }else{
            // AUTHZ_SKIP_TOKEN_GROUPS 2：只有該 SID；AUTHZ_REQUIRE_S4U_LOGON 4（本機帳戶表即 S4U 來源）；AUTHZ_COMPUTE_PRIVILEGES 8。
            const auto flags=u32(0);if(flags&~0xeU)throw AzError{87};if(!arg(1))throw AzError{87};
            const auto sid=read_sid(memory,arg(1));const auto& process=runtime_.token_objects.at(1);
            context.token=VirtualToken{};context.token.user={sid,0};context.token.type=2;context.token.level=2;
            if(!(flags&2U)){
                // 與 S4U 登入／帳戶查詢相同，群組不含呼叫端工作階段的登入 SID（SE_GROUP_LOGON_ID）與登入特性群組（LOCAL、CONSOLE LOGON、NETWORK、
                // BATCH、INTERACTIVE、SERVICE、TERMINAL SERVER USER、REMOTE INTERACTIVE LOGON），AuthenticationId 也不沿用呼叫端工作階段（維持 0）。
                const auto logon_kind=[](const security::Bytes& group){
                    if(group.size()!=12 || group[0]!=1 || group[1]!=1 || group[2] || group[3] || group[4] || group[5] || group[6])return false;
                    const auto rid=std::uint32_t{group[8]}|(std::uint32_t{group[9]}<<8)|(std::uint32_t{group[10]}<<16)|(std::uint32_t{group[11]}<<24);
                    if(group[7]==5)return rid==2 || rid==3 || rid==4 || rid==6 || rid==13 || rid==14;
                    return group[7]==2 && rid<=1;};
                if(sid==process.user.sid){for(const auto& member:process.groups)if((member.attributes&0xc0000000U)!=0xc0000000U && !logon_kind(member.sid))context.token.groups.push_back(member);}
                else{
                    const auto account=security::resolve_account(std::span<const std::uint8_t>(sid),process.user.sid);if(!account)throw AzError{1332};
                    context.token.groups.push_back({sddl_sid("WD"),7U});
                    if(account->type==1){context.token.groups.push_back({sddl_sid("AU"),7U});context.token.groups.push_back({sddl_sid("BU"),7U});}
                }
            }
            if(flags&8U)context.token.privileges=az_privileges(context.token);
            manager=arg(2);
        }
        context.expiration=arg(3-shift)?static_cast<std::int64_t>(memory.load(GuestAddress{arg(3-shift)},64)):INT64_MAX;
        context.identifier=arg(4-shift);context.server=0;
        az_new_context(std::move(context),manager,arg(5-shift),arg(6-shift));
    }else if(symbol=="AuthzAddSidsToContext"){
        // (hContext, Sids, SidCount, RestrictedSids, RestrictedSidCount, phNewContext)：新內容＝原內容加上群組 SID 與限制 SID。
        auto context=az_object(arg(0),az_context);az_out(arg(5));
        az_add_sids(context.token,az_sid_list(arg(1),u32(2)),az_sid_list(arg(3),u32(4)));
        memory.store(GuestAddress{arg(5)},bits,az_create(std::move(context)));
    }else if(symbol=="AuthzGetInformationFromContext"){
        // (hContext, InfoClass, BufferSize, pSizeRequired, Buffer)：輸出與 GetTokenInformation 相同的結構，指標指向 Buffer 內部；不足時 ERROR_INSUFFICIENT_BUFFER。
        const auto& context=az_object(arg(0),az_context);const auto& token=context.token;if(!arg(3))throw AzError{87};
        Block block;const auto groups=[&](const std::vector<TokenSid>& list){
            const auto header=block.reserve(unit,unit);block.set(header,list.size(),4);
            if(list.empty())return;const auto array=block.reserve(list.size()*2*unit,unit);
            for(std::size_t i=0;i<list.size();++i){sid_pointer(block,array+i*2*unit,list[i].sid);block.set(array+i*2*unit+unit,list[i].attributes,4);}};
        const auto attributes=[&]{const auto at=block.reserve(x86_?12U:16U,unit);block.set(at,1,2);};
        switch(u32(1)){
            case 1:{const auto at=block.reserve(2*unit,unit);sid_pointer(block,at,token.user.sid);block.set(at+unit,token.user.attributes,4);break;}
            case 2:groups(token.groups);break;
            case 3:groups(token.restricted);break;
            case 4:{const auto at=block.reserve(4+token.privileges.size()*12,4);block.set(at,token.privileges.size(),4);
                for(std::size_t i=0;i<token.privileges.size();++i){block.set(at+4+i*12,token.privileges[i].luid,8);block.set(at+12+i*12,token.privileges[i].attributes,4);}break;}
            case 5:block.set(block.reserve(8,8),static_cast<std::uint64_t>(context.expiration),8);break;
            case 6:block.set(block.reserve(unit,unit),context.server,unit);break;
            case 7:block.set(block.reserve(8,4),context.identifier,8);break;
            case 10:block.set(block.reserve(8,4),token.authentication_id,8);break;
            case 11:case 13:case 14:attributes();break; // 沒有安全性屬性與宣告：AUTHZ_SECURITY_ATTRIBUTES_INFORMATION 版本 1、0 筆
            case 12:case 15:case 16:groups({});break;      // 沒有裝置群組、應用程式容器與功能 SID：空的 TOKEN_GROUPS
            default:throw AzError{87};                     // AuthzContextInfoSource／All 官方標示未實作
        }
        const auto size=static_cast<std::uint32_t>(block.bytes.size());memory.check(GuestAddress{arg(3)},4,Access::Write);memory.store(GuestAddress{arg(3)},32,size);
        if(u32(2)<size || !arg(4))throw AzError{122};
        for(const auto& [at,target]:block.pointers)block.set(at,arg(4)+target,unit);
        memory.check(GuestAddress{arg(4)},size,Access::Write);memory.write(GuestAddress{arg(4)},block.bytes);
    }else if(symbol=="AuthzAccessCheck" || symbol=="AuthzOpenObjectAudit"){
        // AuthzAccessCheck(Flags, hContext, pRequest, hAuditEvent, pSD, OptionalSDs, OptionalSDCount, pReply, phAccessCheckResults)：
        // Flags 只有 AUTHZ_ACCESS_CHECK_NO_DEEP_COPY_SD 1（結果 handle 一律保存描述元副本，語義相同）。
        // AuthzOpenObjectAudit(Flags, hContext, pRequest, hAuditEvent, pSD, OptionalSDs, OptionalSDCount, pReply)：依 pReply 已有的結果產生 SACL 指定的稽核。
        const bool open_audit=symbol=="AuthzOpenObjectAudit";if(u32(0)&(open_audit?~0U:~1U))throw AzError{87};
        const auto& context=az_object(arg(1),az_context);const auto token=context.token;const auto function=context.dynamic_check,manager=context.manager;
        if(arg(3))(void)az_object(arg(3),az_event);
        const auto request=az_request(arg(2));const auto reply=az_reply(arg(7));const auto descriptor=az_descriptor(arg(4),arg(5),u32(6));
        if(open_audit){
            if(!arg(3))throw AzError{87};const std::size_t nodes=std::max<std::size_t>(request.types.size(),1);
            if((reply.count!=1 && reply.count!=nodes) || !reply.granted || !reply.error)throw AzError{87};
            for(std::uint32_t i=0;i<reply.count;++i){
                const bool allowed=memory.load(GuestAddress{reply.error+std::uint64_t{i}*4},32)==0;const auto granted=static_cast<std::uint32_t>(memory.load(GuestAddress{reply.granted+std::uint64_t{i}*4},32));
                const AzScope scope{arg(1),function,request.arguments,request.types,reply.count==1?std::nullopt:std::optional<std::size_t>{i},request.self};
                if(az_sacl(descriptor.sacl,token,allowed?granted:request.desired,allowed,scope))az_audit(arg(3),manager,token,allowed,request.desired,allowed?granted:0U);
            }
        }else{
            if(arg(8))az_out(arg(8));
            az_check(token,descriptor,arg(1),function,manager,request,reply,arg(3));
            if(arg(8)){
                AuthzObject results;results.kind=az_results;results.token=token;results.manager=manager;results.dynamic_check=function;results.server=arg(1);
                results.descriptor=security::relative_descriptor(descriptor.sd);results.dacl=descriptor.dacl;results.sacl=descriptor.sacl;results.null_dacl=descriptor.null_dacl;memory.store(GuestAddress{arg(8)},bits,az_create(std::move(results)));
            }
        }
    }else if(symbol=="AuthzCachedAccessCheck"){
        // (Flags, hAccessCheckResults, pRequest, hAuditEvent, pReply)：以 AuthzAccessCheck 保存的內容與描述元重新評估新的要求（回呼 ACE 也重新詢問）。
        if(u32(0))throw AzError{87};const auto& cached=az_object(arg(1),az_results);
        const auto token=cached.token;AzDescriptor descriptor;descriptor.sd=security::parse_relative_descriptor(cached.descriptor);
        descriptor.dacl=cached.dacl;descriptor.sacl=cached.sacl;descriptor.null_dacl=cached.null_dacl;
        const auto function=cached.dynamic_check,manager=cached.manager,context=cached.server;
        if(arg(3))(void)az_object(arg(3),az_event);
        az_check(token,descriptor,context,function,manager,az_request(arg(2)),az_reply(arg(4)),arg(3));
    }else if(symbol=="AuthzEvaluateSacl"){
        // (hContext, pRequest, Sacl, GrantedAccess, AccessGranted, pbGenerateAudit)：成功時比對 GrantedAccess、失敗時比對要求的存取。
        const auto& context=az_object(arg(0),az_context);if(!arg(1) || !arg(5))throw AzError{87};
        const auto token=context.token;const auto function=context.dynamic_check;const auto request=az_request(arg(1));memory.check(GuestAddress{arg(5)},4,Access::Write);
        std::vector<security::Bytes> sacl;if(arg(2))sacl=security::acl_entries(security::read_acl(memory,arg(2)).bytes);
        const bool granted=u32(4)!=0;
        const bool audit=az_sacl(sacl,token,granted?u32(3):request.desired,granted,AzScope{arg(0),function,request.arguments,request.types,std::nullopt,request.self});
        memory.store(GuestAddress{arg(5)},32,audit?1U:0U);
    }else if(symbol=="AuthzInitializeObjectAccessAuditEvent" || symbol=="AuthzInitializeObjectAccessAuditEvent2"){
        // (Flags, hAuditEventType, szOperationType, szObjectType, szObjectName, szAdditionalInfo, [szAdditionalInfo2,] phAuditEvent, dwAdditionalParameterCount, ...)
        // Flags：AUTHZ_NO_SUCCESS_AUDIT 1、AUTHZ_NO_FAILURE_AUDIT 2、AUTHZ_NO_ALLOC_STRINGS 4（字串一律複製，語義相同）；hAuditEventType 保留須為 NULL；額外參數數必須為 0。
        const unsigned extra=symbol.ends_with('2')?1U:0U;const auto flags=u32(0);
        if((flags&~7U) || arg(1) || u32(7+extra))throw AzError{87};az_out(arg(6+extra));
        AuthzObject event;event.kind=az_event;event.flags=flags;
        for(unsigned i=2;i<6+extra;++i){event.strings.push_back(az_text(arg(i)));if(event.strings.back().size()>0x7fff)throw AzError{87};}
        memory.store(GuestAddress{arg(6+extra)},bits,az_create(std::move(event)));
    }else if(symbol.ends_with("SecurityEventSource") || symbol=="AuthzEnumerateSecurityEventSources"){
        // 來源登錄：HKLM\SYSTEM\CurrentControlSet\Services\EventLog\Security\<來源>，值 EventSourceFlags、EventMessageFile、XmlSchemaFile、
        // ParameterMessageFile、ExecutableImagePath、ProviderGuid，子機碼 ObjectNames 為物件型別名稱→訊息偏移。dwFlags 皆保留須為 0。
        if(u32(0))throw AzError{87};
        const auto fold=[](std::u16string text){for(auto& c:text)c=unicode_case_unit(c,false);return text;};
        const std::u16string root=std::u16string(1,u'\2')+u"\\system\\currentcontrolset\\services\\eventlog\\security";
        const auto source_name=[&](std::uint64_t address){const auto name=az_text(address);if(name.empty() || name.size()>256 || name.find(u'\\')!=std::u16string::npos)throw AzError{87};return name;};
        const auto installed=[&](const std::u16string& name,std::u16string* display=nullptr)->std::optional<std::map<std::u16string,RegistryValue>>{
            RegistryTransaction transaction(runtime_.registry,registry_file_,&registry_store_cache_,true);if(transaction.error)throw AzError{transaction.error};
            const auto path=root+u"\\"+fold(name);const auto key=runtime_.registry.keys.find(path);if(key==runtime_.registry.keys.end())return std::nullopt;
            if(display){const auto shown=runtime_.registry.display_names.find(path);*display=shown!=runtime_.registry.display_names.end()?shown->second:name;}
            return key->second;};
        const auto levels=[&](const std::u16string& name,bool objects){
            std::vector<std::pair<std::u16string,std::u16string>> list;std::u16string path(1,u'\2');
            for(const auto& [part,display]:std::initializer_list<std::pair<std::u16string_view,std::u16string_view>>{{u"system",u"SYSTEM"},{u"currentcontrolset",u"CurrentControlSet"},
                {u"services",u"Services"},{u"eventlog",u"EventLog"},{u"security",u"Security"}}){path+=u"\\";path+=part;list.emplace_back(path,std::u16string(display));}
            path+=u"\\"+fold(name);list.emplace_back(path,name);if(objects)list.emplace_back(path+u"\\objectnames",u"ObjectNames");return list;};
        const auto string_value=[](std::uint32_t type,const std::u16string& text){auto bytes=utf16_bytes(text);return RegistryValue{type,std::move(bytes),{}};};
        const auto dword_value=[](std::uint32_t value){return RegistryValue{4,{static_cast<std::uint8_t>(value),static_cast<std::uint8_t>(value>>8),static_cast<std::uint8_t>(value>>16),static_cast<std::uint8_t>(value>>24)},{}};};
        const auto value_text=[](const std::map<std::u16string,RegistryValue>& values,std::u16string_view name)->std::optional<std::u16string>{
            const auto found=values.find(std::u16string(name));if(found==values.end() || (found->second.type!=1 && found->second.type!=2))return std::nullopt;
            std::u16string out;for(std::size_t i=0;i+1<found->second.bytes.size();i+=2){const auto c=static_cast<char16_t>(found->second.bytes[i]|(found->second.bytes[i+1]<<8));if(!c)break;out.push_back(c);}return out;};
        const auto value_dword=[](const std::map<std::u16string,RegistryValue>& values,std::u16string_view name){
            const auto found=values.find(std::u16string(name));if(found==values.end() || found->second.type!=4 || found->second.bytes.size()<4)return 0U;
            const auto& b=found->second.bytes;return std::uint32_t{b[0]}|(std::uint32_t{b[1]}<<8)|(std::uint32_t{b[2]}<<16)|(std::uint32_t{b[3]}<<24);};
        // REG_EXPAND_SZ 的環境變數展開（沿用 ExpandEnvironmentStringsW）。
        const auto source_expand=[&](const std::u16string& text)->std::u16string{
            if(text.find(u'%')==std::u16string::npos)return text;
            const auto bytes=utf16_bytes(text);const auto cell=allocate_heap(memory,bytes.size()+65536);if(!cell)throw AzError{8};
            std::u16string expanded=text;
            try{memory.write(GuestAddress{cell},bytes);const auto buffer=cell+bytes.size();
                const auto chars=static_cast<std::uint32_t>(nested_service(state,memory,"kernel32.dll","ExpandEnvironmentStringsW",{cell,buffer,32768}));
                if(chars && chars<=32768)expanded=read_utf16(memory,GuestAddress{buffer},32768);}
            catch(...){(void)free_heap(memory,cell,state);throw;}
            (void)free_heap(memory,cell,state);return expanded;};
        // 來源名稱的跨程序占用：Global 命名空間的具名 mutex（名稱含大小寫摺疊後來源名稱的 FNV-1a 雜湊），已存在時 ERROR_ALREADY_EXISTS。
        const auto source_claim=[&](const std::u16string& name)->std::uint64_t{
            std::uint64_t hash=0xcbf29ce484222325ULL;for(const auto c:fold(name)){hash^=static_cast<std::uint64_t>(c);hash*=0x100000001b3ULL;}
            char buffer[64];std::snprintf(buffer,sizeof buffer,"Global\\x64arm.authz.security-source.%016llx",static_cast<unsigned long long>(hash));
            const auto text=utf16_bytes(utf8_to_utf16(buffer));const auto cell=allocate_heap(memory,text.size());if(!cell)throw AzError{8};
            std::uint64_t mutex=0;std::uint32_t error=0;
            try{memory.write(GuestAddress{cell},text);(void)nested_service(state,memory,"kernel32.dll","SetLastError",{0});
                mutex=nested_service(state,memory,"kernel32.dll","CreateMutexW",{0,0,cell});if(x86_)mutex&=UINT32_MAX;
                error=static_cast<std::uint32_t>(nested_service(state,memory,"kernel32.dll","GetLastError",{}));}
            catch(...){(void)free_heap(memory,cell,state);throw;}
            (void)free_heap(memory,cell,state);
            if(!mutex)throw AzError{error?error:8};
            if(error==183){(void)nested_service(state,memory,"kernel32.dll","CloseHandle",{mutex});throw AzError{183};}
            return mutex;};
        if(symbol=="AuthzInstallSecurityEventSource"){
            // AUTHZ_SOURCE_SCHEMA_REGISTRATION：dwFlags、szEventSourceName、szEventMessageFile、szEventSourceXmlSchemaFile、szEventAccessStringsFile、
            // szExecutableImagePath、pProviderGuid（AUTHZ_MIGRATED_LEGACY_PUBLISHER 時）、dwObjectTypeNameCount、ObjectTypeNames[]{szObjectTypeName, dwOffset}。
            const auto at=arg(1);if(!at)throw AzError{87};const auto field=[&](unsigned i){return memory.load(GuestAddress{at+unit*(1+i)},bits);};
            const auto flags=static_cast<std::uint32_t>(memory.load(GuestAddress{at},32));if(flags&~3U)throw AzError{87};
            const auto name=source_name(field(0));
            // 官方記載的值：szEventMessageFile→EventMessageFile、szEventSourceXmlSchemaFile→XmlSchemaFile、szEventAccessStringsFile→ParameterMessageFile（皆 REG_SZ）。
            std::vector<std::pair<std::u16string,std::optional<RegistryValue>>> values{{u"EventSourceFlags",dword_value(flags)}};
            for(const auto& [index,value_name,type]:std::initializer_list<std::tuple<unsigned,std::u16string_view,std::uint32_t>>{{1,u"EventMessageFile",1},{2,u"XmlSchemaFile",1},
                {3,u"ParameterMessageFile",1},{4,u"ExecutableImagePath",2}})if(const auto pointer=field(index)){const auto text=az_text(pointer);if(text.size()>32767)throw AzError{87};values.emplace_back(std::u16string(value_name),string_value(type,text));}
            if(flags&2U){
                const auto guid=field(5);if(!guid)throw AzError{87};std::array<std::uint8_t,16> id{};memory.read(GuestAddress{guid},id);
                char buffer[40];std::snprintf(buffer,sizeof buffer,"{%02X%02X%02X%02X-%02X%02X-%02X%02X-%02X%02X-%02X%02X%02X%02X%02X%02X}",id[3],id[2],id[1],id[0],id[5],id[4],id[7],id[6],id[8],id[9],id[10],id[11],id[12],id[13],id[14],id[15]);
                values.emplace_back(u"ProviderGuid",string_value(1,utf8_to_utf16(buffer)));
            }
            const auto count_at=at+(x86_?28U:56U),names_at=at+(x86_?32U:64U);const auto count=static_cast<std::uint32_t>(memory.load(GuestAddress{count_at},32));if(count>1024)throw AzError{87};
            std::vector<std::pair<std::u16string,std::optional<RegistryValue>>> objects;
            for(std::uint32_t i=0;i<count;++i){const auto entry=names_at+std::uint64_t{i}*2*unit;const auto type_name=az_text(memory.load(GuestAddress{entry},bits));if(type_name.empty() || type_name.size()>256)throw AzError{87};
                objects.emplace_back(type_name,dword_value(static_cast<std::uint32_t>(memory.load(GuestAddress{entry+unit},32))));}
            const auto all=levels(name,true);std::vector<std::pair<std::u16string,std::u16string>> key_levels(all.begin(),all.end()-1);
            if(const auto error=transaction_registry_edit([&](bool& changed)->std::uint32_t{
                if(runtime_.registry.keys.contains(key_levels.back().first))return 183U; // 同一交易內檢查：已安裝時不寫入
                const auto now=runtime_.system_filetime();
                if(const auto error=edit_registry_values(key_levels.back().first,key_levels,values,false,now))return error;
                if(!objects.empty())if(const auto error=edit_registry_values(all.back().first,all,objects,false,now))return error;
                changed=true;return 0U;}))throw AzError{error};
        }else if(symbol=="AuthzUninstallSecurityEventSource"){
            const auto name=source_name(arg(1));if(!installed(name))throw AzError{2};
            const auto all=levels(name,false);if(const auto error=update_registry_values(all.back().first,{},{},true))throw AzError{error};
        }else if(symbol=="AuthzEnumerateSecurityEventSources"){
            // (dwFlags, Buffer, pdwCount, pdwLength)：Buffer 為固定大小的 AUTHZ_SOURCE_SCHEMA_REGISTRATION 陣列（ObjectTypeNames 不展開，數量為 0），字串與 GUID 接在陣列後；
            // *pdwLength 輸入為緩衝區大小、輸出為所需大小；不足時 ERROR_INSUFFICIENT_BUFFER。
            if(!arg(2) || !arg(3))throw AzError{87};memory.check(GuestAddress{arg(2)},4,Access::Write);memory.check(GuestAddress{arg(3)},4,Access::Write);
            std::vector<std::pair<std::u16string,std::map<std::u16string,RegistryValue>>> sources;
            {RegistryTransaction transaction(runtime_.registry,registry_file_,&registry_store_cache_,true);if(transaction.error)throw AzError{transaction.error};
                const auto prefix=root+u"\\";auto& registry=runtime_.registry;
                for(auto item=registry.keys.lower_bound(prefix);item!=registry.keys.end() && item->first.starts_with(prefix);++item){
                    if(item->first.find(u'\\',prefix.size())!=std::u16string::npos)continue;
                    sources.emplace_back(registry.display_names.contains(item->first)?registry.display_names.at(item->first):item->first.substr(prefix.size()),item->second);}}
            const unsigned record=x86_?40U:80U;Block block;block.reserve(sources.size()*record,unit);
            for(std::size_t i=0;i<sources.size();++i){
                const auto base=i*record;const auto& [name,values]=sources[i];
                block.set(base,value_dword(values,u"eventsourceflags"),4);
                const auto put_text=[&](unsigned index,const std::optional<std::u16string>& text){if(!text)return;auto bytes=utf16_bytes(*text);
                    const auto at=block.reserve(bytes.size(),2);std::copy(bytes.begin(),bytes.end(),block.bytes.begin()+static_cast<std::ptrdiff_t>(at));block.pointers.push_back({base+unit*(1+index),at});};
                put_text(0,name);put_text(1,value_text(values,u"eventmessagefile"));put_text(2,value_text(values,u"xmlschemafile"));
                put_text(3,value_text(values,u"parametermessagefile"));put_text(4,value_text(values,u"executableimagepath"));
                if(const auto guid=value_text(values,u"providerguid");guid && guid->size()==38){
                    std::array<std::uint8_t,16> id{};bool valid=true;const auto text=utf16_to_utf8(*guid);
                    const auto hex_byte=[&](std::size_t at){unsigned value=0;if(std::sscanf(text.c_str()+at,"%2x",&value)!=1)valid=false;return static_cast<std::uint8_t>(value);};
                    for(const auto& [index,at]:std::initializer_list<std::pair<unsigned,std::size_t>>{{3,1},{2,3},{1,5},{0,7},{5,10},{4,12},{7,15},{6,17},{8,20},{9,22},{10,25},{11,27},{12,29},{13,31},{14,33},{15,35}})id[index]=hex_byte(at);
                    if(valid){const auto at=block.reserve(16,4);std::copy(id.begin(),id.end(),block.bytes.begin()+static_cast<std::ptrdiff_t>(at));block.pointers.push_back({base+unit*6,at});}
                }
            }
            const auto size=static_cast<std::uint32_t>(block.bytes.size());const auto capacity=static_cast<std::uint32_t>(memory.load(GuestAddress{arg(3)},32));
            memory.store(GuestAddress{arg(2)},32,sources.size());memory.store(GuestAddress{arg(3)},32,size);
            if(size && (capacity<size || !arg(1)))throw AzError{122};
            if(size){for(const auto& [at,target]:block.pointers)block.set(at,arg(1)+target,unit);memory.check(GuestAddress{arg(1)},size,Access::Write);memory.write(GuestAddress{arg(1)},block.bytes);}
        }else if(symbol=="AuthzRegisterSecurityEventSource"){
            // (dwFlags, szEventSourceName, phEventProvider)：需要已啟用的 SeAuditPrivilege；來源必須已安裝；沒有 AUTHZ_ALLOW_MULTIPLE_SOURCE_INSTANCES 時同一程序只能登記一次。
            const auto name=source_name(arg(1));az_out(arg(2));if(!az_effective().has_privilege(21,true))throw AzError{1314};
            std::u16string display;const auto values=installed(name,&display);if(!values)throw AzError{1168};const auto flags=value_dword(*values,u"eventsourceflags");
            // ExecutableImagePath：只有該映像可以登記（展開環境變數後與目前程序的完整映像路徑不分大小寫比對）。
            if(const auto image=value_text(*values,u"executableimagepath");image && !image->empty()){
                std::u16string current;if(process_image_path(memory,process_id(),current) || fold(source_expand(*image))!=fold(current))throw AzError{5};
            }
            AuthzObject source;source.kind=az_source;source.flags=flags;source.strings.push_back(display);
            // 沒有 AUTHZ_ALLOW_MULTIPLE_SOURCE_INSTANCES 時全系統只能登記一次：以跨程序具名 mutex 占用來源名稱（程序結束時隨 handle 釋放），handle 存於 server。
            if(!(flags&1U))source.server=source_claim(name);
            const auto claim=source.server;
            try{memory.store(GuestAddress{arg(2)},bits,az_create(std::move(source)));}
            catch(...){if(claim)(void)nested_service(state,memory,"kernel32.dll","CloseHandle",{claim});throw;}
        }else{
            // AuthzUnregisterSecurityEventSource(dwFlags, phEventProvider)：釋放並把 *phEventProvider 設為 NULL。
            if(!arg(1))throw AzError{87};memory.check(GuestAddress{arg(1)},unit,Access::Write);const auto provider=memory.load(GuestAddress{arg(1)},bits);
            const auto claim=az_object(provider,az_source).server;az_release(provider,az_source);memory.store(GuestAddress{arg(1)},bits,0);
            if(claim)(void)nested_service(state,memory,"kernel32.dll","CloseHandle",{claim});
        }
    }else if(symbol=="AuthzReportSecurityEvent" || symbol=="AuthzReportSecurityEventFromParams"){
        // (dwFlags, hEventProvider, dwAuditId, pUserSid, dwCount, ...)：可變參數為 dwCount 組「AUDIT_PARAM_TYPE（低 8 位元為型別，其餘為 AP_* 格式旗標）＋值」；
        // FromParams 的第 5 個參數為 AUDIT_PARAMS {Length, Flags, Count, AUDIT_PARAM*}，AUDIT_PARAM {Type, Length, Flags, Data0, Data1}。
        // dwFlags 只有 APF_AuditSuccess 1；pUserSid 為 NULL 時使用呼叫端權杖的使用者。字串依型別轉成文字後寫入 Security 記錄（來源為登記的名稱）。
        // FromParams 的 dwFlags 依文件保留：成功／失敗取自 AUDIT_PARAMS.Flags（與 dwFlags 的 APF_AuditSuccess 取聯集），只驗證 Flags。
        const bool params=symbol.ends_with("FromParams");const auto flags=u32(0);if(!params && (flags&~1U))throw AzError{87};
        const auto& source=az_object(arg(1),az_source);const auto source_display=source.strings[0];
        const auto user=arg(3)?read_sid(memory,arg(3)):az_effective().user.sid;
        std::uint32_t count=0,audit_flags=0;std::uint64_t list=0;
        if(params){if(!arg(4))throw AzError{87};audit_flags=static_cast<std::uint32_t>(memory.load(GuestAddress{arg(4)+4},32));if(audit_flags&~1U)throw AzError{87};
            count=static_cast<std::uint32_t>(memory.load(GuestAddress{arg(4)+8},16));list=memory.load(GuestAddress{arg(4)+(x86_?12U:16U)},bits);if(count && !list)throw AzError{87};}
        else count=u32(4);
        if(count>32)throw AzError{87};
        // 可變參數：x64 每個值一格；x86 每格 4 位元組，64 位元值（LUID、FILETIME、ULONGLONG）佔兩格。
        unsigned slot=5;const auto next=[&](){return arg(slot++);};
        const auto next64=[&]()->std::uint64_t{if(!x86_)return next();const auto low=next()&UINT32_MAX;const auto high=next()&UINT32_MAX;return low|(high<<32);};
        const auto time_text=[](std::uint64_t filetime){
            const auto ticks=filetime%10000000ULL;std::int64_t seconds=static_cast<std::int64_t>(filetime/10000000ULL)-11644473600LL;
            std::int64_t days=seconds>=0?seconds/86400:(seconds-86399)/86400;const auto rest=seconds-days*86400;
            days+=719468;const auto era=(days>=0?days:days-146096)/146097;const auto doe=days-era*146097;const auto yoe=(doe-doe/1460+doe/36524-doe/146096)/365;
            const auto doy=doe-(365*yoe+yoe/4-yoe/100);const auto mp=(5*doy+2)/153;const auto day=doy-(153*mp+2)/5+1;const auto month=mp<10?mp+3:mp-9;const auto year=yoe+era*400+(month<=2?1:0);
            char buffer[48];std::snprintf(buffer,sizeof buffer,"%04lld-%02lld-%02lldT%02lld:%02lld:%02lld.%07lluZ",static_cast<long long>(year),static_cast<long long>(month),static_cast<long long>(day),
                static_cast<long long>(rest/3600),static_cast<long long>(rest/60%60),static_cast<long long>(rest%60),static_cast<unsigned long long>(ticks));return utf8_to_utf16(buffer);};
        const auto guid_text=[&](std::uint64_t address){if(!address)return std::u16string(u"-");std::array<std::uint8_t,16> id{};memory.read(GuestAddress{address},id);
            char buffer[40];std::snprintf(buffer,sizeof buffer,"{%02x%02x%02x%02x-%02x%02x-%02x%02x-%02x%02x-%02x%02x%02x%02x%02x%02x}",id[3],id[2],id[1],id[0],id[5],id[4],id[7],id[6],id[8],id[9],id[10],id[11],id[12],id[13],id[14],id[15]);return utf8_to_utf16(buffer);};
        const auto luid_text=[](std::uint64_t value){char buffer[24];std::snprintf(buffer,sizeof buffer,"0x%llx",static_cast<unsigned long long>(value));return utf8_to_utf16(buffer);};
        std::vector<std::u16string> values;
        // APT_LogonId 展開成帳戶名稱、網域、LogonID 三個字串，APT_LogonIdWithSid 為 SID、帳戶名稱、網域、LogonID 四個；帳戶取自 AuthenticationId
        // 相同的權杖，找不到時填 "-"。
        const auto logon_strings=[&](std::uint64_t luid,bool with_sid){
            std::u16string sid_text(u"-"),account(u"-"),domain(u"-");
            for(const auto& entry:runtime_.token_objects){
                const auto& item=entry.second;if(item.authentication_id!=luid)continue;
                sid_text=utf8_to_utf16(sid_string(item.user.sid));
                if(const auto identity=security::resolve_account(std::span<const std::uint8_t>(item.user.sid),runtime_.token_objects.at(1).user.sid)){
                    if(!identity->name.empty())account=utf8_to_utf16(identity->name);
                    if(!identity->domain.empty())domain=utf8_to_utf16(identity->domain);
                }
                break;
            }
            if(with_sid)values.push_back(sid_text);
            values.push_back(account);values.push_back(domain);values.push_back(luid_text(luid));};
        for(std::uint32_t i=0;i<count;++i){
            std::uint32_t type_flags=0;std::uint64_t data0=0,data1=0;
            if(params){const auto at=list+std::uint64_t{i}*(x86_?20U:32U);type_flags=static_cast<std::uint32_t>(memory.load(GuestAddress{at},32))|static_cast<std::uint32_t>(memory.load(GuestAddress{at+8},32));
                data0=memory.load(GuestAddress{at+(x86_?12U:16U)},bits);data1=memory.load(GuestAddress{at+(x86_?16U:24U)},bits);}
            else type_flags=static_cast<std::uint32_t>(next());
            const auto type=type_flags&0xffU,format=type_flags&~0xffU;
            const auto wide=[&]()->std::uint64_t{if(!params)return next64();return x86_?((data0&UINT32_MAX)|((data1&UINT32_MAX)<<32)):data0;};
            const auto pointer=[&]()->std::uint64_t{return params?data0:next();};
            switch(type){
                case 1:values.push_back(u"-");break;                                                     // APT_None
                case 2:{const auto text=pointer();values.push_back(text?read_utf16(memory,GuestAddress{text},0x8000):u"-");break;} // APT_String
                case 3:{const auto value=static_cast<std::uint32_t>(params?data0:next());values.push_back((format&0x300U)?az_hex(value):utf8_to_utf16(std::to_string(value)));break;} // APT_Ulong
                case 4:values.push_back(az_hex(pointer()));break;                                        // APT_Pointer
                case 5:{const auto sid=pointer();values.push_back(sid?utf8_to_utf16(sid_string(read_sid(memory,sid))):u"-");break;} // APT_Sid
                case 6:{                                                                                 // APT_LogonId：AP_PrimaryLogonId／AP_ClientLogonId 不帶值，取自權杖
                    if(format&0x300U){logon_strings((format&0x200U?az_effective():runtime_.token_objects.at(1)).authentication_id,false);break;}
                    std::uint64_t value=0;if(params)value=(data0&UINT32_MAX)|((data1&UINT32_MAX)<<32);else value=next64();logon_strings(value,false);break;}
                case 7:{                                                                                 // APT_ObjectTypeList：AUDIT_OBJECT_TYPES*（Count、Flags、AUDIT_OBJECT_TYPE*）
                    const auto types=pointer();std::u16string text;
                    if(types){const auto entries=static_cast<std::uint32_t>(memory.load(GuestAddress{types},16));const auto array=memory.load(GuestAddress{types+unit},bits);
                        if(entries>256 || (entries && !array))throw AzError{87};
                        for(std::uint32_t j=0;j<entries;++j){const auto at=array+std::uint64_t{j}*24;if(!text.empty())text+=u" ";text+=guid_text(at)+u":"+az_hex(memory.load(GuestAddress{at+20},32));}}
                    values.push_back(text.empty()?u"-":text);break;}
                case 8:values.push_back(luid_text(wide()));break;                                        // APT_Luid
                case 9:values.push_back(guid_text(pointer()));break;                                     // APT_Guid
                case 10:values.push_back(time_text(wide()));break;                                       // APT_Time
                case 11:{const auto value=wide();values.push_back((format&0x100U)?az_hex(value):utf8_to_utf16(std::to_string(value)));break;} // APT_Int64
                case 12:{                                                                                // APT_IpAddress：AUDIT_IP_ADDRESS*（SOCKADDR_STORAGE），位址與連接埠兩個字串
                    const auto address=pointer();std::u16string ip_text(u"-"),port_text(u"-");
                    if(address){
                        std::array<std::uint8_t,28> raw{};memory.read(GuestAddress{address},raw);
                        const auto family=static_cast<unsigned>(raw[0]|(raw[1]<<8));const auto port=static_cast<unsigned>((raw[2]<<8)|raw[3]);
                        if(family==2){char buffer[24];std::snprintf(buffer,sizeof buffer,"%u.%u.%u.%u",raw[4],raw[5],raw[6],raw[7]);ip_text=utf8_to_utf16(buffer);port_text=utf8_to_utf16(std::to_string(port));}
                        else if(family==23){std::string text;for(unsigned j=0;j<16;j+=2){char part[8];std::snprintf(part,sizeof part,j?":%x":"%x",static_cast<unsigned>((raw[8+j]<<8)|raw[9+j]));text+=part;}
                            ip_text=utf8_to_utf16(text);port_text=utf8_to_utf16(std::to_string(port));}
                    }
                    values.push_back(ip_text);values.push_back(port_text);break;}
                case 13:{                                                                                // APT_LogonIdWithSid：只有 LUID，SID 取自該登入工作階段
                    const std::uint64_t value=params?((data0&UINT32_MAX)|((data1&UINT32_MAX)<<32)):next64();logon_strings(value,true);break;}
                default:throw AzError{87};
            }
        }
        const bool success=((flags|audit_flags)&1U)!=0;
        if(az_policy(success))if(const auto error=security_audit_event(u32(2),success,12290,values,user,source_display))throw AzError{error};
    }else throw AzError{120};
    }catch(const AzError& error){audit_error=error.code;}
     catch(const SecurityDescriptorError& error){audit_error=error.code?error.code:87;}
     catch(const std::invalid_argument&){audit_error=87;}
}
