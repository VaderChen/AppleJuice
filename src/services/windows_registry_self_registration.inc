    if(self_registration){
        const bool remove=symbol=="DllUnregisterServer" || symbol=="NdrDllUnregisterProxy";
        const auto text_value=[](std::u16string name,std::u16string_view data){
            return RegistryValue{1,utf16_bytes(data),std::move(name)};
        };
        enum class Ownership {IndividualValues, FirstValue, TextOwner};
        struct EditedKey {std::uint32_t error{};bool different_owner{},remaining{};};
        // 所有變更都經同一筆 Reg* 交易，沿用 HKCR 覆寫、WOW64、ACL、通知與失敗回滾。
        const auto apply_key=[&](std::uint64_t root,const std::u16string& path,
                                 std::initializer_list<RegistryValue> fields,Ownership ownership,std::u16string_view owner_text={})->EditedKey{
            GuestScratch scratch(*this,memory,state);
            const auto name=scratch.text(path),slot=scratch.allocate(8);
            if(!name || !slot)return {8};
            const auto call=[&](std::string_view api,std::array<std::uint64_t,12> args){return *operation(api,args);};
            const auto status=call("RegOpenKeyExW",{root,name,0,1,slot});
            if(status && status!=2 && status!=3)return {status};
            if(status && remove)return {};
            std::u16string physical;
            if(!status){
                const auto handle=memory.load(GuestAddress{slot},x86_?32:64);
                physical=registry.handles.at(handle).path;
                call("RegCloseKey",{handle});
            }
            for(const auto& field:fields){
                const RegistryValue* existing=nullptr;
                if(!physical.empty()){
                    const auto& values=registry.keys.at(physical);
                    if(auto it=values.find(registry_text_fold(field.display_name));it!=values.end())existing=&it->second;
                }
                bool same=existing && existing->type==field.type && existing->bytes==field.bytes;
                const bool first=&field==fields.begin();
                if(first && !same && ownership==Ownership::TextOwner && existing && existing->type==1){
                    const RegistryTextView lookup{registry,{}};
                    const auto registered=lookup.value_at(physical);
                    same=registered && ((remove && owner_text.empty()) ||
                         registry_text_fold(*registered)==registry_text_fold(std::u16string(owner_text)));
                }
                if(first && !same && ((ownership==Ownership::FirstValue && (existing || remove)) ||
                                      (ownership==Ownership::TextOwner && remove && existing)))
                    return {0,true,true};
                if(remove?!same:same)continue;
                const auto field_name=scratch.text(field.display_name);
                if(!field_name)return {8};
                if(remove){
                    if(auto error=call("RegDeleteKeyValueW",{root,name,field_name}))return {error};
                }else{
                    const auto bytes=scratch.allocate(field.bytes.size());
                    if(!bytes)return {8};
                    memory.write(GuestAddress{bytes},field.bytes);
                    if(auto error=call("RegSetKeyValueW",{root,name,field_name,field.type,bytes,field.bytes.size()}))
                        return {error};
                }
            }
            if(remove){
                const auto prefix=physical+u"\\";
                const auto child=registry.keys.lower_bound(prefix);
                if(!registry.keys.at(physical).empty() || (child!=registry.keys.end() && child->first.starts_with(prefix)))
                    return {0,false,true};
                return {call("RegDeleteKeyW",{root,name})};
            }
            return {};
        };
        if(proxy_registration){
#include "windows_ndr_proxy_registration.inc"
        }else if(inproc_registration.second){
            constexpr std::uint64_t classes_root=0x80000000U;
            const auto image=inproc_registration.second();
            for(const auto& cls:inproc_registration.first){
                const auto key=u"CLSID\\"+windows_guid_text(cls.id);
                const auto server=apply_key(classes_root,key+u"\\InprocServer32",
                    {text_value(u"",image),text_value(u"ThreadingModel",u"Both")},Ownership::TextOwner,image);
                if(server.error)return done(server.error);
                retained_registration|=server.remaining;
                if(server.different_owner)continue; // 另一個伺服器已接管整個類別。
                const auto label=apply_key(classes_root,key,{text_value(u"",cls.name)},Ownership::IndividualValues);
                if(label.error)return done(label.error);
                retained_registration|=label.remaining;
            }
        }else{
#include "windows_rsa_csp_registration.inc"
        }
        return done(0);
    }
