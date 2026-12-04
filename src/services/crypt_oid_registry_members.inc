// crypt32 OID 函式登錄的登錄存取（由 windows_certificates.cpp 在 invoke_certificate 之後引入）：
// HKLM\SOFTWARE\Microsoft\Cryptography\OID\EncodingType N\<函式名稱>\<OID>（OID 為空時只到函式名稱），依呼叫端套用 WOW64 檢視；
// 寫入沿用登錄的安全性檢查與交易，新機碼繼承父機碼的描述元。
std::u16string WindowsServices::crypt_oid_registry_path(std::uint32_t encoding,std::string_view function,std::string_view oid,std::vector<std::pair<std::u16string,std::u16string>>* levels){
    const auto fold=[](std::u16string text){for(auto& c:text)c=unicode_case_unit(c,false);return text;};
    std::vector<std::pair<std::u16string,std::u16string>> parts{{u"software",u"SOFTWARE"},{u"microsoft",u"Microsoft"},{u"cryptography",u"Cryptography"},{u"oid",u"OID"}};
    const auto type=utf8_to_utf16("EncodingType "+std::to_string(encoding));parts.emplace_back(fold(type),type);
    const auto name=utf8_to_utf16(std::string(function));parts.emplace_back(fold(name),name);
    if(!oid.empty()){const auto key=utf8_to_utf16(std::string(oid));parts.emplace_back(fold(key),key);}
    std::u16string logical(1,2);if(levels)levels->clear();
    for(const auto& [folded,display]:parts){logical+=u"\\";logical+=folded;if(levels)levels->emplace_back(registry_view_path(logical,registry_view(0,x86_)),display);}
    return registry_view_path(logical,registry_view(0,x86_));
}
std::optional<RegistryValue> WindowsServices::crypt_oid_registry_value(std::uint32_t encoding,std::string_view function,std::string_view oid,std::u16string_view name){
    if(!registry_file_.empty() && !runtime_.network.external_io)return std::nullopt;
    RegistryTransaction transaction(runtime_.registry,registry_file_,&registry_store_cache_,true);if(transaction.error)return std::nullopt;initialize_registry_views(runtime_.registry);
    const auto key=runtime_.registry.keys.find(crypt_oid_registry_path(encoding,function,oid));if(key==runtime_.registry.keys.end())return std::nullopt;
    std::u16string folded(name);for(auto& c:folded)c=unicode_case_unit(c,false);const auto value=key->second.find(folded);if(value==key->second.end())return std::nullopt;return value->second;
}
std::vector<std::pair<std::u16string,std::map<std::u16string,RegistryValue>>> WindowsServices::crypt_oid_registry_children(std::uint32_t encoding,std::string_view function){
    std::vector<std::pair<std::u16string,std::map<std::u16string,RegistryValue>>> out;if(!registry_file_.empty() && !runtime_.network.external_io)return out;
    RegistryTransaction transaction(runtime_.registry,registry_file_,&registry_store_cache_,true);if(transaction.error)return out;initialize_registry_views(runtime_.registry);
    const auto prefix=crypt_oid_registry_path(encoding,function,{})+u"\\";auto& registry=runtime_.registry;
    for(auto item=registry.keys.lower_bound(prefix);item!=registry.keys.end() && item->first.starts_with(prefix);++item){
        if(item->first.find(u'\\',prefix.size())!=std::u16string::npos)continue;
        out.emplace_back(registry.display_names.contains(item->first)?registry.display_names.at(item->first):item->first.substr(prefix.size()),item->second);
    }
    return out;
}
std::uint32_t WindowsServices::crypt_oid_registry_update(std::uint32_t encoding,std::string_view function,std::string_view oid,const std::vector<std::pair<std::u16string,std::optional<RegistryValue>>>& values,bool remove_key){
    std::vector<std::pair<std::u16string,std::u16string>> levels;
    const auto path=crypt_oid_registry_path(encoding,function,oid,&levels);
    return update_registry_values(path,levels,values,remove_key);
}
std::uint32_t WindowsServices::update_registry_values(const std::u16string& path,
        const std::vector<std::pair<std::u16string,std::u16string>>& levels,
        const std::vector<std::pair<std::u16string,std::optional<RegistryValue>>>& values,bool remove_key){
    return transaction_registry_edit([&](bool& changed){
        const auto error=edit_registry_values(path,levels,values,remove_key,runtime_.system_filetime());
        changed=!error;
        return error;
    });
}

std::uint32_t WindowsServices::transaction_registry_edit(const std::function<std::uint32_t(bool&)>& edit){
    if(!registry_file_.empty() && !runtime_.network.external_io)return 50;
    auto& registry=runtime_.registry;
    RegistryTransaction transaction(registry,registry_file_,&registry_store_cache_,false);
    if(transaction.error)return transaction.error;
    initialize_registry_views(registry);
    auto before=registry;
    try{
        bool changed=false;
        const auto error=edit(changed);
        if(error){registry=std::move(before);transaction.unchanged();return error;}
        if(!changed){transaction.unchanged();return 0;}
        if(const auto failure=commit_registry_transaction(transaction)){registry=std::move(before);return failure;}
    }catch(const SecurityDescriptorError& error){registry=std::move(before);return error.code;}
    catch(...){registry=std::move(before);throw;}
    return 0;
}

std::uint32_t WindowsServices::edit_registry_values(const std::u16string& path,
        const std::vector<std::pair<std::u16string,std::u16string>>& levels,
        const std::vector<std::pair<std::u16string,std::optional<RegistryValue>>>& values,bool remove_key,std::uint64_t now){
    auto& registry=runtime_.registry;
    if(remove_key){
        if(!registry.keys.contains(path))return 2;
        (void)registry_security_access(path,0x10000U);
        const auto erase=[&](auto item){
            for(const auto& [name,value]:item->second){(void)name;registry.bytes-=value.bytes.size();--registry.values;}
            registry.display_names.erase(item->first);
            registry.modified_times.erase(item->first);
            registry.security_descriptors.erase(item->first);
            return registry.keys.erase(item);
        };
        const auto prefix=path+u"\\";
        erase(registry.keys.find(path));
        for(auto item=registry.keys.lower_bound(prefix);item!=registry.keys.end() && item->first.starts_with(prefix);)
            item=erase(item);
        return 0;
    }
    for(const auto& [level,display]:levels){
        if(registry.keys.contains(level))continue;
        const auto parent=level.substr(0,level.find_last_of(u'\\'));
        registry.keys.try_emplace(parent);
        (void)registry_security_access(parent,4U);
        auto descriptor=registry_creation_descriptor(registry_security_descriptor(parent),{});
        registry.keys.try_emplace(level);
        registry.display_names[level]=display;
        registry.modified_times[level]=now;
        registry.security_descriptors[level]=std::move(descriptor);
    }
    if(!values.empty())(void)registry_security_access(path,2U);
    auto& key=registry.keys[path];
    for(const auto& [name,value]:values){
        std::u16string folded=name;
        for(auto& c:folded)c=unicode_case_unit(c,false);
        if(const auto old=key.find(folded);old!=key.end()){
            registry.bytes-=old->second.bytes.size();--registry.values;key.erase(old);
        }
        if(value){
            auto stored=*value;stored.display_name=name;
            registry.bytes+=stored.bytes.size();++registry.values;key[folded]=std::move(stored);
        }
    }
    registry.modified_times[path]=now;
    return 0;
}

std::uint32_t WindowsServices::edit_default_oid_module(std::uint32_t encoding,std::string_view function,std::u16string_view module,
        std::optional<std::uint32_t> position,bool strict,bool& changed,std::uint64_t now){
    std::vector<std::pair<std::u16string,std::u16string>> levels;
    const auto path=crypt_oid_registry_path(encoding,function,"DEFAULT",&levels);
    const auto* value=oid_registry_field(runtime_.registry,path,u"dll");
    if(!strict && value && value->type!=7 && value->type!=1)return 13;
    auto items=oid_dll_names(value && (value->type==7 || value->type==1)?value:nullptr);
    const auto matches=[&](const auto& item){return same_oid_name(item,module);};
    const auto found=std::ranges::find_if(items,matches);
    if(position){
        if(found!=items.end())return strict?80U:0U;
        const auto index=static_cast<std::ptrdiff_t>(std::min<std::size_t>(*position,items.size()));
        items.insert(items.begin()+index,std::u16string(module));
    }else{
        if(found==items.end())return strict?2U:0U;
        if(strict)items.erase(found);else std::erase_if(items,matches);
    }
    const auto error=edit_registry_values(path,levels,{{u"Dll",items.empty()?std::optional<RegistryValue>{}:oid_dll_list(items)}},false,now);
    if(!error)changed=true;
    return error;
}

std::uint32_t WindowsServices::register_cryptnet_providers(bool install){
    constexpr std::u16string_view module=u"cryptnet.dll",entry=u"LdapProvOpenStore";
    return transaction_registry_edit([&](bool& changed)->std::uint32_t{
        const auto now=runtime_.system_filetime();
        const std::optional<std::uint32_t> first=install?std::optional<std::uint32_t>{0}:std::nullopt;
        if(const auto error=edit_default_oid_module(1,"CertDllVerifyRevocation",module,first,false,changed,now))return error;
        for(const auto alias:{"Ldap","#16"}){
            std::vector<std::pair<std::u16string,std::u16string>> levels;
            const auto path=crypt_oid_registry_path(0,"CertDllOpenStoreProv",alias,&levels);
            const auto& registry=runtime_.registry;
            const auto owns=[&](std::u16string_view name,std::u16string_view expected){
                const auto* value=oid_registry_field(registry,path,name);
                if(!value || (value->type!=1 && value->type!=2))return false;
                const auto texts=oid_dll_names(value);
                return texts.size()==1 && same_oid_name(texts.front(),expected);
            };
            const bool owned=owns(u"dll",module) && owns(u"funcname",entry);
            if(install){
                if(owned)continue;
                if(const auto error=edit_registry_values(path,levels,
                    {{u"Dll",RegistryValue{1,utf16_bytes(module),{}}},{u"FuncName",RegistryValue{1,utf16_bytes(entry),{}}}},false,now))return error;
            }else{
                if(!owned)continue;
                // 刪除自己的值；若同一機碼另有使用者值或子機碼，予以保留。
                const auto prefix=path+u"\\";
                const auto child=registry.keys.lower_bound(prefix);
                const bool erase_key=registry.keys.at(path).size()==2 &&
                    (child==registry.keys.end() || !child->first.starts_with(prefix));
                if(const auto error=edit_registry_values(path,levels,{{u"Dll",std::nullopt},{u"FuncName",std::nullopt}},erase_key,now))return error;
            }
            changed=true;
        }
        return 0;
    });
}
