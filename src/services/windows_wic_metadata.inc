// 中繼資料透過客體 COM 物件讀寫。不同 ABI 共用配置與資料位置的計算。
struct MetadataCalls {
    GuestMemory& memory;
    WindowsServices::GuestScratch& scratch;
    std::uint8_t bits;

    std::uint64_t allocate(std::size_t size) const {
        const auto pointer=scratch.allocate(size);
        if(!pointer)throw std::bad_alloc{};
        memory.fill(GuestAddress{pointer},0,size);
        return pointer;
    }
    service_callback::Call method(std::uint64_t object,unsigned slot,std::vector<std::uint64_t> args) const {
        args.insert(args.begin(),object);
        return service_callback::call(wic_method(memory,bits,object,slot),std::move(args));
    }
    service_callback::Task<std::uint32_t> seek(std::uint64_t stream,std::uint64_t offset,unsigned origin,std::uint64_t output=0) const {
        GuestCallback callback{wic_method(memory,bits,stream,5),{stream,offset,origin,output}};
        callback.wide_arguments=2;
        co_return static_cast<std::uint32_t>(co_await service_callback::call_native(std::move(callback)));
    }
    static void check(std::uint32_t hr){if(hr&0x80000000U)throw hr;}
    std::uint64_t pointer(std::uint64_t at) const {return memory.load(GuestAddress{at},bits);}
    std::uint64_t guid_pointer(const Guid& id) const {
        const auto p=allocate(id.size());memory.write(GuestAddress{p},id);return p;
    }
};

struct MetadataHeader {
    std::uint64_t position{},offset{},bytes{};
    std::uint32_t length{};
};

service_callback::Task<MetadataHeader> metadata_header(const MetadataCalls& com,std::uint64_t writer_info,std::uint64_t container){
    const auto actual=com.allocate(4);
    auto hr=co_await com.method(writer_info,18,{container,0,0,actual});
    if(hr!=insufficient_buffer)com.check(hr);
    const auto size=com.memory.load(GuestAddress{actual},32);
    MetadataHeader result;
    if(!size){com.check(hr);co_return result;}
    const auto pointer_offset=com.bits==32?12U:16U;
    const auto data_offset=pointer_offset+com.bits/8;
    if(size<data_offset+8)throw std::uint32_t{0x88982f63U}; // WINCODEC_ERR_BADMETADATAHEADER
    const auto buffer=com.allocate(size);
    com.check(co_await com.method(writer_info,18,{container,size,buffer,actual}));
    result.position=com.memory.load(GuestAddress{buffer},64);
    result.length=static_cast<std::uint32_t>(com.memory.load(GuestAddress{buffer+8},32));
    result.bytes=com.pointer(buffer+pointer_offset);
    result.offset=com.memory.load(GuestAddress{buffer+data_offset},64);
    if(result.length)com.memory.check(GuestAddress{result.bytes},result.length,Access::Read);
    co_return result;
}

std::uint64_t metadata_sum(std::uint64_t a,std::uint64_t b){
    if(a>UINT64_MAX-b)throw std::uint32_t{0x80070216U}; // ERROR_ARITHMETIC_OVERFLOW
    return a+b;
}

service_callback::Task<std::uint32_t> write_metadata_content(const MetadataCalls& com,const WindowsCall& arg,bool size_only){
    const auto container=arg(0),writer=arg(1),output=arg(size_only?2:3);
    if(!container || !writer || !output)co_return invalid;
    std::uint64_t handler=0,info=0,persist=0;
    std::uint32_t result=ok;
    try{
        if(size_only)com.memory.store(GuestAddress{output},64,0);
        const auto slot=com.allocate(8);
        const auto interface_result=[&](){
            const auto object=com.pointer(slot);
            if(!object)throw std::uint32_t{no_interface};
            com.memory.store(GuestAddress{slot},com.bits,0);return object;
        };
        com.check(co_await com.method(writer,4,{slot}));
        handler=interface_result();
        com.check(co_await com.method(handler,0,{com.guid_pointer(guid("b22e3fba-3925-4323-b5c1-9ebfc430f236")),slot}));
        info=interface_result();
        const auto header=co_await metadata_header(com,info,container);
        com.check(co_await com.method(writer,0,{com.guid_pointer(guid("00675040-6908-45f8-86a3-49c7dfd6d9ad")),slot}));
        persist=interface_result();
        if(size_only){
            com.check(co_await com.method(persist,7,{slot}));
            const auto payload_end=metadata_sum(header.offset,com.memory.load(GuestAddress{slot},64));
            com.memory.store(GuestAddress{output},64,metadata_sum(header.position,std::max<std::uint64_t>(header.length,payload_end)));
        }else{
            // Position 相對於呼叫時的串流位置，DataOffset 相對於標頭起點。
            // 相鄰區段直接寫入，讓循序串流也能承接無間隙的區塊。
            if(header.position>INT64_MAX || header.offset>INT64_MAX)throw std::uint32_t{0x80030001U};
            if(header.position)com.check(co_await com.seek(output,header.position,1));
            if(header.length){
                com.check(co_await com.method(output,4,{header.bytes,header.length,slot}));
                if(com.memory.load(GuestAddress{slot},32)!=header.length)throw std::uint32_t{0x80030070U};
            }
            if(header.offset!=header.length)com.check(co_await com.seek(output,header.offset-header.length,1));
            result=co_await com.method(persist,9,{output,static_cast<std::uint32_t>(arg(2)),0});
        }
    }catch(std::uint32_t hr){result=hr;}
    catch(const MemoryFault&){result=pointer_error;}
    catch(const std::bad_alloc&){result=out_of_memory;}
    if(persist)(void)co_await com.method(persist,2,{});
    if(info)(void)co_await com.method(info,2,{});
    if(handler)(void)co_await com.method(handler,2,{});
    co_return result;
}

struct MetadataPattern {
    Guid format;
    std::uint64_t position;
    std::vector<std::uint8_t> bytes,mask;
};

std::vector<MetadataPattern> metadata_patterns(const RegistryTextView& classes,const Guid& container,const std::optional<Guid>& vendor){
    std::vector<MetadataPattern> patterns;
    const auto children=[&](const std::u16string& path){
        std::set<std::u16string> names;
        for(const auto& root:classes.roots){
            RegistryHandle key{};
            key.logical_path=registry_text_fold(root+u"\\"+path);
            key.view=*classes.view;key.path=registry_view_path(key.logical_path,key.view);
            for(const auto& child:registry_subkeys(classes.registry,key))names.insert(child.substr(child.rfind(u'\\')+1));
        }
        return names;
    };
    const auto value=[&](const std::u16string& path,const char16_t* name)->const RegistryValue*{
        for(const auto& root:classes.roots){
            const auto it=classes.registry.keys.find(classes.path_key(root+u"\\"+path));
            if(it==classes.registry.keys.end())continue;
            const auto data=it->second.find(name);
            if(data!=it->second.end())return &data->second;
        }
        return nullptr;
    };
    const std::u16string instances=u"CLSID\\{05AF94D8-7174-4CD2-BE4A-4124B80EE4B8}\\Instance";
    for(const auto& child:children(instances)){
        const auto cls=parse_windows_guid(classes.value(instances+u"\\"+child,u"CLSID").value_or(child),true);
        if(!cls)continue;
        const auto reader=u"CLSID\\"+windows_guid_text(*cls);
        const auto format=parse_windows_guid(classes.value(reader,u"MetadataFormat").value_or(u""),true);
        if(!format || (vendor && vendor!=parse_windows_guid(classes.value(reader,u"Vendor").value_or(u""),true)))continue;
        const auto parent=reader+u"\\Containers\\"+windows_guid_text(container);
        for(const auto& number:children(parent)){
            const auto key=parent+u"\\"+number;
            const auto* bytes=value(key,u"pattern");const auto* mask=value(key,u"mask");
            if(!bytes || !mask || bytes->type!=3 || mask->type!=3 || bytes->bytes.empty() || bytes->bytes.size()!=mask->bytes.size())continue;
            std::uint64_t position=0;
            if(const auto* offset=value(key,u"position")){
                if(!((offset->type==4 && offset->bytes.size()==4) || (offset->type==11 && offset->bytes.size()==8)))continue;
                for(std::size_t i=0;i<offset->bytes.size();++i)position|=std::uint64_t(offset->bytes[i])<<(8*i);
            }
            patterns.push_back({*format,position,bytes->bytes,mask->bytes});
        }
    }
    const bool native_vendor=!vendor || *vendor==guid("f0e749ca-edef-4589-a73a-ee0e626a2a2b");
    const auto builtin=[&](std::u16string_view name,unsigned position,std::string_view signature){
        for(const auto& item:metadata_names)if(item.name==name){
            patterns.push_back({item.id,position,{signature.begin(),signature.end()},std::vector<std::uint8_t>(signature.size(),255)});break;
        }
    };
    if(native_vendor && container==container_png){
        for(const auto chunk:{"tEXt","iTXt","gAMA","cHRM","sRGB","tIME","bKGD","hIST","iCCP"})
            builtin(utf8_to_utf16(chunk),4,chunk);
    }else if(native_vendor && container==container_gif){
        builtin(u"logscrdesc",0,"GIF87a");builtin(u"logscrdesc",0,"GIF89a");builtin(u"imgdesc",0,"\x2c");
        builtin(u"appext",0,"\x21\xff\x0b");builtin(u"commentext",0,"\x21\xfe");builtin(u"grctlext",0,"\x21\xf9\x04");
    }else if(native_vendor && container==container_jpeg){
        builtin(u"app0",0,"\xff\xe0");builtin(u"app1",0,"\xff\xe1");builtin(u"app13",0,"\xff\xed");builtin(u"com",0,"\xff\xfe");
        builtin(u"app0",0,std::string_view("JFIF\0",5));builtin(u"app1",0,std::string_view("Exif\0\0",6));
        builtin(u"app13",0,std::string_view("Photoshop 3.0\0",14));
    }else if(native_vendor && container==container_tiff){
        // TIFF 的目錄區塊從項目數開始，大小端序由外層決定，沒有固定簽章。
        patterns.push_back({guid("537396c6-2d8a-4bb6-9bf8-2f0a8e2a3adf"),0,{0,0},{0,0}});
    }
    // 較精確的簽章先比對，避免全零遮罩攔截其他讀取器；同等精確時沿用登錄順序。
    const auto significant_bits=[](const MetadataPattern& pattern){
        std::uint64_t n=0;
        for(const auto mask:pattern.mask)n+=static_cast<unsigned>(std::popcount(mask));
        return n;
    };
    std::stable_sort(patterns.begin(),patterns.end(),[&](const auto& a,const auto& b){return significant_bits(a)>significant_bits(b);});
    return patterns;
}

service_callback::Task<std::uint32_t> match_metadata_content(const MetadataCalls& com,std::uint64_t stream,std::uint64_t out,
                                                             const std::vector<MetadataPattern>& patterns){
    if(patterns.empty())co_return component_not_found;
    const auto count=com.allocate(8);
    com.check(co_await com.seek(stream,0,1,count));
    const auto saved=com.memory.load(GuestAddress{count},64);
    std::uint32_t result=component_not_found;
    std::optional<Guid> match;
    try{
        std::size_t capacity=0;
        for(const auto& p:patterns)capacity=std::max(capacity,p.bytes.size());
        const auto buffer=com.allocate(capacity);
        std::vector<std::uint8_t> sample(capacity);
        std::uint64_t last_position=UINT64_MAX;
        std::size_t last_request=0,received=0;
        for(const auto& p:patterns){
            if(p.position!=last_position || last_request!=p.bytes.size()){
                com.check(co_await com.seek(stream,p.position,0));
                com.memory.store(GuestAddress{count},32,0);
                com.check(co_await com.method(stream,3,{buffer,p.bytes.size(),count}));
                received=static_cast<std::size_t>(com.memory.load(GuestAddress{count},32));
                if(received>p.bytes.size())throw std::uint32_t{0x8003001eU};
                com.memory.read(GuestAddress{buffer},std::span(sample).first(received));
                last_position=p.position;last_request=p.bytes.size();
            }
            if(received!=p.bytes.size())continue;
            std::size_t i=0;
            while(i<received && !((sample[i]^p.bytes[i])&p.mask[i]))++i;
            if(i==received){match=p.format;result=ok;break;}
        }
    }catch(std::uint32_t hr){result=hr;}
    catch(const MemoryFault&){result=pointer_error;}
    catch(const std::bad_alloc&){result=out_of_memory;}
    const auto restored=co_await com.seek(stream,saved,0);
    if(restored&0x80000000U)co_return restored;
    if(match)com.memory.write(GuestAddress{out},*match);
    co_return result;
}
