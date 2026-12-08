namespace {
enum class GlTextureBufferLayout {native,alpha,luminance,luminance_alpha,intensity};
struct GlTextureBufferFormat {
    GlBufferTexel texel;
    GlTextureBufferLayout layout{};
    unsigned bytes()const{return texel.count*texel.width;}
    bool expand()const{return texel.count==3 || layout!=GlTextureBufferLayout::native;}
    unsigned native_bytes()const{return expand()?4*texel.width:bytes();}
    unsigned component_bits(unsigned channel)const{
        const bool present=layout==GlTextureBufferLayout::native?channel<texel.count:
            channel==3 && (layout==GlTextureBufferLayout::alpha || layout==GlTextureBufferLayout::luminance_alpha);
        return present?8*texel.width:0;
    }
    unsigned component_type()const{
        switch(texel.kind){
        case Kind::unorm:return 0x8c17;
        case Kind::floating:return 0x1406;
        case Kind::sint:return 0x1404;
        case Kind::uint:return 0x1405;
        }
    }
};

GlTextureBufferFormat gl_texture_buffer_format(unsigned internal){
    if(const auto format=gl_buffer_texel(internal);format.count)return {format};
    // ARB／EXT 早期入口沿用 alpha、luminance、luminance-alpha 和 intensity 格式。
    using Layout=GlTextureBufferLayout;
    constexpr Layout layouts[]{Layout::alpha,Layout::luminance,Layout::luminance_alpha,Layout::intensity};
    constexpr unsigned legacy[][10]{
        {0x803c,0x803e,0x881c,0x8816,0x8d90,0x8d8a,0x8d84,0x8d7e,0x8d78,0x8d72},
        {0x8040,0x8042,0x881e,0x8818,0x8d92,0x8d8c,0x8d86,0x8d80,0x8d7a,0x8d74},
        {0x8045,0x8048,0x881f,0x8819,0x8d93,0x8d8d,0x8d87,0x8d81,0x8d7b,0x8d75},
        {0x804b,0x804d,0x881d,0x8817,0x8d91,0x8d8b,0x8d85,0x8d7f,0x8d79,0x8d73}};
    constexpr unsigned canonical[][10]{
        {0x8229,0x822a,0x822d,0x822e,0x8231,0x8233,0x8235,0x8232,0x8234,0x8236},
        {0x822b,0x822c,0x822f,0x8230,0x8237,0x8239,0x823b,0x8238,0x823a,0x823c}};
    for(unsigned type=0;type<std::size(legacy);++type)for(unsigned i=0;i<std::size(legacy[type]);++i)
        if(legacy[type][i]==internal)return {gl_buffer_texel(canonical[type==2][i]),layouts[type]};
    return {};
}

constexpr unsigned gl_texture_buffer_dxgi[][4][3]{
    {{61,56,0},{0,54,41},{64,59,43},{62,57,42}},
    {{49,35,0},{0,34,16},{52,38,18},{50,36,17}},
    {{28,11,0},{0,10,2},{32,14,4},{30,12,3}},
};
unsigned gl_texture_buffer_native_format(const GlTextureBufferFormat& format){
    const auto i=format.expand()?2U:format.texel.count-1;
    const auto bits=format.texel.width==1?0U:format.texel.width==2?1U:2U;
    return gl_texture_buffer_dxgi[i][static_cast<unsigned>(format.texel.kind)][bits];
}

std::uint64_t gl_texture_buffer_size(const GlTextureBuffer& view){
    return !view.source?0U:view.size?view.size:view.source->contents().size();
}

unsigned gl_texture_buffer_width(const GlTextureBuffer& view,const GlTextureBufferFormat& format){
    if(!view.source || !format.bytes())return 0;
    const auto available=view.source->contents().size();
    if(view.offset>=available)return 0;
    const auto bytes=std::min<std::uint64_t>(gl_texture_buffer_size(view),available-view.offset);
    return static_cast<unsigned>(std::min<std::uint64_t>(gl_texture_buffer_limit,bytes/format.bytes()));
}

id<MTLTexture> gl_metal_texture_buffer(const std::shared_ptr<GraphicsResource>& source,unsigned dxgi,
    unsigned offset,unsigned width,unsigned texel,MTLTextureUsage usage=MTLTextureUsageShaderRead){
    auto& resource=metal_resource(source);
    const auto format=metal_format(dxgi);
    const auto alignment=[resource.buffer.device minimumTextureBufferAlignmentForPixelFormat:format];
    if(!alignment || offset%alignment)return nil;
    const auto bytes=std::uint64_t{width}*texel;
    const auto row=((bytes+alignment-1)/alignment)*alignment;
    if(offset+row>resource.buffer.length || row>UINT32_MAX)return nil;
    return resource.shader_view((__bridge const void*)resource.buffer,
        {4,static_cast<std::uint32_t>(format),offset,width,static_cast<unsigned>(row),static_cast<unsigned>(usage)},[&]{
            auto descriptor=[MTLTextureDescriptor textureBufferDescriptorWithPixelFormat:format width:width
                resourceOptions:metal_buffer_view_options(resource.buffer) usage:usage];
            auto texture=[resource.buffer newTextureWithDescriptor:descriptor offset:offset bytesPerRow:row];
            if(!texture)throw std::bad_alloc{};
            return texture;
        });
}

void gl_expand_texture_buffer(std::span<const std::uint8_t> source,std::span<std::uint8_t> output,
                              const GlTextureBufferFormat& format){
    const auto width=format.texel.width;
    const std::uint32_t one=format.texel.kind==Kind::unorm?(width==1?0xffU:0xffffU):
        format.texel.kind==Kind::floating?(width==2?0x3c00U:0x3f800000U):1U;
    using Layout=GlTextureBufferLayout;
    for(std::size_t texel=0;texel<output.size()/format.native_bytes();++texel){
        auto* pixel=output.data()+texel*format.native_bytes();
        const auto* data=source.data()+texel*format.bytes();
        if(!format.expand()){
            std::memcpy(pixel,data,format.bytes());
            continue;
        }
        std::memcpy(pixel+3*width,&one,width);
        switch(format.layout){
        case Layout::native:std::memcpy(pixel,data,3*width);break;
        case Layout::alpha:std::memcpy(pixel+3*width,data,width);break;
        case Layout::intensity:std::memcpy(pixel+3*width,data,width);[[fallthrough]];
        case Layout::luminance:case Layout::luminance_alpha:
            for(unsigned c=0;c<3;++c)std::memcpy(pixel+c*width,data,width);
            if(format.layout==Layout::luminance_alpha)std::memcpy(pixel+3*width,data+width,width);
            break;
        }
    }
}
}

unsigned MetalGl::gl_texture_buffer_alignment(){
    if(texture_buffer_alignment_)return texture_buffer_alignment_;
    unsigned alignment=1;
    for(const auto& components:gl_texture_buffer_dxgi)for(const auto& type:components)for(const auto format:type){
        if(!format)continue;
        alignment=std::max(alignment,static_cast<unsigned>([device_ minimumTextureBufferAlignmentForPixelFormat:metal_format(format)]));
    }
    texture_buffer_alignment_=alignment;
    return alignment;
}

void MetalGl::gl_bind_texture_buffer(std::span<const std::uint64_t> args){
    const auto u=[&](unsigned i){return static_cast<unsigned>(args[i]);};
    const auto selector=u(0),name=u(1),internal=u(3),buffer=u(4),flags=u(5);
    auto target=u(2);
    if(selector!=gl_texture_named && target!=gl_texture_buffer){error(0x500);return;}
    const auto format=gl_texture_buffer_format(internal);
    if(!format.bytes() || (format.layout!=GlTextureBufferLayout::native && !(flags&2U))){error(0x500);return;}
    GlTextureBuffer binding;
    binding.format=internal;
    if(buffer){
        const auto object=gl_.buffers.find(buffer);
        if(object==gl_.buffers.end() || !object->second->created){error(0x502);return;}
        binding.source=object->second;
        if(flags&1U){
            const auto offset=std::bit_cast<std::int64_t>(args[6]),size=std::bit_cast<std::int64_t>(args[7]);
            const auto capacity=binding.source->contents().size();
            if(offset<0 || size<=0 || args[6]>capacity || args[7]>capacity-args[6] ||
               args[6]%gl_texture_buffer_alignment()){error(0x501);return;}
            binding.offset=args[6];binding.size=args[7];
        }
    }
    auto* texture=gl_texture_for_command(selector,name,target);
    if(!texture)return;
    if(target!=gl_texture_buffer){error(0x502);return;}
    texture->buffer_texture=std::move(binding);
}

std::optional<unsigned> MetalGl::gl_texture_buffer_level_parameter(const Texture& texture,unsigned pname){
    const auto& view=texture.buffer_texture;
    const auto format=gl_texture_buffer_format(view.format);
    const auto width=gl_texture_buffer_width(view,format);
    using Layout=GlTextureBufferLayout;
    switch(pname){
    case 0x1000:return width;
    case 0x1001:case 0x8071:return view.source?1U:0U;
    case 0x1003:case 0x8c2e:return view.format;
    case 0x8c2d:return view.source?view.source->name:0U;
    case 0x919d:return static_cast<unsigned>(view.offset);
    case 0x919e:return static_cast<unsigned>(gl_texture_buffer_size(view));
    case 0x1005:case 0x86a1:case 0x884a:return 0;
    case 0x8060:return view.source && (format.layout==Layout::luminance || format.layout==Layout::luminance_alpha)?8U*format.texel.width:0U;
    case 0x8061:return view.source && format.layout==Layout::intensity?8U*format.texel.width:0U;
    case 0x805c:case 0x805d:case 0x805e:case 0x805f:
    case 0x8c10:case 0x8c11:case 0x8c12:case 0x8c13:{
        const bool size=pname<0x8c10;
        const auto channel=pname-(size?0x805cU:0x8c10U);
        const auto bits=format.component_bits(channel);
        if(!view.source || !bits)return 0;
        return size?bits:format.component_type();
    }
    default:return {};
    }
}

GlTextureBufferView MetalGl::sample_gl_texture_buffer(Texture& texture,unsigned sampler){
    auto& view=texture.buffer_texture;
    const auto format=gl_texture_buffer_format(view.format);
    const auto width=gl_texture_buffer_width(view,format);
    const auto kind=format.texel.kind;
    const auto expected=sampler==0x8dd0?Kind::sint:sampler==0x8dd8?Kind::uint:Kind::floating;
    if(!width || (kind==Kind::unorm?Kind::floating:kind)!=expected){
        auto& fallback=texture_buffer_fallbacks_[expected==Kind::floating?0U:expected==Kind::sint?1U:2U];
        if(!fallback.native){
            GraphicsResourceDesc descriptor;descriptor.width=4;descriptor.bind=8;
            auto source=graphics_resource(descriptor);
            const auto dxgi=expected==Kind::floating?41U:expected==Kind::sint?43U:42U;
            fallback={gl_metal_texture_buffer(source,dxgi,0,1,4),std::move(source)};
        }
        return fallback;
    }

    const auto dxgi=gl_texture_buffer_native_format(format);
    if(!format.expand()){
        auto source=gl_buffer_resource(view.source);
        if(auto native=gl_metal_texture_buffer(source,dxgi,static_cast<unsigned>(view.offset),width,format.bytes())){
            ++gl_texture_buffer_direct_;
            return {native,std::move(source)};
        }
    }
    // Metal 沒有 RGB32 texture_buffer。重排後仍由 GPU 讀取 texel，整數位元保持原樣。
    const auto bytes=width*format.native_bytes();
    constexpr auto coherent_write=gl_map_coherent|gl_map_write;
    const auto& mapping=view.source->mapping;
    const bool guest_writes=mapping && (mapping.flags&coherent_write)==coherent_write;
    if(!view.expanded || view.expanded->desc.width!=bytes || view.expanded_generation!=view.source->content_generation || guest_writes){
        std::vector<std::uint8_t> data(bytes);
        gl_wait_storage_write(view.source);
        const auto source=view.source->contents().subspan(static_cast<std::size_t>(view.offset),std::size_t{width}*format.bytes());
        gl_expand_texture_buffer(source,data,format);
        GraphicsResourceDesc descriptor;descriptor.width=bytes;descriptor.bind=8;
        auto expanded=graphics_resource(descriptor);graphics_write(GraphicsView{expanded},data,0,0);
        view.expanded=std::move(expanded);view.expanded_generation=view.source->content_generation;
    }
    ++gl_texture_buffer_expanded_;
    return {gl_metal_texture_buffer(view.expanded,dxgi,0,width,format.native_bytes()),view.expanded};
}
