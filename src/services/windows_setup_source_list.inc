// 安裝來源的查詢結果是程序堆積上的獨立快照；登錄中的兩份清單依機器、使用者順序合併。
if(name=="SetupCancelTemporarySourceList"){
    setup_inf_->temporary_sources.reset();
    return succeed();
}
if(name.starts_with("SetupFreeSourceList")){
    if(!arg(0))return fail(87);
    const GuestAddress slot{arg(0)};
    const auto list=memory.load(slot,width);
    memory.check(slot,unit,Access::Write);
    const auto snapshot=setup_inf_->source_snapshots.find(list);
    const auto generation=runtime_.heap_generations.find(list);
    if(snapshot==setup_inf_->source_snapshots.end() || generation==runtime_.heap_generations.end() ||
       snapshot->second.first!=generation->second || snapshot->second.second!=static_cast<std::uint32_t>(arg(1)))return fail(87);
    if(!free_heap(memory,list,state))return fail(87);
    setup_inf_->source_snapshots.erase(snapshot);
    memory.store(slot,width,0);
    return succeed();
}
if(name.starts_with("SetupQuerySourceList") || name.starts_with("SetupSetSourceList") ||
   name.starts_with("SetupAddToSourceList") || name.starts_with("SetupRemoveFromSourceList")){
    using Sources=std::vector<std::u16string>;
    const bool query=name.starts_with("SetupQuery"),replace=name.starts_with("SetupSet"),remove=name.starts_with("SetupRemove");
    const auto flags=static_cast<std::uint32_t>(arg(0));
    const auto scopes=flags&0x71U;
    const auto allowed=query?0x431U:replace?0x433U:remove?0x571U:0x671U;
    if(flags&~allowed)return fail(87);
    if(replace && (!scopes || ((scopes&1) && (scopes&~1U))))return fail(87);
    auto& temporary=setup_inf_->temporary_sources;
    if(!query && !scopes && !temporary)return fail(87);
    if(query){
        if(!arg(1) || !arg(2))return fail(87);
        memory.check(GuestAddress{arg(1)},unit,Access::Write);
        memory.check(GuestAddress{arg(2)},4,Access::Write);
    }
    const auto normalized=[&](std::u16string path){
        std::replace(path.begin(),path.end(),u'/',u'\\');
        std::size_t root=0;
        const auto type=windows_dos_path_type(path);
        if(type==WindowsDosPathType::UncAbsolute)root=windows_unc_root_length(path);
        else if(fold(path.substr(0,8))==u"\\\\?\\unc\\")
            root=6+windows_unc_root_length(u"\\\\"+path.substr(8));
        else if(type==WindowsDosPathType::DriveAbsolute)root=2;
        else if(type==WindowsDosPathType::Rooted)root=1;
        const auto trim_limit=type==WindowsDosPathType::DriveAbsolute?3:root;
        while(path.size()>trim_limit && path.back()==u'\\')path.pop_back();
        if(!(flags&0x400U)){
            const auto slash=path.find_last_of(u'\\');
            if(slash!=path.npos && slash>=root){
                const auto leaf=fold(path.substr(slash+1));
                for(auto platform:{u"i386",u"x86",u"amd64",u"arm64",u"ia64",u"alpha",u"mips",u"ppc"})
                    if(leaf==platform){path.resize(slash);break;}
            }
        }
        return path;
    };
    const auto path_key=[](const std::u16string& shown){
        auto key=fold(shown);
        // SetupQuerySourceList 將磁碟根部的平台子目錄顯示為 C:，搜尋與刪除時仍指同一個來源根目錄。
        if(key.size()==2 && key[1]==u':')key.push_back(u'\\');
        return key;
    };
    Sources items;
    if(replace){
        const auto count=static_cast<std::uint32_t>(arg(2));
        if(count && !arg(1))return fail(87);
        for(std::uint32_t i=0;i<count;++i){
            const auto item=memory.load(GuestAddress{arg(1)+static_cast<std::uint64_t>(i)*unit},width);
            if(!item)return fail(87);
            items.push_back(read_text(item));
        }
    }else if(!query){
        if(!arg(1))return fail(87);
        items.push_back(normalized(text_arg(1)));
        if(items.front().empty())return fail(87);
    }
    const auto updated=[&](Sources list){
        if(replace)return items;
        const auto key=path_key(items.front());
        std::erase_if(list,[&](const auto& item){
            const auto value=path_key(normalized(item));
            return key==value || (remove && (flags&0x100U) && value.size()>key.size() &&
                value.starts_with(key) && (key.back()==u'\\' || value[key.size()]==u'\\'));
        });
        if(!remove){
            if(flags&0x200U)list.push_back(items.front());else list.insert(list.begin(),items.front());
        }
        return list;
    };
    Sources merged;
    std::set<std::u16string> seen;
    const auto append_unique=[&](const Sources& list){
        for(const auto& item:list){
            auto path=normalized(item);
            if(!path.empty() && seen.insert(path_key(path)).second)
                merged.push_back(std::move(path));
        }
    };
    if((!replace && temporary) || (scopes&1U)){
        if(query){if(temporary)append_unique(*temporary);}
        else {temporary=updated(temporary.value_or(Sources{}));return succeed();}
    }else{
        bool machine=(scopes&0x10U)!=0,current=(scopes&0x20U)!=0;
        if(query && !scopes)machine=current=true;
        if(!query && (machine || (scopes&0x40U))){
            initialize_tokens();
            const auto& token=runtime_.token_objects.at(effective_token_id());
            const auto sid=sddl_sid("BA");
            const bool admin=security::token_sid_matches(token,sid,false) &&
                (!token.restriction_check || security::token_sid_matches(token,sid,false,true));
            if(machine && !admin)return fail(5);
            if(scopes&0x40U){machine|=admin;current|=!admin;}
        }
        if(!registry_file_.empty() && !runtime_.network.external_io)return fail(50);
        auto& registry=runtime_.registry;
        RegistryTransaction transaction(registry,registry_file_,&registry_store_cache_,query);
        if(transaction.error)return fail(transaction.error);
        std::optional<RegistryState> before;
        if(!query)before=registry;
        std::vector<std::pair<std::u16string,std::uint32_t>> changes;
        try{
            for(bool system:{true,false}){
                if(!(system?machine:current))continue;
                auto root=registry_security_handle(system?0x80000002U:0x80000001U,0).first;
                const auto path=registry_view_path(root+u"\\software\\microsoft\\windows\\currentversion\\setup",registry_view(0,x86_));
                const auto key=registry.keys.find(path);
                Sources values;
                if(key!=registry.keys.end()){
                    (void)registry_security_access(path,query?1U:3U);
                    const auto value=key->second.find(u"installation sources");
                    if(!replace && value!=key->second.end()){
                        const auto& raw=value->second.bytes;
                        if(value->second.type!=7 || (raw.size()&1U))throw Failure{13};
                        std::u16string item;
                        for(std::size_t i=0;i<raw.size();i+=2){
                            const auto c=static_cast<char16_t>(raw[i]|(std::uint32_t{raw[i+1]}<<8));
                            if(c)item.push_back(c);
                            else {if(item.empty())break;values.push_back(std::move(item));item.clear();}
                        }
                        if(!item.empty())throw Failure{13};
                    }
                }
                if(query){append_unique(values);continue;}
                auto next=updated(values);
                if(remove && values==next)continue;
                const auto now=runtime_.system_filetime();
                for(auto i=path.find(u'\\');i!=path.npos;){
                    const auto end=path.find(u'\\',i+1);
                    const auto child=path.substr(0,end);
                    if(!registry.keys.contains(child)){
                        const auto parent=path.substr(0,i);
                        (void)registry_security_access(parent,4);
                        auto acl=registry_creation_descriptor(registry_security_descriptor(parent),{});
                        registry_direct::ensure_key(registry,child,now);
                        registry.security_descriptors[child]=std::move(acl);
                        changes.emplace_back(parent,1);
                    }
                    i=end;
                }
                (void)registry_security_access(path,2);
                std::u16string joined;
                for(const auto& item:next){joined+=item;joined.push_back(0);}
                if(joined.empty())joined.push_back(0);
                registry_direct::put_value(registry,path,u"Installation Sources",7,utf16_bytes(joined),now);
                changes.emplace_back(path,4);
            }
            if(!query && !changes.empty())if(const auto error=commit_registry_transaction(transaction))throw Failure{error};
        }catch(const SecurityDescriptorError& error){if(before)registry=std::move(*before);return fail(error.code);}
         catch(...){if(before)registry=std::move(*before);throw;}
        if(!query){
            if(replace)temporary.reset();
            for(const auto& [path,change]:changes)poll_registry_notifications(false,path,change);
            if(!changes.empty())poll_registry_notifications(false,{},0,&memory);
            return succeed();
        }
    }
    // 指標陣列與所有字串同一個配置，讓任何失敗都能一次釋放。
    std::vector<std::vector<std::uint8_t>> strings;
    std::uint64_t size=(merged.size()+1)*unit;
    for(const auto& item:merged){
        if(wide)strings.push_back(utf16_bytes(item));
        else {const auto bytes=utf16_to_ansi(item);strings.emplace_back(bytes.begin(),bytes.end());strings.back().push_back(0);}
        size+=strings.back().size();
    }
    const auto block=allocate_heap(memory,size);
    if(!block)return fail(8);
    try{
        auto cursor=block+(merged.size()+1)*unit;
        for(std::size_t i=0;i<strings.size();++i){
            memory.store(GuestAddress{block+i*unit},width,cursor);
            memory.write(GuestAddress{cursor},strings[i]);cursor+=strings[i].size();
        }
        memory.store(GuestAddress{block+merged.size()*unit},width,0);
        setup_inf_->source_snapshots.insert_or_assign(block,std::pair{runtime_.heap_generations.at(block),static_cast<std::uint32_t>(merged.size())});
        memory.store(GuestAddress{arg(1)},width,block);
        memory.store(GuestAddress{arg(2)},32,merged.size());
    }catch(...){setup_inf_->source_snapshots.erase(block);(void)free_heap(memory,block,state);throw;}
    return succeed();
}
