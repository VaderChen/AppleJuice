    if(symbol=="wglGetExtensionsStringARB" || symbol=="wglGetExtensionsStringEXT"){
        const auto current=current_handle();
        if(symbol=="wglGetExtensionsStringARB"?!dc_window(arg(0)):!current){last_error_=1425;return finish(0);}
        constexpr std::string_view base="WGL_ARB_extensions_string WGL_EXT_extensions_string WGL_ARB_pixel_format WGL_EXT_pixel_format WGL_EXT_swap_control WGL_ARB_create_context";
        auto* context=current?&opengl_.contexts.at(current):nullptr;
        const bool reset=context && context->native->reset_state();
        // WGL 字串依目前 ICD 能力產生，與 GL 的 glGetString 列舉值分開快取。
        auto& cached=reset?context->strings[UINT32_MAX]:opengl_.extensions_string;
        if(!cached){
            std::string value(base);
            if(window_formats().count>1)value+=" WGL_ARB_multisample WGL_EXT_multisample";
            if(reset)value+=" WGL_ARB_create_context_robustness";
            std::vector<std::uint8_t> bytes(value.begin(),value.end());bytes.push_back(0);
            cached=runtime_allocate(memory,bytes);
        }return finish(cached);
    }
    const bool format_float=symbol=="wglGetPixelFormatAttribfvARB" || symbol=="wglGetPixelFormatAttribfvEXT";
    if(format_float || symbol=="wglGetPixelFormatAttribivARB" || symbol=="wglGetPixelFormatAttribivEXT"){
        if(!dc_window(arg(0))){last_error_=6;return finish(0);}
        if(d(3)>256 || (d(3) && (!arg(4) || !arg(5)))){last_error_=87;return finish(0);}
        const auto attributes=read_bytes(memory,arg(4),static_cast<std::size_t>(d(3))*4);
        std::vector<std::uint8_t> values(attributes.size());
        const auto formats=window_formats();
        for(unsigned i=0;i<d(3);++i){
            unsigned name;std::memcpy(&name,attributes.data()+i*4,4);const auto attribute=wgl_format_attribute(formats,d(1),name);
            if(!attribute){last_error_=87;return finish(0);}
            if(name!=0x2000 && (!formats.contains(d(1)) || (!attribute->main_plane_only && n(2)!=0))){last_error_=2000;return finish(0);}
            if(format_float){const auto value=static_cast<float>(attribute->value);std::memcpy(values.data()+i*4,&value,4);}
            else std::memcpy(values.data()+i*4,&attribute->value,4);
        }
        if(!values.empty())memory.write(GuestAddress{arg(5)},values);return finish(1);
    }
    if(symbol=="wglChoosePixelFormatARB" || symbol=="wglChoosePixelFormatEXT"){
        if(!dc_window(arg(0))){last_error_=6;return finish(0);}
        if(!arg(5) || (d(3) && !arg(4))){last_error_=87;return finish(0);}
        const auto formats=window_formats();
        // 整數及浮點清單共用條件比對，重複條件依最後出現的值決定。
        std::map<unsigned,double> requested;
        for(unsigned list=1;list<=2;++list){
            if(!arg(list))continue;bool terminated=false;
            for(unsigned pair=0;pair<256;++pair){
                const auto at=arg(list)+static_cast<std::uint64_t>(pair)*8;
                const auto token=static_cast<std::uint32_t>(memory.load(GuestAddress{at},32));
                const auto numeric=list==1?static_cast<double>(std::bit_cast<std::int32_t>(token)):static_cast<double>(std::bit_cast<float>(token));
                if(numeric==0){terminated=true;break;}
                if(!std::isfinite(numeric) || numeric<0 || numeric>UINT32_MAX || std::floor(numeric)!=numeric){last_error_=87;return finish(0);}
                const auto name=static_cast<unsigned>(numeric);if(!wgl_format_attribute(formats,1,name)){last_error_=87;return finish(0);}
                const auto bits=static_cast<std::uint32_t>(memory.load(GuestAddress{at+4},32));
                const auto value=list==1?static_cast<double>(std::bit_cast<std::int32_t>(bits)):static_cast<double>(std::bit_cast<float>(bits));
                if(!std::isfinite(value)){last_error_=87;return finish(0);}requested[name]=value;
            }
            if(!terminated){last_error_=87;return finish(0);}
        }
        std::array<std::uint32_t,WglWindowFormats::sample_counts.size()+1> matches{};
        std::uint32_t count=0;
        for(unsigned index=1;index<=formats.count;++index){
            if(std::ranges::all_of(requested,[&](const auto& item){
                const auto attribute=*wgl_format_attribute(formats,index,item.first);
                return attribute.ignored || (attribute.minimum?attribute.value>=item.second:attribute.value==item.second);
            }))matches[count++]=index;
        }
        const auto written=std::min(count,d(3));
        memory.check(GuestAddress{arg(5)},4,Access::Write);
        if(written){
            memory.check(GuestAddress{arg(4)},static_cast<std::size_t>(written)*4,Access::Write);
            for(unsigned i=0;i<written;++i)memory.store(GuestAddress{arg(4)+i*4},32,matches[i]);
        }
        // EXT 回傳符合的總數；ARB 保證回傳值不超過輸出陣列容量。
        memory.store(GuestAddress{arg(5)},32,symbol.ends_with("EXT")?count:written);
        return finish(1);
    }
