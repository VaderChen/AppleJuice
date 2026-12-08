namespace {
const Vec gl_palette_white{1,1,1,1};

Vec gl_palette_color(const GlTexturePalette* palette,unsigned index,bool sampling){
    if(!palette)return gl_palette_white;
    const auto* entry=palette->entries.data()+4*gl_palette_entry_index(index,palette->width());
    return gl_palette_rgba({entry[0],entry[1],entry[2],entry[3]},palette->base,sampling);
}

}

const std::shared_ptr<const GlTexturePalette>& MetalGl::gl_active_palette(const Texture& texture)const{
    return state_.enabled.contains(gl_shared_texture_palette)?shared_palette_:texture.palette;
}

std::uint64_t MetalGl::gl_palette_command(GlOperation op,std::span<const std::uint64_t> args,
                                         std::span<const std::uint8_t> data,std::span<std::uint8_t> output){
    const auto u=[&](unsigned i){return static_cast<unsigned>(args[i]);};
    const auto target=u(0),binding=gl_palette_target(target);
    const bool define=op==GlOperation::TexturePalette,parameter=op==GlOperation::GetTexturePaletteParameter;
    const bool proxy=gl_palette_proxy(target),get=op==GlOperation::GetTexturePalette;
    if(!binding || (proxy && !define && !parameter)){error(0x500);return 0;}
    auto* texture=binding==gl_shared_texture_palette || proxy?nullptr:bound_texture(binding);
    auto& palette=texture?texture->palette:shared_palette_;
    const auto width=palette?palette->width():1U;
    auto& proxy_info=proxy_palettes_[gl_palette_proxy_slot(target)];
    if(parameter){
        const auto name=u(1);
        if(name<gl_color_table_format || name>gl_color_table_intensity_size){error(0x500);return 0;}
        if(output.size()<4)return 0;
        const GlColorTableInfo real{width,palette?palette->format:0x1908U,palette?palette->base:0x1908U};
        const auto& info=proxy?proxy_info:real;
        const auto value=name==gl_color_table_format?info.format:name==gl_color_table_width?
            (u(3) && compiling_ && !replaying_?gl_palette_limit:info.width):gl_color_table_bits(info.base,name)/2;
        const auto result=u(2)?std::bit_cast<unsigned>(static_cast<float>(value)):value;
        std::memcpy(output.data(),&result,4);
        return 4;
    }
    if(get){
        if(const auto invalid=gl_statistics_output_error(u(1),u(2),true)){error(invalid);return 0;}
        if(!palette)return pack_pixels(gl_palette_white,4,1,1,u(1),u(2),false,output);
        std::vector<float> pixels(std::size_t{width}*4);
        for(unsigned i=0;i<width;++i){
            const auto rgba=gl_palette_color(palette.get(),i,false);
            std::copy(rgba.begin(),rgba.end(),pixels.begin()+4*i);
        }
        return pack_pixels(pixels,4,width,1,u(1),u(2),false,output);
    }
    const auto second=u(1),requested=u(2),format=u(3),type=u(4);
    if(const auto invalid=gl_statistics_output_error(format,type,true)){error(invalid);return 0;}
    if(define){
        if(const auto invalid=gl_palette_definition_error(second,std::bit_cast<std::int32_t>(requested),proxy)){
            error(invalid);return 0;
        }
    }else if(second>INT32_MAX || requested>INT32_MAX){error(0x501);return 0;}
    const auto base=define?gl_color_table_base(second,false):palette?palette->base:0x1908U;
    if(proxy){
        proxy_info=requested<=gl_palette_limit?GlColorTableInfo{requested,second,base}:GlColorTableInfo{0,0,0};
        return 0;
    }
    const auto count=define?requested:gl_palette_subtable_count(width,second,requested);
    if(!count)return 0;
    if(data.empty()){error(0x501);return 0;}
    const auto decoded=unpack_image(count,1,format,type,data,false,false,true,1);
    if(!decoded || decoded->kind!=1 || decoded->discarded)return 0;
    auto next=std::make_shared<GlTexturePalette>();
    next->base=base;
    next->format=define?second:palette?palette->format:0x1908U;
    next->lease=reserve_gpu_memory(std::uint64_t{define?requested:width}*4*sizeof(float));
    if(define)next->entries.resize(std::size_t{requested}*4);
    else if(palette)next->entries=palette->entries;
    else next->entries.assign(gl_palette_white.begin(),gl_palette_white.end());
    const auto first=define?0U:second;
    for(std::size_t i=0;i<std::min<std::size_t>(count,decoded->values.size()/4);++i){
        const auto* value=decoded->values.data()+i*4;
        const auto entry=gl_color_table_entry({value[0],value[1],value[2],value[3]},base,{1,1,1,1},{});
        // 調色盤量化為 16 位元正規化色彩，查詢和 Metal 的取樣使用同一精度。
        for(unsigned channel=0;channel<4;++channel)
            next->entries[4*(first+i)+channel]=std::round(entry[channel]*65535.F)/65535.F;
    }
    palette=std::move(next);
    if(texture){texture->indexed_sample={};texture->sampled_palette.reset();}
    return 0;
}

void MetalGl::gl_index_texture(Texture& texture,unsigned target,unsigned internal,const GlTextureRegion& region,
                               unsigned format,unsigned type,std::span<const std::uint8_t> data,bool define,bool probe,unsigned border){
    const bool proxy=gl_palette_proxy(target),volume=target==0x806f || target==0x8070;
    const bool cube=gl_is_cube_face(target) || target==gl_proxy_cube;
    const auto maximum=volume?max_volume_size:16384U;
    const auto [level,x,y,z,width,height,depth]=region;
    if(level>=static_cast<unsigned>(std::bit_width(maximum)) || std::max({width,height,depth,x,y,z})>INT32_MAX ||
       border>1 || (define && cube && width!=height)){error(0x501);return;}
    if(!gl_index_input_type(type)){error(0x500);return;}
    if(format!=0x1900){error(0x502);return;}
    if(internal==0x1900){
        if(!proxy){error(0x501);return;}
        internal=gl_index_proxy_format(type);
    }
    const auto pixels=std::uint64_t{width}*height;
    const auto limit=maximum>>level;
    const bool fits=!border && std::max({width,height,depth})<=limit;
    const bool within_budget=fits && pixels*depth<=32U*1024U*1024U;
    if(proxy){
        if(!probe)proxy_levels_[16*gl_palette_proxy_slot(target)+level]=within_budget?
            gl_level_info(width,height,depth,internal,MTLPixelFormatInvalid):TextureLevelInfo{};
        return;
    }
    if(define && !fits){error(border?0x502:0x501);return;}
    if(define && !within_budget)throw std::bad_alloc{};
    const auto key=std::pair{target,level};
    auto found=texture.indexed.find(key);
    if(!define){
        if(found==texture.indexed.end()){error(0x502);return;}
        const auto& old=*found->second;
        if(x>old.width || width>old.width-x || y>old.height || height>old.height-y ||
           z>old.depth || depth>old.depth-z){error(0x501);return;}
        if(!width || !height || !depth)return;
        if(!probe && data.empty()){error(0x502);return;}
    }
    if(probe)return;
    const auto store=pixel_store(false,width,false);
    const auto geometry=pixel_geometry(store,format,type);
    const auto [plane,slice_start]=volume?volume_pixel_layout(false,width,height,format,type):
        std::pair<std::size_t,std::size_t>{0,0};
    const auto row_end=(store.skip_pixels+width)*geometry.group;
    const auto row_start=store.skip_rows*geometry.stride+store.skip_pixels*geometry.group;
    if(width && height && depth && !data.empty()){
        if(slice_start>data.size() || (depth>1 && plane>(data.size()-slice_start)/(depth-1))){
            error(0x501);return;
        }
        const auto available=data.size()-slice_start-(depth-1)*plane;
        const auto last_row=store.skip_rows+height-1;
        if(row_end>available || (last_row && geometry.stride>(available-row_end)/last_row)){
            error(0x501);return;
        }
    }
    std::shared_ptr<GlIndexedImage> replacement;
    if(define){
        replacement=std::make_shared<GlIndexedImage>();
        *replacement={width,height,depth,internal,reserve_gpu_memory(pixels*depth*sizeof(std::uint16_t)),{}};
        replacement->indices.resize(pixels*depth);
    }
    auto& destination=define?*replacement:*found->second;
    const auto mask=(1U<<gl_index_bits(internal))-1U;
    if(!data.empty() && width && height && depth){
        const auto& map=pixel_maps_[0];
        for(unsigned slice=0;slice<depth;++slice)for(unsigned row=0;row<height;++row){
            const auto* from=data.data()+slice_start+slice*plane+row_start+row*geometry.stride;
            auto* to=destination.indices.data()+((std::size_t{z+slice}*destination.height+y+row)*destination.width+x);
            for(unsigned column=0;column<width;++column){
                std::uint32_t raw=0;
                std::memcpy(&raw,from+column*geometry.group,geometry.element);
                if(store.swap && geometry.element==2)raw=__builtin_bswap16(static_cast<std::uint16_t>(raw));
                if(store.swap && geometry.element==4)raw=__builtin_bswap32(raw);
                auto index=index_transfer(static_cast<std::int64_t>(index_element(raw,type)));
                if(state_.transfer.map_color)
                    index=std::llround(map[static_cast<std::uint64_t>(index)&(map.size()-1)]);
                to[column]=static_cast<std::uint16_t>(static_cast<std::uint64_t>(index)&mask);
            }
        }
    }
    if(define){
        texture.indexed.insert_or_assign(key,std::move(replacement));
        texture.formats.erase(level);
        texture.volume_levels.erase(level);
        texture.volume_mips={};
        if(texture.compressed.erase(level)){texture.compressed_texture=nil;texture.compressed_lease.reset();}
        if(cube && texture.cube){
            if(const auto mip=texture.cube->levels.find(level);mip!=texture.cube->levels.end()){
                const auto face=target-gl_cube_positive_x;
                mip->second.faces[face]={};
                mip->second.compressed[face].reset();
                mip->second.cube={};
                mip->second.layered_view=nil;
            }
            texture.cube->mip_chain={};
        }
    }
    texture.indexed_sample={};
    texture.sampled_palette.reset();
}

GlVolumeLevel MetalGl::gl_sample_indexed(Texture& texture,unsigned target,unsigned min_filter){
    const bool cube=target==gl_texture_cube,volume=target==0x806f;
    const auto face_target=cube?gl_cube_positive_x:target;
    const auto first=texture.effective_base(),last=texture.effective_max();
    const auto* base=gl_indexed_image(texture,face_target,first);
    if(!base || !base->width || !base->height || !base->depth || last<first)return {};
    const auto full=static_cast<unsigned>(std::bit_width(std::max({base->width,base->height,base->depth})));
    const auto count=min_filter<=0x2601?1U:std::min(full,last-first+1);
    auto& cache=texture.indexed_sample;
    const auto& palette=gl_active_palette(texture);
    if(cache.native && cache.level==first && cache.native.mipmapLevelCount==count && texture.sampled_palette==palette)
        return cache;
    const auto faces=cube?gl_cube_face_count:1U;
    for(unsigned mip=0;mip<count;++mip)for(unsigned face=0;face<faces;++face){
        const auto* image=gl_indexed_image(texture,face_target+face,first+mip);
        if(!image || image->format!=base->format || image->width!=std::max(1U,base->width>>mip) ||
           image->height!=std::max(1U,base->height>>mip) || image->depth!=std::max(1U,base->depth>>mip))
            return {};
    }
    constexpr unsigned rgba16=0x805b,texel=8;
    constexpr auto native=MTLPixelFormatRGBA16Unorm;
    auto image=cube?make_gl_cube(base->width,rgba16,count):
        volume?make_gl_volume(base->width,base->height,base->depth,rgba16,native,texel,count):
        make_gl_texture_2d(base->width,base->height,rgba16,native,texel,count);
    std::vector<std::array<std::uint16_t,4>> colors(palette?palette->width():1U);
    for(unsigned i=0;i<colors.size();++i){
        const auto rgba=gl_palette_color(palette.get(),i,true);
        for(unsigned channel=0;channel<4;++channel)colors[i][channel]=static_cast<std::uint16_t>(std::round(rgba[channel]*65535.F));
    }
    // 索引、調色盤或有效層級改變時重建貼圖。既有繪圖保留原生資源，過濾與 LOD 由 Metal 完成。
    std::vector<std::array<std::uint16_t,4>> pixels;
    for(unsigned mip=0;mip<count;++mip)for(unsigned face=0;face<faces;++face){
        const auto& level=*gl_indexed_image(texture,face_target+face,first+mip);
        const auto row=std::size_t{level.width}*texel;
        const auto plane=row*level.height;
        pixels.resize(std::size_t{level.width}*level.height);
        for(unsigned z=0;z<level.depth;++z){
            const auto* indices=level.indices.data()+z*pixels.size();
            for(std::size_t i=0;i<pixels.size();++i)
                pixels[i]=colors[gl_palette_entry_index(indices[i],static_cast<unsigned>(colors.size()))];
            [image.native replaceRegion:MTLRegionMake3D(0,0,z,level.width,level.height,1) mipmapLevel:mip
                    slice:face withBytes:pixels.data() bytesPerRow:row bytesPerImage:plane];
        }
    }
    image.level=first;
    image.format=palette?palette->base:0x1908U;
    texture.sampled_palette=palette;
    cache=image;
    return image;
}
