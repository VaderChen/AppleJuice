        if(name=="DXVAHD_CreateDevice" || service.family==dxvahd::device_family || service.family==dxvahd::processor_family){
            namespace hd=dxvahd;
            constexpr std::uint32_t invalid_call=0x8876086cU;
            const auto d3d=[&](std::string_view member,std::initializer_list<std::uint64_t> values){
                return static_cast<std::uint32_t>(nested_service(state,memory,"internal-d3d9",member,values));
            };
            const auto u=[&](unsigned i){return static_cast<std::uint32_t>(arg(i));};
            const auto read32=[&](std::uint64_t from){return static_cast<std::uint32_t>(memory.load(GuestAddress{from},32));};
            const auto store32=[&](std::uint64_t to,std::uint32_t value){memory.store(GuestAddress{to},32,value);};
            const auto store_pointer=[&](std::uint64_t to,std::uint64_t value){memory.store(GuestAddress{to},bits,value);};
            const auto read_words=[&](std::uint64_t from,unsigned count){
                std::array<std::uint32_t,5> words{};
                memory.check(GuestAddress{from},count*4,Access::Read);
                for(unsigned i=0;i<count;++i)words[i]=read32(from+i*4);
                return words;
            };
            const auto write_words=[&](std::uint64_t to,std::span<const std::uint32_t> words){
                memory.check(GuestAddress{to},words.size_bytes(),Access::Write);
                for(const auto word:words){store32(to,word);to+=4;}
            };
            const auto clear_pointer=[&](std::uint64_t to){
                if(!to)return false;
                store_pointer(to,0);
                return true;
            };
            const auto ex_device=[&](std::uint64_t device){
                // 方法表的項目可能是常駐入口，不能以函式位址判斷裝置種類；直接查詢 IDirect3DDevice9Ex。
                if(!device)return false;
                const auto scratch=allocate_heap(memory,24);if(!scratch)throw std::bad_alloc{};
                bool supported=false;
                try {
                    memory.write(GuestAddress{scratch},guid(0xb18b10ce,0x2649,0x405a,{0x87,0x0f,0x95,0xf7,0x77,0xd4,0x31,0x3a}));
                    supported=!d3d("DeviceEx.QueryInterface",{device,scratch,scratch+16});
                    if(supported)d3d("DeviceEx.Release",{device});
                }catch(...){(void)free_heap(memory,scratch,state);throw;}
                (void)free_heap(memory,scratch,state);
                return supported;
            };
            const auto table_for_hd=[&](bool processor){
                auto& image=runtime_.builtin_images.at(runtime_.modules.at("dxva2.dll"));
                if(!image.provider_data_used){
                    std::array<std::uint8_t,(std::size(hd::device_methods)+std::size(hd::processor_methods))*8> tables{};
                    unsigned offset=0;
                    const auto add=[&](std::span<const WindowsServiceDescriptor> methods){
                        for(const auto& method_descriptor:methods){
                            const auto target=resolve(method_descriptor.family,method_descriptor.symbol).value;
                            for(unsigned i=0;i<unit;++i)tables[offset++]=static_cast<std::uint8_t>(target>>(i*8));
                        }
                    };
                    add(hd::device_methods);
                    add(hd::processor_methods);
                    detail::initialize_builtin_module_data(memory,image,std::span(tables).first(offset));
                }
                return image.base+image.provider_data_rva+(processor?std::size(hd::device_methods)*unit:0);
            };
            const auto create_hd=[&](std::uint64_t device,bool processor,std::uint64_t output){
                if(dxva2_services_.size()>=4096)return no_memory;
                const auto table=table_for_hd(processor);
                const auto object=allocate_heap(memory,unit+(processor?hd::state_words*4:0));
                if(!object)return no_memory;
                bool held=false;
                try {
                    const auto references=d3d("DeviceEx.AddRef",{device});
                    if(!references || (references&0x80000000U)){
                        (void)free_heap(memory,object,state);
                        return no_interface;
                    }
                    held=true;
                    store_pointer(object,table);
                    if(processor)write_words(object+unit,hd::default_state);
                    dxva2_services_.emplace(object,Dxva2Service{device,1,processor});
                    store_pointer(output,object);
                }catch(...){
                    dxva2_services_.erase(object);
                    (void)free_heap(memory,object,state);
                    if(held)d3d("DeviceEx.Release",{device});
                    throw;
                }
                return 0U;
            };
            if(name=="DXVAHD_CreateDevice"){
                if(!clear_pointer(arg(4)))return finish(pointer_error);
                if(!arg(0) || !arg(1) || u(2)>2)return finish(invalid);
                if(arg(3) || !ex_device(arg(0)))return finish(no_interface);
                const auto content=arg(1);
                memory.check(GuestAddress{content},36,Access::Read);
                if(read32(content)>2)return finish(invalid);
                if(read32(content))return finish(hd::not_available);
                for(const auto offset:{12U,16U,28U,32U}){
                    const auto extent=read32(content+offset);
                    if(!extent || extent>16384)return finish(invalid);
                }
                for(const auto offset:{4U,20U})if(read32(content+offset) && !read32(content+offset+4))return finish(invalid);
                return finish(create_hd(arg(0),false,arg(4)));
            }
            const bool processor=service.family==hd::processor_family;
            const auto object=arg(0);
            const auto entry=dxva2_services_.find(object);
            if(entry==dxva2_services_.end() || entry->second.processor!=processor ||
               memory.load(GuestAddress{object},bits)!=table_for_hd(processor))return finish(invalid);
            auto& video=entry->second;
            if(name=="QueryInterface"){
                if(!clear_pointer(arg(2)) || !arg(1))return finish(pointer_error);
                const auto iid=read_guid(arg(1));
                if(iid!=unknown_iid && iid!=(processor?hd::processor_iid:hd::device_iid))return finish(no_interface);
                ++video.references;
                store_pointer(arg(2),object);
                return finish(0);
            }
            if(name=="AddRef")return finish(++video.references);
            const auto device=video.device;
            if(name=="Release"){
                const auto remaining=--video.references;
                if(!remaining){
                    dxva2_services_.erase(entry);
                    (void)free_heap(memory,object,state);
                    d3d("DeviceEx.Release",{device});
                }
                return finish(remaining);
            }
            if(!processor){
                if(name=="GetVideoProcessorDeviceCaps"){
                    if(!arg(1))return finish(pointer_error);
                    constexpr std::array<std::uint32_t,11> caps{0,0,0,0,0,0,hd::output_formats.size(),hd::input_formats.size(),1,1,1};
                    write_words(arg(1),caps);
                    return finish(0);
                }
                if(name=="GetVideoProcessorOutputFormats" || name=="GetVideoProcessorInputFormats"){
                    const std::span formats=name=="GetVideoProcessorOutputFormats" ? std::span<const std::uint32_t>(hd::output_formats) :
                        std::span<const std::uint32_t>(hd::input_formats);
                    if(!u(1) || u(1)>formats.size())return finish(invalid);
                    if(!arg(2))return finish(pointer_error);
                    write_words(arg(2),formats.first(u(1)));
                    return finish(0);
                }
                if(name=="GetVideoProcessorCaps"){
                    if(u(1)!=1)return finish(invalid);
                    if(!arg(2))return finish(pointer_error);
                    memory.check(GuestAddress{arg(2)},36,Access::Write);
                    memory.write(GuestAddress{arg(2)},hd::progressive_rgb_guid);
                    memory.fill(GuestAddress{arg(2)+16},0,20);
                    return finish(0);
                }
                if(name=="GetVideoProcessorCustomRates"){
                    if(!arg(1))return finish(pointer_error);
                    if(read_guid(arg(1))!=hd::progressive_rgb_guid || u(2))return finish(invalid);
                    return finish(0); // 該處理器無自訂速率，僅允許查詢零個元素。
                }
                if(name=="GetVideoProcessorFilterRange"){
                    if(!arg(2))return finish(pointer_error);
                    return finish(u(1)<=6?hd::not_available:invalid);
                }
                if(name=="CreateVideoProcessor"){
                    if(!clear_pointer(arg(2)) || !arg(1))return finish(pointer_error);
                    if(read_guid(arg(1))!=hd::progressive_rgb_guid)return finish(invalid);
                    return finish(create_hd(device,true,arg(2)));
                }
                // CreateVideoSurface：全數成功後才交付；建立中途失敗，釋放已取得的 D3D9 表面。
                const auto count=u(7),type=u(6),format=u(3);
                if(!count || count>4096 || !u(1) || !u(2) || u(4) || u(5) || type>2 || arg(9))return finish(invalid);
                if(!arg(8))return finish(pointer_error);
                if(type==1 || (type==2 ? format!=hd::output_formats.front() : std::ranges::find(hd::input_formats,format)==hd::input_formats.end()))
                    return finish(hd::not_available);
                const auto output=arg(8);
                memory.check(GuestAddress{output},std::size_t{count}*unit,Access::Write);
                memory.fill(GuestAddress{output},0,std::size_t{count}*unit);
                unsigned created=0;
                const auto rollback=[&]{
                    for(unsigned i=0;i<created;++i){
                        const auto cell=output+i*unit;
                        d3d("Surface.Release",{memory.load(GuestAddress{cell},bits)});
                        store_pointer(cell,0);
                    }
                };
                try {
                    for(;created<count;++created){
                        const auto cell=output+created*unit;
                        const auto hr=type==2 ? d3d("DeviceEx.CreateRenderTarget",{device,u(1),u(2),format,0,0,1,cell,0}) :
                            d3d("DeviceEx.CreateOffscreenPlainSurface",{device,u(1),u(2),format,0,cell,0});
                        if(hr){rollback();return finish(hr);}
                    }
                }catch(...){rollback();throw;}
                return finish(0);
            }
            const auto saved=object+unit;
            if(name!="VideoProcessBltHD"){
                const bool stream=name.find("Stream")!=name.npos;
                const bool setting=name.starts_with("Set");
                if(stream && u(1)!=0)return finish(invalid);
                const std::span states=stream?std::span<const hd::StateValue>(hd::stream_states):
                    std::span<const hd::StateValue>(hd::blit_states);
                const auto index=u(stream?2:1);
                if(index>=states.size() || !states[index].words)return finish(hd::not_available);
                const auto item=states[index];
                if(!arg(stream?4:3))return finish(pointer_error);
                if(u(stream?3:2)!=item.words*4)return finish(invalid);
                const auto address=arg(stream?4:3),resident=saved+item.offset*4;
                if(setting){
                    const auto words=read_words(address,item.words);
                    if(!hd::validate_state(stream,index,words))return finish(invalid);
                    write_words(resident,std::span(words).first(item.words));
                }else{
                    const auto words=read_words(resident,item.words);
                    write_words(address,std::span(words).first(item.words));
                }
                return finish(0);
            }
            // 先完成 ABI、表面歸屬與矩形檢查。等尺寸原生表面可直接使用 D3D9Ex 的 Metal blit。
            if(!arg(1) || (u(3) && !arg(4)))return finish(pointer_error);
            if(u(3)>1)return finish(invalid);
            const auto stream=arg(4);
            std::uint64_t input=0;
            if(u(3)){
                const auto pointer_at=x86_?20U:24U;
                memory.check(GuestAddress{stream},pointer_at+3*unit,Access::Read);
                if(read32(stream)){
                    if(read32(stream+4) || read32(stream+12) || read32(stream+16))return finish(invalid);
                    input=memory.load(GuestAddress{stream+pointer_at+unit},bits);
                    if(!input)return finish(pointer_error);
                }
            }
            const auto scratch=allocate_heap(memory,48);
            if(!scratch)return finish(no_memory);
            struct FreeScratch {
                WindowsServices& services;GuestMemory& memory;GuestState& state;std::uint64_t address;
                ~FreeScratch(){(void)services.free_heap(memory,address,state);}
            } free_scratch{*this,memory,state,scratch};
            const auto check_surface=[&](std::uint64_t surface,bool output)->std::optional<hd::Rect>{
                if(d3d("Surface.GetDesc",{surface,scratch}))return {};
                const auto format=read32(scratch),usage=read32(scratch+8),pool=read32(scratch+12),samples=read32(scratch+16);
                if(pool || samples || (output ? (!(usage&1U) || format!=hd::output_formats.front()) :
                   (std::ranges::find(hd::input_formats,format)==hd::input_formats.end())))return {};
                const hd::Rect bounds{0,0,static_cast<std::int32_t>(read32(scratch+24)),static_cast<std::int32_t>(read32(scratch+28))};
                if(d3d("Surface.GetDevice",{surface,scratch}))return {};
                const auto owner=memory.load(GuestAddress{scratch},bits);
                d3d("Device.Release",{owner});
                if(owner!=device)return {};
                return bounds;
            };
            const auto output=arg(1);
            const auto output_bounds=check_surface(output,true);
            if(!output_bounds || input==output)return finish(invalid_call);
            const auto target_state=read_words(saved+hd::blit_states[0].offset*4,5);
            const auto target=target_state[0]?hd::intersect(*output_bounds,hd::rect_words(target_state)):*output_bounds;
            if(!hd::nonempty(target))return finish(0);
            const auto background=read_words(saved+hd::blit_states[1].offset*4,5);
            if(!hd::validate_state(false,1,background))return finish(invalid);
            const auto write_rect=[&](std::uint64_t address,const hd::Rect& rect){
                for(const auto coordinate:rect){store32(address,std::bit_cast<std::uint32_t>(coordinate));address+=4;}
            };
            const auto fill=[&](const hd::Rect& rect){
                if(!hd::nonempty(rect))return 0U;
                write_rect(scratch,rect);
                return d3d("DeviceEx.ColorFill",{device,output,scratch,hd::bgra(background)});
            };
            if(!input)return finish(fill(target));
            const auto input_bounds=check_surface(input,false);
            if(!input_bounds)return finish(invalid_call);
            const auto format=read32(saved+hd::stream_states[0].offset*4);
            if(format && (d3d("Surface.GetDesc",{input,scratch}) || read32(scratch)!=format))return finish(invalid_call);
            const auto source_state=read_words(saved+hd::stream_states[4].offset*4,5);
            const auto destination_state=read_words(saved+hd::stream_states[5].offset*4,5);
            auto source=source_state[0]?hd::rect_words(source_state):*input_bounds;
            const auto destination=destination_state[0]?hd::rect_words(destination_state):*output_bounds;
            if(!hd::nonempty(source) || source!=hd::intersect(source,*input_bounds) || !hd::nonempty(destination))return finish(invalid_call);
            const auto visible=hd::intersect(destination,target);
            if(!hd::nonempty(visible))return finish(fill(target));
            // 裁掉目標外的部分時，等比例裁掉對應的來源像素，以維持畫面縮放比例。
            for(unsigned axis=0;axis<2;++axis){
                const auto denominator=std::int64_t{destination[axis+2]}-destination[axis];
                const auto extent=source[axis+2]-source[axis];
                const auto begin=source[axis];
                source[axis]=static_cast<std::int32_t>(begin+(std::int64_t{visible[axis]}-destination[axis])*extent/denominator);
                source[axis+2]=static_cast<std::int32_t>(begin+((std::int64_t{visible[axis+2]}-destination[axis])*extent+denominator-1)/denominator);
            }
            write_rect(scratch,source);
            write_rect(scratch+16,visible);
            if(const auto hr=d3d("DeviceEx.StretchRect",{device,input,scratch,output,scratch+16,2}))return finish(hr);
            const std::array<hd::Rect,4> border{{
                {target[0],target[1],target[2],visible[1]},
                {target[0],visible[3],target[2],target[3]},
                {target[0],visible[1],visible[0],visible[3]},
                {visible[2],visible[1],target[2],visible[3]},
            }};
            for(const auto& rect:border)if(const auto hr=fill(rect))return finish(hr);
            return finish(0);
        }
