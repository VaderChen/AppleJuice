// WCS 與 ICM 共用沙箱中的已安裝設定檔及關聯。系統與使用者的設定分別存入 HKLM 與 HKCU。
namespace {
constexpr std::uint32_t icm_monitor=0x6d6e7472,icm_printer=0x70727472,icm_scanner=0x73636e72;
constexpr std::uint32_t icm_rgb=0x52474220;
bool valid_profile_selection(bool device,std::uint32_t type,std::uint32_t subtype){
    switch(type){
    case 0:case 1:return device?(subtype==4 || subtype==7 || subtype==8):(subtype==5 || subtype==6);
    case 2:return subtype==4;
    case 3:return device?subtype==4:subtype<=3;
    default:return false;
    }
}
std::u16string default_profile_name(std::u16string_view device,std::uint32_t type,std::uint32_t subtype,std::uint32_t id){
    // 一個工作空間只能選 ICC 或 DMP 其中一份設定檔。
    if(device.empty() && type<=1 && (subtype==5 || subtype==6))type=0;
    std::u16string name;
    for(auto number:{type,subtype,id}){
        for(int shift=28;shift>=0;shift-=4)name.push_back(u"0123456789abcdef"[(number>>shift)&15]);
        name.push_back(u':');
    }
    return name+icm_lower(std::u16string(device));
}
std::optional<IcmProfileInfo> color_profile_info(std::span<const std::uint8_t> bytes){
    IcmProfileInfo info;
    if(const auto icc=icc_parse(bytes)){
        info.header=icc->header;info.device_class=icc_u32(info.header,12);
        info.rgb_working_space=icc_u32(info.header,16)==icm_rgb &&
            (info.device_class==icm_monitor || info.device_class==0x73706163 || info.device_class==0x64697370);
        return info;
    }
    if(bytes.empty() || bytes.size()>INT_MAX)return std::nullopt;
    std::unique_ptr<xmlDoc,decltype(&xmlFreeDoc)> doc(xmlReadMemory(reinterpret_cast<const char*>(bytes.data()),
        static_cast<int>(bytes.size()),nullptr,nullptr,XML_PARSE_NONET|XML_PARSE_NOERROR|XML_PARSE_NOWARNING),xmlFreeDoc);
    if(!doc || doc->intSubset || doc->extSubset)return std::nullopt;
    const auto* root=xmlDocGetRootElement(doc.get());
    if(!root || !root->ns || !root->ns->href)return std::nullopt;
    const auto node_name=[](const xmlNode* node){return std::string_view(reinterpret_cast<const char*>(node->name));};
    const auto model=node_name(root);
    if(model=="ColorDeviceModel")info.type=1;
    else if(model=="ColorAppearanceModel")info.type=2;
    else if(model=="GamutMapModel")info.type=3;
    else return std::nullopt;
    const std::string schema="http://schemas.microsoft.com/windows/2005/02/color/"+std::string(model);
    if(schema!=reinterpret_cast<const char*>(root->ns->href))return std::nullopt;
    bool has_name=false,has_model=false;
    for(auto* child=root->children;child;child=child->next){
        if(child->type!=XML_ELEMENT_NODE || !child->ns || !xmlStrEqual(child->ns->href,root->ns->href))continue;
        const auto name=node_name(child);
        if(name=="ProfileName")has_name=true;
        else if(info.type==2 && name=="ViewingConditions")has_model=true;
        else if(info.type==3 && name=="DefaultBaselineGamutMapModel")has_model=true;
        else if(info.type==1){
            if(name=="CRTDevice" || name=="LCDDevice" || name=="RGBVirtualDevice"){
                info.device_class=icm_monitor;info.rgb_working_space=true;
            }else if(name=="RGBProjectorDevice")info.device_class=icm_monitor;
            else if(name=="ScannerDevice" || name=="CameraDevice")info.device_class=icm_scanner;
            else if(name=="RGBPrinterDevice" || name=="CMYKPrinterDevice")info.device_class=icm_printer;
            else continue;
            has_model=true;
            icc_put32(info.header,12,info.device_class);icc_put32(info.header,16,name=="CMYKPrinterDevice"?0x434d594b:icm_rgb);
        }
    }
    return has_name && has_model?std::optional{info}:std::nullopt;
}
}
std::optional<IcmProfileInfo> WindowsServices::IcmStore::profile_info(std::u16string_view path){
    const auto bytes=self.read_guest_file(state,memory,path,1,64*1024*1024);if(!bytes)return std::nullopt;
    auto info=color_profile_info(*bytes);if(!info)self.last_error_=icm_error_invalid_profile;return info;
}
bool WindowsServices::IcmStore::per_user(std::u16string_view device){
    return read_number(u"UsePerUserProfiles",device,IcmScope::User).value_or(0)!=0;
}
bool WindowsServices::IcmStore::set_per_user(std::u16string_view device,bool enable){
    if(enable && !per_user(device)){
        // 第一次使用時拍下系統清單；暫停後再啟用仍可取回先前的個人設定。
        if(!read_number(u"InitializedProfileAssociations",device,IcmScope::User)){
            auto initial=associations(device);
            for(const auto& file:associations(device,IcmScope::User)){
                if(std::none_of(initial.begin(),initial.end(),[&](const auto& item){return icm_lower(item)==icm_lower(file);}))initial.push_back(file);
            }
            if(!write_list(u"ProfileAssociations",device,initial,IcmScope::User))return false;
            const auto folded=icm_lower(std::u16string(device));
            for(const auto& name:names(u"DefaultProfiles")){
                if(name.size()<27 || icm_lower(name.substr(27))!=folded)continue;
                const auto value=read_string(u"DefaultProfiles",name);
                if(value && !read_string(u"DefaultProfiles",name,IcmScope::User) && !write_string(u"DefaultProfiles",name,*value,IcmScope::User))return false;
            }
            if(!write_number(u"InitializedProfileAssociations",device,1,IcmScope::User))return false;
        }
    }
    return write_number(u"UsePerUserProfiles",device,enable,IcmScope::User);
}
bool WindowsServices::IcmStore::matches_device_class(std::u16string_view device,std::uint32_t expected){
    if(device.empty() || (expected!=icm_monitor && expected!=icm_printer && expected!=icm_scanner))return false;
    const auto folded=icm_lower(std::u16string(device));
    const auto& monitors=self.gui_monitors();
    for(std::size_t i=0;i<monitors.size();++i){
        const auto n=static_cast<std::uint32_t>(i+1);
        const auto display=u"\\\\.\\display"+utf8_to_utf16(std::to_string(n));
        if(folded==display || folded==display+u"\\monitor0" ||
           folded==icm_lower(display_identity::monitor_instance(n)) ||
           folded==icm_lower(display_identity::monitor_interface_path(n)) ||
           folded==icm_lower(display_identity::monitor_device_key(n)))return expected==icm_monitor;
    }
    const auto address=text(device);
    const auto devnode=scratch.allocate(4),guid=scratch.allocate(80),size=scratch.allocate(4);
    if(!devnode || !guid || !size)throw std::bad_alloc();
    if(!self.nested_service(state,memory,"cfgmgr32.dll","CM_Locate_DevNodeW",{devnode,address,0})){
        memory.store(GuestAddress{size},32,80);
        if(!self.nested_service(state,memory,"cfgmgr32.dll","CM_Get_DevNode_Registry_PropertyW",
             {memory.load(GuestAddress{devnode},32),9,0,guid,size,0})){
            const auto cls=icm_lower(read_utf16(memory,GuestAddress{guid},39));
            if(cls==u"{4d36e96e-e325-11ce-bfc1-08002be10318}")return expected==icm_monitor;
            if(cls==u"{4d36e979-e325-11ce-bfc1-08002be10318}")return expected==icm_printer;
            if(cls==u"{6bdd1fc6-810f-11d0-bec7-08002be2092f}")return expected==icm_scanner;
        }
    }
    const auto handle=scratch.allocate(8);if(!handle)throw std::bad_alloc();
    if(self.nested_service(state,memory,"winspool.drv","OpenPrinterW",{address,handle,0})){
        (void)self.nested_service(state,memory,"winspool.drv","ClosePrinter",{memory.load(GuestAddress{handle},self.x86_?32:64)});
        return expected==icm_printer;
    }
    return false;
}
bool WindowsServices::IcmStore::remove_profile_defaults(std::u16string_view file,std::optional<std::u16string_view> device,IcmScope scope){
    const auto folded=icm_lower(std::u16string(file));
    for(const auto& name:names(u"DefaultProfiles",scope)){
        if(device && (name.size()<27 || icm_lower(name.substr(27))!=icm_lower(std::u16string(*device))))continue;
        const auto value=read_string(u"DefaultProfiles",name,scope);
        if(value && icm_lower(*value)==folded && !remove(u"DefaultProfiles",name,scope))return false;
    }
    return true;
}
std::optional<std::u16string> WindowsServices::IcmStore::default_profile(IcmScope scope,std::u16string_view device,
        std::uint32_t type,std::uint32_t subtype,std::uint32_t id){
    if(!valid_profile_selection(!device.empty(),type,subtype)){self.last_error_=87;return std::nullopt;}
    const auto name=default_profile_name(device,type,subtype,id);
    const auto selected=read_string(u"DefaultProfiles",name,scope);
    if(selected && !selected->empty() && installed(*selected)){
        const auto info=profile_info(icm_profile_path(*selected));
        if(info && info->type==type)return selected;
        self.last_error_=icm_error_profile_not_found;return std::nullopt;
    }
    if(!device.empty() && !selected && !id && subtype==4){
        for(const auto& file:associations(device,scope)){
            const auto info=profile_info(icm_profile_path(file));
            if(info && info->type==type && installed(file))return file;
        }
    }
    if(scope==IcmScope::User)return default_profile(IcmScope::System,device,type,subtype,id);
    if(type==0 && !id && (subtype==4 || subtype==5)){
        const auto standard=standard_profile(lcs_srgb);if(standard)return icm_file_part(*standard);
    }
    self.last_error_=icm_error_profile_not_found;return std::nullopt;
}
bool WindowsServices::IcmStore::set_default(IcmScope scope,std::u16string_view device,std::uint32_t type,
        std::uint32_t subtype,std::uint32_t id,const std::optional<std::u16string>& profile){
    if(!valid_profile_selection(!device.empty(),type,subtype) || (!profile && scope!=IcmScope::User)){self.last_error_=87;return false;}
    const auto key_name=default_profile_name(device,type,subtype,id);
    if(!profile)return write_string(u"DefaultProfiles",key_name,u"",scope);
    const auto file=icm_file_part(*profile);
    if(!installed(file)){self.last_error_=icm_error_profile_not_found;return false;}
    const auto info=profile_info(icm_profile_path(file));if(!info)return false;
    if(info->type!=type || ((subtype==5 || subtype==6) && !info->rgb_working_space)){
        self.last_error_=icm_error_invalid_profile;return false;
    }
    if(!device.empty() && type<=1 && !associate(file,device,false,scope))return false;
    return write_string(u"DefaultProfiles",key_name,file,scope);
}
