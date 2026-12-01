// GDI 與 NT 的 HDC 色彩轉換沿用 mscms 的 ICC 與 ColorSync 資源。
if(service.family=="gdi32.dll" || service.family=="win32u.dll"){
    const auto hdc=arg(0);
    const auto context=gui_.contexts.find(hdc);
    if(context==gui_.contexts.end())return fail(6);
    if(name=="ColorMatchToTarget")return finish(store.match_target(hdc,arg(1),d(2)));
    if(name=="NtGdiDeleteColorTransform" || name=="NtGdiCheckBitmapBits"){
        const auto handle=arg(1);
        const auto* transform=transform_of(handle);
        if(!transform || transform->owner_dc!=hdc)return fail(6);
        if(name=="NtGdiDeleteColorTransform"){opened.transforms.erase(handle);return finish(1);}
        return finish(nested_service(state,memory,"mscms.dll","CheckBitmapBits",{handle,arg(2),d(3),d(4),d(5),d(6),arg(7),0,0}));
    }
    if(name=="NtGdiColorCorrectPalette"){
        const auto command=d(5);if(command>1)return fail(87);
        return finish(nested_service(state,memory,"gdi32.dll",command?"SetPaletteEntries":"GetPaletteEntries",
                                     {arg(1),d(2),d(3),arg(4)}));
    }
    const bool creating=name=="NtGdiCreateColorTransform",checking=name=="CheckColorsInGamut";
    if(checking && context->second.icm_mode!=2)return fail(2018);
    std::vector<std::vector<std::uint8_t>> sequence;
    std::array<std::uint32_t,17> logical{0x50534f43,0x400,588,lcs_srgb,4};
    std::u16string filename;
    if(creating && arg(1)){
        for(unsigned i=0;i<logical.size();++i)logical[i]=static_cast<std::uint32_t>(memory.load(GuestAddress{arg(1)+4*i},32));
        if(!arg(2))filename=read_utf16(memory,GuestAddress{arg(1)+68},259);
    }
    if(logical[0]!=0x50534f43)return fail(87);
    const auto append_profile=[&](std::optional<std::vector<std::uint8_t>> bytes){
        if(!bytes)return false;
        sequence.push_back(std::move(*bytes));return true;
    };
    const auto raw_profile=[&](unsigned index){
        const auto count=d(index+1);
        if(!arg(index) || count<132 || count>64*1024*1024){last_error_=87;return false;}
        memory.check(GuestAddress{arg(index)},count,Access::Read);
        std::vector<std::uint8_t> bytes(count);memory.read(GuestAddress{arg(index)},bytes);
        if(!icc_parse(bytes)){last_error_=icm_error_invalid_profile;return false;}
        sequence.push_back(std::move(bytes));return true;
    };
    auto intent=icc_rendering_intent(logical[4]);
    if(creating && (arg(2) || d(3))){
        if(!raw_profile(2))return finish(0);
        if(!arg(1)){
            const auto space=gui_.color_spaces.find(context->second.color_space);
            if(space!=gui_.color_spaces.end() && space->second.size()>=20){
                std::uint32_t value;std::memcpy(&value,space->second.data()+16,4);intent=icc_rendering_intent(value);
            }
        }
    }else if(creating && arg(1)){
        if(!filename.empty()){if(!append_profile(store.read_profile(icm_profile_path(filename))))return finish(0);}
        else if(!append_profile(icc_logical_rgb(logical)))return fail(87);
    }else if(!append_profile(store.logical_dc_profile(hdc,intent)))return finish(0);
    if(creating && (arg(6) || d(7)) && !raw_profile(6))return finish(0);
    if(creating && (arg(4) || d(5))){if(!raw_profile(4))return finish(0);}
    else{
        const auto path=store.dc_profile(hdc);if(!path || !append_profile(store.read_profile(*path)))return finish(0);
    }
    // 邏輯 PALETTEENTRY 的結果是 RGB；非 RGB 輸出裝置先做模擬，再轉回顯示用 RGB。
    if(!creating && !checking && icc_u32(sequence.back(),16)!=icc_rgb)sequence.push_back(icc_rgb_profile(icc_srgb_parameters()));
    auto transform=build(sequence,{intent});if(!transform)return finish(0);
    if(creating){transform->owner_dc=hdc;return finish(keep(std::move(*transform)));}
    if(transform->input_space!=icc_rgb)return fail(2021);
    if(checking){
        const auto count=d(3);if(!count)return finish(1);
        if(!arg(1) || !arg(2))return fail(87);
        memory.check(GuestAddress{arg(1)},std::uint64_t{count}*3,Access::Read);
        memory.check(GuestAddress{arg(2)},count,Access::Write);
        const auto batch=std::min(count,4096U);
        std::vector<std::uint8_t> triples(batch*3),result(count);
        std::vector<float> values(batch*3),translated(batch*transform->output);
        for(std::uint64_t offset=0;offset<count;offset+=batch){
            const auto n=static_cast<unsigned>(std::min<std::uint64_t>(batch,count-offset));
            memory.read(GuestAddress{arg(1)+3*offset},std::span(triples).first(3*n));
            for(unsigned i=0;i<n;++i)for(unsigned c=0;c<3;++c)values[i*3+c]=triples[i*3+2-c]/255.0F;
            if(!native_color_convert(*transform->native,n,3,values.data(),transform->output,translated.data(),true))return fail(icm_error_invalid_cmm);
            for(unsigned i=0;i<n;++i)result[offset+i]=gamut_result(translated.data()+i*transform->output,transform->output);
        }
        memory.write(GuestAddress{arg(2)},result);return finish(1);
    }
    const auto palette=gui_.palettes.find(arg(1));if(palette==gui_.palettes.end())return fail(6);
    const auto start=d(2),count=d(3);auto& entries=palette->second.entries;
    if(start>entries.size() || count>entries.size()-start)return fail(87);
    if(!count)return finish(1);
    std::vector<float> values(count*3),translated(count*3);
    for(unsigned i=0;i<count;++i)for(unsigned c=0;c<3;++c)values[i*3+c]=static_cast<float>((entries[start+i]>>(8*c))&255U)/255.0F;
    if(!native_color_convert(*transform->native,count,3,values.data(),3,translated.data(),false))return fail(icm_error_invalid_cmm);
    for(unsigned i=0;i<count;++i){
        auto& value=entries[start+i];if(value&0x02000000U)continue;
        value&=0xff000000U;
        for(unsigned c=0;c<3;++c)value|=static_cast<std::uint32_t>(quantize_wcs(translated[i*3+c]*255,0,255))<<(8*c);
    }
    ++palette->second.generation;return finish(1);
}
