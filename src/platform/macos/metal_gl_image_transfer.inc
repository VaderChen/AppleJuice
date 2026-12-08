namespace {
constexpr unsigned gl_image_renderbuffer=0x8d41;
bool gl_native_image_target(unsigned target){
    return target==0xde0 || target==0xde1 || target==0x806f || target==gl_texture_cube ||
           target==0x84f5 || target==0x8c18 || target==0x8c1a || target==0x9009 ||
           gl_is_multisample_target(target) || target==gl_image_renderbuffer;
}
bool gl_image_span(unsigned offset,unsigned count,unsigned size){return offset<=size && count<=size-offset;}
unsigned gl_image_view_bits(unsigned internal){
    switch(internal){
    case 0x8229:case 0x8231:case 0x8232:return 8;
    case 0x822a:case 0x822b:case 0x822d:case 0x8233:case 0x8234:case 0x8237:case 0x8238:return 16;
    case 0x8051:case 0x8c41:case 0x8d8f:case 0x8d7d:return 24;
    case 0x8058:case 0x8059:case 0x822c:case 0x822e:case 0x822f:case 0x8235:case 0x8236:
    case 0x8239:case 0x823a:case 0x8c3a:case 0x8c43:case 0x8d8e:case 0x8d7c:case 0x906f:return 32;
    case 0x8054:case 0x881b:case 0x8d89:case 0x8d77:return 48;
    case 0x805b:case 0x881a:case 0x8230:case 0x823b:case 0x823c:case 0x8d88:case 0x8d76:return 64;
    case 0x8815:case 0x8d83:case 0x8d71:return 96;
    case 0x8814:case 0x8d82:case 0x8d70:return 128;
    default:return 0;
    }
}
bool gl_image_formats_compatible(unsigned source,unsigned destination){
    if(source==destination)return true;
    const auto s=gl_compressed_block_bytes(source),d=gl_compressed_block_bytes(destination);
    if(s && d){
        if(gl_s3tc_block_bytes(source) && gl_s3tc_block_bytes(destination))
            return gl_s3tc_index(source)==gl_s3tc_index(destination);
        return gl_bptc_format(source) && gl_bptc_format(destination) &&
            gl_compressed_float(source)==gl_compressed_float(destination);
    }
    if(s || d){
        const auto other=s?destination:source;
        return (s?s:d)==8?(other==0x805b || other==0x881a || other==0x8230 || other==0x823b || other==0x823c ||
                           other==0x8d88 || other==0x8d76):
                          (other==0x8814 || other==0x8d82 || other==0x8d70);
    }
    const auto bits=gl_image_view_bits(source);
    return bits && bits==gl_image_view_bits(destination);
}
unsigned gl_image_native_bytes(unsigned internal,MTLPixelFormat format){
    if(const auto storage=gl_texture_storage(internal);storage && storage->format==format)return storage->texel_size();
    if(const auto storage=gl_renderbuffer_format(internal);storage && storage->format==format)return storage->bytes;
    if(format==MTLPixelFormatRGBA8Unorm_sRGB)return 4;
    return 0;
}
id<MTLTexture> gl_image_root(id<MTLTexture> texture){
    while(texture.parentTexture)texture=texture.parentTexture;
    return texture;
}
}

std::optional<MetalGl::GlImageObject> MetalGl::gl_image_object(unsigned name,unsigned target,unsigned level){
    if(!name || name==UINT32_MAX || name==texture_1d_default)return std::nullopt;
    if(target==gl_image_renderbuffer){
        const auto found=gl_.renderbuffers.find(name);
        if(found==gl_.renderbuffers.end() || !found->second)return std::nullopt;
        const auto& object=*found->second;
        return GlImageObject{nullptr,{object.texture.native,object.texture.lease,0,object.width,object.height,1,object.format},
                             target,level,1};
    }
    const auto found=textures_.find(name);
    if(found==textures_.end() || !found->second.created)return std::nullopt;
    auto& texture=found->second;
    const auto actual=texture.target;
    unsigned layers=1;
    if(actual==gl_texture_cube)layers=gl_cube_face_count;
    else if(gl_is_multisample_target(actual))layers=texture.multisample.layers;
    else if(actual==gl_texture_2d_array || actual==gl_texture_cube_array)layers=texture.view.layers;
    else if(actual==0x806f){
        const auto image=gl_texture_image(texture,actual,level);
        if(image)layers=image->depth;
    }
    return GlImageObject{&texture,{},actual,level,layers};
}

std::optional<MetalGl::GlImagePlane> MetalGl::gl_image_plane(const GlImageObject& object,unsigned layer){
    if(layer>=object.layers)return std::nullopt;
    if(!object.texture){
        if(!object.level && object.renderbuffer.native)return GlImagePlane{object.renderbuffer,{},0,0};
        return std::nullopt;
    }
    const auto& texture=*object.texture;
    if(gl_is_multisample_target(object.target)){
        if(object.level || !texture.native || !texture.formats.contains(0))return std::nullopt;
        const auto& layout=texture.multisample;
        return GlImagePlane{{texture.native,texture.lease,0,layout.width,layout.height,layout.layers,texture.formats.at(0)},{},layer,0};
    }
    const auto target=object.target==gl_texture_cube?gl_cube_positive_x+layer:object.target;
    const auto image=gl_texture_image(texture,target,object.level);
    if(!image || gl_index_bits(image->format))return std::nullopt;
    const bool array=target==gl_texture_2d_array || target==gl_texture_cube_array;
    const auto compressed=gl_compressed_image(texture,target,object.level);
    return GlImagePlane{*image,compressed,array && !compressed?layer:0U,
                        target==0x806f || (array && compressed)?layer:0U};
}

bool MetalGl::gl_image_copy_complete(const GlImageObject& object){
    if(!object.texture || gl_is_multisample_target(object.target))return true;
    const auto& texture=*object.texture;
    const auto base=texture.effective_base(),limit=texture.effective_max();
    auto at=object;
    at.level=base;
    if(at.target==0x806f){
        const auto base_level=gl_texture_image(texture,at.target,base);
        if(!base_level)return false;
        at.layers=base_level->depth;
    }
    const auto first=gl_image_plane(at,0);
    if(!first || base>limit)return false;
    const auto& image=first->image;
    if(!image.width || !image.height || !image.depth || (at.target==gl_texture_cube && image.width!=image.height))
        return false;
    const bool mipmapped=texture.min>=0x2700 && texture.min<=0x2703;
    const bool volume=at.target==0x806f;
    const auto mip_count=static_cast<unsigned>(std::bit_width(std::max({image.width,image.height,volume?image.depth:1U})));
    const auto last=mipmapped?std::min(limit,base+mip_count-1):base;
    for(auto level=base;level<=last;++level){
        const auto mip=level-base;
        at.level=level;
        const auto planes=at.target==gl_texture_cube?gl_cube_face_count:1U;
        for(unsigned plane=0;plane<planes;++plane){
            const auto current=gl_image_plane(at,plane);
            if(!current || current->image.format!=image.format ||
               current->image.width!=std::max(1U,image.width>>mip) ||
               current->image.height!=std::max(1U,image.height>>mip) ||
               current->image.depth!=(volume?std::max(1U,image.depth>>mip):image.depth))return false;
        }
    }
    return true;
}

void MetalGl::gl_image_written(const GlImageObject& object){
    if(!object.texture)return;
    auto& texture=*object.texture;
    if(object.target==0x806f)texture.volume_mips={};
    if(object.target==gl_texture_cube && texture.cube)texture.cube->mip_chain={};
}

std::uint64_t MetalGl::gl_clear_texture_image(GlOperation op,std::span<const std::uint64_t> args,std::span<const std::uint8_t> data){
    const auto u=[&](unsigned i){return static_cast<unsigned>(args[i]);};
    const bool clear=op==GlOperation::ClearTextureImage,whole=u(10),probe=u(11);
    const auto fail=[&](unsigned code){error(code);return 0U;};
    const auto object=gl_image_object(u(0),0,u(1));
    if(!object)return fail(clear?0x502:0x501);
    const auto maximum=gl_is_multisample_target(object->target)?0U:object->target==0x806f?std::bit_width(max_volume_size)-1U:14U;
    if(u(1)>maximum)return fail(clear?0x502:0x501);
    const unsigned first=whole?0U:u(4),count=whole?object->layers:u(7);
    if(!gl_image_span(first,count,object->layers))return fail(clear?0x502:0x501);
    const auto x=whole?0U:u(2),y=whole?0U:u(3);
    const auto format=u(8),type=u(9),base_format=gl_image_clear_base_format(format);
    const bool source_integer=format!=base_format;
    const bool packed_depth=base_format==0x84f9;
    if(clear){
        if(packed_depth){
            if(type!=0x84fa && type!=0x8dad)return fail(0x500);
        }else{
            if(const auto invalid=pixel_format_error(base_format,type))return fail(invalid);
            if(type==0x1a00 || base_format==0x1900)return fail(0x500);
            if(source_integer && (type==0x1406 || type==0x140b || type==0x8c3b))return fail(0x502);
        }
    }
    struct OperationPlane {GlImagePlane plane;unsigned width,height,layer;};
    std::vector<OperationPlane> planes;
    for(unsigned i=0;i<std::max(1U,count);++i){
        const auto image=gl_image_plane(*object,count?first+i:std::min(first,object->layers?object->layers-1:0));
        if(!image){
            if(clear)return fail(0x502);
            if(whole)continue;
            return fail(0x501);
        }
        const auto width=whole?image->image.width:u(5),height=whole?image->image.height:u(6);
        if(!gl_image_span(x,width,image->image.width) || !gl_image_span(y,height,image->image.height))
            return fail(clear?0x502:0x501);
        if(clear){
            if(image->compressed)return fail(0x502);
            const auto pixel=image->image.native.pixelFormat;
            const bool depth=pixel==MTLPixelFormatDepth32Float || pixel==MTLPixelFormatDepth32Float_Stencil8;
            const bool stencil=pixel==MTLPixelFormatStencil8 || pixel==MTLPixelFormatDepth32Float_Stencil8;
            const bool integer=gl_integer_renderbuffer(image->image.format);
            if(source_integer!=integer || (depth && stencil && !packed_depth) ||
               (depth && !stencil && format!=0x1902) || (!depth && stencil && format!=0x1901) ||
               (!depth && !stencil && (packed_depth || format==0x1901 || format==0x1902)))return fail(0x502);
        }
        if(count && width && height)planes.push_back({*image,width,height,first+i});
    }
    if(probe || planes.empty())return 1;
    std::array<float,4> rgba{};
    std::array<double,4> integer_rgba{};
    double depth_value=0;
    unsigned stencil_value=0;
    if(clear && !data.empty()){
        if(packed_depth){
            std::uint32_t depth_word=0,stencil_word=0;
            std::memcpy(&depth_word,data.data(),4);
            if(type==0x8dad){
                std::memcpy(&stencil_word,data.data()+4,4);
                depth_value=std::clamp(static_cast<double>(std::bit_cast<float>(depth_word)),0.,1.);
            }else{
                stencil_word=depth_word;
                depth_value=static_cast<double>(depth_word>>8)/16777215.;
            }
            stencil_value=stencil_word&255U;
        }else if(source_integer){
            std::array<double,4> channels{};
            if(const auto packed=packed_layout(type)){
                std::uint32_t raw=0;std::memcpy(&raw,data.data(),packed->bytes);
                unsigned shift=packed->rev?0U:packed->bytes*8;
                for(unsigned i=0;i<packed->count;++i){
                    const auto bits=packed->bits[i];
                    if(!packed->rev)shift-=bits;
                    channels[i]=(raw>>shift)&((1U<<bits)-1U);
                    if(packed->rev)shift+=bits;
                }
            }else{
                const auto unit=scalar_size(type);
                for(unsigned i=0;i<format_components(base_format);++i){
                    std::uint32_t raw=0;std::memcpy(&raw,data.data()+unit*i,unit);
                    channels[i]=index_element(raw,type);
                }
            }
            integer_rgba={channels[0],channels[1],channels[2],format_components(base_format)==4?channels[3]:1.};
            if(base_format==0x80e0 || base_format==0x80e1)std::swap(integer_rgba[0],integer_rgba[2]);
            if(base_format==0x1904)integer_rgba={0,channels[0],0,1};
            if(base_format==0x1905)integer_rgba={0,0,channels[0],1};
        }else{
            const auto value=unpack_image(1,1,format,type,data,true,false,false);
            if(!value)return 0;
            if(value->kind==1)std::copy_n(value->values.begin(),4,rgba.begin());
            else if(value->kind==2)depth_value=value->values[0];
            else stencil_value=static_cast<unsigned>(value->values[0]);
        }
    }
    for(const auto& plan:planes){
        const auto& plane=plan.plane;
        const auto& image=plane.image;
        if(plane.compressed){
            // 部分壓縮區塊還有有效 texel，只捨棄完全被範圍涵蓋的區塊。
            const auto left=(x+3)&~3U,top=(y+3)&~3U;
            const auto right=x+plan.width==image.width?image.width:(x+plan.width)&~3U;
            const auto bottom=y+plan.height==image.height?image.height:(y+plan.height)&~3U;
            if(left<right && top<bottom){
                const std::vector<std::uint8_t> discarded(gl_compressed_plane_bytes(image.format,right-left,bottom-top));
                if(object->target==gl_texture_cube)
                    gl_update_compressed_cube(*object->texture,{object->level,left,top,plan.layer,right-left,bottom-top,1},discarded);
                else gl_update_compressed(*object->texture,object->level,left,top,right-left,bottom-top,discarded,plane.depth_plane);
            }
            continue;
        }
        const auto pixel=image.native.pixelFormat;
        const bool depth=pixel==MTLPixelFormatDepth32Float || pixel==MTLPixelFormatDepth32Float_Stencil8;
        const bool stencil=pixel==MTLPixelFormatStencil8 || pixel==MTLPixelFormatDepth32Float_Stencil8;
        const auto attach=[&](MTLRenderPassAttachmentDescriptor* attachment){
            attachment.texture=image.native;attachment.level=image.level;
            attachment.slice=plane.slice;attachment.depthPlane=plane.depth_plane;
        };
        const bool full=!x && !y && plan.width==image.width && plan.height==image.height;
        if(!clear && full){
            auto pass=[MTLRenderPassDescriptor renderPassDescriptor];
            const auto discard=[&](MTLRenderPassAttachmentDescriptor* attachment){
                attach(attachment);attachment.loadAction=MTLLoadActionDontCare;attachment.storeAction=MTLStoreActionDontCare;
            };
            if(depth)discard(pass.depthAttachment);
            if(stencil)discard(pass.stencilAttachment);
            if(!depth && !stencil)discard(pass.colorAttachments[0]);
            begin_commands(true,"texture_invalidate");
            pending_leases_.push_back(image.lease);
            MetalEncoderScope scope{[commands_ renderCommandEncoderWithDescriptor:pass]};
            continue;
        }
        const MTLScissorRect region{x,y,plan.width,plan.height};
        if(depth){
            auto attachment=[MTLRenderPassDepthAttachmentDescriptor new];attach(attachment);
            gl_clear_surface(attachment,0x1801,0x1406,0,{},depth_value,0,region,image.lease,1);
        }
        if(stencil){
            auto attachment=[MTLRenderPassStencilAttachmentDescriptor new];attach(attachment);
            gl_clear_surface(attachment,0x1802,0x1406,0,{},0,stencil_value,region,image.lease,1);
        }
        if(!depth && !stencil){
            auto attachment=[MTLRenderPassColorAttachmentDescriptor new];attach(attachment);
            auto values=gl_texture_components(image.format,rgba);
            if(pixel==MTLPixelFormatRGBA8Unorm_sRGB)for(unsigned i=0;i<3;++i){
                const auto value=std::clamp(values[i],0.F,1.F);
                values[i]=value<=0.04045F?value/12.92F:std::pow((value+0.055F)/1.055F,2.4F);
            }
            auto components=std::bit_cast<std::array<std::uint32_t,4>>(values);
            unsigned scalar=0x1406;
            if(const auto* integer=gl_integer_color(pixel)){
                scalar=integer->signed_values?0x1404U:0x1405U;
                for(unsigned i=0;i<4;++i){
                    const auto bits=integer->bits(i);
                    if(!bits){components[i]=0;continue;}
                    const auto range=std::int64_t{1}<<(bits-integer->signed_values);
                    components[i]=static_cast<unsigned>(static_cast<std::int64_t>(std::clamp(integer_rgba[i],
                        static_cast<double>(integer->signed_values?-range:0),static_cast<double>(range-1))));
                }
            }
            gl_clear_surface(attachment,0x1800,scalar,15,components,0,0,region,image.lease,1);
        }
    }
    gl_image_written(*object);
    return 1;
}

void MetalGl::gl_copy_image_data(std::span<const std::uint64_t> args){
    const auto u=[&](unsigned i){return static_cast<unsigned>(args[i]);};
    const auto source_target=u(1),destination_target=u(7);
    if(!gl_native_image_target(source_target) || !gl_native_image_target(destination_target)){error(0x500);return;}
    const auto source=gl_image_object(u(0),source_target,u(2)),destination=gl_image_object(u(6),destination_target,u(8));
    if(!source || !destination){error(0x501);return;}
    if(source->target!=source_target || destination->target!=destination_target){error(0x500);return;}
    const auto sx=u(3),sy=u(4),sz=u(5),dx=u(9),dy=u(10),dz=u(11),width=u(12),height=u(13),depth=u(14);
    if(!gl_image_span(sz,depth,source->layers) || !gl_image_span(dz,depth,destination->layers)){error(0x501);return;}
    if(!gl_image_copy_complete(*source) || !gl_image_copy_complete(*destination)){error(0x502);return;}
    struct CopyPlane {
        GlImagePlane source,destination;
        unsigned width,height,bytes,columns,rows;
    };
    std::vector<CopyPlane> plans;
    const auto samples=[](const GlImagePlane& plane){return plane.compressed?1U:static_cast<unsigned>(plane.image.native.sampleCount);};
    for(unsigned i=0;i<std::max(1U,depth);++i){
        const auto s=gl_image_plane(*source,depth?sz+i:std::min(sz,source->layers?source->layers-1:0));
        const auto d=gl_image_plane(*destination,depth?dz+i:std::min(dz,destination->layers?destination->layers-1:0));
        if(!s || !d){error(0x501);return;}
        if(samples(*s)!=samples(*d) || !gl_image_formats_compatible(s->image.format,d->image.format)){error(0x502);return;}
        if(!gl_image_span(sx,width,s->image.width) || !gl_image_span(sy,height,s->image.height)){error(0x501);return;}
        const unsigned columns=s->compressed?(width+3)/4:width,rows=s->compressed?(height+3)/4:height;
        unsigned dw=width,dh=height;
        if(s->compressed && !d->compressed){dw=columns;dh=rows;}
        else if(!s->compressed && d->compressed){
            if(dx>d->image.width || dy>d->image.height){error(0x501);return;}
            dw=std::min(columns*4,d->image.width-dx);dh=std::min(rows*4,d->image.height-dy);
            if((dw+3)/4!=columns || (dh+3)/4!=rows){error(0x501);return;}
        }
        if(!gl_image_span(dx,dw,d->image.width) || !gl_image_span(dy,dh,d->image.height) ||
           (s->compressed && !gl_compressed_region(*s->compressed,sx,sy,width,height)) ||
           (d->compressed && !gl_compressed_region(*d->compressed,dx,dy,dw,dh))){error(0x501);return;}
        const auto bytes=[](const GlImagePlane& plane){
            return plane.compressed?gl_compressed_block_bytes(plane.image.format):
                gl_image_native_bytes(plane.image.format,plane.image.native.pixelFormat);
        };
        const auto unit=bytes(*s);
        if(!unit || unit!=bytes(*d)){error(0x502);return;}
        if(depth && width && height)plans.push_back({*s,*d,dw,dh,unit,columns,rows});
    }
    if(plans.empty())return;
    const auto origin=[](const GlImagePlane& plane,unsigned x,unsigned y){return MTLOriginMake(x,y,plane.depth_plane);};
    const auto texture_copy=[&](id<MTLBlitCommandEncoder> encoder,const GlImagePlane& s,unsigned x,unsigned y,
        const GlImagePlane& d,unsigned to_x,unsigned to_y,MTLSize size){
        [encoder copyFromTexture:s.image.native sourceSlice:s.slice sourceLevel:s.image.level sourceOrigin:origin(s,x,y)
                        sourceSize:size toTexture:d.image.native destinationSlice:d.slice destinationLevel:d.image.level
                 destinationOrigin:origin(d,to_x,to_y)];
    };
    // 相同儲存的不同層可能重疊。先保留來源區域，完成全部讀取後才開始寫入。
    bool aliases=false,mixed_format=false;
    std::set<std::uintptr_t> destinations;
    for(const auto& plan:plans)
        if(const auto image=plan.destination.image.native)
            destinations.insert(reinterpret_cast<std::uintptr_t>((__bridge void*)gl_image_root(image)));
    for(const auto& plan:plans){
        const auto s=plan.source.image.native,d=plan.destination.image.native;
        mixed_format|=s && d && s.pixelFormat!=d.pixelFormat;
        if(s)aliases|=destinations.contains(reinterpret_cast<std::uintptr_t>((__bridge void*)gl_image_root(s)));
    }
    const bool compressed_source=plans.front().source.compressed!=nullptr;
    const bool compressed_destination=plans.front().destination.compressed!=nullptr;
    const auto& first=plans.front();
    for(const auto& plan:plans){
        if(bool(plan.source.compressed)!=compressed_source || bool(plan.destination.compressed)!=compressed_destination ||
           plan.bytes!=first.bytes || plan.rows!=first.rows || plan.columns!=first.columns ||
           plan.width!=first.width || plan.height!=first.height){error(0x502);return;}
    }
    const auto raw_size=MTLSizeMake(width,height,1);
    if(mixed_format && samples(plans.front().source)>1){
        // 多重取樣影像不能經單樣本緩衝區搬移。以相同位元寬度的 Metal view 重解譯，保留每個樣本。
        for(auto& plan:plans){
            auto& texture=plan.source.image.native;
            const auto format=plan.destination.image.native.pixelFormat;
            if(texture.pixelFormat==format)continue;
            if(!(texture.usage&MTLTextureUsagePixelFormatView)){error(0x502);return;}
            auto view=[texture newTextureViewWithPixelFormat:format];
            if(!view){error(0x502);return;}
            texture=view;
        }
        mixed_format=false;
    }
    if(!compressed_source && !compressed_destination && !mixed_format){
        std::vector<GlImagePlane> temporaries;
        if(aliases){
            temporaries.reserve(plans.size());
            for(const auto& plan:plans){
                const auto& image=plan.source.image;
                const auto format=image.native.pixelFormat;
                GlVolumeLevel temp;
                if(image.native.sampleCount>1){
                    const auto storage=gl_multisample_texture(format,width,height,1,
                        static_cast<unsigned>(image.native.sampleCount),false,plan.bytes);
                    temp={storage.native,storage.lease,0,width,height,1,image.format};
                }else{
                    auto descriptor=[MTLTextureDescriptor texture2DDescriptorWithPixelFormat:format width:width height:height mipmapped:NO];
                    descriptor.storageMode=MTLStorageModePrivate;
                    auto lease=reserve_gpu_memory(std::uint64_t{width}*height*plan.bytes);
                    auto native=[device_ newTextureWithDescriptor:descriptor];
                    if(!native)throw std::bad_alloc{};
                    temp={native,std::move(lease),0,width,height,1,image.format};
                }
                temporaries.push_back({std::move(temp),{},0,0});
            }
        }
        begin_commands(true,"texture_image_copy");
        auto encoder=[commands_ blitCommandEncoder];
        MetalEncoderScope scope{encoder};
        if(aliases)for(unsigned i=0;i<plans.size();++i){
            texture_copy(encoder,plans[i].source,sx,sy,temporaries[i],0,0,raw_size);
            pending_leases_.push_back(temporaries[i].image.lease);
        }
        for(unsigned i=0;i<plans.size();++i){
            const auto& plan=plans[i];
            texture_copy(encoder,aliases?temporaries[i]:plan.source,aliases?0U:sx,aliases?0U:sy,
                         plan.destination,dx,dy,raw_size);
            pending_leases_.push_back(plan.source.image.lease);
            pending_leases_.push_back(plan.destination.image.lease);
        }
        gl_image_written(*destination);
        return;
    }
    const auto row_size=std::size_t{plans.front().columns}*plans.front().bytes;
    const auto rows=plans.front().rows;
    const auto stride=(row_size+255)&~std::size_t{255};
    const auto plane_size=stride*rows;
    const auto allocation=plane_size*plans.size();
    std::shared_ptr<GpuMemoryReservation> lease;
    id<MTLBuffer> staging=nil;
    if(!compressed_source || !compressed_destination){
        lease=reserve_gpu_memory(allocation);
        staging=[device_ newBufferWithLength:allocation options:compressed_source || compressed_destination?
            MTLResourceStorageModeShared:MTLResourceStorageModePrivate];
        if(!staging)throw std::bad_alloc{};
    }
    std::vector<std::uint8_t> raw;
    const auto compressed_read=[&](const CopyPlane& plan,std::uint8_t* bytes,std::size_t pitch){
        const auto& image=*plan.source.compressed;
        const auto source_stride=gl_compressed_row_bytes(image.format,image.width);
        const auto source_plane=gl_compressed_plane_bytes(image.format,image.width,image.height);
        const auto offset=plan.source.depth_plane*source_plane+(sy/4)*source_stride+(sx/4)*plan.bytes;
        for(unsigned row=0;row<rows;++row)
            std::memcpy(bytes+row*pitch,image.bytes.data()+offset+row*source_stride,row_size);
    };
    const auto compressed_write=[&](std::span<const std::uint8_t> bytes){
        auto& texture=*destination->texture;
        if(destination->target==gl_texture_cube)
            gl_update_compressed_cube(texture,{destination->level,dx,dy,dz,first.width,first.height,depth},bytes);
        else gl_update_compressed(texture,destination->level,dx,dy,first.width,first.height,bytes,first.destination.depth_plane,depth);
    };
    if(compressed_source && compressed_destination){
        const auto tight_plane=row_size*rows;
        raw.resize(tight_plane*plans.size());
        for(unsigned i=0;i<plans.size();++i)compressed_read(plans[i],raw.data()+i*tight_plane,row_size);
        compressed_write(raw);
        return;
    }
    if(compressed_source){
        auto* bytes=static_cast<std::uint8_t*>(staging.contents);
        for(unsigned i=0;i<plans.size();++i)compressed_read(plans[i],bytes+i*plane_size,stride);
    }else{
        begin_commands(true,"texture_image_copy_read");
        auto encoder=[commands_ blitCommandEncoder];
        MetalEncoderScope scope{encoder};
        for(unsigned i=0;i<plans.size();++i){
            const auto& s=plans[i].source;
            [encoder copyFromTexture:s.image.native sourceSlice:s.slice sourceLevel:s.image.level sourceOrigin:origin(s,sx,sy)
                           sourceSize:raw_size toBuffer:staging destinationOffset:i*plane_size destinationBytesPerRow:stride
             destinationBytesPerImage:plane_size];
            pending_leases_.push_back(s.image.lease);
        }
    }
    if(compressed_destination){
        pending_leases_.push_back(lease);
        flush(true);
        const auto tight_plane=row_size*rows;
        raw.resize(tight_plane*plans.size());
        const auto* bytes=static_cast<const std::uint8_t*>(staging.contents);
        for(unsigned i=0;i<plans.size();++i)for(unsigned row=0;row<rows;++row)
            std::memcpy(raw.data()+i*tight_plane+row*row_size,bytes+i*plane_size+row*stride,row_size);
        compressed_write(raw);
        return;
    }
    begin_commands(true,"texture_image_copy_write");
    auto encoder=[commands_ blitCommandEncoder];
    MetalEncoderScope scope{encoder};
    for(unsigned i=0;i<plans.size();++i){
        const auto& plan=plans[i];
        const auto& d=plan.destination;
        [encoder copyFromBuffer:staging sourceOffset:i*plane_size sourceBytesPerRow:stride sourceBytesPerImage:plane_size
                     sourceSize:MTLSizeMake(plan.width,plan.height,1) toTexture:d.image.native destinationSlice:d.slice
               destinationLevel:d.image.level destinationOrigin:origin(d,dx,dy)];
        pending_leases_.push_back(d.image.lease);
    }
    pending_leases_.push_back(std::move(lease));
    gl_image_written(*destination);
}
