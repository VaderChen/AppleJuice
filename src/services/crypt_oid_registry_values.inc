std::vector<std::u16string> oid_dll_names(const RegistryValue* value){
    std::vector<std::u16string> items;
    if(!value || (value->type!=7 && value->type!=1 && value->type!=2))return items;
    std::u16string item;
    for(std::size_t i=0;i+1<value->bytes.size();i+=2){
        const auto c=static_cast<char16_t>(value->bytes[i]|(value->bytes[i+1]<<8));
        if(c){item+=c;continue;}
        if(item.empty())break;
        items.push_back(std::move(item));item.clear();
    }
    if(!item.empty())items.push_back(std::move(item));
    return items;
}
RegistryValue oid_dll_list(const std::vector<std::u16string>& items){
    RegistryValue value{7,{},{}};
    for(const auto& item:items){
        const auto bytes=utf16_bytes(item);
        value.bytes.insert(value.bytes.end(),bytes.begin(),bytes.end());
    }
    value.bytes.push_back(0);value.bytes.push_back(0);
    return value;
}
bool same_oid_name(std::u16string_view left,std::u16string_view right){
    const auto fold=[](char16_t c){return unicode_case_unit(c,false);};
    return std::ranges::equal(left,right,{},fold,fold);
}
const RegistryValue* oid_registry_field(const RegistryState& state,const std::u16string& path,std::u16string_view name){
    const auto key=state.keys.find(path);
    if(key==state.keys.end())return nullptr;
    const auto value=key->second.find(std::u16string(name));
    return value==key->second.end()?nullptr:&value->second;
}
