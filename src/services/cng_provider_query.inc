// 在同一個唯讀登錄交易內解析別名、介面與提供者優先順序。
using cng_config::Image;
using cng_config::Interface;
using cng_config::Provider;
using cng_config::Reference;

std::uint32_t registered_flags(const RegistryState& registry,const std::u16string& display){
    const auto* value=find_value(registry,folded(display),u"Flags");
    if(!value || value->type!=4 || value->bytes.size()!=4)return 0;
    const auto& b=value->bytes;
    return b[0]|(std::uint32_t(b[1])<<8)|(std::uint32_t(b[2])<<16)|(std::uint32_t(b[3])<<24);
}
std::u16string image_path(const RegistryValue* value){
    std::u16string result;
    if(value && value->type==1)for(std::size_t i=0;i+1<value->bytes.size();i+=2){
        const auto c=static_cast<char16_t>(value->bytes[i]|(value->bytes[i+1]<<8));
        if(!c)break;
        result.push_back(c);
    }
    return result;
}
constexpr std::array<unsigned,11> interface_ids{1,2,3,4,5,6,7,0x10001,0x10002,0x10003,0x10004};

std::vector<Provider> registered_providers(const RegistryState& registry){
    using namespace cng_config;
    std::vector<Provider> providers;
    auto names=children(registry,providers_display);
    if(!registry.keys.contains(folded(std::u16string(providers_display)+u"\\"+cng_catalog::primitive_provider)))
        names.insert(names.begin(),cng_catalog::primitive_provider);
    append_name(names,storage_provider);
    for(auto& name:names){
        const auto path=std::u16string(providers_display)+u"\\"+name;
        Provider provider{name,{},{}};
        const bool registered=registry.keys.contains(folded(path));
        if(registered)provider.aliases=multi_strings(find_value(registry,folded(path),u"Aliases"));
        for(unsigned i=0;i<2;++i){
            Image image;
            const auto branch=path+(i?u"\\KM":u"\\UM");
            if(registered){
                image.path=image_path(find_value(registry,folded(branch),u"Image"));
                if(image.path.empty())continue;
                for(const auto id:interface_ids){
                    const auto key=branch+u"\\"+interface_name(id);
                    if(registry.keys.contains(folded(key)))
                        image.interfaces.push_back({id,registered_flags(registry,key),multi_strings(find_value(registry,folded(key),u"Functions"))});
                }
            }else if(same(name,cng_catalog::primitive_provider)){
                image.path=i?u"cng.sys":u"bcryptprimitives.dll";
                for(const auto& algorithm:cng_catalog::algorithms){
                    auto it=std::ranges::find(image.interfaces,algorithm.kind,&Interface::id);
                    if(it==image.interfaces.end()){
                        image.interfaces.push_back({algorithm.kind,0,{}});
                        it=std::prev(image.interfaces.end());
                    }
                    it->functions.emplace_back(algorithm.name);
                }
            }else if(!i && same(name,storage_provider)){
                image.path=u"ncryptprov.dll";
                image.interfaces.push_back({0x10001,0,{u"KEY_STORAGE"}});
            }else continue;
            provider.images[i]=std::move(image);
        }
        providers.push_back(std::move(provider));
    }
    return providers;
}
bool provider_named(const Provider& provider,std::u16string_view name){
    return same(provider.name,name) || std::ranges::any_of(provider.aliases,[&](const auto& alias){return same(alias,name);});
}
const Interface* image_interface(const std::optional<Image>& image,unsigned id){
    if(!image)return nullptr;
    const auto it=std::ranges::find(image->interfaces,id,&Interface::id);
    return it==image->interfaces.end()?nullptr:&*it;
}
bool filter_registration(Provider& provider,unsigned mode,unsigned id){
    bool matches=false;
    for(unsigned i=0;i<2;++i){
        auto& image=provider.images[i];
        if(!(mode&(1U<<i)))image.reset();
        if(!image)continue;
        if(id){
            std::erase_if(image->interfaces,[&](const auto& entry){return entry.id!=id;});
            if(image->interfaces.empty()){image.reset();continue;}
        }
        matches=true;
    }
    return matches;
}
void read_properties(const RegistryState& registry,const std::u16string& display,Reference& ref){
    const auto it=registry.keys.find(folded(display+u"\\Properties"));
    if(it==registry.keys.end())return;
    for(const auto& [key,value]:it->second)if(value.type==3){
        const auto existing=std::ranges::find_if(ref.properties,[&](const auto& item){return same(item.first,key);});
        if(existing!=ref.properties.end())ref.properties.erase(existing);
        ref.properties.emplace(value.display_name.empty()?key:value.display_name,value.bytes);
    }
}
struct ProviderSearch {
    std::u16string context,function,provider;
    unsigned interface_id,mode,flags;
};
std::vector<Reference> resolve_providers(const RegistryState& registry,const ProviderSearch& search){
    const auto registrations=registered_providers(registry);
    const bool is_default=same(search.context,u"Default");
    const bool constrained=(registered_flags(registry,context_display(search.context))&crypt_exclusive)!=0;
    std::set<std::u16string> selected;
    std::vector<Reference> refs;
    for(const auto id:interface_ids){
        if(search.interface_id && id!=search.interface_id)continue;
        const auto local=read_functions(registry,search.context,id);
        const bool fallback=!is_default && (!constrained || local.has_value());
        const auto defaults=fallback?read_functions(registry,u"Default",id):std::nullopt;
        auto functions=local.value_or(std::vector<std::u16string>{});
        if(defaults)for(const auto& f:*defaults)append_name(functions,f);
        for(const auto& function:functions){
            if(!search.function.empty() && !same(search.function,function))continue;
            const auto local_key=interface_display(search.context,id)+u"\\"+function;
            const auto default_key=interface_display(u"Default",id)+u"\\"+function;
            const bool in_local=local && std::ranges::any_of(*local,[&](const auto& f){return same(f,function);});
            const auto flags=registered_flags(registry,in_local?local_key:default_key);
            std::vector<std::u16string> names;
            if(in_local)names=read_providers(registry,search.context,id,function);
            if(!(flags&crypt_exclusive)){
                if(defaults && std::ranges::any_of(*defaults,[&](const auto& f){return same(f,function);}))
                    for(const auto& name:read_providers(registry,u"Default",id,function))append_name(names,name);
                for(const auto& reg:registrations)append_name(names,reg.name);
            }else if(!in_local)names=read_providers(registry,u"Default",id,function);
            std::set<std::u16string> seen;
            for(const auto& name:names){
                const auto owner=std::ranges::find_if(registrations,[&](const auto& p){return provider_named(p,name);});
                if(owner==registrations.end() || (!search.provider.empty() && !provider_named(*owner,search.provider)))continue;
                const auto canonical=folded(owner->name);
                if(!seen.insert(canonical).second)continue;
                if(!selected.empty() && !(search.flags&2U) && !selected.contains(canonical))continue;
                if(!(search.flags&1U) && selected.contains(canonical))continue;
                Reference ref{id,function,owner->name,{},{}};
                for(unsigned i=0;i<2;++i)if(search.mode&(1U<<i)){
                    const auto* iface=image_interface(owner->images[i],id);
                    if(iface && std::ranges::any_of(iface->functions,[&](const auto& f){return same(f,function);}))
                        ref.images[i]=std::pair{owner->images[i]->path,iface->flags};
                }
                if(!ref.images[0] && !ref.images[1])continue;
                if(fallback)read_properties(registry,default_key,ref);
                if(in_local)read_properties(registry,local_key,ref);
                refs.push_back(std::move(ref));selected.insert(canonical);
            }
        }
    }
    return refs;
}
