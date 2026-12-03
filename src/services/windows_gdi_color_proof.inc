// 打樣先把邏輯色轉成目標裝置可呈現的通道，再把這組裝置值轉到預覽 DC。
// 中間通道必須限制在裝置色域，單純串接可逆的 RGB 矩陣會失去窄色域的效果。
std::optional<std::vector<std::uint8_t>> WindowsServices::IcmStore::logical_dc_profile(std::uint64_t dc,std::uint32_t& intent){
    const auto context=self.gui_.contexts.find(dc);if(context==self.gui_.contexts.end()){self.last_error_=6;return std::nullopt;}
    const auto found=self.gui_.color_spaces.find(context->second.color_space);
    std::array<std::uint32_t,17> fields{0x50534f43,0x400,588,lcs_srgb,4};
    std::u16string filename;
    if(found!=self.gui_.color_spaces.end()){
        const auto& bytes=found->second;if(bytes.size()<68){self.last_error_=87;return std::nullopt;}
        std::memcpy(fields.data(),bytes.data(),68);
        // LOGCOLORSPACEW 的檔名固定為 260 個 WCHAR；擴充結構的建立旗標接在其後。
        for(std::size_t i=68;i+1<std::min<std::size_t>(bytes.size(),588);i+=2){
            const auto c=static_cast<char16_t>(bytes[i]|(bytes[i+1]<<8));if(!c)break;filename+=c;
        }
    }
    intent=icc_rendering_intent(fields[4]);
    if(!filename.empty())return read_profile(icm_profile_path(filename));
    auto bytes=icc_logical_rgb(fields);if(!bytes)self.last_error_=87;return bytes;
}
bool IcmRgbMapping::convert(std::span<std::uint32_t> pixels) const{
    if(pixels.empty())return true;
    const auto batch=std::min<std::size_t>(pixels.size(),4096);
    std::vector<float> rgb(3*batch),intermediate(intermediate_channels*batch);
    for(std::size_t begin=0;begin<pixels.size();begin+=batch){
        const auto count=std::min(batch,pixels.size()-begin);
        for(std::size_t i=0;i<count;++i)for(unsigned c=0;c<3;++c)rgb[3*i+c]=static_cast<float>((pixels[begin+i]>>(8*c))&255U)/255.0F;
        if(!native_color_convert(*first,count,3,rgb.data(),intermediate_channels,intermediate.data(),false))return false;
        const float* result=intermediate.data();
        if(second){
            for(std::size_t i=0;i<count*intermediate_channels;++i)intermediate[i]=std::clamp(intermediate[i],0.0F,1.0F);
            if(!native_color_convert(*second,count,intermediate_channels,intermediate.data(),3,rgb.data(),false))return false;
            result=rgb.data();
        }
        for(std::size_t i=0;i<count;++i){
            std::uint32_t value=pixels[begin+i]&0xff000000U;
            for(unsigned c=0;c<3;++c){
                const float v=result[i*3+c];
                const auto code=std::isnan(v)?0U:static_cast<std::uint32_t>(std::lround(std::clamp(v,0.0F,1.0F)*255));
                value|=code<<(8*c);
            }
            pixels[begin+i]=value;
        }
    }
    return true;
}
bool IcmRgbMapping::convert(GuiDraw& draw) const{
    std::array colors{draw.color,draw.fill_color,draw.pattern_background,draw.pattern_color};
    if(!convert(colors))return false;
    draw.color=colors[0];draw.fill_color=colors[1];draw.pattern_background=colors[2];draw.pattern_color=colors[3];return true;
}
namespace {
std::shared_ptr<IcmRgbMapping> rgb_mapping(const std::vector<std::uint8_t>& source,const std::vector<std::uint8_t>& preview,
                                          const std::vector<std::uint8_t>* target,std::uint32_t intent){
    const auto& first_device=target?*target:preview;
    auto mapping=std::make_shared<IcmRgbMapping>();
    if(icc_u32(source,16)!=icm_rgb)return {};
    mapping->intermediate_channels=icc_space_channels(icc_u32(first_device,16));
    if(!mapping->intermediate_channels)return {};
    mapping->first=native_color_transform({source,first_device},{intent});if(!mapping->first)return {};
    mapping->first_device=std::make_shared<const std::vector<std::uint8_t>>(first_device);
    mapping->intent=intent;
    std::vector<std::vector<std::uint8_t>> output;
    if(target)output={*target,preview};
    if(icc_u32(preview,16)!=icm_rgb){
        if(output.empty())output.push_back(preview);
        output.push_back(icc_rgb_profile(icc_srgb_parameters()));
    }
    if(!output.empty()){mapping->second=native_color_transform(output,{intent});if(!mapping->second)return {};}
    return mapping;
}
}
bool WindowsServices::IcmStore::refresh_dc_colors(std::uint64_t dc){
    const auto found=self.gui_.contexts.find(dc);
    if(found==self.gui_.contexts.end()){self.last_error_=6;return false;}
    if(found->second.icm_mode!=2)return true;
    std::uint32_t intent=0;
    const auto source=logical_dc_profile(dc,intent);
    const auto path_profile=dc_profile(dc);
    if(!source || !path_profile)return false;
    const auto dest=read_profile(*path_profile);if(!dest)return false;
    std::shared_ptr<IcmRgbMapping> mapping;
    if(*source!=*dest){
        mapping=rgb_mapping(*source,*dest,nullptr,intent);
        if(!mapping){self.last_error_=icm_error_invalid_profile;return false;}
    }
    auto& states=self.icm_profiles().dc_colors;
    if(mapping || states.contains(dc))states[dc].normal=std::move(mapping);
    return true;
}
bool WindowsServices::IcmStore::match_target(std::uint64_t preview,std::uint64_t target,std::uint32_t action){
    const auto from=self.gui_.contexts.find(preview),to=self.gui_.contexts.find(target);
    if(from==self.gui_.contexts.end() || to==self.gui_.contexts.end()){self.last_error_=6;return false;}
    if(preview==target || action<1 || action>3){self.last_error_=87;return false;}
    auto& states=self.icm_profiles().dc_colors;
    const auto existing=states.find(preview);
    if(action!=1){
        if(existing==states.end() || existing->second.target!=target){self.last_error_=2020;return false;}
        auto& binding=existing->second;binding.proof_enabled=false;
        if(action==3){binding.proof.reset();binding.target=0;binding.preview_profile.clear();binding.target_profile.clear();}
        return true;
    }
    if(from->second.icm_mode!=2 || to->second.icm_mode!=2){self.last_error_=2018;return false;}
    if(existing!=states.end() && existing->second.proof_enabled){
        if(existing->second.target==target)return true;
        self.last_error_=170;return false;
    }
    const auto chained=states.find(target);
    if((chained!=states.end() && chained->second.proof_enabled) ||
       std::any_of(states.begin(),states.end(),[&](const auto& item){return item.second.proof_enabled && item.second.target==preview;})){
        self.last_error_=170;return false;
    }
    const auto preview_path=dc_profile(preview),target_path=dc_profile(target);
    if(!preview_path || !target_path)return false;
    auto& binding=states[preview];
    if(!binding.proof || binding.target!=target || binding.logical_space!=from->second.color_space ||
       binding.preview_profile!=*preview_path || binding.target_profile!=*target_path){
        std::uint32_t intent=0;
        const auto source=logical_dc_profile(preview,intent),dst=read_profile(*preview_path),proof=read_profile(*target_path);
        if(!source || !dst || !proof)return false;
        auto candidate=rgb_mapping(*source,*dst,&*proof,intent);
        if(!candidate){self.last_error_=icm_error_invalid_profile;return false;}
        binding.logical_space=from->second.color_space;binding.target=target;
        binding.preview_profile=*preview_path;binding.target_profile=*target_path;binding.proof=std::move(candidate);
    }
    binding.proof_enabled=true;return true;
}
std::shared_ptr<const IcmRgbMapping> WindowsServices::IcmProfiles::drawing_mapping(std::uint64_t dc) const{
    const auto found=dc_colors.find(dc);if(found==dc_colors.end())return {};
    return found->second.proof_enabled?found->second.proof:found->second.normal;
}
bool WindowsServices::IcmStore::translate_dib(std::uint64_t dc,std::span<std::uint32_t> pixels,std::uint64_t info,
                                              std::uint32_t header,std::uint32_t profile_start,std::uint32_t capacity){
    const auto context=self.gui_.contexts.find(dc);
    if(context==self.gui_.contexts.end() || context->second.icm_mode!=2)return true;
    const auto& states=self.icm_profiles();
    const auto mapping=states.drawing_mapping(dc);
    const auto fail=[&](std::uint32_t error){self.last_error_=error;return false;};
    const auto convert=[&](const IcmRgbMapping* transform){
        return !transform || transform->convert(pixels) || fail(icm_error_invalid_cmm);
    };
    if(header<108)return convert(mapping.get());
    const auto field=[&](unsigned offset){return static_cast<std::uint32_t>(memory.load(GuestAddress{info+offset},32));};
    const auto type=field(56),bitmap_intent=header==124?field(108):0;
    std::optional<std::vector<std::uint8_t>> source;
    if(header==124 && (type==0x4d424544 || type==0x4c494e4b)){
        const bool linked=type==0x4c494e4b;
        const auto offset=field(112),size=field(116);
        if(offset<profile_start || offset>capacity || size>capacity-offset || !size ||
           size>(linked?32768U:64U*1024U*1024U))return fail(87);
        memory.check(GuestAddress{info+offset},size,Access::Read);
        std::vector<std::uint8_t> bytes(size);memory.read(GuestAddress{info+offset},bytes);
        if(linked){
            const auto end=std::find(bytes.begin(),bytes.end(),0);
            if(end==bytes.begin() || end==bytes.end())return fail(87);
            const std::string_view file(reinterpret_cast<const char*>(bytes.data()),static_cast<std::size_t>(end-bytes.begin()));
            source=read_profile(icm_profile_path(cp1252_to_utf16(file)));
            if(!source)return false;
        }else{
            if(!icc_parse(bytes))return fail(icm_error_invalid_profile);
            source=std::move(bytes);
        }
    }else if(type==lcs_srgb || type==lcs_windows_color_space || type==lcs_calibrated_rgb){
        std::array<std::uint32_t,17> fields{0x50534f43,0x400,588,type,bitmap_intent};
        if(type==lcs_calibrated_rgb){
            for(unsigned i=5;i<17;++i)fields[i]=field(60+4*(i-5));
            if(std::all_of(fields.begin()+5,fields.end(),[](auto value){return value==0;}))return convert(mapping.get());
        }
        source=icc_logical_rgb(fields);if(!source)return fail(icm_error_invalid_profile);
    }else return fail(icm_error_invalid_profile);
    if(icc_u32(*source,16)!=icm_rgb)return fail(icm_error_invalid_profile);
    if(mapping){
        auto override_source=*mapping;
        const auto intent=bitmap_intent?icc_rendering_intent(bitmap_intent):mapping->intent;
        override_source.first=native_color_transform({*source,*mapping->first_device},{intent});
        if(!override_source.first)return fail(icm_error_invalid_profile);
        return convert(&override_source);
    }
    const auto path=dc_profile(dc);if(!path)return false;
    const auto device=read_profile(*path);if(!device)return false;
    if(*source==*device)return true;
    const auto transform=rgb_mapping(*source,*device,nullptr,icc_rendering_intent(bitmap_intent));
    return transform?convert(transform.get()):fail(icm_error_invalid_profile);
}
bool WindowsServices::erase_gui_dc(std::uint64_t dc){
    if(icm_profiles_)icm_profiles_->release_dc(dc);
    return gui_.contexts.erase(dc)!=0;
}
void WindowsServices::IcmProfiles::release_dc(std::uint64_t dc){
    dc_colors.erase(dc);
    std::erase_if(brush_translations,[&](const auto& item){return item.first.second==dc;});
    std::erase_if(transforms,[&](const auto& item){return dc && item.second.owner_dc==dc;});
    std::erase_if(saved_colors,[&](const auto& item){return item.first.first==dc;});
    const auto detach=[&](IcmDcColors& binding){
        if(binding.target==dc){binding.proof_enabled=false;binding.proof.reset();binding.target=0;}
    };
    for(auto& [key,binding]:dc_colors)detach(binding);
    for(auto& [key,binding]:saved_colors)detach(binding);
}
void WindowsServices::IcmProfiles::release_space(std::uint64_t space){
    const auto detach=[&](IcmDcColors& binding){
        if(binding.logical_space==space){binding.proof_enabled=false;binding.proof.reset();binding.target=0;}
    };
    for(auto& [key,binding]:dc_colors)detach(binding);
    for(auto& [key,binding]:saved_colors)detach(binding);
}
namespace {
// 只包裝本次 HDC 寫入，避免兩個 HDC 選入同一張點陣時共用打樣狀態。
class IcmDrawingSurface final : public RasterSurface {
    std::shared_ptr<RasterSurface> base_;
    std::shared_ptr<const IcmRgbMapping> mapping_;
    void colors(GuiDraw& draw) const{
        if(!mapping_->convert(draw))throw std::runtime_error("DC 色彩轉換失敗");
    }
public:
    IcmDrawingSurface(std::shared_ptr<RasterSurface> base,std::shared_ptr<const IcmRgbMapping> mapping)
        :base_(std::move(base)),mapping_(std::move(mapping)){}
    std::uint32_t width() const override{return base_->width();}
    std::uint32_t height() const override{return base_->height();}
    void draw(const GuiDraw& original,RasterSurface* pattern) override{
        auto drawing=original;colors(drawing);
        base_->draw(drawing,pattern);
    }
    void upload(std::span<const std::uint32_t> pixels,bool alpha) override{base_->upload(pixels,alpha);}
    void import_frame(void* frame,std::size_t size,std::uint32_t w,std::uint32_t h,std::shared_ptr<void> owner) override{
        base_->import_frame(frame,size,w,h,std::move(owner));
    }
    void set_dib_alpha(bool enabled) override{base_->set_dib_alpha(enabled);}
    void set_transparent(bool enabled) override{base_->set_transparent(enabled);}
    void blit(RasterSurface& source,const GuiRect& destination,const GuiRect& from,const GuiDc& dc,std::uint32_t blend,
              const RasterBlit& original,RasterSurface* pattern) override{
        // BitBlt／StretchBlt 搬移既有裝置像素。點陣輸入的色彩轉換發生在 StretchDIBits 解碼後。
        auto options=original;
        const bool uses_brush=((options.operation^(options.operation>>4))&15U)!=0;
        if(uses_brush)colors(options.brush);
        auto* wrapper=dynamic_cast<IcmDrawingSurface*>(&source);
        base_->blit(wrapper?*wrapper->base_:source,destination,from,dc,blend,options,pattern);
    }
    GuiBitmap snapshot() override{return base_->snapshot();}
    std::uint32_t pixel(std::uint32_t x,std::uint32_t y) override{return base_->pixel(x,y);}
    void flush(bool wait) override{base_->flush(wait);}
    std::string renderer() const override{return base_->renderer();}
};
}
std::shared_ptr<RasterSurface> icm_drawing_surface(std::shared_ptr<RasterSurface> surface,std::shared_ptr<const IcmRgbMapping> mapping){
    if(!surface || !mapping)return surface;
    return std::make_shared<IcmDrawingSurface>(std::move(surface),std::move(mapping));
}
