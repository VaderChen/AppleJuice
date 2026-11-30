// 像素格式的遮罩以記憶體中的通道順序排列。共用於登錄與 IWICPixelFormatInfo。
std::vector<std::uint8_t> channel_mask(const PixelFormat& f,unsigned index){
    const auto width=[&](unsigned channel){
        if(f.id==fmt_bgr101010)return 10U;
        if(f.dxgi==85)return channel==1?6U:5U; // B5G6R5
        if(f.dxgi==86)return channel==3?1U:5U; // B5G5R5A1
        if(f.dxgi==24)return channel==3?2U:10U;
        if(f.channels==3 && f.bits==32)return 8U; // 末端有一個填充位元組
        return f.bits/f.channels;
    };
    unsigned first=0;
    for(unsigned i=0;i<index;++i)first+=width(i);
    std::vector<std::uint8_t> mask((f.bits+7)/8);
    for(unsigned bit=first;bit<first+width(index);++bit)mask[bit/8]|=static_cast<std::uint8_t>(1U<<(bit%8));
    return mask;
}

com_registry::UpdateResult register_wic(RegistryState& registry,const std::filesystem::path& file,RegistryStoreCache& cache,
                                       RegistryView view,std::u16string_view module,bool remove,std::uint64_t time){
    constexpr Guid decoders=guid("7ed96837-96f0-4812-b211-f13c24117ed3"),converters=guid("7835eae8-bf14-49d1-93ce-533a407b2248"),
        pixel_formats=guid("2b46e70f-cda7-473e-89f6-dc9630a2390b"),vendor=guid("f0e749ca-edef-4589-a73a-ee0e626a2a2b");
    const auto class_key=[](const Guid& id){return u"CLSID\\"+windows_guid_text(id);};
    com_registry::Catalog catalog;
    std::vector<com_registry::ClassEntry> classes;
    const auto imaging=class_key(guid("fae3d380-fea4-4623-8c75-c6b61110b681"));
    catalog.key(imaging);
    catalog.key(imaging+u"\\Instance");
    for(const auto& category:{decoders,converters,pixel_formats,guid("ac757296-3522-4e11-9862-c17be5a1767e"),
                             guid("05af94d8-7174-4cd2-be4a-4124b80ee4b8"),guid("abe3b9a4-257d-4b97-bd1a-294af496222e")}){
        const auto id=windows_guid_text(category);
        const auto member=imaging+u"\\Instance\\"+id;
        catalog.roots.insert(member);catalog.text(member,u"CLSID",id);
        catalog.key(class_key(category));catalog.key(class_key(category)+u"\\Instance");
    }
    const auto component=[&](const Guid& id,const Guid& category,std::u16string_view name){
        const auto member=class_key(category)+u"\\Instance\\"+windows_guid_text(id);
        catalog.roots.insert(member);
        catalog.text(member,u"CLSID",windows_guid_text(id));
        catalog.text(member,u"FriendlyName",name);
        const auto key=class_key(id);
        catalog.text(key,u"FriendlyName",name);
        catalog.text(key,u"Vendor",windows_guid_text(vendor));
        return key;
    };
    for(const auto& cls:wic::classes){
        classes.push_back({cls.id,cls.name});
        if(cls.kind==wic::ClassKind::Factory)continue;
        if(cls.kind==wic::ClassKind::Converter){
            const auto key=component(cls.id,converters,cls.name);
            for(const auto& f:formats)catalog.key(key+u"\\PixelFormats\\"+windows_guid_text(f.id));
            continue;
        }
        const auto key=component(cls.id,decoders,cls.name);
        catalog.text(key,u"ContainerFormat",windows_guid_text(cls.container));
        catalog.text(key,u"MimeTypes",cls.mime);
        catalog.text(key,u"FileExtensions",cls.extensions);
        unsigned index=0;
        const auto pattern=[&](std::initializer_list<std::uint8_t> bytes){
            const auto path=key+u"\\Patterns\\"+utf8_to_utf16(std::to_string(index++));
            catalog.dword(path,u"Position",0);
            catalog.dword(path,u"Length",static_cast<std::uint32_t>(bytes.size()));
            catalog.binary(path,u"Pattern",bytes);
            catalog.binary(path,u"Mask",std::vector<std::uint8_t>(bytes.size(),255));
        };
        if(cls.container==container_bmp)pattern({'B','M'});
        else if(cls.container==container_png)pattern({137,'P','N','G',13,10,26,10});
        else if(cls.container==container_jpeg)pattern({255,216,255});
        else if(cls.container==container_gif){pattern({'G','I','F','8','7','a'});pattern({'G','I','F','8','9','a'});}
        else if(cls.container==container_tiff){pattern({'I','I',42,0});pattern({'M','M',0,42});}
        else if(cls.container==container_dds)pattern({'D','D','S',' '});
        const auto output=cls.container==container_jpeg?formats[6].id:formats[0].id;
        for(const auto& f:formats)if(f.id==output || (cls.container==container_dds && f.dxgi))
            catalog.key(key+u"\\Formats\\"+windows_guid_text(f.id));
    }
    for(const auto& f:formats){
        const auto key=component(f.id,pixel_formats,f.name);
        catalog.roots.insert(key);
        catalog.dword(key,u"BitLength",f.bits);
        catalog.dword(key,u"ChannelCount",f.channels);
        catalog.dword(key,u"NumericRepresentation",f.numeric);
        catalog.dword(key,u"SupportsTransparency",f.alpha?1:0);
        for(unsigned i=0;i<f.channels;++i)catalog.binary(key+u"\\ChannelMasks",utf8_to_utf16(std::to_string(i)),channel_mask(f,i));
    }
    return com_registry::update(registry,file,cache,view,classes,module,remove,time,&catalog);
}
