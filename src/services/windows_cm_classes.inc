// CM 類別函式：與 SetupDi 類別共用 Control\Class 與 DeviceClasses 的登錄資料（上方已同步裝置節點的類別）。
const auto class_guid=[&](std::uint64_t pointer){WindowsGuid guid{};memory.read(GuestAddress{pointer},guid);return guid;};
const auto class_key=[&](bool interface_kind,const WindowsGuid& guid){return (interface_kind?interface_root:root)+u"\\"+folded(windows_guid_text(guid));};
const auto encode=[&](std::u16string_view text){std::vector<std::uint8_t> bytes;if(wide)bytes=utf16_bytes(text);else {const auto ansi=utf16_to_ansi(std::u16string(text));bytes.assign(ansi.begin(),ansi.end());bytes.push_back(0);}return bytes;};
const auto value_of=[&](const std::u16string& path,std::u16string_view value_name)->const RegistryValue*{
    const auto key=registry.keys.find(path);if(key==registry.keys.end())return nullptr;const auto found=key->second.find(std::u16string(value_name));return found==key->second.end()?nullptr:&found->second;
};
// DEVPKEY_DeviceClass_*（安裝類別）與 DEVPKEY_DeviceInterfaceClass_*（介面類別）的 fmtid（devpkey.h）：安裝類別的 pid 2～12 為 {259abffc-…}，
// 對應舊 SPCRP_* 的 pid 19、20、25～29（UpperFilters、LowerFilters、Security、SecuritySDS、DevType、Exclusive、Characteristics）為 {4321918b-…}。
static constexpr std::array<std::uint8_t,16> device_class_format{0xfc,0xbf,0x9a,0x25,0xa7,0x50,0xce,0x47,0xaf,0x08,0x68,0xc9,0xa7,0xd7,0x33,0x66};
static constexpr std::array<std::uint8_t,16> class_registry_format{0x8b,0x91,0x21,0x43,0x9e,0xf6,0x0d,0x47,0xa5,0xde,0x4d,0x88,0xc7,0x5a,0xd2,0x4b};
static constexpr std::array<std::uint8_t,16> interface_class_format{0x99,0x3a,0xc8,0x14,0x3f,0x0b,0xb7,0x44,0xbe,0x4c,0xa1,0x78,0xd3,0x99,0x05,0x64};
// 內建類別屬性 pid 所屬的 fmtid。
const auto builtin_class_format=[](bool interface_kind,std::uint32_t pid)->const std::array<std::uint8_t,16>&{
    if(interface_kind)return interface_class_format;return pid==19 || pid==20 || (pid>=25 && pid<=29)?class_registry_format:device_class_format;};
// 自訂類別屬性（沒有登錄對應的屬性鍵）：類別鍵的 Properties\{fmtid}\<pid 十六進位>，預設值型別為 0xFFFF0000｜DEVPROPTYPE，與裝置的自訂屬性同格式。
const auto class_custom_tail=[&](const DevicePropertyKey& key){
    constexpr char16_t digits[]=u"0123456789abcdef";std::u16string id;const int top=key.id>0xffffU?28:12;for(int shift=top;shift>=0;shift-=4)id+=digits[(key.id>>shift)&15U];
    return guid_name(key.format)+u"\\"+id;};
const auto class_custom=[&](const std::u16string& path,const DevicePropertyKey& key)->std::optional<UnifiedDeviceProperty>{
    const auto* value=value_of(path+u"\\properties\\"+class_custom_tail(key),u"");if(!value || (value->type&0xffff0000U)!=0xffff0000U)return std::nullopt;
    return UnifiedDeviceProperty{value->type&0xffffU,value->bytes};};
const auto class_custom_keys=[&](const std::u16string& path){
    std::vector<DevicePropertyKey> keys;const auto prefix=path+u"\\properties\\";
    for(auto item=registry.keys.lower_bound(prefix);item!=registry.keys.end() && item->first.starts_with(prefix);++item){
        const auto rest=std::u16string_view(item->first).substr(prefix.size()); // {8-4-4-4-12}\xxxx
        if(rest.size()<40 || rest.size()>47 || rest[38]!=u'\\')continue;
        const auto value=item->second.find(u"");if(value==item->second.end() || (value->second.type&0xffff0000U)!=0xffff0000U)continue;
        const auto guid=parse_windows_guid(rest.substr(0,38),true);if(!guid)continue;
        DevicePropertyKey key;key.format=*guid;bool valid=true;
        for(const auto c:rest.substr(39)){const int digit=c>=u'0' && c<=u'9'?c-u'0':c>=u'a' && c<=u'f'?c-u'a'+10:-1;if(digit<0){valid=false;break;}key.id=key.id*16+static_cast<std::uint32_t>(digit);}
        if(valid)keys.push_back(key);
    }
    return keys;};
if(name=="CM_Enumerate_Classes"){
    // (ulClassIndex, ClassGuid, ulFlags)：CM_ENUMERATE_CLASSES_INSTALLER／INTERFACE；超過結尾回 CR_NO_SUCH_VALUE。
    const auto kind=static_cast<std::uint32_t>(arg(2));if(!arg(1))return finish(3);if(kind>1)return finish(4);
    const auto prefix=(kind?interface_root:root)+u"\\";std::vector<WindowsGuid> list;
    for(const auto& [path,entries]:registry.keys){
        (void)entries;if(!path.starts_with(prefix))continue;const auto tail=std::u16string_view(path).substr(prefix.size());
        if(tail.find(u'\\')!=tail.npos)continue;if(const auto guid=parse_windows_guid(tail,true))list.push_back(*guid);
    }
    const auto index=static_cast<std::uint32_t>(arg(0));if(index>=list.size())return finish(37);
    memory.write(GuestAddress{arg(1)},list[index]);return finish(0);
}
if(name.starts_with("CM_Get_Class_Key_Name")){
    // (ClassGuid, pszKeyName, pulLength, ulFlags)：類別鍵名稱即大寫的 {GUID}；長度以字元（A 為位元組）計並含結尾 NUL。
    if(!arg(0) || !arg(2))return finish(3);if(arg(3))return finish(4);
    const auto text=windows_guid_text(class_guid(arg(0)));const auto bytes=encode(text);const auto required=wide?bytes.size()/2:bytes.size();
    const auto capacity=memory.load(GuestAddress{arg(2)},32);memory.check(GuestAddress{arg(2)},4,Access::Write);memory.store(GuestAddress{arg(2)},32,required);
    if(!arg(1) || capacity<required)return finish(26);memory.write(GuestAddress{arg(1)},bytes);return finish(0);
}
if(name.starts_with("CM_Get_Class_Name")){
    // (ClassGuid, Buffer, pulLength, ulFlags)：安裝類別的名稱（Control\\Class\\{GUID} 的 Class 值）；類別不存在回 CR_NO_SUCH_VALUE。
    if(!arg(0) || !arg(2))return finish(3);if(arg(3))return finish(4);
    const auto* value=value_of(class_key(false,class_guid(arg(0))),u"class");if(!value || value->type!=1)return finish(37);
    auto text=std::u16string(value->bytes.size()/2,u'\0');for(std::size_t i=0;i<text.size();++i)text[i]=static_cast<char16_t>(value->bytes[i*2]|value->bytes[i*2+1]<<8);
    if(const auto end=text.find(u'\0');end!=text.npos)text.resize(end);
    const auto bytes=encode(text);const auto required=wide?bytes.size()/2:bytes.size();
    const auto capacity=memory.load(GuestAddress{arg(2)},32);memory.check(GuestAddress{arg(2)},4,Access::Write);memory.store(GuestAddress{arg(2)},32,required);
    if(!arg(1) || capacity<required)return finish(26);memory.write(GuestAddress{arg(1)},bytes);return finish(0);
}
if(name.starts_with("CM_Open_Class_Key")){
    // (ClassGuid, pszClassName, samDesired, Disposition, phkClass, ulFlags)：HKLM 類別鍵對未提升的帳號只開放讀取，
    // 與 CM_Open_DevNode_Key 相同；建立新類別鍵需要寫入權，回 CR_ACCESS_DENIED。
    if(!arg(4))return finish(3);const auto kind=static_cast<std::uint32_t>(arg(5)),disposition=static_cast<std::uint32_t>(arg(3)),access=static_cast<std::uint32_t>(arg(2));
    if(kind>1)return finish(4);if(disposition>1)return finish(31);memory.check(GuestAddress{arg(4)},x86_?4:8,Access::Write);
    const auto path=arg(0)?class_key(kind==1,class_guid(arg(0))):kind==1?interface_root:root;
    if(!registry.keys.contains(path))return finish(disposition==1?46U:51U);
    const auto requested=access&~0x02000300U;if(requested&~0x20019U)return finish(51);
    if(registry.handles.size()>=4096)return finish(2);
    const auto token=registry.next_handle++;registry.handles.emplace(token,RegistryHandle{path,(access&0x02000000U)?0x20019U:requested,registry_view(access,x86_),path});
    memory.store(GuestAddress{arg(4)},x86_?32:64,token);return finish(0);
}
if(name.starts_with("CM_Get_Class_Registry_Property") || name.starts_with("CM_Set_Class_Registry_Property")){
    // Get：(ClassGuid, ulProperty, pulRegDataType, Buffer, pulLength, ulFlags, hMachine)；Set：(ClassGuid, ulProperty, Buffer, ulLength, ulFlags, hMachine)。
    // 篩選器在類別鍵，其餘在 Properties 子鍵；SECURITY_SDS 與 SECURITY 共用同一個二進位值，以 SDDL 文字交換。
    const bool set=name.starts_with("CM_Set");if(!machine_valid(arg(set?5:6)))return finish(49);
    if(!arg(0) || (!set && !arg(4)))return finish(3);if(arg(set?4:5))return finish(4);
    const auto property=static_cast<std::uint32_t>(arg(1));std::u16string_view value_name;bool nested=true;std::uint32_t type=4;
    switch(property){case 0x12:value_name=u"upperfilters";nested=false;type=7;break;case 0x13:value_name=u"lowerfilters";nested=false;type=7;break;
        case 0x18:case 0x19:value_name=u"security";type=3;break;case 0x1a:value_name=u"devicetype";break;case 0x1b:value_name=u"exclusive";break;case 0x1c:value_name=u"devicecharacteristics";break;default:return finish(53);}
    const auto base=class_key(false,class_guid(arg(0)));if(!registry.keys.contains(base))return finish(46);
    const auto path=nested?base+u"\\properties":base;
    if(!set){
        const auto* value=value_of(path,value_name);if(!value)return finish(37);
        std::vector<std::uint8_t> bytes;std::uint32_t reported=value->type;
        if(property==0x19){bytes=encode(utf8_to_utf16(sddl_text(security::parse_relative_descriptor(value->bytes),0xfU,machine_account_domain())));reported=1;}
        else bytes=property_bytes(*value,wide);
        const auto capacity=memory.load(GuestAddress{arg(4)},32);memory.check(GuestAddress{arg(4)},4,Access::Write);if(arg(2))memory.check(GuestAddress{arg(2)},4,Access::Write);
        memory.store(GuestAddress{arg(4)},32,bytes.size());if(arg(2))memory.store(GuestAddress{arg(2)},32,reported);
        if(!arg(3) || capacity<bytes.size())return finish(26);memory.write(GuestAddress{arg(3)},bytes);return finish(0);
    }
    if(!administrator())return finish(51);
    const auto length=static_cast<std::uint32_t>(arg(3));std::optional<RegistryValue> data;
    if(arg(2) && length){
        std::vector<std::uint8_t> bytes(length);memory.read(GuestAddress{arg(2)},bytes);RegistryValue value;value.type=type;
        if(type==7){
            if(wide){if(length%2)return finish(31);value.bytes=std::move(bytes);}
            else {value.bytes=utf16_bytes(utf8_to_utf16(std::string(bytes.begin(),bytes.end())));value.bytes.resize(value.bytes.size()-2);}
            if(value.bytes.size()<4 || value.bytes[value.bytes.size()-1] || value.bytes[value.bytes.size()-2] || value.bytes[value.bytes.size()-3] || value.bytes[value.bytes.size()-4])return finish(31);
        }else if(property==0x19){
            std::u16string text;if(wide){for(std::size_t i=0;i+1<bytes.size();i+=2){const auto c=static_cast<char16_t>(bytes[i]|(bytes[i+1]<<8));if(!c)break;text.push_back(c);}}else text=utf8_to_utf16(std::string(reinterpret_cast<const char*>(bytes.data()),strnlen(reinterpret_cast<const char*>(bytes.data()),bytes.size())));
            try{value.bytes=sddl_descriptor(utf16_to_utf8(text),machine_account_domain());}catch(const SddlError&){return finish(31);}
        }else if(type==3){try{(void)security::parse_relative_descriptor(bytes);}catch(...){return finish(31);}value.bytes=std::move(bytes);}
        else {if(length!=4)return finish(31);value.bytes=std::move(bytes);}
        value.display_name=std::u16string(value_name);data=std::move(value);
    }
    const auto previous=registry;
    if(data){
        for(std::size_t end=1;;){registry.keys.try_emplace(path.substr(0,end));end=path.find(u'\\',end+1);if(end==path.npos){registry.keys.try_emplace(path);break;}}
        auto& entries=registry.keys[path];const auto old=entries.find(std::u16string(value_name));
        if(old!=entries.end()){registry.bytes-=old->second.bytes.size();entries.erase(old);}else ++registry.values;
        registry.bytes+=data->bytes.size();entries.emplace(std::u16string(value_name),std::move(*data));
        if(registry.bytes>output_limit || registry.values>4096 || registry.keys.size()>4096){registry=previous;return finish(2);}
    }else if(const auto key=registry.keys.find(path);key!=registry.keys.end()){
        if(const auto old=key->second.find(std::u16string(value_name));old!=key->second.end()){registry.bytes-=old->second.bytes.size();--registry.values;key->second.erase(old);}
        else return finish(0);
    }else return finish(0);
    if(transaction.commit()){registry=previous;return finish(29);}
    return finish(0);
}
if(name.starts_with("CM_Set_Class_Property")){
    // (ClassGUID, PropertyKey, PropertyType, PropertyBuffer, PropertyBufferSize, ulFlags)：ulFlags 為 CM_CLASS_PROPERTY_INSTALLER（0）／INTERFACE（1）。
    // 可寫的內建屬性只有 {4321918b-…} 的 UpperFilters、LowerFilters、Security、SecuritySDS、DevType、Exclusive、Characteristics（與 CM_Set_Class_Registry_Property
    // 的 CM_CRP 相同），寫入 CM_Get_Class_Property 讀取的同一個類別鍵值（型別須相符）；其餘內建屬性（{259abffc-…} 的 pid 2～12、介面類別名稱）唯讀，
    // 回 CR_ACCESS_DENIED（與裝置內建屬性回 ERROR_ACCESS_DENIED 一致）。其他屬性鍵存為自訂屬性；DEVPROP_TYPE_EMPTY 刪除。
    // 寫入 HKLM 類別鍵需要系統管理員；類別不存在為 CR_NO_SUCH_REGISTRY_KEY；登錄鍵或值超過上限為 CR_OUT_OF_MEMORY。
    const auto kind=static_cast<std::uint32_t>(arg(5));if(kind>1)return finish(4);if(!arg(0) || !arg(1))return finish(3);
    const auto type=static_cast<std::uint32_t>(arg(2)),size=static_cast<std::uint32_t>(arg(4));
    if((type&~0x3fffU) || (type&0xfffU)>0x19U || (type&0x3000U)==0x3000U)return finish(31);
    if(type?(!arg(3) && size):(arg(3) || size))return finish(type?3U:31U);
    if(size>65536)return finish(2);
    const bool interface_kind=kind==1;const auto guid=class_guid(arg(0));const auto path=class_key(interface_kind,guid);if(!registry.keys.contains(path))return finish(46);
    const auto key=read_device_property_key(memory,arg(1));if(!valid_device_property_key(key))return finish(53);
    std::vector<std::uint8_t> bytes(size);if(size)memory.read(GuestAddress{arg(3)},bytes);
    if(!administrator())return finish(0x33);
    const auto result=[&](std::uint32_t error){return finish(error==0?0U:error==8?2U:error==5?0x33U:0x1dU);};
    const std::u16string display=std::u16string(1,2)+u"\\SYSTEM\\CurrentControlSet\\Control\\"+(interface_kind?u"DeviceClasses":u"Class")+u"\\"+windows_guid_text(guid);
    // (pid, 登錄值名稱, 是否在 Properties 子鍵, DEVPROPTYPE, 登錄型別)：與 CM_Get_Class_Property 的讀取對應。
    struct Mapping {std::uint32_t pid;std::u16string_view value;bool nested;std::uint32_t type,registry_type;};
    static constexpr Mapping installer_map[]{{19,u"UpperFilters",false,0x2012,7},{20,u"LowerFilters",false,0x2012,7},{25,u"Security",true,0x13,3},{26,u"Security",true,0x14,3},
        {27,u"DeviceType",true,7,4},{28,u"Exclusive",true,17,4},{29,u"DeviceCharacteristics",true,6,4}};
    const Mapping* mapping=nullptr;
    if(!interface_kind && key.format==class_registry_format)for(const auto& item:installer_map)if(item.pid==key.id){mapping=&item;break;}
    const bool read_only=interface_kind?key.format==interface_class_format && key.id==3:key.format==device_class_format && key.id>=2 && key.id<=12;
    if(read_only)return finish(0x33);
    if(!mapping){
        const auto tail=class_custom_tail(key),stored=path+u"\\properties\\"+tail;
        if(!type)return registry.keys.contains(stored)?result(erase_registry_tree_locked(registry,transaction,stored)):finish(0);
        RegistryValue value;value.type=0xffff0000U|type;value.bytes=std::move(bytes);
        return result(write_registry_key_locked(registry,transaction,display+u"\\Properties\\"+tail,{{std::u16string{},std::move(value)}},{},output_limit));
    }
    const auto target=mapping->nested?path+u"\\properties":path;const auto target_display=mapping->nested?display+u"\\Properties":display;
    const std::u16string value_name(mapping->value);
    const auto remove=[&]{return value_of(target,folded(value_name))?result(write_registry_key_locked(registry,transaction,target_display,{},{value_name},output_limit)):finish(0);};
    if(!type)return remove();
    if(type!=mapping->type)return finish(31);
    RegistryValue value;value.type=mapping->registry_type;value.display_name=value_name;
    switch(mapping->type){
    case 0x2012:if(size<4 || size%2 || bytes[size-1] || bytes[size-2] || bytes[size-3] || bytes[size-4])return finish(31);value.bytes=std::move(bytes);break;
    case 17:if(size!=1)return finish(31);value.bytes={static_cast<std::uint8_t>(bytes[0]?1:0),0,0,0};break; // Exclusive：REG_DWORD
    case 6:case 7:if(size!=4)return finish(31);value.bytes=std::move(bytes);break;
    case 0x13:try{(void)security::parse_relative_descriptor(bytes);}catch(...){return finish(31);}value.bytes=std::move(bytes);break;
    case 0x14:{
        std::u16string text;for(std::size_t i=0;i+1<bytes.size();i+=2){const auto c=static_cast<char16_t>(bytes[i]|(bytes[i+1]<<8));if(!c)break;text.push_back(c);}
        try{value.bytes=sddl_descriptor(utf16_to_utf8(text),machine_account_domain());}catch(const SddlError&){return finish(31);}break;}
    default:return finish(31);
    }
    return result(write_registry_key_locked(registry,transaction,target_display,{{value_name,std::move(value)}},{},output_limit));
}
if(name.starts_with("CM_Get_Class_Property")){
    // Get：(ClassGUID, PropertyKey, PropertyType, PropertyBuffer, PropertyBufferSize, ulFlags)；Keys：(ClassGUID, PropertyKeyArray, PropertyKeyCount, ulFlags)。
    // CM_CLASS_PROPERTY_INSTALLER 讀 DEVPKEY_DeviceClass_*，INTERFACE 讀 DEVPKEY_DeviceInterfaceClass_*；值都來自同一個類別鍵。
    const bool keys=name=="CM_Get_Class_Property_Keys";const auto kind=static_cast<std::uint32_t>(arg(keys?3:5));if(kind>1)return finish(4);
    if(!arg(0) || !arg(2) || (!keys && (!arg(1) || !arg(4))))return finish(3);
    const bool interface_kind=kind==1;const auto path=class_key(interface_kind,class_guid(arg(0)));if(!registry.keys.contains(path))return finish(46);
    const auto text_property=[&](const RegistryValue* value,std::uint32_t type)->std::optional<UnifiedDeviceProperty>{
        if(!value || (value->type!=1 && value->type!=2 && value->type!=7) || value->bytes.size()<2)return {};return UnifiedDeviceProperty{type,value->bytes};
    };
    const auto lookup=[&](std::uint32_t pid)->std::optional<UnifiedDeviceProperty>{
        const auto nested=path+u"\\properties";
        if(interface_kind)return pid==3?text_property(value_of(path,u""),18):std::nullopt;
        switch(pid){
        case 2:{const auto* value=value_of(path,u"");return text_property(value?value:value_of(path,u"class"),18);}
        case 3:return text_property(value_of(path,u"class"),18);
        case 4:return text_property(value_of(path,u"icon"),18);
        case 5:return text_property(value_of(path,u"installer32"),18);
        case 6:return text_property(value_of(path,u"enumproppages32"),18);
        case 7:case 8:case 9:case 10:{constexpr std::array<std::u16string_view,4> flags_names{u"noinstallclass",u"nodisplayclass",u"silentinstall",u"nouseclass"};
            if(!value_of(path,flags_names[pid-7]))return {};return UnifiedDeviceProperty{17,{0xff}};}
        case 11:return text_property(value_of(path,u"default service"),18);
        case 12:return text_property(value_of(path,u"iconpath"),0x2012);
        case 19:return text_property(value_of(path,u"upperfilters"),0x2012);
        case 20:return text_property(value_of(path,u"lowerfilters"),0x2012);
        case 25:{const auto* value=value_of(nested,u"security");if(!value)return {};return UnifiedDeviceProperty{0x13,value->bytes};}
        case 26:{const auto* value=value_of(nested,u"security");if(!value)return {};return UnifiedDeviceProperty{0x14,utf16_bytes(utf8_to_utf16(sddl_text(security::parse_relative_descriptor(value->bytes),0xfU,machine_account_domain())))};}
        case 27:case 29:{const auto* value=value_of(nested,pid==27?u"devicetype":u"devicecharacteristics");if(!value || value->bytes.size()!=4)return {};return UnifiedDeviceProperty{pid==27?7U:6U,value->bytes};} // DevType UINT32、Characteristics INT32
        case 28:{const auto* value=value_of(nested,u"exclusive");if(!value || value->bytes.size()!=4)return {};return UnifiedDeviceProperty{17,{static_cast<std::uint8_t>(std::any_of(value->bytes.begin(),value->bytes.end(),[](auto b){return b!=0;})?0xff:0)}};}
        default:return {};
        }
    };
    if(keys){
        std::vector<std::uint8_t> list;std::uint32_t count=0;
        for(const auto pid:{2U,3U,4U,5U,6U,7U,8U,9U,10U,11U,12U,19U,20U,25U,26U,27U,28U,29U})if(lookup(pid)){
            const auto& format=builtin_class_format(interface_kind,pid);list.insert(list.end(),format.begin(),format.end());for(unsigned shift=0;shift<32;shift+=8)list.push_back(static_cast<std::uint8_t>(pid>>shift));++count;}
        for(const auto& custom:class_custom_keys(path)){
            if(custom.format==builtin_class_format(interface_kind,custom.id) && lookup(custom.id))continue;
            list.insert(list.end(),custom.format.begin(),custom.format.end());for(unsigned shift=0;shift<32;shift+=8)list.push_back(static_cast<std::uint8_t>(custom.id>>shift));++count;}
        const auto capacity=memory.load(GuestAddress{arg(2)},32);if(!arg(1) && capacity)return finish(3);memory.check(GuestAddress{arg(2)},4,Access::Write);memory.store(GuestAddress{arg(2)},32,count);
        if(!arg(1) || capacity<count)return finish(26);memory.write(GuestAddress{arg(1)},list);return finish(0);
    }
    const auto capacity=memory.load(GuestAddress{arg(4)},32);if(!arg(3) && capacity)return finish(3);
    const auto key=read_device_property_key(memory,arg(1));if(!valid_device_property_key(key))return finish(53);
    auto property=key.format==builtin_class_format(interface_kind,key.id)?lookup(key.id):std::nullopt;if(!property)property=class_custom(path,key);if(!property)return finish(37);
    memory.check(GuestAddress{arg(2)},4,Access::Write);memory.check(GuestAddress{arg(4)},4,Access::Write);
    const bool fits=arg(3) && capacity>=property->bytes.size();if(fits)memory.check(GuestAddress{arg(3)},property->bytes.size(),Access::Write);
    memory.store(GuestAddress{arg(2)},32,property->type);memory.store(GuestAddress{arg(4)},32,property->bytes.size());
    if(!fits)return finish(26);memory.write(GuestAddress{arg(3)},property->bytes);return finish(0);
}
throw HostCallFault("尚未實作 CM 類別服務："+std::string(name));
