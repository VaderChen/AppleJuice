// 檔案關聯處理常式（shell32）：SHCreateAssociationRegistration（IApplicationAssociationRegistration）、SHAssocEnumHandlers、
// SHAssocEnumHandlersForProtocolByApplication（IEnumAssocHandlers／IAssocHandler／IAssocHandlerInvoker）。
// 查詢沿用 query_association（與 AssocQueryString 相同的 UserChoice／ProgID／Applications 規則），啟動沿用 ShellExecuteExW（SEE_MASK_CLASSNAME），
// 項目路徑沿用 SHCreateShellItemArrayFromDataObject。使用者預設值寫入沙箱登錄的 UserChoice（不計算 Windows 8 起的雜湊，query_association
// 直接採用），因此 SetAppAsDefault／ClearUserAssociations 依 Windows 7 的語義生效。所有登錄存取都經 advapi32 服務（沙箱登錄與 WOW64 檢視）。
std::optional<std::uint32_t> WindowsServices::invoke_assoc_handlers(GuestState& state,GuestMemory& memory,const WindowsServiceDescriptor& service){
    const WindowsCall arg(state,memory,service);const auto name=service.symbol;const auto family=service.family;
    const unsigned unit=x86_?4U:8U;const auto bits=static_cast<std::uint8_t>(unit*8);
    const auto done=[&](std::uint64_t value)->std::optional<std::uint32_t>{arg.return_to(state,value);return {};};
    const auto host=[&](std::string_view dll,std::string_view symbol,std::initializer_list<std::uint64_t> args){return nested_service(state,memory,dll,symbol,args);};
    constexpr std::uint32_t pointer_error=0x80004003U,no_interface=0x80004002U,no_memory=0x8007000eU,no_association=0x80070483U; // invalid 沿用本檔的 E_INVALIDARG
    const std::uint64_t classes_root=x86_?0x80000000ULL:0xffffffff80000000ULL,current_user=classes_root+1,local_machine=classes_root+2;
    using Guid16=std::array<std::uint8_t,16>;
    constexpr Guid16 unknown{0,0,0,0,0,0,0,0,0xc0,0,0,0,0,0,0,0x46};
    constexpr Guid16 registration_iid{0x0a,0x0b,0x53,0x4e,0x11,0xe6,0x77,0x4c,0xa3,0xac,0x90,0x31,0xd0,0x22,0x28,0x1b}; // IApplicationAssociationRegistration
    constexpr Guid16 enum_iid{0xae,0x10,0x38,0x97,0x99,0x95,0x88,0x4b,0x9e,0x4d,0x6e,0xe9,0x8c,0x95,0x52,0xda};         // IEnumAssocHandlers
    constexpr Guid16 handler_iid{0xac,0x61,0x40,0xf0,0x59,0x16,0x3f,0x4a,0xa9,0x54,0x77,0x5a,0xa5,0x7f,0xc0,0x83};      // IAssocHandler
    constexpr Guid16 invoker_iid{0xab,0x8c,0x21,0x92,0xaa,0xec,0x35,0x43,0x81,0x33,0x80,0x7f,0xd2,0x34,0xc2,0xee};      // IAssocHandlerInvoker
    static constexpr std::array<std::string_view,4> families{"internal-assoc-registration","internal-assoc-enum","internal-assoc-handler","internal-assoc-invoker"};
    // ASSOCIATIONTYPE 對應的 Capabilities 子機碼：AT_FILEEXTENSION 0、AT_URLPROTOCOL 1、AT_STARTMENUCLIENT 2、AT_MIMETYPE 3。
    static constexpr std::array<std::u16string_view,4> capability_keys{u"\\FileAssociations",u"\\URLAssociations",u"\\StartMenu",u"\\MimeAssociations"};
    const auto fold=[](std::u16string text){for(auto& c:text)c=unicode_case_unit(c,false);return text;};
    const auto create=[&](std::uint32_t kind,AssocComObject object)->std::uint64_t{
        if(assoc_objects_.size()>=65536)throw std::bad_alloc();
        auto& table=assoc_vtables_[kind];
        if(!table){
            std::vector<std::string_view> methods;for(const auto& entry:path_service_descriptors())if(entry.family==families[kind])methods.push_back(entry.symbol);
            const auto address=runtime_allocate(memory,{},methods.size()*unit);if(!address)throw std::bad_alloc();
            for(std::size_t i=0;i<methods.size();++i)memory.store(GuestAddress{address+i*unit},bits,resolve(families[kind],methods[i]).value);table=address;
        }
        const auto instance=allocate_heap(memory,unit);if(!instance)throw std::bad_alloc();
        memory.store(GuestAddress{instance},bits,table);object.kind=kind;assoc_objects_.emplace(instance,std::move(object));return instance;};
    const auto co_task_text=[&](const std::u16string& text,std::uint64_t out)->std::uint32_t{
        const auto bytes=utf16_bytes(text);auto block=host("ole32.dll","CoTaskMemAlloc",{bytes.size()});if(x86_)block&=UINT32_MAX;if(!block)return no_memory;
        memory.write(GuestAddress{block},bytes);memory.store(GuestAddress{out},bits,block);return 0;};
    // 登錄字串值（RRF_RT_REG_SZ，REG_EXPAND_SZ 會展開）；不存在或為空字串時為 nullopt。
    const auto reg_text=[&](std::uint64_t root,const std::u16string& key,std::u16string_view value)->std::optional<std::u16string>{
        GuestScratch temporary(*this,memory,state);constexpr std::uint32_t capacity=8192;
        const auto path=temporary.text(key),field=temporary.text(value),data=temporary.allocate(capacity),size=temporary.allocate(4);
        if(!path || !field || !data || !size)throw std::bad_alloc();
        memory.store(GuestAddress{size},32,capacity);
        if(host("advapi32.dll","RegGetValueW",{root,path,field,2,0,data,size})&UINT32_MAX)return std::nullopt;
        auto text=read_utf16_counted(memory,GuestAddress{data},std::min<std::uint32_t>(static_cast<std::uint32_t>(memory.load(GuestAddress{size},32)),capacity)/2);
        while(!text.empty() && !text.back())text.pop_back();if(text.empty())return std::nullopt;return text;};
    const auto reg_exists=[&](std::uint64_t root,const std::u16string& key,std::u16string_view value){
        GuestScratch temporary(*this,memory,state);const auto path=temporary.text(key),field=temporary.text(value),size=temporary.allocate(4);
        if(!path || !field || !size)throw std::bad_alloc();memory.store(GuestAddress{size},32,0);
        return (host("advapi32.dll","RegGetValueW",{root,path,field,0xffff,0,0,size})&UINT32_MAX)==0;};
    // 子機碼（values=false）或值名稱（values=true）清單，最多 4096 項。
    const auto reg_names=[&](std::uint64_t root,const std::u16string& key,bool values){
        std::vector<std::u16string> out;GuestScratch temporary(*this,memory,state);constexpr std::uint32_t capacity=16384;
        const auto path=temporary.text(key),slot=temporary.allocate(unit),buffer=temporary.allocate(2*capacity),length=temporary.allocate(4);
        if(!path || !slot || !buffer || !length)throw std::bad_alloc();
        memory.store(GuestAddress{slot},bits,0);
        if(host("advapi32.dll","RegOpenKeyExW",{root,path,0,0x20019,slot})&UINT32_MAX)return out; // KEY_READ
        const auto opened=memory.load(GuestAddress{slot},bits);
        for(std::uint32_t i=0;i<4096;++i){
            memory.store(GuestAddress{length},32,capacity);
            const auto status=static_cast<std::uint32_t>(values?host("advapi32.dll","RegEnumValueW",{opened,i,buffer,length,0,0,0,0}):host("advapi32.dll","RegEnumKeyExW",{opened,i,buffer,length,0,0,0,0}));
            if(status==259)break; // ERROR_NO_MORE_ITEMS
            if(status)continue;
            out.push_back(read_utf16_counted(memory,GuestAddress{buffer},std::min<std::uint32_t>(static_cast<std::uint32_t>(memory.load(GuestAddress{length},32)),capacity)));
        }
        (void)host("advapi32.dll","RegCloseKey",{opened});return out;};
    const auto reg_set=[&](std::uint64_t root,const std::u16string& key,std::u16string_view value,const std::u16string& text)->std::uint32_t{
        GuestScratch temporary(*this,memory,state);const auto path=temporary.text(key),field=temporary.text(value),data=temporary.text(text);if(!path || !field || !data)throw std::bad_alloc();
        const auto status=static_cast<std::uint32_t>(host("advapi32.dll","RegSetKeyValueW",{root,path,field,1,data,(text.size()+1)*2}));return status?0x80070000U|(status&0xffffU):0U;};
    const auto notify=[&]{(void)host("shell32.dll","SHChangeNotify",{0x08000000U,0,0,0});}; // SHCNE_ASSOCCHANGED
    // 查詢字串：副檔名須以點開頭；任何型別都不可含反斜線（避免組成其他登錄路徑）。
    const auto valid_query=[](const std::u16string& query,std::uint32_t type){
        if(query.empty() || query.find(u'\\')!=query.npos)return false;return type!=0 || (query.size()>1 && query.front()==u'.');};
    const auto user_choice_key=[](std::uint32_t type,const std::u16string& query)->std::u16string{
        switch(type){
        case 0:return u"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\FileExts\\"+query+u"\\UserChoice";
        case 1:return u"Software\\Microsoft\\Windows\\Shell\\Associations\\UrlAssociations\\"+query+u"\\UserChoice";
        case 3:return u"Software\\Microsoft\\Windows\\Shell\\Associations\\MIMEAssociations\\"+query+u"\\UserChoice";
        default:return u"Software\\Clients\\"+query;
        }};
    // ASSOCIATIONLEVEL：AL_MACHINE 0 只看 HKLM\Software\Classes，AL_USER 2 只看使用者（UserChoice 與 HKCU\Software\Classes），
    // AL_EFFECTIVE 1 依 Windows 的順序：使用者選擇優先，其次合併的 HKEY_CLASSES_ROOT。
    const auto class_root=[&](std::uint32_t level){return level==0?local_machine:level==2?current_user:classes_root;};
    const auto class_prefix=[](std::uint32_t level){return std::u16string(level==1?u"":u"Software\\Classes\\");};
    const auto extension_default=[&](const std::u16string& extension,std::uint32_t level)->std::optional<std::u16string>{
        if(level!=0)if(auto choice=reg_text(current_user,user_choice_key(0,extension),u"ProgId"))return choice;
        return reg_text(class_root(level),class_prefix(level)+extension,u"");};
    const auto current_default=[&](const std::u16string& query,std::uint32_t type,std::uint32_t level)->std::optional<std::u16string>{
        if(type==0)return extension_default(query,level);
        if(type==2){
            if(level!=0)if(auto value=reg_text(current_user,u"Software\\Clients\\"+query,u""))return value;
            if(level!=2)return reg_text(local_machine,u"Software\\Clients\\"+query,u"");
            return std::nullopt;
        }
        if(level!=0)if(auto choice=reg_text(current_user,user_choice_key(type,query),u"ProgId"))return choice;
        if(type==3){
            // MIME 類型：Content Type 的 Extension，再依該副檔名的預設值。
            const auto extension=reg_text(class_root(level),class_prefix(level)+u"MIME\\Database\\Content Type\\"+query,u"Extension");
            if(!extension || !valid_query(*extension,0))return std::nullopt;return extension_default(*extension,level);
        }
        // URL 通訊協定：類別機碼有 URL Protocol 值時，通訊協定名稱本身就是 ProgID。
        if(reg_exists(class_root(level),class_prefix(level)+query,u"URL Protocol"))return query;
        return std::nullopt;};
    // RegisteredApplications（HKLM 優先，其次 HKCU）的值是同一根機碼下 Capabilities 機碼的路徑。
    const auto capabilities=[&](const std::u16string& app)->std::optional<std::pair<std::uint64_t,std::u16string>>{
        if(app.empty())return std::nullopt;
        for(const auto root:{local_machine,current_user})if(auto path=reg_text(root,u"Software\\RegisteredApplications",app))return std::pair{root,*path};
        return std::nullopt;};
    const auto set_default=[&](std::uint32_t type,const std::u16string& query,const std::u16string& value)->std::uint32_t{
        return type==2?reg_set(current_user,u"Software\\Clients\\"+query,u"",value):reg_set(current_user,user_choice_key(type,query),u"ProgId",value);};
    // 處理常式：flags 0 時 source 為 ProgID，flags 2（ASSOCF_INIT_BYEXENAME）時為 Applications 下的執行檔名稱。
    const auto class_name=[](const AssocHandlerEntry& entry){return entry.flags?u"Applications\\"+entry.source:entry.source;};
    try{
        // 續行完成後 API 會以進入點狀態重入一次取回結果：Release 已在第一次進入時刪除物件、CreateInvoker 已建立啟動器並寫入輸出，
        // 重入時不可再查表、刪除或建立（否則回 RPC_E_DISCONNECTED 並殘留已完成的續行，或洩漏第一個啟動器）。
        for(const std::string_view kind:{"AssocInvokerRelease","AssocCreateInvoker","AssocHandlerInvoke"})
            if(service_callback::completed(this,threads_.current,kind,state))
                return nested_continuation(state,memory,kind,[](GuestState&,GuestMemory&)->service_callback::Task<std::optional<std::uint32_t>>{
                    throw HostCallFault("關聯處理常式續行不應重新建立");});
        if(name=="SHCreateAssociationRegistration"){
            // (riid, ppv)
            if(!arg(1))return done(pointer_error);memory.store(GuestAddress{arg(1)},bits,0);if(!arg(0))return done(invalid);
            Guid16 requested{};memory.read(GuestAddress{arg(0)},requested);if(requested!=registration_iid && requested!=unknown)return done(no_interface);
            memory.store(GuestAddress{arg(1)},bits,create(0,{}));return done(0);
        }
        if(name=="SHAssocEnumHandlers" || name=="SHAssocEnumHandlersForProtocolByApplication"){
            // SHAssocEnumHandlers(副檔名, ASSOC_FILTER, IEnumAssocHandlers**)：推薦的處理常式依序為預設 ProgID、OpenWithProgids（HKCR 與使用者）、
            // OpenWithList（HKCR 子機碼、使用者 MRU 值、PerceivedType 的 SystemFileAssociations）；ASSOC_FILTER_NONE 再加上 HKCR\Applications 中
            // 有命令且沒有 NoOpenWith 的其他程式（不推薦）。SHAssocEnumHandlersForProtocolByApplication(通訊協定, riid, ppv)：
            // 各 RegisteredApplications 的 Capabilities\URLAssociations 中登錄此通訊協定的 ProgID。只保留找得到執行檔的處理常式，最多 512 個。
            const bool protocol=name=="SHAssocEnumHandlersForProtocolByApplication";const auto out=arg(2);
            if(!out)return done(pointer_error);memory.store(GuestAddress{out},bits,0);if(!arg(0))return done(invalid);
            if(protocol){if(!arg(1))return done(invalid);Guid16 requested{};memory.read(GuestAddress{arg(1)},requested);if(requested!=enum_iid && requested!=unknown)return done(no_interface);}
            const auto filter=protocol?1U:static_cast<std::uint32_t>(arg(1));if(filter&~1U)return done(invalid);
            const auto source=read_utf16(memory,GuestAddress{arg(0)},2048);if(!valid_query(source,protocol?1U:0U))return done(invalid);
            AssocComObject enumerator;std::set<std::u16string> seen;
            const auto add=[&](std::u16string handler,std::uint32_t flags,bool recommended){
                // UserChoice／預設 ProgID 可能是 "Applications\執行檔"（MakeDefault 與 Windows 都寫這種格式）：改成以執行檔名稱初始化的項目（flags 2）。
                if(!flags && handler.size()>13 && fold(handler.substr(0,13))==u"applications\\"){handler.erase(0,13);flags=2;}
                if(handler.empty() || handler.find(u'\\')!=handler.npos || enumerator.handlers.size()>=512)return;
                AssocHandlerEntry entry{std::move(handler),source,flags,recommended,protocol};const auto key=fold(class_name(entry));if(seen.contains(key))return;
                std::u16string executable;if(query_association(entry.flags,2,entry.source,u"",executable))return; // ASSOCSTR_EXECUTABLE
                seen.insert(key);enumerator.handlers.push_back(std::move(entry));};
            if(protocol){
                if(auto current=current_default(source,1,1))add(*current,0,true);
                for(const auto root:{local_machine,current_user})for(const auto& app:reg_names(root,u"Software\\RegisteredApplications",true)){
                    if(app.empty())continue;const auto path=reg_text(root,u"Software\\RegisteredApplications",app);if(!path)continue;
                    if(auto progid=reg_text(root,*path+u"\\URLAssociations",source))add(*progid,0,true);
                }
            }else{
                std::u16string progid;if(!query_association(0,20,source,u"",progid))add(progid,0,true); // ASSOCSTR_PROGID
                const std::u16string user=u"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\FileExts\\"+source;
                for(auto& value:reg_names(classes_root,source+u"\\OpenWithProgids",true))add(value,0,true);
                for(auto& value:reg_names(current_user,user+u"\\OpenWithProgids",true))add(value,0,true);
                for(auto& key:reg_names(classes_root,source+u"\\OpenWithList",false))add(key,2,true);
                for(const auto& value:reg_names(current_user,user+u"\\OpenWithList",true))
                    if(!value.empty() && fold(value)!=u"mrulist")if(auto executable=reg_text(current_user,user+u"\\OpenWithList",value))add(*executable,2,true);
                if(auto perceived=reg_text(classes_root,source,u"PerceivedType");perceived && valid_query(*perceived,1))
                    for(auto& key:reg_names(classes_root,u"SystemFileAssociations\\"+*perceived+u"\\OpenWithList",false))add(key,2,true);
                if(!(filter&1U))for(auto& key:reg_names(classes_root,u"Applications",false)){
                    if(key.empty() || seen.contains(fold(u"Applications\\"+key)) || reg_exists(classes_root,u"Applications\\"+key,u"NoOpenWith"))continue;add(key,2,false);}
            }
            memory.store(GuestAddress{out},bits,create(1,std::move(enumerator)));return done(0);
        }
        const auto found=assoc_objects_.find(arg(0));if(found==assoc_objects_.end())return done(0x80010108U); // RPC_E_DISCONNECTED
        auto& object=found->second;
        if(name=="QueryInterface"){
            if(!arg(2))return done(pointer_error);memory.store(GuestAddress{arg(2)},bits,0);if(!arg(1))return done(pointer_error);
            Guid16 requested{};memory.read(GuestAddress{arg(1)},requested);
            const auto& own=object.kind==0?registration_iid:object.kind==1?enum_iid:object.kind==2?handler_iid:invoker_iid;
            if(requested!=own && requested!=unknown)return done(no_interface);
            ++object.references;memory.store(GuestAddress{arg(2)},bits,arg(0));return done(0);
        }
        if(name=="AddRef")return done(++object.references);
        if(name=="Release"){
            if(--object.references)return done(object.references);
            const auto data_object=object.data_object;assoc_objects_.erase(found);(void)free_heap(memory,arg(0),state);
            if(!data_object)return done(0);
            // 啟動器持有的 IDataObject 參照以客體回呼釋放。
            return nested_continuation(state,memory,"AssocInvokerRelease",[this,service,data_object](GuestState& s,GuestMemory& m)->service_callback::Task<std::optional<std::uint32_t>>{
                const WindowsCall call(s,m,service);const auto width=static_cast<std::uint8_t>(x86_?32:64);
                const auto release=m.load(GuestAddress{m.load(GuestAddress{data_object},width)+2*(x86_?4U:8U)},width);
                (void)co_await service_callback::call(release,{data_object});call.return_to(s,0);co_return std::nullopt;});
        }
        if(family=="internal-assoc-registration"){
            if(name=="QueryCurrentDefault"){
                // (pszQuery, ASSOCIATIONTYPE, ASSOCIATIONLEVEL, LPWSTR*)：結果以 CoTaskMemAlloc 配置；沒有關聯時 HRESULT_FROM_WIN32(ERROR_NO_ASSOCIATION)。
                const auto out=arg(4);if(!out)return done(pointer_error);memory.store(GuestAddress{out},bits,0);
                const auto type=static_cast<std::uint32_t>(arg(2)),level=static_cast<std::uint32_t>(arg(3));if(!arg(1) || type>3 || level>2)return done(invalid);
                const auto query=read_utf16(memory,GuestAddress{arg(1)},2048);if(!valid_query(query,type))return done(invalid);
                const auto value=current_default(query,type,level);if(!value)return done(no_association);return done(co_task_text(*value,out));
            }
            if(name=="QueryAppIsDefault"){
                // (pszQuery, 型別, 層級, pszAppRegistryName, BOOL*)：應用程式在 Capabilities 登錄的 ProgID 與目前預設值相同時為 TRUE。
                const auto out=arg(5);if(!out)return done(pointer_error);memory.store(GuestAddress{out},32,0);
                const auto type=static_cast<std::uint32_t>(arg(2)),level=static_cast<std::uint32_t>(arg(3));if(!arg(1) || !arg(4) || type>3 || level>2)return done(invalid);
                const auto query=read_utf16(memory,GuestAddress{arg(1)},2048);if(!valid_query(query,type))return done(invalid);
                const auto cap=capabilities(read_utf16(memory,GuestAddress{arg(4)},2048));if(!cap)return done(0x80070002U);
                const auto own=reg_text(cap->first,cap->second+std::u16string(capability_keys[type]),query);const auto current=current_default(query,type,level);
                memory.store(GuestAddress{out},32,own && current && fold(*own)==fold(*current)?1U:0U);return done(0);
            }
            if(name=="QueryAppIsDefaultAll"){
                // (層級, pszAppRegistryName, BOOL*)：Capabilities 中每一個關聯都是目前預設值時為 TRUE（沒有任何關聯時為 FALSE）。
                const auto out=arg(3);if(!out)return done(pointer_error);memory.store(GuestAddress{out},32,0);
                const auto level=static_cast<std::uint32_t>(arg(1));if(!arg(2) || level>2)return done(invalid);
                const auto cap=capabilities(read_utf16(memory,GuestAddress{arg(2)},2048));if(!cap)return done(0x80070002U);
                bool all=true,any=false;
                for(std::uint32_t type=0;type<4 && all;++type){
                    const auto key=cap->second+std::u16string(capability_keys[type]);
                    for(const auto& query:reg_names(cap->first,key,true)){
                        if(!valid_query(query,type))continue;const auto own=reg_text(cap->first,key,query);if(!own)continue;any=true;
                        const auto current=current_default(query,type,level);if(!current || fold(*current)!=fold(*own)){all=false;break;}
                    }
                }
                memory.store(GuestAddress{out},32,all && any?1U:0U);return done(0);
            }
            if(name=="SetAppAsDefault"){
                // (pszAppRegistryName, pszSet, ASSOCIATIONTYPE)：把 Capabilities 中對應的 ProgID（開始功能表為用戶端名稱）寫入使用者選擇。
                const auto type=static_cast<std::uint32_t>(arg(3));if(!arg(1) || !arg(2) || type>3)return done(invalid);
                const auto query=read_utf16(memory,GuestAddress{arg(2)},2048);if(!valid_query(query,type))return done(invalid);
                const auto cap=capabilities(read_utf16(memory,GuestAddress{arg(1)},2048));if(!cap)return done(0x80070002U);
                const auto own=reg_text(cap->first,cap->second+std::u16string(capability_keys[type]),query);if(!own)return done(no_association);
                const auto status=set_default(type,query,*own);if(!status)notify();return done(status);
            }
            if(name=="SetAppAsDefaultAll"){
                if(!arg(1))return done(invalid);
                const auto cap=capabilities(read_utf16(memory,GuestAddress{arg(1)},2048));if(!cap)return done(0x80070002U);
                std::uint32_t status=0;bool any=false;
                for(std::uint32_t type=0;type<4 && !status;++type){
                    const auto key=cap->second+std::u16string(capability_keys[type]);
                    for(const auto& query:reg_names(cap->first,key,true)){
                        if(!valid_query(query,type))continue;const auto own=reg_text(cap->first,key,query);if(!own)continue;
                        any=true;if((status=set_default(type,query,*own)))break;
                    }
                }
                if(any)notify();return done(status);
            }
            if(name=="ClearUserAssociations"){
                // 移除目前使用者的所有 UserChoice（副檔名、URL 通訊協定、MIME 類型）及 HKCU\Software\Clients 各類別的使用者預設用戶端
                //（SetAppAsDefault 的 AT_STARTMENUCLIENT），之後回到機碼與 HKCR 的預設值。
                bool any=false;
                for(const std::u16string base:{u"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\FileExts",u"Software\\Microsoft\\Windows\\Shell\\Associations\\UrlAssociations",
                                               u"Software\\Microsoft\\Windows\\Shell\\Associations\\MIMEAssociations"})
                    for(const auto& key:reg_names(current_user,base,false)){
                        if(key.empty())continue;GuestScratch temporary(*this,memory,state);const auto path=temporary.text(base+u"\\"+key+u"\\UserChoice");if(!path)throw std::bad_alloc();
                        if(!(host("advapi32.dll","RegDeleteTreeW",{current_user,path})&UINT32_MAX))any=true;
                    }
                // 只刪各類別機碼的預設值：機碼底下可能有每使用者安裝的用戶端登錄，不可整棵刪除。
                for(const auto& client:reg_names(current_user,u"Software\\Clients",false)){
                    if(client.empty() || client.find(u'\\')!=client.npos)continue;
                    GuestScratch temporary(*this,memory,state);const auto path=temporary.text(u"Software\\Clients\\"+client),field=temporary.text(u"");
                    if(!path || !field)throw std::bad_alloc();
                    if(!(host("advapi32.dll","RegDeleteKeyValueW",{current_user,path,field})&UINT32_MAX))any=true;
                }
                if(any)notify();return done(0);
            }
        }
        if(family=="internal-assoc-enum" && name=="Next"){
            // (celt, IAssocHandler**, pceltFetched)：pceltFetched 為 NULL 時 celt 只能是 1；取不足時回 S_FALSE。
            const auto count=static_cast<std::uint32_t>(arg(1));const auto output=arg(2),fetched=arg(3);
            if(!output || (!fetched && count!=1))return done(invalid);if(fetched)memory.store(GuestAddress{fetched},32,0);
            std::uint32_t produced=0;
            while(produced<count && object.next<object.handlers.size()){
                AssocComObject handler;handler.handlers.push_back(object.handlers[object.next]);
                memory.store(GuestAddress{output+std::uint64_t{produced}*unit},bits,create(2,std::move(handler)));++produced;++object.next;
            }
            if(fetched)memory.store(GuestAddress{fetched},32,produced);return done(produced==count?0U:1U);
        }
        if((family=="internal-assoc-handler" || family=="internal-assoc-invoker") && !object.handlers.empty()){
            const auto entry=object.handlers.front();
            if(name=="GetName" || name=="GetUIName"){
                // GetName：執行檔完整路徑；GetUIName：FriendlyAppName（沒有時用執行檔名稱去掉副檔名）。
                if(!arg(1))return done(pointer_error);memory.store(GuestAddress{arg(1)},bits,0);
                std::u16string executable;const auto status=query_association(entry.flags,2,entry.source,u"",executable);if(status)return done(status);
                if(name=="GetName")return done(co_task_text(executable,arg(1)));
                std::u16string friendly;
                if(query_association(entry.flags,4,entry.source,u"",friendly) || friendly.empty()){
                    friendly=executable.substr(executable.find_last_of(u"\\/")+1);if(const auto dot=friendly.find_last_of(u'.');dot!=friendly.npos && dot)friendly.resize(dot);
                }
                return done(co_task_text(friendly,arg(1)));
            }
            if(name=="GetIconLocation"){
                // 應用程式圖示：執行檔的第一個圖示（索引 0）。
                if(!arg(1) || !arg(2))return done(pointer_error);memory.store(GuestAddress{arg(1)},bits,0);memory.store(GuestAddress{arg(2)},32,0);
                std::u16string executable;const auto status=query_association(entry.flags,2,entry.source,u"",executable);if(status)return done(status);
                return done(co_task_text(executable,arg(1)));
            }
            if(name=="IsRecommended")return done(entry.recommended?0U:1U);
            if(name=="MakeDefault"){
                // (pszDescription)：成為目前使用者的預設處理常式（UserChoice）；說明文字不需要（處理常式已有 ProgID 或 Applications 機碼）。
                const auto status=set_default(entry.protocol?1U:0U,entry.extension,class_name(entry));if(!status)notify();return done(status);
            }
            if(name=="SupportsSelection")return done(0);
            if(name=="CreateInvoker"){
                // (IDataObject*, IAssocHandlerInvoker**)：啟動器持有資料物件的參照，Invoke 時再取出項目。
                if(!arg(2))return done(pointer_error);memory.store(GuestAddress{arg(2)},bits,0);if(!arg(1))return done(invalid);
                const auto data_object=arg(1);AssocComObject invoker;invoker.handlers.push_back(entry);invoker.data_object=data_object;
                const auto instance=create(3,std::move(invoker));memory.store(GuestAddress{arg(2)},bits,instance);
                return nested_continuation(state,memory,"AssocCreateInvoker",[this,service,data_object](GuestState& s,GuestMemory& m)->service_callback::Task<std::optional<std::uint32_t>>{
                    const WindowsCall call(s,m,service);const auto width=static_cast<std::uint8_t>(x86_?32:64);
                    const auto add_ref=m.load(GuestAddress{m.load(GuestAddress{data_object},width)+(x86_?4U:8U)},width);
                    (void)co_await service_callback::call(add_ref,{data_object});call.return_to(s,0);co_return std::nullopt;});
            }
            if(name=="Invoke"){
                // 處理常式 Invoke(IDataObject*) 或啟動器 Invoke()：資料物件的每個檔案系統項目各以 ShellExecuteExW（SEE_MASK_CLASSNAME，
                // lpClass 為此處理常式的類別機碼）開啟；回傳第一個失敗的 HRESULT。
                const auto data_object=family=="internal-assoc-invoker"?object.data_object:arg(1);if(!data_object)return done(invalid);
                return nested_continuation(state,memory,"AssocHandlerInvoke",[this,service,data_object,klass=class_name(entry)](GuestState& s,GuestMemory& m)->service_callback::Task<std::optional<std::uint32_t>>{
                    const WindowsCall call(s,m,service);const unsigned size=x86_?4U:8U;const auto width=static_cast<std::uint8_t>(size*8);
                    const auto method_at=[&](std::uint64_t target,unsigned index){return m.load(GuestAddress{m.load(GuestAddress{target},width)+index*size},width);};
                    const auto failed=[](std::uint32_t status){return (status&0x80000000U)!=0;};
                    std::uint32_t result=0;std::uint64_t array=0;
                    try{
                        GuestScratch temporary(*this,m,s);
                        constexpr std::array<std::uint8_t,16> array_iid{0x6d,0xa7,0x3e,0xb6,0x85,0x1f,0x6f,0x45,0xa1,0x9c,0x48,0x15,0x9e,0xfa,0x85,0x8b}; // IShellItemArray
                        const unsigned info_size=x86_?60U:112U;
                        const auto iid=temporary.allocate(16),slot=temporary.allocate(16),info=temporary.allocate(info_size),klass_text=temporary.text(klass);
                        if(!iid || !slot || !info || !klass_text)throw std::bad_alloc();
                        m.write(GuestAddress{iid},array_iid);m.store(GuestAddress{slot},width,0);
                        result=static_cast<std::uint32_t>(co_await service_callback::call(resolve("shell32.dll","SHCreateShellItemArrayFromDataObject").value,{data_object,iid,slot}));
                        if(!failed(result)){
                            array=m.load(GuestAddress{slot},width);m.store(GuestAddress{slot},width,0);
                            result=static_cast<std::uint32_t>(co_await service_callback::call(method_at(array,7),{array,slot})); // GetCount
                            const auto count=failed(result)?0U:static_cast<std::uint32_t>(m.load(GuestAddress{slot},32));
                            for(std::uint32_t i=0;i<count && i<4096 && !failed(result);++i){
                                m.store(GuestAddress{slot},width,0);
                                result=static_cast<std::uint32_t>(co_await service_callback::call(method_at(array,8),{array,i,slot})); // GetItemAt
                                if(failed(result))break;
                                const auto item=m.load(GuestAddress{slot},width);m.store(GuestAddress{slot},width,0);
                                result=static_cast<std::uint32_t>(co_await service_callback::call(method_at(item,5),{item,0x80058000U,slot})); // GetDisplayName(SIGDN_FILESYSPATH)
                                (void)co_await service_callback::call(method_at(item,2),{item});
                                if(failed(result))break;
                                const auto path=m.load(GuestAddress{slot},width);if(!path){result=0x80004005U;break;}
                                // SHELLEXECUTEINFOW：cbSize、fMask SEE_MASK_CLASSNAME、lpFile（x86 16／x64 24）、nShow SW_SHOWNORMAL（28／48）、lpClass（40／72）。
                                m.fill(GuestAddress{info},0,info_size);m.store(GuestAddress{info},32,info_size);m.store(GuestAddress{info+4},32,1);
                                m.store(GuestAddress{info+(x86_?16U:24U)},width,path);m.store(GuestAddress{info+(x86_?28U:48U)},32,1);m.store(GuestAddress{info+(x86_?40U:72U)},width,klass_text);
                                const auto opened=static_cast<std::uint32_t>(co_await service_callback::call(resolve("shell32.dll","ShellExecuteExW").value,{info}));const auto error=last_error_;
                                (void)co_await service_callback::call(resolve("ole32.dll","CoTaskMemFree").value,{path});
                                if(!opened)result=0x80070000U|((error?error:1155U)&0xffffU); // ERROR_NO_ASSOCIATION 1155
                                else result=0;
                            }
                        }
                    }catch(const std::bad_alloc&){result=0x8007000eU;}
                    catch(const MemoryFault&){result=0x80070057U;}
                    if(array)(void)co_await service_callback::call(method_at(array,2),{array});
                    call.return_to(s,failed(result)?result:0U);co_return std::nullopt;});
            }
        }
        if(family=="internal-assoc-handler" || family=="internal-assoc-invoker")return done(0x8000ffffU); // E_UNEXPECTED
    }catch(const std::invalid_argument&){return done(invalid);}
    catch(const std::bad_alloc&){return done(no_memory);}
    throw HostCallFault("未知的檔案關聯處理常式服務");
}
