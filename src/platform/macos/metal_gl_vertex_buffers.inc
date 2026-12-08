// VAO 與緩衝區契約集中於同一處；失效前先驗證完整範圍，未綁定 VAO 保留刪除中的物件。
static bool gl_shared_buffers_enabled(){
    static const bool enabled=[] {const auto* value=std::getenv("X64ARM_GL_SHARED_BUFFERS");return !value || std::string_view(value)!="0";}();return enabled;
}
// 只有 Metal 能直接讀取的版面才使用原始緩衝，缺省分量由轉換路徑補成 (0, 0, 0, 1)。
static std::optional<MTLVertexFormat> gl_shared_vertex_format(const GlVertexAttribute& attribute,const GlslAttribute& input){
    const auto components=attribute.components();if(!components || components>4 || attribute.size==0x80e1 || attribute.wide)return {};
    if(input.scalar_type!=0x1406){
        if(!attribute.integer || attribute.type<0x1400 || attribute.type>0x1405 ||
           components!=input.components || (attribute.type&1U)!=(input.scalar_type&1U))return {};
        constexpr MTLVertexFormat formats[][4]{
            {MTLVertexFormatChar,MTLVertexFormatChar2,MTLVertexFormatChar3,MTLVertexFormatChar4},
            {MTLVertexFormatUChar,MTLVertexFormatUChar2,MTLVertexFormatUChar3,MTLVertexFormatUChar4},
            {MTLVertexFormatShort,MTLVertexFormatShort2,MTLVertexFormatShort3,MTLVertexFormatShort4},
            {MTLVertexFormatUShort,MTLVertexFormatUShort2,MTLVertexFormatUShort3,MTLVertexFormatUShort4},
            {MTLVertexFormatInt,MTLVertexFormatInt2,MTLVertexFormatInt3,MTLVertexFormatInt4},
            {MTLVertexFormatUInt,MTLVertexFormatUInt2,MTLVertexFormatUInt3,MTLVertexFormatUInt4},
        };
        return formats[attribute.type-0x1400][components-1];
    }
    if(attribute.integer)return {};
    if(attribute.normalized && components==4 && gl_vertex_2101010(attribute.type))
        return attribute.type==0x8368?MTLVertexFormatUInt1010102Normalized:MTLVertexFormatInt1010102Normalized;
    unsigned format=0;
    if(attribute.type==0x1406){constexpr unsigned formats[]{41,16,6,2};format=formats[components-1];}
    // Metal 的 SNorm 將整數零映射到零，與這裡的 OpenGL 2.0 有號規則不同。
    else if(attribute.normalized && components!=3){
        const auto index=components==4?2U:components-1;
        switch(attribute.type){
        case 0x1400:{
            constexpr MTLVertexFormat formats[]{MTLVertexFormatCharNormalized,MTLVertexFormatChar2Normalized,MTLVertexFormatChar4Normalized};
            return attribute.legacy_normalization?std::nullopt:std::optional{formats[index]};
        }
        case 0x1402:{
            constexpr MTLVertexFormat formats[]{MTLVertexFormatShortNormalized,MTLVertexFormatShort2Normalized,MTLVertexFormatShort4Normalized};
            return attribute.legacy_normalization?std::nullopt:std::optional{formats[index]};
        }
        case 0x1401:{constexpr unsigned formats[]{61,49,28};format=formats[index];break;}
        case 0x1403:{constexpr unsigned formats[]{56,35,11};format=formats[index];break;}
        default:break;
        }
    }
    return format?std::optional<MTLVertexFormat>{metal_vertex_format(format)}:std::nullopt;
}
static std::uint32_t gl_vertex_word(double value,unsigned type){
    if(type==0x1406)return std::bit_cast<std::uint32_t>(static_cast<float>(value));
    if(std::isnan(value))value=0;
    if(type==0x1405)return static_cast<std::uint32_t>(std::clamp(value,0.,double(UINT32_MAX)));
    return std::bit_cast<std::uint32_t>(static_cast<std::int32_t>(std::clamp(value,double(INT32_MIN),double(INT32_MAX))));
}
static std::array<std::uint32_t,4> gl_current_vertex_words(const GlCurrentVertexAttribute& value,unsigned type){
    if(value.type==type)return value.words;
    std::array<std::uint32_t,4> words;
    for(unsigned i=0;i<words.size();++i)words[i]=gl_vertex_word(value.value(i),type);
    return words;
}
// OpenGL 4.2 起的新格式維持零的精確值；舊指標入口的有號格式保留既有相容性。
static double gl_normalized_vertex_component(const GlVertexAttribute& attr,double value){
    if(!attr.legacy_normalization){
        switch(attr.type){
        case 0x1400:return std::max(-1.,value/127.);
        case 0x1402:return std::max(-1.,value/32767.);
        case 0x1404:return std::max(-1.,value/2147483647.);
        }
    }
    return gl_legacy_normalized_attribute(attr.type,value);
}
static unsigned gl_vertex_scalar_width(unsigned type){
    switch(type){
    case 0x1400:case 0x1401:return 1;
    case 0x1402:case 0x1403:case 0x140b:return 2;
    case 0x140a:return 8;
    default:return 4;
    }
}
static bool gl_vertex_packed(unsigned type){return gl_vertex_2101010(type) || type==0x8c3b;}
static unsigned gl_vertex_element_width(const GlVertexAttribute& attribute){
    return gl_vertex_packed(attribute.type)?4U:gl_vertex_scalar_width(attribute.type)*attribute.components();
}

std::array<double,4> MetalGl::gl_vertex_array_values(const GlVertexAttribute& attribute,std::span<const std::uint8_t> bytes){
    const bool packed=gl_vertex_packed(attribute.type),bgra=attribute.size==0x80e1;
    const auto width=gl_vertex_scalar_width(attribute.type);
    std::uint32_t word=0;
    if(packed)std::memcpy(&word,bytes.data(),sizeof(word));
    std::array<double,4> values{0,0,0,1};
    for(unsigned c=0;c<attribute.components();++c){
        const auto lane=bgra && c<3?2U-c:c;
        const auto at=lane*width;
        if(attribute.type==0x8c3b)values[c]=unpack_rg11b10(word,lane);
        else if(packed)values[c]=gl_packed_vertex_component(word,attribute.type,lane,attribute.normalized);
        else if(attribute.type==0x140b){
            __fp16 half;
            std::memcpy(&half,bytes.data()+at,sizeof(half));
            values[c]=half;
        }else if(attribute.type==0x140c){
            std::int32_t fixed;
            std::memcpy(&fixed,bytes.data()+at,sizeof(fixed));
            values[c]=fixed/65536.;
        }else{
            const auto value=number(bytes,at,attribute.type);
            values[c]=attribute.normalized?gl_normalized_vertex_component(attribute,value):value;
        }
    }
    return values;
}

std::uint64_t MetalGl::gl_prepare_array_element(unsigned index,std::span<std::uint8_t> output){
    OpenGlArrayElementAttributes samples{};
    if(output.size()!=sizeof(samples))return 0;
    const auto& vao=gl_.vao();
    unsigned enabled=0;
    for(unsigned slot=0;slot<vao.attributes.size();++slot){
        const auto& attribute=vao.attributes[slot];
        if(!attribute.enabled)continue;
        const auto& binding=vao.bindings[attribute.binding];
        const auto stride_offset=std::uint64_t{binding.divisor?0U:index}*binding.stride+attribute.relative;
        const auto width=gl_vertex_element_width(attribute);
        if(binding.offset>UINT64_MAX-stride_offset){error(0x502);return 0;}
        const auto offset=binding.offset+stride_offset;
        auto& sample=samples[slot];
        if(binding.client){
            sample.client_address=offset;
            sample.client_size=width;
        }else{
            const auto& buffer=binding.buffer;
            if(!buffer || buffer->mapping.blocks_use()){error(0x502);return 0;}
            gl_wait_storage_write(buffer);
            const auto bytes=buffer->contents();
            if(offset>bytes.size() || width>bytes.size()-offset){error(0x502);return 0;}
            std::memcpy(sample.bytes.data(),bytes.data()+offset,width);
        }
        enabled|=1U<<slot;
    }
    if(enabled)std::memcpy(output.data(),samples.data(),sizeof(samples));
    return gl_array_element_prepared|enabled;
}

void MetalGl::gl_apply_array_element_attributes(std::span<const std::uint8_t> data){
    OpenGlArrayElementAttributes samples;
    if(data.size()!=sizeof(samples))return;
    std::memcpy(samples.data(),data.data(),sizeof(samples));
    const auto& vao=gl_.vao();
    const auto apply=[&](unsigned slot){
        const auto& attribute=vao.attributes[slot];
        if(!attribute.enabled)return;
        const auto values=gl_vertex_array_values(attribute,samples[slot].bytes);
        // 以現有屬性命令執行，顯示清單因此擷取值並在重播時沿用當下的著色器。
        if(attribute.integer){
            const unsigned type=attribute.type&1U?0x1405:0x1404;
            execute(GlOperation::VertexAttribI4,std::array<std::uint64_t,6>{slot,type,
                gl_vertex_word(values[0],type),gl_vertex_word(values[1],type),
                gl_vertex_word(values[2],type),gl_vertex_word(values[3],type)},{},{});
        }else if(attribute.wide){
            execute(GlOperation::VertexAttribL4,std::array<std::uint64_t,5>{slot,
                std::bit_cast<std::uint64_t>(values[0]),std::bit_cast<std::uint64_t>(values[1]),
                std::bit_cast<std::uint64_t>(values[2]),std::bit_cast<std::uint64_t>(values[3])},{},{});
        }else{
            execute(GlOperation::VertexAttrib4f,std::array<std::uint64_t,5>{slot,
                gl_vertex_word(values[0],0x1406),gl_vertex_word(values[1],0x1406),
                gl_vertex_word(values[2],0x1406),gl_vertex_word(values[3],0x1406)},{},{});
        }
    };
    for(unsigned slot=1;slot<vao.attributes.size();++slot)apply(slot);
    apply(0);
}

static std::optional<std::uint64_t> gl_vertex_attribute_state(const GlVertexArray& vao,unsigned index,unsigned pname){
    const auto& attr=vao.attributes[index];
    const auto& binding=vao.bindings[attr.binding];
    switch(pname){
    case 0x8622:return attr.enabled;
    case 0x8623:return attr.size;
    case 0x8624:return attr.legacy_stride;
    case 0x8625:return attr.type;
    case 0x8645:return attr.legacy_pointer;
    case 0x874e:return attr.wide;
    case 0x886a:return attr.normalized;
    case 0x889f:return binding.buffer?binding.buffer->name:0;
    case 0x88fd:return attr.integer;
    case 0x88fe:return binding.divisor;
    case 0x82d4:return attr.binding;
    case 0x82d5:return attr.relative;
    default:return std::nullopt;
    }
}
std::shared_ptr<GraphicsResource> MetalGl::gl_buffer_resource(const std::shared_ptr<GlBuffer>& buffer){
    if(!buffer->resource){
        if(buffer->coherent_owner){
            buffer->resource=graphics_buffer_alias(buffer->coherent_owner,buffer->coherent_pages);
            if(!buffer->resource)throw std::bad_alloc{};
        }else{
            const auto contents=buffer->contents();
            GraphicsResourceDesc descriptor;descriptor.width=static_cast<std::uint32_t>(contents.size());descriptor.bind=3;
            auto resource=graphics_resource(descriptor);graphics_write(GraphicsView{resource},contents,0,0);
            buffer->resource=std::move(resource);++gl_.buffer_uploads;gl_.buffer_upload_bytes+=contents.size();
        }
    }
    return buffer->resource;
}
void MetalGl::gl_buffer_update(const std::shared_ptr<GlBuffer>& buffer,std::span<const std::uint8_t> data,std::uint32_t offset){
    if(data.empty())return;
    ++buffer->content_generation;
    if(!buffer->resource)return;
    if(buffer->coherent_owner){
        // 客體與 Metal 共用這份頁面。API 寫入先等待讀取舊資料的批次，保留命令順序。
        wait_resource(buffer->resource);
        return;
    }
    GraphicsView view{buffer->resource};view.first=offset;view.count=static_cast<std::uint32_t>(data.size());
    // DirectX 的 staging、queue 順序及資源使用追蹤保護 pending／in-flight draw。
    graphics_write(view,data,0,0);++gl_.buffer_uploads;gl_.buffer_upload_bytes+=data.size();
}
void MetalGl::gl_buffer_fill(const std::shared_ptr<GlBuffer>& buffer,std::size_t offset,std::size_t count,
                             const std::array<std::uint8_t,16>& pattern,unsigned width){
    if(!count)return;
    const auto repeat=[&](std::span<std::uint8_t> range){
        if(width==1){std::ranges::fill(range,pattern[0]);return;}
        for(std::size_t at=0;at<range.size();at+=width)std::memcpy(range.data()+at,pattern.data(),width);
    };
    if(buffer->resource){
        if(buffer->coherent_owner)wait_resource(buffer->resource);
        else if(!(offset%4) && !(count%4)){
            auto& resource=metal_resource(buffer->resource);
            const bool uniform=std::all_of(pattern.begin(),pattern.begin()+width,[&](auto value){return value==pattern[0];});
            const auto source=uniform?nil:metal_clear_source(pattern,width,count);
            begin_commands(true,"gl_buffer_clear");
            auto encoder=[commands_ blitCommandEncoder];
            MetalEncoderScope scope{encoder};
            if(uniform)[encoder fillBuffer:resource.buffer range:NSMakeRange(offset,count) value:pattern[0]];
            else{
                const auto chunk=source.length/(4*width)*(4*width);
                for(std::size_t at=0;at<count;at+=chunk)
                    [encoder copyFromBuffer:source sourceOffset:0 toBuffer:resource.buffer destinationOffset:offset+at
                                      size:std::min<std::size_t>(chunk,count-at)];
            }
            graphics_pending_.push_back(buffer->resource);
        }else{
            std::vector<std::uint8_t> staging(count);
            repeat(staging);
            gl_buffer_update(buffer,staging,static_cast<std::uint32_t>(offset));
        }
    }
    repeat(buffer->contents().subspan(offset,count));
    ++buffer->content_generation;
}
std::shared_ptr<GlBuffer> MetalGl::gl_buffer(unsigned target){
    if(target==0x8893)return gl_.vao().elements;
    const auto binding=gl_.buffer_bindings.find(target);
    if(binding==gl_.buffer_bindings.end() || !binding->second)return {};
    const auto buffer=gl_.buffers.find(binding->second);
    return buffer==gl_.buffers.end()?nullptr:buffer->second;
}
std::optional<std::uint64_t> MetalGl::vertex_buffers_execute(GlOperation op,std::span<const std::uint64_t> args,std::span<const std::uint8_t> data,std::span<std::uint8_t> output){
    const auto u=[&](unsigned i){return static_cast<unsigned>(args[i]);};
    const auto n=[&](unsigned i){return std::bit_cast<int>(u(i));};
    const auto selector=args.size()>5?u(5):gl_buffer_bound;
    const auto selected=[&](unsigned reference)->std::shared_ptr<GlBuffer>{
        if(selector==gl_buffer_bound){
            if(!gl_buffer_target(reference)){error(0x500);return {};}
            auto buffer=gl_buffer(reference);
            if(!buffer)error(0x502);
            return buffer;
        }
        const auto found=gl_.buffers.find(reference);
        if(found!=gl_.buffers.end() && found->second->created)return found->second;
        error(op==GlOperation::InvalidateBufferStorage?0x501:0x502);
        return {};
    };
    switch(op){
    case GlOperation::GenVertexArrays:case GlOperation::GenBuffers:{
        if(n(0)<0 || output.size()<static_cast<std::size_t>(u(0))*4){error(0x501);return 0;}
        const auto limit=op==GlOperation::GenBuffers?gl_max_buffer_objects:65536U;
        if(u(0)>limit || (op==GlOperation::GenBuffers?gl_.buffers.size():gl_.vertex_arrays.size())+u(0)>limit)throw std::bad_alloc{};
        for(unsigned i=0;i<u(0);++i){unsigned name;
            if(op==GlOperation::GenBuffers){while(!gl_.next_buffer || gl_.buffers.contains(gl_.next_buffer))++gl_.next_buffer;name=gl_.next_buffer++;auto buffer=std::make_shared<GlBuffer>();buffer->name=name;buffer->created=args.size()>1 && u(1);gl_.buffers.emplace(name,std::move(buffer));}
            else{while(!gl_.next_vertex_array || gl_.vertex_arrays.contains(gl_.next_vertex_array))++gl_.next_vertex_array;name=gl_.next_vertex_array++;gl_.vertex_arrays.emplace(name,GlVertexArray{}).first->second.created=args.size()>1 && u(1);}
            std::memcpy(output.data()+i*4,&name,4);
        }return 1;
    }
    case GlOperation::BindVertexArray:{
        const auto it=gl_.vertex_arrays.find(u(0));if(it==gl_.vertex_arrays.end()){error(0x502);return 0;}
        it->second.created=true;gl_.vertex_array=u(0);return 1;
    }
    case GlOperation::DeleteVertexArrays:
        if(n(0)<0 || data.size()<static_cast<std::size_t>(u(0))*4){error(0x501);return 0;}
        for(unsigned i=0;i<u(0);++i){unsigned name;std::memcpy(&name,data.data()+i*4,4);if(!name)continue;if(gl_.vertex_array==name)gl_.vertex_array=0;gl_.vertex_arrays.erase(name);}return 1;
    case GlOperation::IsVertexArray:{const auto it=gl_.vertex_arrays.find(u(0));return u(0) && it!=gl_.vertex_arrays.end() && it->second.created;}
    case GlOperation::IsBuffer:{const auto it=gl_.buffers.find(u(0));return u(0) && it!=gl_.buffers.end() && it->second->created;}
    case GlOperation::PrepareNamedBuffer:{
        if(!u(0)){error(0x502);return 0;}
        auto found=gl_.buffers.find(u(0));
        if(found==gl_.buffers.end()){
            if(gl_.buffers.size()>=gl_max_buffer_objects)throw std::bad_alloc{};
            auto buffer=std::make_shared<GlBuffer>();
            buffer->name=u(0);
            found=gl_.buffers.emplace(u(0),std::move(buffer)).first;
        }
        found->second->created=true;
        return 1;
    }
    case GlOperation::BindBuffer:{
        if(!gl_buffer_target(u(0))){error(0x500);return 0;}
        std::shared_ptr<GlBuffer> buffer;
        if(u(1)){auto it=gl_.buffers.find(u(1));if(it==gl_.buffers.end()){if(gl_.buffers.size()>=gl_max_buffer_objects)throw std::bad_alloc{};buffer=std::make_shared<GlBuffer>();buffer->name=u(1);gl_.buffers.emplace(u(1),buffer);}else buffer=it->second;buffer->created=true;}
        if(u(0)==0x8893)gl_.vao().elements=buffer;else gl_.buffer_bindings[u(0)]=u(1);return 1;
    }
    case GlOperation::BufferData:case GlOperation::BufferStorage:
    case GlOperation::BufferSubData:case GlOperation::WriteMappedBuffer:case GlOperation::WritePixelBuffer:{
        auto buffer=selected(u(0));
        if(!buffer)return 0;
        if(op==GlOperation::BufferData || op==GlOperation::BufferStorage){
            const bool immutable=op==GlOperation::BufferStorage;
            const auto flags=u(3);
            if(buffer->immutable || (immutable && buffer->mapping)){error(0x502);return 0;}
            if(args[1]>256U*1024U*1024U || (immutable && !args[1]) ||
               (!data.empty() && data.size()!=args[1])){error(0x501);return 0;}
            if(immutable && ((flags&~gl_buffer_storage_flags) ||
                ((flags&gl_map_persistent) && !(flags&(gl_map_read|gl_map_write))) ||
                ((flags&gl_map_coherent) && !(flags&gl_map_persistent)))){error(0x501);return 0;}
            if(!immutable && (flags<0x88e0 || flags>0x88ea || (flags&3)==3)){error(0x500);return 0;}
            const auto size=static_cast<std::size_t>(args[1]);
            std::vector<std::uint8_t> replacement;
            std::shared_ptr<MemoryBacking> backing;
            if(immutable && (flags&gl_map_coherent)){
                const auto mask=static_cast<std::size_t>(getpagesize())-1;
                backing=std::make_shared<MemoryBacking>((size+mask)&~mask);
                if(!data.empty())std::memcpy(backing->data(),data.data(),data.size());
            }else{
                replacement.resize(size);
                if(!data.empty())std::copy(data.begin(),data.end(),replacement.begin());
            }
            buffer->bytes=std::move(replacement);
            buffer->coherent_pages=backing?std::span(backing->data(),backing->size()):std::span<std::uint8_t>{};
            buffer->coherent_owner=std::move(backing);
            buffer->coherent_size=size;
            buffer->immutable=immutable;
            buffer->storage_flags=immutable?flags:0U;
            buffer->usage=immutable?0x88e4:flags;
            buffer->resource.reset();
            buffer->storage_gpu_written=false;
            buffer->storage_mapping_dirty=false;
            ++buffer->content_generation;
            buffer->mapping={};
            buffer->access=0x88ba;
        }else{
            const bool mapped_write=op==GlOperation::WriteMappedBuffer;
            if(mapped_write){
                const auto& mapping=buffer->mapping;
                if(!mapping || !(mapping.flags&gl_map_write) || args[1]<mapping.offset ||
                   args[1]-mapping.offset>mapping.length || args[2]>mapping.length-(args[1]-mapping.offset)){
                    error(0x502);return 0;
                }
            }else if(buffer->mapping.blocks_use() ||
                     (op==GlOperation::BufferSubData && buffer->immutable && !(buffer->storage_flags&gl_dynamic_storage))){
                error(0x502);return 0;
            }
            auto contents=buffer->contents();
            if(args[1]>contents.size() || args[2]>contents.size()-args[1] || data.size()!=args[2]){
                error(0x501);return 0;
            }
            // 失效整個緩衝的映射可更換 GPU 資源，仍由既有 flight 保留舊繪製參照。
            if(mapped_write && (buffer->mapping.flags&gl_map_invalidate_buffer) && !buffer->coherent_owner)
                buffer->resource.reset();
            gl_buffer_update(buffer,data,static_cast<std::uint32_t>(args[1]));
            std::copy(data.begin(),data.end(),contents.begin()+static_cast<std::ptrdiff_t>(args[1]));
        }
        return 1;
    }
    case GlOperation::ClearBufferStorage:{
        auto buffer=selected(u(0));
        if(!buffer)return 0;
        const auto& mapping=buffer->mapping;
        if(mapping.blocks_use() && args[2] && args[1]<mapping.offset+mapping.length && mapping.offset<args[1]+args[2]){
            error(0x502);return 0;
        }
        std::array<std::uint8_t,16> pattern{};
        const auto size=gl_buffer_clear_pattern(u(3),u(4),u(6),u(7),data,pattern);
        if(!size)return 0;
        const auto [element,source]=*size;
        const auto total=buffer->contents().size();
        if(args[1]>total || args[2]>total-args[1] || args[1]%element || args[2]%element){
            error(0x501);return 0;
        }
        if(u(7)){
            if(output.size()<sizeof(source))return 0;
            std::memcpy(output.data(),&source,sizeof(source));
        }else gl_buffer_fill(buffer,static_cast<std::size_t>(args[1]),static_cast<std::size_t>(args[2]),pattern,element);
        return 1;
    }
    case GlOperation::InvalidateBufferStorage:{
        auto buffer=selected(u(0));
        if(!buffer)return 0;
        const auto total=buffer->contents().size();
        if(args[1]>total || args[2]>total-args[1]){error(0x501);return 0;}
        const auto& mapping=buffer->mapping;
        if(mapping.blocks_use() && args[2] && args[1]<mapping.offset+mapping.length && mapping.offset<args[1]+args[2]){
            error(0x502);return 0;
        }
        if(!args[1] && args[2]==total && !buffer->coherent_owner)buffer->resource.reset();
        gl_buffer_fill(buffer,static_cast<std::size_t>(args[1]),static_cast<std::size_t>(args[2]),{},1);
        return 1;
    }
    case GlOperation::GetBufferParameteriv:{
        auto buffer=selected(u(0));if(!buffer)return 0;
        std::uint64_t value=0;
        switch(u(1)){
        case 0x8764:value=buffer->contents().size();break;
        case 0x8765:value=buffer->usage;break;
        case 0x88bb:value=buffer->access;break;
        case 0x88bc:value=buffer->mapping?1U:0U;break;
        case 0x911f:value=buffer->mapping.flags;break;
        case 0x9120:value=buffer->mapping.length;break;
        case 0x9121:value=buffer->mapping.offset;break;
        case 0x821f:value=buffer->immutable;break;
        case 0x8220:value=buffer->storage_flags;break;
        default:error(0x500);return 0;
        }
        if(output.size()!=4 && output.size()!=8){error(0x501);return 0;}
        std::memcpy(output.data(),&value,output.size());
        return 1;
    }
    case GlOperation::GetBufferSubData:{
        auto buffer=selected(u(0));if(!buffer)return 0;
        if(buffer->mapping.blocks_use()){error(0x502);return 0;}
        if(args[1]>buffer->contents().size() || args[2]>buffer->contents().size()-args[1] || output.size()<args[2]){error(0x501);return 0;}
        if(args[2]){
            gl_wait_storage_write(buffer);
            std::memcpy(output.data(),buffer->contents().data()+args[1],static_cast<std::size_t>(args[2]));
        }
        return 1;
    }
    case GlOperation::CopyBufferSubData:{
        auto source=selected(u(0)),destination=selected(u(1));if(!source || !destination)return 0;
        if(source->mapping.blocks_use() || destination->mapping.blocks_use()){error(0x502);return 0;}
        const auto from=args[2],to=args[3],size=args[4];
        if(from>source->contents().size() || size>source->contents().size()-from || to>destination->contents().size() || size>destination->contents().size()-to){error(0x501);return 0;}
        if(source==destination && size && from<to+size && to<from+size){error(0x501);return 0;}
        if(size){
            gl_wait_storage_write(source);
            gl_buffer_update(destination,std::span(source->contents()).subspan(static_cast<std::size_t>(from),static_cast<std::size_t>(size)),static_cast<std::uint32_t>(to));
            std::memcpy(destination->contents().data()+to,source->contents().data()+from,static_cast<std::size_t>(size));
        }
        return 1;
    }
    case GlOperation::DeleteBuffers:
        if(n(0)<0 || data.size()<static_cast<std::size_t>(u(0))*4){error(0x501);return 0;}
        for(unsigned i=0;i<u(0);++i){unsigned name;std::memcpy(&name,data.data()+i*4,4);if(!name)continue;auto it=gl_.buffers.find(name);if(it==gl_.buffers.end())continue;
            for(auto& [target,binding]:gl_.buffer_bindings){(void)target;if(binding==name)binding=0;}
            for(auto& binding:gl_.uniform_bindings)if(binding.buffer==it->second)binding={};
            for(auto& binding:gl_.storage_bindings)if(binding.buffer==it->second)binding={};
            for(auto& binding:gl_.atomic_counter_bindings)if(binding.buffer==it->second)binding={};
            if(!gl_.feedback().active)for(auto& binding:gl_.feedback().buffers)if(binding.buffer==it->second)binding={};
            for(auto& binding:gl_.vao().bindings)if(binding.buffer==it->second)binding.buffer.reset();
            if(gl_.vao().elements==it->second)gl_.vao().elements.reset();
            it->second->mapping={};gl_.buffers.erase(it);
        }return 1;
    case GlOperation::RetireBufferMappings:{
        // 其他 context 仍持有同一名稱空間時，映射也仍然有效。
        if(!gl_.buffers.exclusive())return 0;
        const auto count=static_cast<std::size_t>(std::count_if(gl_.buffers.begin(),gl_.buffers.end(),
            [](const auto& entry){return static_cast<bool>(entry.second->mapping);}));
        if(output.empty())return count;
        if(output.size()<count*sizeof(OpenGlBufferMapping))return 0;
        std::size_t index=0;
        for(auto& [name,buffer]:gl_.buffers){
            (void)name;
            if(!buffer->mapping)continue;
            std::memcpy(output.data()+index*sizeof(OpenGlBufferMapping),&buffer->mapping,sizeof(OpenGlBufferMapping));
            buffer->mapping={};
            ++index;
        }
        return index;
    }
    case GlOperation::BindBufferBase:case GlOperation::BindIndexedBuffers:case GlOperation::GetIndexedBufferState:
        return gl_indexed_buffers(op,args,data,output);
    case GlOperation::VertexArrayControl:return gl_vertex_array_control(args,data);
    case GlOperation::GetVertexArrayState:return gl_vertex_array_state(args,output);
    case GlOperation::EnableVertexAttribArray:case GlOperation::DisableVertexAttribArray:
    case GlOperation::VertexAttribPointer:case GlOperation::VertexAttribIPointer:case GlOperation::VertexAttribDivisor:{
        if(u(0)>=gl_vertex_slots){error(0x501);return 0;}
        auto& vao=gl_.vao();
        auto& attribute=vao.attributes[u(0)];
        if(op==GlOperation::EnableVertexAttribArray || op==GlOperation::DisableVertexAttribArray)
            attribute.enabled=op==GlOperation::EnableVertexAttribArray;
        else if(op==GlOperation::VertexAttribDivisor){
            attribute.binding=u(0);
            vao.bindings[u(0)].divisor=u(1);
        }else{
            const bool integer=op==GlOperation::VertexAttribIPointer;
            const unsigned stride=integer?3U:4U;
            return gl_vertex_pointer(vao,u(0),u(1),u(2),!integer && (u(3)&0xffU)!=0,u(stride),args[stride+1],
                                     integer?gl_vertex_integer:gl_vertex_float,gl_buffer(0x8892),!gl_.vertex_array);
        }
        return 1;
    }
    case GlOperation::DescribeVertexClientBindings:{
        const auto& vao=gl_.vao();
        std::array<OpenGlVertexClientBinding,gl_vertex_slots> descriptions{};
        if(output.size()<sizeof(descriptions))return 0;
        for(const auto& attribute:vao.attributes){
            if(!attribute.enabled)continue;
            const auto& binding=vao.bindings[attribute.binding];
            if(!binding.client)continue;
            auto& info=descriptions[attribute.binding];
            info.address=binding.offset;
            info.extent=std::max(info.extent,attribute.relative+gl_vertex_element_width(attribute));
            info.stride=binding.stride;
            info.divisor=binding.divisor;
        }
        std::memcpy(output.data(),descriptions.data(),sizeof(descriptions));
        return 1;
    }
    case GlOperation::VertexAttribClientData:{
        if(u(0)>=gl_vertex_slots){error(0x501);return 0;}
        auto& binding=gl_.vao().bindings[u(0)];
        if(!binding.client){error(0x502);return 0;}
        if(!binding.client_data)binding.client_data=std::make_shared<GlBuffer>();
        binding.client_data->bytes.assign(data.begin(),data.end());
        binding.client_data->resource.reset();
        return 1;
    }
    case GlOperation::GetVertexAttribiv:case GlOperation::GetVertexAttribfv:case GlOperation::GetVertexAttribdv:
    case GlOperation::GetVertexAttribIiv:case GlOperation::GetVertexAttribIuiv:case GlOperation::GetVertexAttribPointerv:case GlOperation::GetVertexAttribLdv:{
        if(u(0)>=gl_vertex_slots){error(0x501);return 0;}
        const auto& vao=gl_.vao();
        if(op==GlOperation::GetVertexAttribPointerv){
            if(u(1)!=0x8645){error(0x500);return 0;}
            if(output.size()!=4 && output.size()!=8){error(0x501);return 0;}
            std::memcpy(output.data(),&vao.attributes[u(0)].legacy_pointer,output.size());
            return 1;
        }
        if(op==GlOperation::GetVertexAttribLdv && u(1)!=0x8626){error(0x500);return 0;}
        std::array<double,4> values{};
        unsigned count=1;
        if(u(1)==0x8626){
            if(u(0)==0){error(0x502);return 0;}
            const auto& current=gl_.attribute_values[u(0)];
            if(op==GlOperation::GetVertexAttribIiv || op==GlOperation::GetVertexAttribIuiv){
                const auto words=gl_current_vertex_words(current,op==GlOperation::GetVertexAttribIiv?0x1404:0x1405);
                if(output.size()<sizeof(words)){error(0x501);return 0;}
                std::memcpy(output.data(),words.data(),sizeof(words));
                return 1;
            }
            count=4;for(unsigned i=0;i<count;++i)values[i]=current.value(i);
        }else if(const auto value=gl_vertex_attribute_state(vao,u(0),u(1));value && u(1)!=0x8645){
            values[0]=static_cast<double>(*value);
        }else{error(0x500);return 0;}
        const bool wide=op==GlOperation::GetVertexAttribdv || op==GlOperation::GetVertexAttribLdv;
        const auto width=wide?sizeof(double):sizeof(float);
        if(output.size()<count*width){error(0x501);return 0;}
        if(wide){
            std::memcpy(output.data(),values.data(),count*width);
        }else for(unsigned i=0;i<count;++i){
            if(op==GlOperation::GetVertexAttribfv){
                const auto value=static_cast<float>(values[i]);std::memcpy(output.data()+i*width,&value,width);
            }else{
                const auto value=gl_vertex_word(std::round(values[i]),op==GlOperation::GetVertexAttribIuiv?0x1405:0x1404);
                std::memcpy(output.data()+i*width,&value,width);
            }
        }
        return 1;
    }
    default:return std::nullopt;
    }
}
