// 所有硬體設定檔查詢共用同一筆沙箱登錄交易。CM 的 HMACHINE 已由裝置服務驗證。
const WindowsCall arg(state,memory,service);
const auto symbol=service.symbol;
const bool wide=symbol.ends_with('W');
const bool cm=symbol.starts_with("CM_");
const bool list=symbol.starts_with("SetupDiGetHwProfileList");
const bool friendly=symbol.starts_with("SetupDiGetHwProfileFriendlyName");
const auto finish=[&](std::uint32_t error)->std::optional<std::uint32_t>{
    if(cm){
        std::uint32_t result=0;
        switch(error){
        case 0:break;
        case 87:case 998:result=3;break; // CR_INVALID_POINTER
        case 1004:result=4;break; // CR_INVALID_FLAG
        case 259:result=0x23;break; // CR_NO_MORE_HW_PROFILES
        case 8:result=2;break;
        case 13:case 111:result=0x1f;break;
        default:result=0x1d;break; // CR_REGISTRY_ERROR
        }
        arg.return_to(state,result);
    }else{
        if(error)last_error_=error;
        arg.return_to(state,error?0:1);
    }
    return {};
};
try{
    const auto output=arg(cm || friendly?1:0);
    const auto address=GuestAddress{output};
    if(cm && arg(2))return finish(1004);
    if((friendly || list) && symbol.find("Ex")!=symbol.npos){
        if(arg(5))return finish(87);
        if(arg(4)){
            auto machine=registry_text_fold(wide?read_utf16(memory,GuestAddress{arg(4)},256):ansi_to_utf16(read_ansi(memory,arg(4),256)));
            if(machine.starts_with(u"\\\\"))machine.erase(0,2);
            if(!machine.empty() && machine!=u"." && machine!=u"localhost" && machine!=u"x64arm")return finish(50);
        }
    }
    if(list || friendly){
        if(!output && arg(list?1:2))return finish(87);
        if(list && !arg(2))return finish(87);
        if(arg(3))memory.check(GuestAddress{arg(3)},4,Access::Write);
        if(list)memory.check(GuestAddress{arg(2)},4,Access::Write);
    }else{
        if(!output)return finish(87);
        memory.check(address,cm?(wide?168:88):(wide?244:124),Access::Write);
    }
    if(!registry_file_.empty() && !runtime_.network.external_io)throw HostCallFault("比較模式不允許持久硬體設定檔 I/O");
    auto& registry=runtime_.registry;
    RegistryTransaction transaction(registry,registry_file_,&registry_store_cache_);
    if(transaction.error)return finish(transaction.error);
    // 多數呼叫只查資料。只有第一次寫入才備份，交易失敗時還原。
    struct Rollback {
        RegistryState& state;std::optional<RegistryState> before;
        void writing(){if(!before)before=state;}
        ~Rollback(){if(before)std::swap(state,*before);}
    } rollback{registry,{}};
    const auto persist=[&]()->std::uint32_t{
        if(!rollback.before){transaction.unchanged();return 0;}
        const auto error=commit_registry_transaction(transaction);
        if(!error)rollback.before.reset();
        return error;
    };
    const std::u16string database=u"\x0002\\system\\currentcontrolset\\control\\idconfigdb";
    const auto profiles=database+u"\\hardware profiles\\";
    const auto legacy=database+u"\\hardware profile\\";
    const auto set=[&](const std::u16string& path,std::u16string name,std::uint32_t type,std::vector<std::uint8_t> bytes){
        rollback.writing();
        auto& values=registry.keys.at(path);
        if(const auto it=values.find(name);it!=values.end())registry.bytes-=it->second.bytes.size();
        else ++registry.values;
        registry.bytes+=bytes.size();
        values.insert_or_assign(std::move(name),RegistryValue{type,std::move(bytes)});
    };
    if(!registry.keys.contains(database)){
        rollback.writing();
        const auto initial=profiles+u"0001";
        for(auto end=initial.find(u'\\');;end=initial.find(u'\\',end+1)){
            registry.keys.try_emplace(initial.substr(0,end));
            if(end==initial.npos)break;
        }
        set(database,u"currentconfig",4,{1,0,0,0});
        set(initial,u"dockstate",4,{7,0,0,0});
        set(initial,u"friendlyname",1,utf16_bytes(u"AppleJuice Hardware Profile"));
    }
    const auto dword=[](const auto& values,const char16_t* key)->std::optional<std::uint32_t>{
        const auto it=values.find(key);
        if(it==values.end() || it->second.type!=4 || it->second.bytes.size()!=4)return {};
        std::uint32_t v=0;for(unsigned i=0;i<4;++i)v|=std::uint32_t(it->second.bytes[i])<<(8*i);
        return v;
    };
    const auto active=dword(registry.keys.at(database),u"currentconfig");
    if(!active)return finish(1015);
    std::uint32_t id=friendly && arg(0)?static_cast<std::uint32_t>(arg(0)):*active;
    if(list || (cm && static_cast<std::uint32_t>(arg(0))!=UINT32_MAX)){
        // 舊版用單數子鍵。合併兩種來源後，以設定檔 ID 排序並去重，只列直接子鍵。
        std::set<std::uint32_t> ids;
        for(const auto* prefix:{&profiles,&legacy}){
            for(auto it=registry.keys.lower_bound(*prefix);it!=registry.keys.end() && it->first.starts_with(*prefix);++it){
                const auto digits=std::u16string_view(it->first).substr(prefix->size());
                if(digits.size()<4 || digits.size()>10 || (digits.size()>4 && digits.front()==u'0'))continue;
                std::uint64_t value=0;
                for(const auto c:digits){if(c<u'0' || c>u'9'){value=UINT64_MAX;break;}value=value*10+(c-u'0');}
                if(value && value<=UINT32_MAX)ids.insert(static_cast<std::uint32_t>(value));
            }
        }
        if(list){
            const auto it=ids.find(*active);
            if(it==ids.end())return finish(1015);
            const auto count=std::min<std::size_t>(arg(1),ids.size());
            if(count)memory.check(address,count*4,Access::Write);
            if(const auto err=persist())return finish(err);
            auto item=ids.begin();
            for(std::size_t i=0;i<count;++i,++item)memory.store(GuestAddress{output+i*4},32,*item);
            memory.store(GuestAddress{arg(2)},32,ids.size());
            if(arg(3))memory.store(GuestAddress{arg(3)},32,static_cast<std::uint32_t>(std::distance(ids.begin(),it)));
            return finish(count<ids.size()?122:0);
        }
        if(arg(0)>=ids.size())return finish(259);
        id=*std::next(ids.begin(),static_cast<std::ptrdiff_t>(arg(0)));
    }
    auto digits=std::to_string(id);
    if(digits.size()<4)digits.insert(0,4-digits.size(),'0');
    const auto suffix=utf8_to_utf16(digits);
    auto path=profiles+suffix;
    if(!registry.keys.contains(path))path=legacy+suffix;
    if(!registry.keys.contains(path))return finish(friendly && arg(0)?0xe0000210U:1015U);
    auto& profile=registry.keys.at(path);
    if(!profile.contains(u"friendlyname"))set(path,u"friendlyname",1,utf16_bytes(u"AppleJuice Hardware Profile"));
    const auto text=[&](const char16_t* key,std::size_t maximum)->std::optional<std::u16string>{
        const auto& value=profile.at(key);
        if(value.type!=1 || value.bytes.size()%2)return {};
        std::u16string out;
        for(std::size_t i=0;i<value.bytes.size();i+=2){
            const auto c=static_cast<char16_t>(value.bytes[i]|(unsigned(value.bytes[i+1])<<8));
            if(!c)return out;
            if(out.size()>=maximum-1)return {};
            out+=c;
        }
        return {};
    };
    const auto name=text(u"friendlyname",80);
    if(!name)return finish(13);
    const auto encode=[&](const std::u16string& src){
        if(wide)return utf16_bytes(src);
        const auto ansi=utf16_to_ansi(src);
        std::vector<std::uint8_t> result(ansi.begin(),ansi.end());result.push_back(0);return result;
    };
    const auto label=encode(*name);
    if(friendly){
        const auto units=label.size()/(wide?2:1);
        const bool fits=output && arg(2)>=units;
        if(fits)memory.check(address,label.size(),Access::Write);
        if(const auto err=persist())return finish(err);
        if(arg(3))memory.store(GuestAddress{arg(3)},32,units);
        if(!fits)return finish(122);
        memory.write(address,label);return finish(0);
    }
    const auto room=wide?160U:80U;
    if(label.size()>room)return finish(111);
    const auto dock=dword(profile,u"dockstate").value_or(7);
    std::vector<std::uint8_t> buffer;
    if(cm){
        buffer.resize(room+8);
        for(unsigned i=0;i<4;++i)buffer[i]=static_cast<std::uint8_t>(id>>(8*i));
        std::copy(label.begin(),label.end(),buffer.begin()+4);
        const auto state_bits=dock&3U;
        buffer[4+room]=state_bits==3?0:static_cast<std::uint8_t>(state_bits);
    }else{
        if(!profile.contains(u"hwprofileguid")){
            std::array<std::uint8_t,16> bytes{};if(!random_bytes(bytes))return finish(31);
            bytes[6]=static_cast<std::uint8_t>((bytes[6]&15U)|64U);bytes[8]=static_cast<std::uint8_t>((bytes[8]&63U)|128U);
            constexpr char16_t hex[]=u"0123456789ABCDEF";std::u16string guid=u"{";
            for(unsigned i=0;i<16;++i){if(i==4 || i==6 || i==8 || i==10)guid+=u'-';guid+=hex[bytes[i]>>4];guid+=hex[bytes[i]&15];}guid+=u'}';
            set(path,u"hwprofileguid",1,utf16_bytes(guid));
        }
        const auto guid=text(u"hwprofileguid",39);
        if(!guid || guid->size()!=38 || guid->front()!=u'{' || guid->back()!=u'}')return finish(13);
        const auto guid_bytes=encode(*guid);
        if(guid_bytes.size()>(wide?78:39))return finish(111);
        buffer.resize(wide?244:124);
        for(unsigned i=0;i<4;++i)buffer[i]=static_cast<std::uint8_t>((dock?dock:7U)>>(8*i));
        std::copy(guid_bytes.begin(),guid_bytes.end(),buffer.begin()+4);
        std::copy(label.begin(),label.end(),buffer.begin()+(wide?82:43));
    }
    if(const auto err=persist())return finish(err);
    memory.write(address,buffer);return finish(0);
}catch(const MemoryFault&){return finish(998);}catch(const std::invalid_argument&){return finish(13);}catch(const std::bad_alloc&){return finish(8);}
