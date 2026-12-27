// 共用單次繪製的客體資料與 VAO 處理。批次呼叫按原順序提交到同一個 renderer。
if(operation_in({GlOperation::DrawArrays,GlOperation::DrawElements,GlOperation::DrawArraysInstanced,GlOperation::DrawElementsInstanced,
                 GlOperation::GetTransformFeedbackDrawCount})){
    const bool feedback_replay=found->operation==GlOperation::GetTransformFeedbackDrawCount;
    const bool feedback_stream=feedback_replay && symbol.find("Stream")!=std::string_view::npos;
    const bool feedback_instanced=feedback_replay && symbol.ends_with("Instanced");
    const auto operation=feedback_replay?(feedback_instanced?GlOperation::DrawArraysInstanced:GlOperation::DrawArrays):found->operation;
    const bool element_call=operation==GlOperation::DrawElements || operation==GlOperation::DrawElementsInstanced;
    const bool instanced=operation==GlOperation::DrawArraysInstanced || operation==GlOperation::DrawElementsInstanced;
    const bool ranged=symbol.starts_with("glDrawRangeElements");
    const bool multi=symbol.starts_with("glMultiDraw");
    const bool indirect=symbol.find("Indirect")!=std::string_view::npos;
    const bool count_buffer=indirect && symbol.ends_with("Count");
    const bool ext_indirect=indirect && service.symbol.ends_with("EXT");
    const bool has_base_vertex=symbol.find("BaseVertex")!=std::string_view::npos;
    const auto base_instance=symbol.ends_with("BaseInstance")?d(element_call?5+has_base_vertex:4):0U;
    const auto mode=d(0);
    const auto type=element_call?d(indirect?1:ranged?4:2):0U;
    const auto instances=instanced && !indirect?n(feedback_replay?2+feedback_stream:element_call?4:3):1;
    if((mode>9 && mode!=gl_patches) || (element_call && type!=0x1401 && type!=0x1403 && type!=0x1405)){
        error(c,invalid_enum);return finish(0);
    }
    if(instances<0 || (ranged && d(2)<d(1))){
        error(c,invalid_value);return finish(0);
    }
    const std::array<std::uint64_t,1> strict{ext_indirect};
    if(instanced && !c.native->execute(GlOperation::ValidateInstancedDraw,
                                      ext_indirect?std::span<const std::uint64_t>(strict):std::span<const std::uint64_t>{})){
        error(c,invalid_operation);return finish(0);
    }
    const bool patches=mode==gl_patches;
    if(patches && !c.native->programmable()){error(c,invalid_operation);return finish(0);}
    const auto input_state=c.native->programmable()?c.native->execute(GlOperation::GetDrawVertexInput,
        std::array<std::uint64_t,2>{element_call?type:1U,patches}):0;
    const bool programmable=(input_state&gl_draw_generic_vertex_input)!=0;
    const auto conventional_mask=static_cast<unsigned>((input_state>>gl_draw_conventional_input_shift)&gl_draw_conventional_inputs);
    const bool generic_client=programmable && !c.vertex_array &&
        std::any_of(c.generic_arrays.begin(),c.generic_arrays.end(),[](const auto& a){return a.client;});
    const auto element_buffer=element_call?c.native->bound_buffer(0x8893):nullptr;
    const auto restart=input_state&((UINT64_C(1)<<gl_draw_conventional_input_shift)-1);
    const auto draw=[&](std::int32_t first,std::int32_t count,std::uint64_t pointer,std::int32_t base_vertex,
                        std::int32_t draw_instances,std::uint32_t draw_base_instance,std::uint32_t draw_id,
                        std::uint64_t indirect_offset=0){
        if(first<0 || count<0 || draw_instances<0){error(c,invalid_value);return;}
        if(!count || !draw_instances)return;
        const auto vertex_start=static_cast<std::uint32_t>(first);
        const auto vertex_count=static_cast<std::uint32_t>(count);
        const auto instance_count=static_cast<std::uint32_t>(draw_instances);
        const bool array_restart=!element_call && restart>vertex_start && restart<=std::uint64_t{vertex_start}+vertex_count;
        const bool indexed=element_call || array_restart;
        const auto accepted_type=array_restart?0x1405U:type;
        const auto index_width=type_size(accepted_type);
        const auto index_length=std::uint64_t{vertex_count}*index_width;
        const auto draw_operation=array_restart?(instanced?GlOperation::DrawElementsInstanced:GlOperation::DrawElements):operation;
        std::array<std::uint64_t,11> args{mode,vertex_start,vertex_count,instance_count,0,0,draw_base_instance,0,0,draw_id,indirect_offset};
        std::span<const std::uint8_t> index_data;
        auto& input=c.input_scratch;
        if(indexed){
            args={mode,vertex_count,accepted_type,pointer,instance_count,static_cast<std::uint32_t>(base_vertex),
                  draw_base_instance,restart,array_restart,draw_id,array_restart?0:indirect_offset};
            if(array_restart){
                if(index_length>transfer_limit){error(c,out_of_memory);return;}
                input.resize(static_cast<std::size_t>(index_length));
                for(std::uint32_t i=0;i<vertex_count;++i){
                    const auto raw=vertex_start+i;
                    std::memcpy(input.data()+std::size_t{i}*4,&raw,sizeof(raw));
                }
                index_data=input;
            }else if(element_buffer){
                const auto& bytes=element_buffer->contents();
                if(element_buffer->mapping.blocks_use() || pointer>bytes.size() || index_length>bytes.size()-pointer){error(c,invalid_operation);return;}
                index_data=std::span(bytes).subspan(static_cast<std::size_t>(pointer),static_cast<std::size_t>(index_length));
            }else{
                if(index_length>transfer_limit){error(c,out_of_memory);return;}
                read_reusable(memory,pointer,index_length,input);
                index_data=input;
            }
        }
        const auto restart_at=[&](std::size_t i){return restart && gl_is_restart(gl_index_at(index_data,i*index_width,index_width),restart);};

        if(programmable){
            // 未綁 VBO 的 generic 陣列需把客體資料交給 Metal。使用實際索引上限及 instance divisor。
            if(generic_client){
                std::uint64_t last=std::uint64_t{vertex_start}+vertex_count-1;
                bool has_restart=false;
                if(indexed){
                    const auto range=gl_index_range(index_data,index_width,base_vertex,restart);
                    if(!range){error(c,invalid_operation);return;}
                    if(!range->has_vertices)return;
                    last=range->adjusted.maximum;
                    has_restart=range->has_restart;
                }
                std::array<OpenGlVertexClientBinding,gl_vertex_slots> bindings{};
                if(!c.native->execute(GlOperation::DescribeVertexClientBindings,{},{},
                    {reinterpret_cast<std::uint8_t*>(bindings.data()),sizeof(bindings)}))return;
                for(unsigned i=0;i<bindings.size();++i){
                    const auto& binding=bindings[i];
                    if(!binding.extent)continue;
                    const auto last_element=binding.divisor?std::uint64_t{draw_base_instance}+(instance_count-1)/binding.divisor:last;
                    if(last_element && binding.stride>(transfer_limit-binding.extent)/last_element){
                        error(c,out_of_memory);return;
                    }
                    const auto length=last_element*binding.stride+binding.extent;
                    auto& bytes=c.array_scratch;
                    bytes.resize(static_cast<std::size_t>(length));
                    try{
                        if(has_restart && !binding.divisor){
                            std::fill(bytes.begin(),bytes.end(),0);
                            for(std::size_t j=0;j<vertex_count;++j){
                                if(restart_at(j))continue;
                                const auto index=gl_index_at(index_data,j*index_width,index_width)+static_cast<std::uint32_t>(base_vertex);
                                const auto offset=std::uint64_t{index}*binding.stride;
                                if(binding.address>UINT64_MAX-offset){error(c,invalid_value);return;}
                                memory.read(GuestAddress{binding.address+offset},std::span(bytes).subspan(static_cast<std::size_t>(offset),binding.extent));
                            }
                        }else memory.read(GuestAddress{binding.address},bytes);
                    }catch(const MemoryFault&){error(c,invalid_value);return;}
                    c.native->execute(GlOperation::VertexAttribClientData,std::array<std::uint64_t,1>{i},bytes);
                }
            }
            if(!conventional_mask){
                // 綁定 EBO 時保留位移，讓 Metal 直接使用原生索引緩衝區。
                c.native->execute(draw_operation,args,element_buffer?std::span<const std::uint8_t>{}:index_data);
                ++c.draws;
                return;
            }
        }

        for(unsigned i=0;i<c.client.arrays.size();++i){
            const auto& a=c.client.arrays[i];
            if((!programmable || (conventional_mask&(1U<<i))) && a.enabled && a.buffer && a.buffer->mapping.blocks_use()){
                error(c,invalid_operation);return;
            }
        }
        std::uint32_t minimum=vertex_start,maximum=vertex_start+vertex_count-1;
        auto& indices=c.index_scratch;
        bool has_restart=false,has_vertex=false;
        if(indexed){
            minimum=UINT32_MAX;maximum=0;
            indices.resize(vertex_count);
            for(std::size_t i=0;i<indices.size();++i){
                const auto raw=gl_index_at(index_data,i*index_width,index_width);
                if(gl_is_restart(raw,restart)){has_restart=true;continue;}
                // ARB_draw_elements_base_vertex：先擴成 32 位元再相加，溢位時回繞，與 gl_index_range 相同。
                const auto sum=std::int64_t{raw}+base_vertex;
                if(sum<0){error(c,invalid_operation);return;}
                const auto value=static_cast<std::uint32_t>(sum);
                indices[i]=value;
                minimum=std::min(minimum,value);maximum=std::max(maximum,value);
                has_vertex=true;
            }
            if(!has_vertex)return;
        }
        if(!programmable && (c.client.arrays[4].enabled || c.client.arrays[5].enabled)){
            // 邊旗標與色彩索引仍沿用逐元素路徑，每個實例各自組合圖元。
            for(unsigned instance=0;instance<instance_count;++instance){
                c.native->execute(GlOperation::Begin,std::array<std::uint64_t,1>{mode});
                try{
                    if(indexed){for(std::size_t i=0;i<indices.size();++i){
                        if(has_restart && restart_at(i))c.native->execute(GlOperation::PrimitiveRestart);
                        else array_element(indices[i]);
                    }}
                    else for(std::uint64_t i=minimum;i<=maximum;++i)array_element(static_cast<std::uint32_t>(i));
                }catch(...){
                    c.native->execute(GlOperation::End);
                    throw;
                }
                c.native->execute(GlOperation::End);
            }
            ++c.draws;
            return;
        }
        // 同一個著色器可同時讀取傳統與泛用陣列，兩者必須保留相同的索引原點。
        const auto origin=programmable?0U:minimum;
        const auto extent=std::uint64_t{maximum}-origin+1;
        if(extent>transfer_limit/32){error(c,out_of_memory);return;}
        for(unsigned i:gl_fixed_draw_arrays){
            if(programmable && !(conventional_mask&(1U<<i)))continue;
            const auto& a=c.client.arrays[i];
            const auto extra=i>=gl_extra_texture_array?1U<<gl_array_texture_unit(i):0U;
            if(!a.enabled){
                if((!extra || (c.uploaded_texture_arrays&extra)) &&
                   !upload(i,static_cast<std::int32_t>(gl_fixed_array_components(i,a.size)),a.type,{},false))return;
                c.uploaded_texture_arrays&=~extra;
                continue;
            }
            const auto element=gl_fixed_array_element_bytes(a);
            const auto stride=a.stride?static_cast<std::uint32_t>(a.stride):element;
            const auto length=(extent-1)*stride+element;
            if(length>transfer_limit){error(c,out_of_memory);return;}
            auto& bytes=c.array_scratch;
            bytes.resize(static_cast<std::size_t>(length));
            if(has_restart || origin!=minimum){
                std::fill(bytes.begin(),bytes.end(),0);
                for(std::uint32_t j=0;j<vertex_count;++j){
                    if(indexed && restart_at(j))continue;
                    const auto vertex=indexed?indices[j]:vertex_start+j;
                    const auto offset=std::uint64_t{vertex-origin}*stride;
                    if(!array_read(a,std::uint64_t{vertex}*stride,std::span(bytes).subspan(static_cast<std::size_t>(offset),element)))return;
                }
            }else if(!array_read(a,std::uint64_t{origin}*stride,bytes))return;
            if(gl_vertex_2101010(a.type) || a.size==gl_bgra_array_size){
                // 將緊湊格式解成後端共用的 float 版面；索引重複引用的元素只轉換一次。
                const auto components=gl_fixed_array_components(i,a.size);
                const auto width=components*sizeof(float);
                auto& unpacked=c.packed_scratch;
                unpacked.resize(static_cast<std::size_t>(extent)*width);
                const auto source=std::span(bytes);
                for(std::size_t j=0;j<extent;++j){
                    const auto decoded=gl_fixed_array_values(i,a,source.subspan(j*stride,element));
                    std::array<float,4> floats{};
                    for(unsigned k=0;k<components;++k)floats[k]=static_cast<float>(decoded[k]);
                    std::memcpy(unpacked.data()+j*width,floats.data(),width);
                }
                if(!upload(i,static_cast<std::int32_t>(components),0x1406,unpacked,true))return;
            }else if(stride==element){
                if(!upload(i,a.size,a.type,bytes,true))return;
            }else{
                auto& packed=c.packed_scratch;
                packed.resize(static_cast<std::size_t>(extent*element));
                for(std::size_t j=0;j<extent;++j)std::memcpy(packed.data()+j*element,bytes.data()+j*stride,element);
                if(!upload(i,a.size,a.type,packed,true))return;
            }
            c.uploaded_texture_arrays|=extra;
        }
        if(programmable){
            c.native->execute(draw_operation,args,element_buffer?std::span<const std::uint8_t>{}:index_data);
            ++c.draws;
            return;
        }
        if(indexed){
            for(std::size_t i=0;i<indices.size();++i)indices[i]=has_restart && restart_at(i)?UINT32_MAX:indices[i]-minimum;
            args[2]=0x1405;
            args[5]=0; // 固定管線已搬移頂點資料及索引。
            args[7]=has_restart?UINT64_C(0x100000000):0;
            index_data=std::span(reinterpret_cast<const std::uint8_t*>(indices.data()),indices.size()*sizeof(indices[0]));
        }else args[1]=0;
        c.native->execute(draw_operation,args,index_data);
        ++c.draws;
    };
    try{
        if(feedback_replay){
            if(c.beginning || !c.native->programmable()){error(c,invalid_operation);return finish(0);}
            if(c.native->execute(GlOperation::ConditionalRenderDiscarded))return finish(0);
            const std::array<std::uint64_t,2> args{d(1),feedback_stream?d(2):0};
            const auto result=c.native->execute(GlOperation::GetTransformFeedbackDrawCount,args);
            if(result)draw(0,static_cast<std::int32_t>(result-1),0,0,instances,0,0);
        }else if(indirect){
            const unsigned command=element_call?2U:1U;
            const auto address=arg(command);
            const auto stride_param=multi?n(command+(count_buffer?3U:2U)):0;
            const auto limit=multi?n(command+(count_buffer?2U:1U)):1;
            if((address&3U) || stride_param<0 || (stride_param&3) || limit<0 || (!count_buffer && !limit)){
                error(c,invalid_value);return finish(0);
            }
            const auto buffer=c.native->bound_buffer(gl_draw_indirect_buffer);
            if((buffer && buffer->mapping.blocks_use()) || (!buffer && (count_buffer || ext_indirect)) ||
               (element_call && (!element_buffer || element_buffer->mapping.blocks_use()))){
                error(c,invalid_operation);return finish(0);
            }
            auto draws=static_cast<std::uint32_t>(limit);
            if(count_buffer){
                const auto count_offset=arg(command+1);
                if(count_offset&3U){error(c,invalid_value);return finish(0);}
                const auto parameters=c.native->bound_buffer(gl_parameter_buffer);
                if(!parameters || parameters->mapping.blocks_use()){error(c,invalid_operation);return finish(0);}
                const auto bytes=parameters->contents();
                if(count_offset>bytes.size() || sizeof(draws)>bytes.size()-count_offset){error(c,invalid_operation);return finish(0);}
                std::int32_t value;
                std::memcpy(&value,bytes.data()+count_offset,sizeof(value));
                draws=static_cast<std::uint32_t>(std::clamp(value,0,limit));
            }
            if(!draws)return finish(0);
            const unsigned command_size=element_call?20U:16U;
            const auto stride=stride_param?static_cast<unsigned>(stride_param):command_size;
            const auto extent=std::uint64_t{draws-1}*stride+command_size;
            const auto bytes=buffer?buffer->contents():std::span<std::uint8_t>{};
            if((buffer && (address>bytes.size() || extent>bytes.size()-address)) ||
               (!buffer && (address>UINT64_MAX-extent || extent>transfer_limit))){
                error(c,buffer?invalid_operation:invalid_value);return finish(0);
            }
            for(std::uint32_t id=0;id<draws;++id){
                const auto offset=address+std::uint64_t{id}*stride;
                std::array<std::uint32_t,5> words{};
                if(buffer)std::memcpy(words.data(),bytes.data()+offset,command_size);
                else memory.read(GuestAddress{offset},{reinterpret_cast<std::uint8_t*>(words.data()),command_size});
                const auto count=std::bit_cast<std::int32_t>(words[0]);
                const auto draw_instances=std::bit_cast<std::int32_t>(words[1]);
                const auto native_offset=buffer?offset+1:0;
                if(element_call){
                    const auto index=std::uint64_t{words[2]}*type_size(type);
                    draw(0,count,index,std::bit_cast<std::int32_t>(words[3]),draw_instances,words[4],id,native_offset);
                }else draw(std::bit_cast<std::int32_t>(words[2]),count,0,0,draw_instances,words[3],id,native_offset);
            }
        }else if(multi){
            const auto draws=n(element_call?4:3);
            if(draws<0){error(c,invalid_value);return finish(0);}
            const auto pointer_width=memory.execution_mode()==ExecutionMode::X86?4U:8U;
            if(static_cast<std::uint64_t>(draws)*(element_call?pointer_width:4U)>transfer_limit){
                error(c,out_of_memory);return finish(0);
            }
            const auto counts=read_bytes(memory,arg(element_call?1:2),static_cast<std::uint64_t>(draws)*4);
            const auto list=arg(element_call?3:1);
            const auto width=element_call?pointer_width:4U;
            const auto bases=has_base_vertex?arg(5):0;
            for(std::size_t i=0;i<static_cast<unsigned>(draws);++i){
                std::int32_t count;
                std::memcpy(&count,counts.data()+i*4,sizeof(count));
                if(count<=0)continue;
                // 長度為零或負值的項目不讀起點或索引指標。EBO 位移 0 則是有效的繪製項目。
                const auto offset=i*width;
                if(list>UINT64_MAX-offset)throw HostCallFault("OpenGL 批次繪圖陣列位址溢位");
                const auto element=memory.load(GuestAddress{list+offset},static_cast<std::uint8_t>(width*8));
                if(element_call){
                    std::int32_t base=0;
                    if(has_base_vertex){
                        if(bases>UINT64_MAX-i*4)throw HostCallFault("OpenGL 頂點基址陣列位址溢位");
                        base=std::bit_cast<std::int32_t>(static_cast<std::uint32_t>(memory.load(GuestAddress{bases+i*4},32)));
                    }
                    draw(0,count,element,base,instances,base_instance,static_cast<std::uint32_t>(i));
                }else draw(std::bit_cast<std::int32_t>(static_cast<std::uint32_t>(element)),count,0,0,instances,base_instance,static_cast<std::uint32_t>(i));
            }
        }else if(element_call){
            const auto base=has_base_vertex?n(ranged?6:instanced?5:4):0;
            draw(0,n(ranged?3:1),arg(ranged?5:3),base,instances,base_instance,0);
        }else draw(n(1),n(2),0,0,instances,base_instance,0);
    }catch(const MemoryFault&){
        if(!indirect)throw;
        error(c,invalid_value);
    }catch(const std::bad_alloc&){error(c,out_of_memory);}
    return finish(0);
}
