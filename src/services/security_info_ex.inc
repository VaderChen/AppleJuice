// GetNamedSecurityInfoExA／W(lpObject, ObjectType, SecurityInfo, lpProvider, lpProperty, ppAccessList, ppAuditList, lppOwner, lppGroup)
// GetSecurityInfoExA／W(hObject, ObjectType, SecurityInfo, lpProvider, lpProperty, ppAccessList, ppAuditList, lppOwner, lppGroup)
// 與提供者無關的存取控制模型（accctrl.h 的 ACTRL_*）：Windows NT Access Provider 把物件的安全性描述元轉成 ACTRL_ACCESS（DACL）、
// ACTRL_AUDIT（SACL）與擁有者、群組名稱。本實作以 GetNamedSecurityInfo／GetSecurityInfo（同一個 A／W 版本）取得描述元後轉換：
// - 每個輸出各是一個 LocalAlloc 區塊（呼叫端以 LocalFree 釋放），結構與字串放在同一個區塊內。
// - ACE → ACTRL_ACCESS_ENTRY：受託者以名稱表示（TRUSTEE_IS_NAME，「網域\名稱」，型別取自 LookupAccountSid 的 SID_NAME_USE）；
//   查不到名稱時用 SID 字串、型別 TRUSTEE_IS_UNKNOWN。fAccessFlags：DACL 的允許 1／拒絕 2，SACL 的稽核依成功／失敗旗標 4／8。
//   存取權先以物件型別的泛用對應展開泛用權限，標準權限換成 ACTRL_*（DELETE→ACTRL_DELETE、READ_CONTROL→ACTRL_READ_CONTROL、
//   WRITE_DAC→ACTRL_CHANGE_ACCESS、WRITE_OWNER→ACTRL_CHANGE_OWNER、SYNCHRONIZE→ACTRL_SYNCHRONIZE、ACCESS_SYSTEM_SECURITY→
//   ACTRL_SYSTEM_ACCESS），物件專屬權限照原位元；Inheritance 為 ACE 的繼承旗標（值與 INHERIT_FLAGS 相同）。
//   ACTRL 沒有對應的 ACE（警示、強制標籤、資源屬性、範圍原則）不列出。
// - 屬性：物件型 ACE 依 ObjectType GUID（「{XXXXXXXX-XXXX-XXXX-XXXX-XXXXXXXXXXXX}」）分組成各自的 ACTRL_PROPERTY_ENTRY，其他 ACE 屬於
//   物件本身（lpProperty NULL）；lpProperty 非 NULL 時只回該屬性的項目（沒有對應 ACE 時為空清單）。lpInheritProperty 為繼承物件型別 GUID。
//   DACL 受保護時 fListFlags 為 ACTRL_ACCESS_PROTECTED；NULL DACL（所有人完整存取）以 pAccessEntryList NULL 表示。
// - lpProvider 只接受 NULL 或 "Windows NT Access Provider"（不分大小寫），其他回 ERROR_BAD_PROVIDER。要求的輸出指標為 NULL 時回
//   ERROR_INVALID_PARAMETER；失敗時要求的輸出設為 NULL，已配置的區塊全部釋放。回傳 Win32 錯誤碼。
if(service.symbol=="GetNamedSecurityInfoExA" || service.symbol=="GetNamedSecurityInfoExW" || service.symbol=="GetSecurityInfoExA" || service.symbol=="GetSecurityInfoExW")
return nested_continuation(state,memory,"ACTRL 安全性資訊",[this,service](GuestState& s,GuestMemory& m)->service_callback::Task<std::optional<std::uint32_t>>{
    const WindowsCall call(s,m,service);
    const bool wide=service.symbol.back()=='W',named=service.symbol.starts_with("GetNamed");
    const unsigned unit=x86_?4U:8U,cw=wide?2U:1U;const std::uint8_t bits=x86_?32:64;
    const auto done=[&](std::uint32_t error){call.return_to(s,error);return std::optional<std::uint32_t>{};};
    struct Scratch {WindowsServices& self;GuestState& state;GuestMemory& memory;std::uint64_t base{};~Scratch(){if(base)(void)self.free_heap(memory,base,state);}} scratch{*this,s,m};
    const auto local_alloc=resolve("kernel32.dll","LocalAlloc").value,local_free=resolve("kernel32.dll","LocalFree").value;
    std::vector<std::uint64_t> blocks; // 已配置的輸出區塊；失敗時釋放
    std::uint64_t descriptor=0;
    const auto release=[&]()->service_callback::Task<int>{
        for(const auto block:blocks)(void)co_await service_callback::call(local_free,{block});
        blocks.clear();
        if(descriptor){(void)co_await service_callback::call(local_free,{descriptor});descriptor=0;}
        co_return 0;
    };
    std::uint32_t fault=0;
    try{
        const auto type=static_cast<std::uint32_t>(call(1)),info=static_cast<std::uint32_t>(call(2));
        const std::array<std::uint64_t,4> outputs{call(5),call(6),call(7),call(8)}; // 存取清單、稽核清單、擁有者、群組
        if(type==0 || type>13 || (named && !call(0)))co_return done(87);
        if(((info&4U) && !outputs[0]) || ((info&8U) && !outputs[1]) || ((info&1U) && !outputs[2]) || ((info&2U) && !outputs[3]))co_return done(87);
        // 字串依 A／W 版本以原始位元組處理（含結尾 NUL）；Bytes 即 security::Bytes（std::vector<std::uint8_t>）。
        const auto read_text=[&](std::uint64_t address,std::size_t limit)->Bytes{
            Bytes out;
            for(std::size_t i=0;i<limit;++i){
                const auto c=static_cast<std::uint16_t>(m.load(GuestAddress{address+i*cw},static_cast<std::uint8_t>(cw*8)));
                if(!c)break;
                out.push_back(static_cast<std::uint8_t>(c));if(wide)out.push_back(static_cast<std::uint8_t>(c>>8));
            }
            return out;
        };
        const auto ascii=[&](std::string_view text){Bytes out;for(const char c:text){out.push_back(static_cast<std::uint8_t>(c));if(wide)out.push_back(0);}return out;};
        const auto terminate=[&](Bytes text){text.push_back(0);if(wide)text.push_back(0);return text;};
        if(call(3)){
            const auto provider=read_text(call(3),260);std::string folded;
            for(std::size_t i=0;i<provider.size();i+=cw){const auto c=wide?static_cast<std::uint16_t>(provider[i]|(provider[i+1]<<8)):provider[i];folded.push_back(c>='A' && c<='Z'?static_cast<char>(c+32):c<128?static_cast<char>(c):'?');}
            if(folded!="windows nt access provider")co_return done(1204);
        }
        std::optional<Bytes> property;
        if(call(4)){
            // 屬性名稱以 GUID 字串比對（不分大小寫，去掉大括號後比較）。
            const auto raw=read_text(call(4),64);std::string folded;
            for(std::size_t i=0;i<raw.size();i+=cw){const auto c=wide?static_cast<std::uint16_t>(raw[i]|(raw[i+1]<<8)):raw[i];if(c!='{' && c!='}')folded.push_back(c>='a' && c<='z'?static_cast<char>(c-32):c<128?static_cast<char>(c):'?');}
            property=ascii(folded);
        }
        // 暫存區：GetNamedSecurityInfo 的 5 個輸出指標，之後是 LookupAccountSid 的名稱／網域緩衝與長度、SID_NAME_USE。
        constexpr std::size_t name_chars=512;
        const std::size_t name_at=64,domain_at=name_at+name_chars*2,counts_at=domain_at+name_chars*2;
        scratch.base=allocate_heap(m,counts_at+16);if(!scratch.base)co_return done(8);
        const auto base=scratch.base;m.fill(GuestAddress{base},0,64);
        const auto query=resolve("advapi32.dll",named?(wide?"GetNamedSecurityInfoW":"GetNamedSecurityInfoA"):"GetSecurityInfo").value;
        const auto error=static_cast<std::uint32_t>(co_await service_callback::call(query,
            {call(0),type,info&15U,base,base+unit,base+2*unit,base+3*unit,base+4*unit}));
        descriptor=m.load(GuestAddress{base+4*unit},bits);
        if(error){(void)co_await release();for(unsigned i=0;i<4;++i)if(info&(i==0?4U:i==1?8U:i==2?1U:2U))m.store(GuestAddress{outputs[i]},bits,0);co_return done(error);}
        const auto owner_sid=m.load(GuestAddress{base},bits),group_sid=m.load(GuestAddress{base+unit},bits);
        const auto dacl=m.load(GuestAddress{base+2*unit},bits),sacl=m.load(GuestAddress{base+3*unit},bits);
        const auto control=descriptor?static_cast<std::uint16_t>(m.load(GuestAddress{descriptor+2},16)):std::uint16_t{0};
        // SID → 名稱（快取同一次呼叫內的查詢）。
        const auto lookup=resolve("advapi32.dll",wide?"LookupAccountSidW":"LookupAccountSidA").value;
        std::map<Bytes,std::pair<Bytes,std::uint32_t>> names;
        const auto sid_bytes=[&](std::uint64_t sid){
            const auto count=static_cast<std::uint8_t>(m.load(GuestAddress{sid+1},8));
            Bytes out(8+count*4U);m.read(GuestAddress{sid},out);return out;
        };
        const auto sid_string=[&](const Bytes& sid){
            std::uint64_t authority=0;for(unsigned i=2;i<8;++i)authority=(authority<<8)|sid[i];
            char buffer[32];std::string text="S-"+std::to_string(sid[0])+"-";
            if(authority>>32){std::snprintf(buffer,sizeof(buffer),"0x%012llX",static_cast<unsigned long long>(authority));text+=buffer;}else text+=std::to_string(authority);
            for(unsigned i=0;i<sid[1];++i){std::uint32_t sub=0;std::memcpy(&sub,sid.data()+8+i*4,4);text+="-"+std::to_string(sub);}
            return ascii(text);
        };
        const auto account=[&](std::uint64_t sid)->service_callback::Task<std::pair<Bytes,std::uint32_t>>{
            const auto key=sid_bytes(sid);
            if(const auto found=names.find(key);found!=names.end())co_return found->second;
            m.store(GuestAddress{base+counts_at},32,name_chars);m.store(GuestAddress{base+counts_at+4},32,name_chars);m.store(GuestAddress{base+counts_at+8},32,0);
            std::pair<Bytes,std::uint32_t> result;
            if(co_await service_callback::call(lookup,{0,sid,base+name_at,base+counts_at,base+domain_at,base+counts_at+4,base+counts_at+8})){
                auto name=read_text(base+name_at,name_chars),domain=read_text(base+domain_at,name_chars);
                if(!domain.empty()){domain.push_back('\\');if(wide)domain.push_back(0);name.insert(name.begin(),domain.begin(),domain.end());}
                // SID_NAME_USE → TRUSTEE_TYPE：使用者 1～無效 7 相同，未知 8 → 0，電腦 9 → 8，其他 → 0。
                const auto use=static_cast<std::uint32_t>(m.load(GuestAddress{base+counts_at+8},32));
                result={std::move(name),use>=1 && use<=7?use:use==9?8U:0U};
            }else result={sid_string(key),0U};
            names.emplace(key,result);co_return result;
        };
        // 泛用權限對應（GENERIC_READ、WRITE、EXECUTE、ALL）依 SE_OBJECT_TYPE。
        const std::array<std::uint32_t,4> mapping=[&]()->std::array<std::uint32_t,4>{
            switch(type){
            case 1: case 5: return {0x120089U,0x120116U,0x1200a0U,0x1f01ffU};          // 檔案、網路分享
            case 2: return {0x2008dU,0x20002U,0x20170U,0xf01ffU};                     // 服務
            case 3: return {0x20008U,0x20008U,0x20008U,0xf000cU};                     // 印表機
            case 4: case 12: case 13: return {0x20019U,0x20006U,0x20019U,0xf003fU};   // 登錄機碼
            case 8: case 9: return {0x20094U,0x20028U,0x20004U,0xf01ffU};             // 目錄服務物件
            default: return {0x20000U,0x20000U,0x20000U,0x1fffffU};                   // 核心物件等：標準權限
            }}();
        const auto actrl_rights=[&](std::uint32_t mask){
            if(mask&0x80000000U)mask|=mapping[0];if(mask&0x40000000U)mask|=mapping[1];if(mask&0x20000000U)mask|=mapping[2];if(mask&0x10000000U)mask|=mapping[3];
            std::uint32_t rights=mask&0xffffU;
            if(mask&0x10000U)rights|=0x08000000U;if(mask&0x20000U)rights|=0x10000000U;if(mask&0x40000U)rights|=0x20000000U;
            if(mask&0x80000U)rights|=0x40000000U;if(mask&0x100000U)rights|=0x80000000U;if(mask&0x1000000U)rights|=0x04000000U;
            return rights;
        };
        const auto guid_text=[&](std::uint64_t at){
            std::array<std::uint8_t,16> g{};m.read(GuestAddress{at},g);
            char buffer[48];
            std::snprintf(buffer,sizeof(buffer),"%02X%02X%02X%02X-%02X%02X-%02X%02X-%02X%02X-%02X%02X%02X%02X%02X%02X",
                g[3],g[2],g[1],g[0],g[5],g[4],g[7],g[6],g[8],g[9],g[10],g[11],g[12],g[13],g[14],g[15]);
            return std::string(buffer);
        };
        struct Entry {std::uint32_t flags{},access{},inheritance{},trustee_type{};Bytes trustee;std::optional<Bytes> inherit_property;};
        struct Property {std::optional<Bytes> name;std::vector<Entry> entries;};
        // ACL → ACTRL_ALIST 區塊。audit 為 SACL；null_list 表示 NULL DACL。
        const auto build=[&](std::uint64_t acl,bool audit,std::uint32_t list_flags)->service_callback::Task<std::uint64_t>{
            std::vector<Property> properties;properties.push_back({});
            if(acl){
                const auto count=static_cast<std::uint16_t>(m.load(GuestAddress{acl+4},16));const auto acl_size=static_cast<std::uint16_t>(m.load(GuestAddress{acl+2},16));
                std::uint64_t at=acl+8;
                for(unsigned index=0;index<count;++index){
                    if(at+8>acl+acl_size)break;
                    const auto ace_type=static_cast<std::uint8_t>(m.load(GuestAddress{at},8)),ace_flags=static_cast<std::uint8_t>(m.load(GuestAddress{at+1},8));
                    const auto ace_size=static_cast<std::uint16_t>(m.load(GuestAddress{at+2},16));
                    if(ace_size<8 || at+ace_size>acl+acl_size)break;
                    const auto next=at+ace_size;
                    const bool object=ace_type==5 || ace_type==6 || ace_type==7 || ace_type==11 || ace_type==12 || ace_type==15;
                    const bool allowed=ace_type==0 || ace_type==5 || ace_type==9 || ace_type==11,denied=ace_type==1 || ace_type==6 || ace_type==10 || ace_type==12;
                    const bool auditing=ace_type==2 || ace_type==7 || ace_type==13 || ace_type==15;
                    if(audit?!auditing:!(allowed || denied)){at=next;continue;}
                    Entry entry;entry.access=actrl_rights(static_cast<std::uint32_t>(m.load(GuestAddress{at+4},32)));entry.inheritance=ace_flags&0x1fU;
                    entry.flags=audit?((ace_flags&0x40U)?4U:0U)|((ace_flags&0x80U)?8U:0U):allowed?1U:2U;
                    std::uint64_t sid=at+8;std::optional<std::string> object_type;
                    if(object){
                        const auto present=static_cast<std::uint32_t>(m.load(GuestAddress{at+8},32));sid=at+12;
                        if(present&1U){object_type=guid_text(sid);sid+=16;}
                        if(present&2U){entry.inherit_property=terminate(ascii("{"+guid_text(sid)+"}"));sid+=16;}
                    }
                    if(sid+8>next){at=next;continue;}
                    auto [name,trustee_type]=co_await account(sid);entry.trustee=terminate(std::move(name));entry.trustee_type=trustee_type;
                    auto* target=&properties.front();
                    if(object_type){
                        const auto key=ascii(*object_type);
                        auto found=std::find_if(properties.begin()+1,properties.end(),[&](const Property& p){return p.name && *p.name==key;});
                        if(found==properties.end()){properties.push_back({key,{}});target=&properties.back();}else target=&*found;
                    }
                    target->entries.push_back(std::move(entry));at=next;
                }
            }
            if(property){
                // 只回指定屬性；名稱另存成「{GUID}」形式。
                auto found=std::find_if(properties.begin()+1,properties.end(),[&](const Property& p){return *p.name==*property;});
                Property selected{*property,found==properties.end()?std::vector<Entry>{}:std::move(found->entries)};
                properties.clear();properties.push_back(std::move(selected));
            }
            for(auto& p:properties)if(p.name){Bytes text=ascii("{");text.insert(text.end(),p.name->begin(),p.name->end());const auto close=ascii("}");text.insert(text.end(),close.begin(),close.end());p.name=terminate(std::move(text));}
            const bool null_list=!audit && !acl;
            const std::uint64_t alist=x86_?8:16,prop=x86_?12:24,list=x86_?8:16,entry_size=x86_?40:56,trustee=x86_?20:32;
            std::uint64_t total_entries=0,strings=0;
            for(const auto& p:properties){total_entries+=p.entries.size();if(p.name)strings+=p.name->size();for(const auto& e:p.entries){strings+=e.trustee.size();if(e.inherit_property)strings+=e.inherit_property->size();}}
            const auto props_at=alist,lists_at=props_at+properties.size()*prop,entries_at=lists_at+(null_list?0:properties.size()*list);
            const auto strings_at=entries_at+total_entries*entry_size,size=strings_at+strings;
            auto block=co_await service_callback::call_value(local_alloc,{0x40,size});if(x86_)block&=UINT32_MAX; // x64 的 LocalAlloc 位址在 4 GiB 以上，必須取完整 64 位元
            if(!block)co_return 0;
            blocks.push_back(block);
            m.store(GuestAddress{block},32,properties.size());m.store(GuestAddress{block+unit},bits,block+props_at);
            std::uint64_t entry_cursor=block+entries_at,string_cursor=block+strings_at;
            const auto put=[&](const Bytes& text){const auto at=string_cursor;m.write(GuestAddress{at},text);string_cursor+=text.size();return at;};
            for(std::size_t i=0;i<properties.size();++i){
                const auto& p=properties[i];const auto at=block+props_at+i*prop;
                m.store(GuestAddress{at},bits,p.name?put(*p.name):0);
                if(!null_list){
                    const auto list_at=block+lists_at+i*list;m.store(GuestAddress{at+unit},bits,list_at);
                    m.store(GuestAddress{list_at},32,p.entries.size());m.store(GuestAddress{list_at+unit},bits,p.entries.empty()?0:entry_cursor);
                }
                m.store(GuestAddress{at+2*unit},32,list_flags);
                for(const auto& e:p.entries){
                    // TRUSTEE {pMultipleTrustee, MultipleTrusteeOperation, TrusteeForm=TRUSTEE_IS_NAME, TrusteeType, ptstrName}
                    m.store(GuestAddress{entry_cursor+unit+4},32,1);m.store(GuestAddress{entry_cursor+unit+8},32,e.trustee_type);
                    m.store(GuestAddress{entry_cursor+trustee-unit},bits,put(e.trustee));
                    m.store(GuestAddress{entry_cursor+trustee},32,e.flags);m.store(GuestAddress{entry_cursor+trustee+4},32,e.access);
                    m.store(GuestAddress{entry_cursor+trustee+12},32,e.inheritance);
                    m.store(GuestAddress{entry_cursor+trustee+16},bits,e.inherit_property?put(*e.inherit_property):0);
                    entry_cursor+=entry_size;
                }
            }
            co_return block;
        };
        const auto text_block=[&](const Bytes& text)->service_callback::Task<std::uint64_t>{
            auto block=co_await service_callback::call_value(local_alloc,{0x40,text.size()});if(x86_)block&=UINT32_MAX;
            if(block){blocks.push_back(block);m.write(GuestAddress{block},text);}
            co_return block;
        };
        std::array<std::uint64_t,4> results{};
        bool failed=false;
        if(info&4U){results[0]=co_await build(dacl,false,(control&0x1000U)?1U:0U);failed|=!results[0];}
        if(!failed && (info&8U)){results[1]=co_await build(sacl,true,(control&0x2000U)?1U:0U);failed|=!results[1];}
        if(!failed && (info&1U)){results[2]=owner_sid?co_await text_block(terminate((co_await account(owner_sid)).first)):co_await text_block(terminate({}));failed|=!results[2];}
        if(!failed && (info&2U)){results[3]=group_sid?co_await text_block(terminate((co_await account(group_sid)).first)):co_await text_block(terminate({}));failed|=!results[3];}
        if(failed){(void)co_await release();for(unsigned i=0;i<4;++i)if(info&(i==0?4U:i==1?8U:i==2?1U:2U))m.store(GuestAddress{outputs[i]},bits,0);co_return done(8);}
        for(unsigned i=0;i<4;++i)if(info&(i==0?4U:i==1?8U:i==2?1U:2U))m.store(GuestAddress{outputs[i]},bits,results[i]);
        blocks.clear();
        if(descriptor){(void)co_await service_callback::call(local_free,{descriptor});descriptor=0;}
        co_return done(0);
    }catch(const MemoryFault&){fault=998;}
    catch(const std::bad_alloc&){fault=8;}
    // 協程不能在例外處理常式內 co_await：先記下錯誤，離開處理常式後再釋放。
    (void)co_await release();co_return done(fault);
});
