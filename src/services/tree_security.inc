// TreeSetNamedSecurityInfoW(pObjectName, ObjectType, SecurityInfo, pOwner, pGroup, pDacl, pSacl, dwAction, fnProgress, ProgressInvokeSetting, Args)
// TreeResetNamedSecurityInfoW(…, pSacl, KeepExplicit, fnProgress, ProgressInvokeSetting, Args)
// 把安全性資訊套用到根物件並傳播到整棵樹。dwAction：TREE_SEC_INFO_SET 1、RESET 2、RESET_KEEP_EXPLICIT 3。
// 根物件由 SetNamedSecurityInfoW 設定（它已把可繼承的 ACE 傳播到子物件並保留子物件的明確 ACE）；RESET 再把每個子物件的 DACL 換成
// 只含繼承項（空 DACL＋UNPROTECTED_DACL_SECURITY_INFORMATION）。fnProgress(pObjectName, Status, pInvokeSetting, Args, SecuritySet)：
// ProgressInvokeNever 1、EveryObject 2、OnError 3、CancelOperation 4、RetryOperation 5、PrePostError 6。
// 範圍：SE_FILE_OBJECT（1）走訪整棵目錄樹；SE_REGISTRY_KEY（4）只處理根機碼（其傳播由登錄安全性實作負責）。回傳 Win32 錯誤碼。
if(service.symbol=="TreeSetNamedSecurityInfoW" || service.symbol=="TreeResetNamedSecurityInfoW")
return nested_continuation(state,memory,"安全性樹狀套用",[this,service](GuestState& s,GuestMemory& m)->service_callback::Task<std::optional<std::uint32_t>>{
    const WindowsCall call(s,m,service);
    const auto done=[&](std::uint32_t error){call.return_to(s,error);return std::optional<std::uint32_t>{};};
    struct Scratch {WindowsServices& self;GuestState& state;GuestMemory& memory;std::uint64_t base{};~Scratch(){if(base)(void)self.free_heap(memory,base,state);}} scratch{*this,s,m};
    try{
        const bool reset_api=service.symbol.starts_with("TreeReset");
        const auto type=static_cast<std::uint32_t>(call(1)),info=static_cast<std::uint32_t>(call(2));
        const auto action=reset_api?(call(7)?3U:2U):static_cast<std::uint32_t>(call(7));
        const auto progress=call(8);auto setting=static_cast<std::uint32_t>(call(9));const auto context=call(10);
        if(!call(0) || !info || action<1 || action>3 || (type!=1 && type!=4))co_return done(87);
        if(progress && (setting<1 || setting>6))co_return done(87);
        if(!progress)setting=1;
        const auto root=read_utf16(m,GuestAddress{call(0)},32767);if(root.empty())co_return done(87);
        constexpr std::size_t path_capacity=32768; // WIN32_FIND_DATAW（592 位元組）放在暫存區開頭
        const std::size_t setting_at=600,acl_at=608,path_at=624;
        scratch.base=allocate_heap(m,path_at+path_capacity*2);if(!scratch.base)co_return done(8);
        const auto base=scratch.base;
        m.store(GuestAddress{base+acl_at},64,0x0000000000080002ULL); // 空 ACL：AclRevision 2、AclSize 8、AceCount 0
        const auto set_security=resolve("advapi32.dll","SetNamedSecurityInfoW").value;
        const auto put_path=[&](const std::u16string& path){
            std::vector<std::uint8_t> bytes((path.size()+1)*2);for(std::size_t i=0;i<path.size();++i){bytes[i*2]=static_cast<std::uint8_t>(path[i]);bytes[i*2+1]=static_cast<std::uint8_t>(path[i]>>8);}
            m.write(GuestAddress{base+path_at},bytes);};
        std::uint32_t first_error=0;bool cancelled=false;
        // 依設定回呼進度。
        const auto report=[&](std::uint64_t name_at,std::uint32_t error)->service_callback::Task<bool>{
            // 回傳 true 表示要重試。
            if(!progress || setting==1 || setting==4 || (setting==3 && !error))co_return false;
            m.store(GuestAddress{base+setting_at},32,setting);
            (void)co_await service_callback::call(progress,{name_at,error,base+setting_at,context,error?0U:1U});
            const auto next=static_cast<std::uint32_t>(m.load(GuestAddress{base+setting_at},32));
            if(next==5)co_return true;
            if(next==4)cancelled=true;else if(next>=1 && next<=6)setting=next;
            co_return false;
        };
        // 根物件。
        for(unsigned attempt=0;;++attempt){
            const auto error=static_cast<std::uint32_t>(co_await service_callback::call(set_security,{call(0),type,info,call(3),call(4),call(5),call(6)}));
            const bool retry=co_await report(call(0),error);
            if(retry && attempt<16)continue;
            if(error)co_return done(error);
            break;
        }
        if(cancelled)co_return done(1223);
        const bool reset_children=action==2 && (info&4U);
        const bool walk=type==1 && (reset_children || (progress && setting!=1));
        if(walk){
            const auto find_first=resolve("kernel32.dll","FindFirstFileW").value,find_next=resolve("kernel32.dll","FindNextFileW").value,find_close=resolve("kernel32.dll","FindClose").value;
            const std::uint64_t invalid=x86_?0xffffffffULL:~0ULL;
            std::vector<std::u16string> pending{root};std::size_t visited=0;
            while(!pending.empty() && !cancelled){
                auto directory=std::move(pending.back());pending.pop_back();
                while(directory.size()>3 && (directory.back()==u'\\' || directory.back()==u'/'))directory.pop_back();
                const auto pattern=directory+(directory.back()==u'\\'?u"*":u"\\*");
                if(pattern.size()+1>path_capacity)continue;
                put_path(pattern);
                const auto handle=co_await service_callback::call(find_first,{base+path_at,base});
                if((handle&invalid)==invalid)continue; // 不是目錄或無法列舉
                std::vector<std::pair<std::u16string,bool>> children;
                for(;;){
                    const auto attributes=static_cast<std::uint32_t>(m.load(GuestAddress{base},32));
                    const auto name=read_utf16(m,GuestAddress{base+44},260);
                    if(name!=u"." && name!=u".." && !name.empty() && !(attributes&0x400U))children.emplace_back(name,(attributes&0x10U)!=0);
                    if(!(co_await service_callback::call(find_next,{handle,base})))break;
                }
                (void)co_await service_callback::call(find_close,{handle});
                for(const auto& [name,is_directory]:children){
                    if(cancelled)break;
                    if(++visited>1000000)throw std::bad_alloc{};
                    const auto path=directory+(directory.back()==u'\\'?u"":u"\\")+name;
                    if(path.size()+1>path_capacity){if(!first_error)first_error=206;continue;}
                    for(unsigned attempt=0;;++attempt){
                        put_path(path);
                        const auto error=reset_children?static_cast<std::uint32_t>(co_await service_callback::call(set_security,{base+path_at,1,0x20000004U,0,0,base+acl_at,0})):0U;
                        put_path(path); // 巢狀呼叫期間沒有其他寫入者；回呼前保證名稱仍是這個物件
                        const bool retry=co_await report(base+path_at,error);
                        if(retry && attempt<16)continue;
                        if(error && !first_error)first_error=error;
                        break;
                    }
                    if(is_directory)pending.push_back(path);
                }
            }
        }
        co_return done(cancelled?1223U:first_error);
    }catch(const MemoryFault&){co_return done(998);}catch(const std::bad_alloc&){co_return done(8);}
});
