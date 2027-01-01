        if(!graphics_handled && symbol.starts_with("Fx")){
            graphics_handled=true;auto id=object(arg(0)).identity,owner=fx_owner(id);require(bool(owner->effect_fields->effect));auto& program=*owner->effect_fields->effect;
            const auto fx_technique=[&](unsigned index){auto value=fx_handle(owner,Kind::EffectTechnique10,"technique:"+std::to_string(index));value->effect_fields->effect_technique=index;value->effect_fields->effect_valid=index<program.techniques.size();return value;};
            const auto fx_pass=[&](unsigned technique,unsigned pass){auto value=fx_handle(owner,Kind::EffectPass10,"pass:"+std::to_string(technique)+":"+std::to_string(pass));value->effect_fields->effect_technique=technique;value->effect_fields->effect_pass=pass;value->effect_fields->effect_valid=technique<program.techniques.size() && pass<program.techniques[technique].passes.size();return value;};
            if(symbol=="FxPoolAsEffect")result=owner->root; // 借用介面，與 pool 共用引用計數。
            else if(symbol.ends_with("IsValid"))result=id->effect_fields->effect_valid;
            else if(symbol=="FxIsPool")result=owner->effect_fields->effect_is_pool;
            else if(symbol=="FxIsOptimized")result=owner->effect_fields->effect_optimized;
            else if(symbol=="FxGetDevice"){output(1);hold(owner->device);write_pointer(arg(1),owner->device);}
            else if(symbol=="FxGetDesc"){
                require(arg(1)!=0);
                const auto pool=fx_pool(owner);
                std::vector<std::uint8_t> bytes(24);
                put_word(bytes,0,bool(pool));
                put_word(bytes,4,static_cast<std::uint32_t>(program.buffers.size()));
                put_word(bytes,12,static_cast<std::uint32_t>(program.variables.size()));
                put_word(bytes,20,static_cast<std::uint32_t>(program.techniques.size()));
                if(pool){
                    put_word(bytes,8,static_cast<std::uint32_t>(pool->effect_fields->effect->buffers.size()));
                    put_word(bytes,16,static_cast<std::uint32_t>(pool->effect_fields->effect->variables.size()));
                }
                memory.write(GuestAddress{arg(1)},bytes);
            }
            else if(symbol.starts_with("FxGetVariableBy")){
                const auto location=symbol.ends_with("Index")?fx_index(owner,u32(1),false):
                    fx_named(owner,arg(1)?read_ansi(memory,arg(1)):std::string{},false,symbol.ends_with("Semantic"));
                result=fx_variable(location?location.scope:owner,location.index)->root;
            }else if(symbol.starts_with("FxGetConstantBufferBy")){
                const auto location=symbol.ends_with("Index")?fx_index(owner,u32(1),true):
                    fx_named(owner,arg(1)?read_ansi(memory,arg(1)):std::string{},true);
                result=fx_buffer(location?location.scope:owner,location.index)->root;
            }else if(symbol.starts_with("FxGetTechniqueBy")){
                unsigned index=u32(1);if(symbol.ends_with("Name")){index=UINT32_MAX;const auto name=read_ansi(memory,arg(1));for(unsigned i=0;i<program.techniques.size();++i)if(program.techniques[i].name==name){index=i;break;}}result=fx_technique(index)->root;
            }else if(symbol.starts_with("FxTechniqueGetPassBy")){
                unsigned index=u32(1);if(symbol.ends_with("Name")){index=UINT32_MAX;if(id->effect_fields->effect_valid){const auto name=read_ansi(memory,arg(1));const auto& passes=program.techniques[id->effect_fields->effect_technique].passes;for(unsigned i=0;i<passes.size();++i)if(passes[i].name==name){index=i;break;}}}result=fx_pass(id->effect_fields->effect_technique,index)->root;
            }else if(symbol=="FxTechniqueGetDesc"){
                require(id->effect_fields->effect_valid);const auto& technique=program.techniques[id->effect_fields->effect_technique];std::vector<std::uint8_t> bytes(pointer_size+8);const auto name=fx_string(owner,technique.name);std::memcpy(bytes.data(),&name,pointer_size);put_word(bytes,pointer_size,static_cast<std::uint32_t>(technique.passes.size()));put_word(bytes,pointer_size+4,static_cast<std::uint32_t>(technique.annotations.size()));memory.write(GuestAddress{arg(1)},bytes);
            }else if(symbol=="FxPassApply" || symbol=="FxPassGetDesc"){
                require(id->effect_fields->effect_valid);const auto& pass=program.techniques[id->effect_fields->effect_technique].passes[id->effect_fields->effect_pass];auto context=object(object(owner->device).identity->immediate_context).identity;
                if(symbol=="FxPassGetDesc"){
                    std::uint64_t shader=0;std::uint32_t stencil=0,mask=UINT32_MAX;std::array<std::uint32_t,4> factor{0x3f800000,0x3f800000,0x3f800000,0x3f800000};
                    for(const auto& assignment:pass.assignments){if(assignment.state==6)shader=fx_object(owner,assignment,0);else if(assignment.state>=9 && assignment.state<=11){const auto values=fx_numeric(owner,assignment);require(!values.empty());if(assignment.state==9)stencil=fx_integer(values[0]);else if(assignment.state==11)mask=fx_integer(values[0]);else {require(values.size()==4);for(unsigned i=0;i<4;++i)factor[i]=fx_float(values[i]);}}}
                    std::uint64_t signature=0,length=0;if(shader){const auto& bytes=object(shader).identity->desc;length=bytes.size();const auto key="signature:"+std::to_string(shader);if(owner->effect_fields->effect_handles.contains(key))signature=owner->effect_fields->effect_handles.at(key);else{signature=allocate_heap(memory,bytes.size());if(!signature)throw std::bad_alloc{};owner->allocations.push_back(signature);memory.write(GuestAddress{signature},bytes);owner->effect_fields->effect_handles[key]=signature;}}
                    std::vector<std::uint8_t> bytes(x86_?40:56);const auto name=fx_string(owner,pass.name);std::memcpy(bytes.data(),&name,pointer_size);put_word(bytes,pointer_size,static_cast<std::uint32_t>(pass.annotations.size()));const auto offset=x86_?8U:16U;std::memcpy(bytes.data()+offset,&signature,pointer_size);std::memcpy(bytes.data()+offset+pointer_size,&length,pointer_size);put_word(bytes,offset+pointer_size*2,stencil);put_word(bytes,offset+pointer_size*2+4,mask);for(unsigned i=0;i<4;++i)put_word(bytes,offset+pointer_size*2+8+i*4,factor[i]);memory.write(GuestAddress{arg(1)},bytes);
                }else {
                    require(u32(1)==0);std::array<bool,3> changed{};
                    for(const auto& assignment:pass.assignments){const auto state_id=assignment.state;
                        if(state_id==0 || state_id==1 || state_id==2){const auto pointer=fx_object(owner,assignment,0);bind_one(context,state_id==0?"Raster":state_id==1?"DepthState":"Blend",pointer);}
                        else if(state_id>=6 && state_id<=8){const auto stage=state_id==6?0U:state_id==7?1U:2U;bind_one(context,stage_names[stage]+"Shader",fx_object(owner,assignment,stage));changed[stage]=true;}
                        else if(state_id>=9 && state_id<=11){const auto values=fx_numeric(owner,assignment);require(!values.empty());if(state_id==9)context->stencil_reference=fx_integer(values[0]);else if(state_id==11)context->sample_mask=fx_integer(values[0]);else{require(values.size()==4);for(unsigned i=0;i<4;++i)context->blend_factor[i]=std::bit_cast<float>(fx_float(values[i]));}}
                        else if(state_id==5){const auto pointer=fx_object(owner,assignment,0);if(pointer)context->native->graphics_mips(view_of(pointer));}
                        else if(state_id==3 || state_id==4){const auto pointer=fx_object(owner,assignment,0);const std::array values{pointer};remove_conflicts(context,values,state_id==3?"Targets":"Depth");bind(context,state_id==3?"Targets":"Depth",state_id==3?assignment.index:0,values,state_id==3?8:1);}
                        else throw std::invalid_argument("FX4 pass state 無效");
                    }
                    for(unsigned stage=0;stage<3;++stage)if(changed[stage])if(const auto shader=binding(context,stage_names[stage]+"Shader")){
                        const auto shader_id=object(shader).identity;
                        const auto shader_scope=fx_owner(shader_id);
                        const auto reflected=shader_id->reflection_fields->reflection;require(bool(reflected));
                        for(const auto& slot:reflected->bindings){
                            if(slot.type==0 || slot.type==1){
                                const auto location=fx_named(shader_scope,slot.name,true);
                                require(location && slot.count==1);
                                const auto suffix=std::to_string(location.index);
                                const auto buffer=location.scope->bindings.at("EffectBuffer:"+suffix).at(0);
                                if(buffer && !location.scope->effect_fields->effect_handles.contains("external-buffer:"+suffix))
                                    context->native->graphics_write(GraphicsView{object(buffer).identity->resource},
                                        location.scope->effect_fields->effect->buffers[location.index].bytes,0,0);
                                const auto pointer=slot.type==0?buffer:location.scope->bindings.at("EffectBufferView:"+suffix).at(0);
                                const std::array values{pointer};
                                bind(context,stage_names[stage]+(slot.type==0?"ConstantBuffers":"ShaderResources"),slot.slot,values,slot.type==0?14:128);
                            }else if(slot.type==2 || slot.type==3){
                                const auto variable=fx_named(shader_scope,slot.name,false);
                                require(bool(variable));
                                const auto& v=variable.scope->effect_fields->effect->variables[variable.index];
                                require(slot.count<=v.type->count());
                                std::vector<std::uint64_t> values(slot.count);
                                for(unsigned i=0;i<slot.count;++i){
                                    if(slot.type==3)values[i]=fx_state(variable.scope,variable.index,i);
                                    else if(v.type->detail==21){
                                        // 舊式 sampler_state.Texture 的關聯隨每次 Apply 解析，保留變數更新。
                                        require(i<v.objects.size());const auto& assignments=v.objects[i].assignments;
                                        const auto texture=std::find_if(assignments.rbegin(),assignments.rend(),[](const auto& a){return a.state==55;});
                                        if(texture!=assignments.rend())values[i]=fx_object(variable.scope,*texture,stage);
                                    }else values[i]=variable.scope->bindings.at("EffectObject:"+std::to_string(variable.index)).at(i);
                                    if(slot.type==2 && outputs_conflict(context,values[i]))values[i]=0;
                                }
                                bind(context,stage_names[stage]+(slot.type==3?"Samplers":"ShaderResources"),slot.slot,values,slot.type==3?16:128);
                            }else throw std::invalid_argument("FX4 shader resource 類別未支援");
                        }
                    }
                }
            }else if(symbol=="FxPassGetVertexShaderDesc" || symbol=="FxPassGetGeometryShaderDesc" || symbol=="FxPassGetPixelShaderDesc"){
                require(id->effect_fields->effect_valid && arg(1));const unsigned state_id=symbol=="FxPassGetVertexShaderDesc"?6:symbol=="FxPassGetPixelShaderDesc"?7:8;
                const auto& pass=program.techniques.at(id->effect_fields->effect_technique).passes.at(id->effect_fields->effect_pass);const auto found=std::find_if(pass.assignments.rbegin(),pass.assignments.rend(),[&](const auto& a){return a.state==state_id;});
                auto value=fx_handle(owner,Kind::EffectShader10,"pass-shader:"+std::to_string(id->root)+":"+std::to_string(state_id));value->effect_fields->effect_valid=found!=pass.assignments.rend();unsigned index=0;
                if(value->effect_fields->effect_valid){const auto& a=*found;if(a.kind==1 || a.kind==7){value->effect_fields->effect_anonymous=true;value->effect_fields->effect_type=std::make_shared<fx10::Type>();value->effect_fields->effect_type->kind=2;value->effect_fields->effect_type->detail=state_id==6?6:state_id==7?5:7;value->effect_fields->effect_type->name=state_id==6?"VertexShader":state_id==7?"PixelShader":"GeometryShader";value->effect_fields->effect_inline_shader=fx_object(owner,a,state_id==6?0:state_id==7?1:2);}
                    else {
                        std::string name;
                        if(a.kind==2)name=program.string(a.offset);
                        else if(a.kind==3 || a.kind==4){
                            name=program.string(program.get(a.offset));
                            index=program.get(a.offset+4);
                            if(a.kind==4)index=fx_subscript(owner,program.string(index));
                        }else throw std::invalid_argument("FX4 pass shader expression 尚未解碼");
                        const auto variable=fx_named(owner,name,false);
                        require(variable && index<variable.scope->effect_fields->effect->variables[variable.index].type->count());
                        value=fx_variable(variable.scope,variable.index);
                    }
                }
                memory.fill(GuestAddress{arg(1)},0,pointer_size*2);write_pointer(arg(1),interface(value,Kind::EffectShader10));memory.store(GuestAddress{arg(1)+pointer_size},32,index);
            }else if(symbol.find("GetAnnotationBy")!=symbol.npos){
                const std::vector<fx10::Annotation>* annotations=nullptr;
                if(id->effect_fields->effect_valid && !id->effect_fields->effect_annotation){if(symbol.starts_with("FxTechnique"))annotations=&program.techniques.at(id->effect_fields->effect_technique).annotations;else if(symbol.starts_with("FxPass"))annotations=&program.techniques.at(id->effect_fields->effect_technique).passes.at(id->effect_fields->effect_pass).annotations;else if(id->effect_fields->effect_variable<program.variables.size())annotations=&program.variables[id->effect_fields->effect_variable].annotations;else if(id->effect_fields->effect_buffer<program.buffers.size())annotations=&program.buffers[id->effect_fields->effect_buffer].annotations;}
                unsigned index=u32(1);if(symbol.ends_with("Name")){index=UINT32_MAX;const auto name=read_ansi(memory,arg(1));if(annotations)for(unsigned i=0;i<annotations->size();++i)if((*annotations)[i].name==name){index=i;break;}}
                auto value=fx_handle(owner,Kind::EffectVariable10,"annotation:"+std::to_string(id->root)+":"+std::to_string(index));value->effect_fields->effect_valid=annotations && index<annotations->size();
                if(value->effect_fields->effect_valid){value->effect_fields->effect_annotation=&(*annotations)[index];value->effect_fields->effect_type=value->effect_fields->effect_annotation->type;if(value->effect_fields->effect_type->kind!=2 && value->effect_fields->effect_annotation_data.empty()){value->effect_fields->effect_annotation_data.resize(value->effect_fields->effect_type->size);require(value->effect_fields->effect_annotation->values.size()==1);auto offset=value->effect_fields->effect_annotation->values[0];program.unpack(*value->effect_fields->effect_type,offset,value->effect_fields->effect_annotation_data,0);}}
                result=value->root;
            }else if(symbol=="FxPassComputeStateBlockMask" || symbol=="FxTechniqueComputeStateBlockMask"){
                require(id->effect_fields->effect_valid && arg(1));std::vector<std::uint8_t> mask(76);
                const auto mark=[&](unsigned offset,unsigned slot,unsigned limit){require(slot<limit);mask.at(offset+slot/8)|=static_cast<std::uint8_t>(1U<<(slot%8));};
                const auto pass_mask=[&](const fx10::Pass& pass){for(const auto& assignment:pass.assignments){const auto state_id=assignment.state;
                    if(state_id==0)mask[73]=1;else if(state_id==1 || state_id==9)mask[69]=1;else if(state_id==2 || state_id==10 || state_id==11)mask[70]=1;else if(state_id==3 || state_id==4)mask[68]=1;
                    else if(state_id>=6 && state_id<=8){const auto stage=state_id==6?0U:state_id==7?1U:2U;const unsigned offset=stage==0?0:stage==1?42:21;mask[offset]=1;const auto shader=fx_object(owner,assignment,stage);if(shader)for(const auto& slot:object(shader).identity->reflection_fields->reflection->bindings){const unsigned relative=slot.type==0?19:slot.type==3?1:3,limit=slot.type==0?14:slot.type==3?16:128;for(unsigned i=0;i<slot.count;++i)mark(offset+relative,slot.slot+i,limit);}}
                }};
                if(symbol.starts_with("FxPass"))pass_mask(program.techniques.at(id->effect_fields->effect_technique).passes.at(id->effect_fields->effect_pass));else for(const auto& pass:program.techniques.at(id->effect_fields->effect_technique).passes)pass_mask(pass);
                memory.write(GuestAddress{arg(1)},mask);
            }else if(symbol=="FxTypeGetDesc"){
                require(id->effect_fields->effect_valid && id->effect_fields->effect_type && arg(1));const auto& t=*id->effect_fields->effect_type;
                unsigned classification=5,base=0;
                if(t.kind==1){classification=(t.detail&7)==3?((t.detail&0x4000)?3:2):(t.detail&7)-1;const std::array<unsigned,5> types{0,3,2,19,1};require(t.scalar()<types.size());base=types[t.scalar()];}
                else if(t.kind==2){classification=4;const std::array<unsigned,24> types{0,4,24,23,22,15,16,21,21,5,6,28,7,29,32,33,8,9,26,30,31,10,25,34};require(t.detail<types.size());base=types[t.detail];}
                const std::array<unsigned,9> values{classification,base,t.elements,static_cast<unsigned>(t.members.size()),t.kind==1?t.rows():0,t.kind==1?t.columns():0,t.packed,t.size,t.stride};
                memory.fill(GuestAddress{arg(1)},0,x86_?40:48);write_pointer(arg(1),fx_string(owner,t.name));for(unsigned i=0;i<values.size();++i)memory.store(GuestAddress{arg(1)+pointer_size+i*4},32,values[i]);
            }else if(symbol.starts_with("FxTypeGetMember")){
                unsigned index=u32(1);if(symbol.ends_with("ByName") || symbol.ends_with("BySemantic")){index=UINT32_MAX;const auto name=read_ansi(memory,arg(1));if(id->effect_fields->effect_valid && id->effect_fields->effect_type)for(unsigned i=0;i<id->effect_fields->effect_type->members.size();++i){const auto& m=id->effect_fields->effect_type->members[i];if((symbol.ends_with("Semantic")?m.semantic:m.name)==name){index=i;break;}}}
                const bool valid=id->effect_fields->effect_valid && id->effect_fields->effect_type && index<id->effect_fields->effect_type->members.size();
                if(symbol=="FxTypeGetMemberName" || symbol=="FxTypeGetMemberSemantic")result=valid?fx_string(owner,symbol.ends_with("Semantic")?id->effect_fields->effect_type->members[index].semantic:id->effect_fields->effect_type->members[index].name):0;
                else {auto value=fx_handle(owner,Kind::EffectType10,"member-type:"+std::to_string(id->root)+":"+std::to_string(index));value->effect_fields->effect_valid=valid;if(valid)value->effect_fields->effect_type=id->effect_fields->effect_type->members[index].type;result=value->root;}
            }else if(symbol=="FxVariableSetConstantBuffer" || symbol.starts_with("FxBuffer")){
                require(id->effect_fields->effect_valid && id->effect_fields->effect_buffer<program.buffers.size());const bool texture=symbol.find("Texture")!=symbol.npos,set=symbol.find("Set")!=symbol.npos;const auto index=id->effect_fields->effect_buffer;
                require(texture==bool(program.buffers[index].flags&1));const auto key=std::string(texture?"EffectBufferView:":"EffectBuffer:")+std::to_string(index);
                if(set){const auto pointer=arg(1);if(pointer){auto resource=typed(pointer,texture?Kind::ShaderResource:Kind::BufferObject);require(resource->device==owner->device);if(!texture)require((word(resource->desc,8)&4)!=0 && word(resource->desc,0)>=program.buffers[index].bytes.size());}
                    const auto original="original-buffer:"+std::to_string(index);if(!owner->effect_fields->effect_handles.contains(original)){const auto current=owner->bindings.at(key).at(0);if(current)hold(current);owner->bindings[original]={current};owner->effect_fields->effect_handles[original]=current;}
                    const auto replacement=pointer?pointer:owner->effect_fields->effect_handles.at(original);bind_one(owner,key,replacement);const auto external="external-buffer:"+std::to_string(index);if(pointer)owner->effect_fields->effect_handles[external]=pointer;else owner->effect_fields->effect_handles.erase(external);
                }else {output(1);const auto pointer=owner->bindings.at(key).at(0);if(pointer)hold(pointer);write_pointer(arg(1),pointer);}
            }else if(symbol=="FxVariableGetBlendState" || symbol=="FxVariableGetDepthStencilState" || symbol=="FxVariableGetRasterizerState" || symbol=="FxVariableGetSampler" || symbol.ends_with("GetBackingStore")){
                require(id->effect_fields->effect_valid && id->effect_fields->effect_variable<program.variables.size());const auto pointer=fx_state(owner,id->effect_fields->effect_variable,id->effect_fields->effect_element+u32(1));require(arg(2));
                if(symbol.ends_with("GetBackingStore")){const auto& bytes=object(pointer).identity->desc;if(symbol=="FxBlendGetBackingStore"){std::vector<std::uint8_t> desc(68);put_word(desc,0,word(bytes,0));for(unsigned i=0;i<8;++i){put_word(desc,4+i*4,word(bytes,8+i*32));desc[60+i]=bytes[8+i*32+28];}for(unsigned i=0;i<6;++i)put_word(desc,36+i*4,word(bytes,12+i*4));memory.write(GuestAddress{arg(2)},desc);}else memory.write(GuestAddress{arg(2)},bytes);}
                else {hold(pointer);write_pointer(arg(2),pointer);}
            }else if(symbol=="FxShaderGetVertexShader" || symbol=="FxShaderGetGeometryShader" || symbol=="FxShaderGetPixelShader" || symbol=="FxVariableGetShaderDesc" || symbol=="FxShaderGetInputSignatureElementDesc" || symbol=="FxShaderGetOutputSignatureElementDesc"){
                require(id->effect_fields->effect_valid && (id->effect_fields->effect_anonymous || id->effect_fields->effect_variable<program.variables.size()));fx10::Variable anonymous;if(id->effect_fields->effect_anonymous){anonymous.type=id->effect_fields->effect_type;anonymous.objects.resize(1);}const auto& variable=id->effect_fields->effect_anonymous?anonymous:program.variables[id->effect_fields->effect_variable];const auto index=id->effect_fields->effect_element+u32(1);require(index<variable.objects.size());const auto pointer=id->effect_fields->effect_anonymous?id->effect_fields->effect_inline_shader:owner->bindings.at("EffectObject:"+std::to_string(id->effect_fields->effect_variable)).at(index);
                if(symbol=="FxVariableGetShaderDesc"){
                    require(arg(2));std::vector<std::uint8_t> desc(x86_?28:48);put_word(desc,pointer_size,id->effect_fields->effect_anonymous);if(pointer){const auto shader=object(pointer).identity;const auto key="shader-bytes:"+std::to_string(pointer);auto found=owner->effect_fields->effect_handles.find(key);std::uint64_t bytes=found==owner->effect_fields->effect_handles.end()?0:found->second;if(!bytes){bytes=allocate_heap(memory,shader->desc.size());if(!bytes)throw std::bad_alloc{};owner->allocations.push_back(bytes);memory.write(GuestAddress{bytes},shader->desc);owner->effect_fields->effect_handles[key]=bytes;}
                        if(variable.type->detail!=5)std::memcpy(desc.data(),&bytes,pointer_size);const unsigned code=x86_?8:16,so=x86_?16:32;std::memcpy(desc.data()+code,&bytes,pointer_size);put_word(desc,code+pointer_size,static_cast<unsigned>(shader->desc.size()));const auto declaration=fx_string(owner,program.string(variable.objects[index].stream_output));std::memcpy(desc.data()+so,&declaration,pointer_size);put_word(desc,so+pointer_size,static_cast<unsigned>(shader->reflection_fields->reflection->signatures[0].size()));put_word(desc,so+pointer_size+4,static_cast<unsigned>(shader->reflection_fields->reflection->signatures[1].size()));}
                    memory.write(GuestAddress{arg(2)},desc);
                }else if(symbol.ends_with("SignatureElementDesc")){
                    require(pointer && arg(3));const auto& entries=object(pointer).identity->reflection_fields->reflection->signatures[symbol=="FxShaderGetInputSignatureElementDesc"?0:1];require(u32(2)<entries.size());const auto& entry=entries[u32(2)];memory.fill(GuestAddress{arg(3)},0,x86_?24:32);write_pointer(arg(3),fx_string(owner,entry.name));const std::array values{entry.index,entry.reg,entry.system,entry.component,entry.mask|(entry.used<<8)};for(unsigned i=0;i<values.size();++i)memory.store(GuestAddress{arg(3)+pointer_size+i*4},32,values[i]);
                }else {const auto expected=symbol=="FxShaderGetVertexShader"?6U:symbol=="FxShaderGetPixelShader"?5U:7U;require(variable.type->detail==expected || (expected==7 && variable.type->detail==8));require(arg(2));if(pointer)hold(pointer);write_pointer(arg(2),pointer);}
            }else if(symbol=="FxVariableGetType"){
                auto value=fx_handle(owner,Kind::EffectType10,"type:"+std::to_string(id->root));value->effect_fields->effect_type=id->effect_fields->effect_type;value->effect_fields->effect_valid=id->effect_fields->effect_valid;result=value->root;
            }else if(symbol=="FxVariableGetParentConstantBuffer")result=fx_buffer(owner,id->effect_fields->effect_buffer)->root;
            else if(symbol.starts_with("FxVariableAs")){
                Kind kind=Kind::EffectVariable10;bool valid=id->effect_fields->effect_valid && bool(id->effect_fields->effect_type);const auto type=valid?id->effect_fields->effect_type->kind:0,detail=valid?id->effect_fields->effect_type->detail:0;
                if(symbol.ends_with("Scalar")){kind=Kind::EffectScalar10;valid&=type==1 && (detail&7)==1;}
                else if(symbol.ends_with("Vector")){kind=Kind::EffectVector10;valid&=type==1 && (detail&7)==2;}
                else if(symbol.ends_with("Matrix")){kind=Kind::EffectMatrix10;valid&=type==1 && (detail&7)==3;}
                else if(symbol.ends_with("String")){kind=Kind::EffectString10;valid&=type==2 && detail==1;}
                else if(symbol.ends_with("ShaderResource")){kind=Kind::EffectResource10;valid&=type==2 && ((detail>=9 && detail<=17) || detail==22 || detail==23);}
                else if(symbol.ends_with("RenderTargetView")){kind=Kind::EffectRenderTarget10;valid&=type==2 && detail==19;}
                else if(symbol.ends_with("DepthStencilView")){kind=Kind::EffectDepthView10;valid&=type==2 && detail==20;}
                else if(symbol.ends_with("ConstantBuffer")){kind=Kind::EffectBuffer10;valid&=id->effect_fields->effect_buffer!=UINT32_MAX && id->effect_fields->effect_variable==UINT32_MAX;}
                else if(symbol.ends_with("Shader")){kind=Kind::EffectShader10;valid&=type==2 && detail>=5 && detail<=8;}
                else if(symbol.ends_with("Blend")){kind=Kind::EffectBlend10;valid&=type==2 && detail==2;}
                else if(symbol.ends_with("DepthStencil")){kind=Kind::EffectDepth10;valid&=type==2 && detail==3;}
                else if(symbol.ends_with("Rasterizer")){kind=Kind::EffectRaster10;valid&=type==2 && detail==4;}
                else if(symbol.ends_with("Sampler")){kind=Kind::EffectSampler10;valid&=type==2 && detail==21;}
                if(valid)result=interface(id,kind);else{auto value=fx_handle(owner,kind,"invalid:"+std::to_string(static_cast<unsigned>(kind)));value->effect_fields->effect_valid=false;result=value->root;}
            }else if(symbol=="FxVariableGetDesc"){
                require(id->effect_fields->effect_valid);if(id->effect_fields->effect_anonymous){std::vector<std::uint8_t> bytes(pointer_size*2+16);const auto name=fx_string(owner,"$Anonymous");std::memcpy(bytes.data(),&name,pointer_size);memory.write(GuestAddress{arg(1)},bytes);}else if(id->effect_fields->effect_annotation){std::vector<std::uint8_t> bytes(pointer_size*2+16);const auto name=fx_string(owner,id->effect_fields->effect_annotation->name);std::memcpy(bytes.data(),&name,pointer_size);put_word(bytes,pointer_size*2,2);memory.write(GuestAddress{arg(1)},bytes);}else {const auto buffer=id->effect_fields->effect_variable==UINT32_MAX;const auto name=fx_string(owner,buffer?program.buffers.at(id->effect_fields->effect_buffer).name:program.variables.at(id->effect_fields->effect_variable).name),semantic=buffer?0:fx_string(owner,program.variables[id->effect_fields->effect_variable].semantic);std::vector<std::uint8_t> bytes(pointer_size*2+16);std::memcpy(bytes.data(),&name,pointer_size);std::memcpy(bytes.data()+pointer_size,&semantic,pointer_size);put_word(bytes,pointer_size*2,buffer?static_cast<unsigned>(owner->effect_fields->effect_is_pool):program.variables[id->effect_fields->effect_variable].flags);put_word(bytes,pointer_size*2+4,static_cast<std::uint32_t>(buffer?program.buffers[id->effect_fields->effect_buffer].annotations.size():program.variables[id->effect_fields->effect_variable].annotations.size()));put_word(bytes,pointer_size*2+8,id->effect_fields->effect_offset);put_word(bytes,pointer_size*2+12,buffer?program.buffers[id->effect_fields->effect_buffer].bind:program.variables[id->effect_fields->effect_variable].bind);memory.write(GuestAddress{arg(1)},bytes);}
            }else if(symbol=="FxVariableGetElement" || symbol.starts_with("FxVariableGetMemberBy")){
                unsigned index=u32(1);const auto array=symbol=="FxVariableGetElement";
                if(!array && !id->effect_fields->effect_annotation && id->effect_fields->effect_variable==UINT32_MAX && id->effect_fields->effect_valid && id->effect_fields->effect_buffer<program.buffers.size()){
                    const auto& indices=program.buffers[id->effect_fields->effect_buffer].variables;if(symbol.ends_with("Index"))result=fx_variable(owner,index<indices.size()?indices[index]:UINT32_MAX)->root;
                    else {unsigned found=UINT32_MAX;const auto name=read_ansi(memory,arg(1));for(auto candidate:indices)if((symbol.ends_with("Semantic")?program.variables[candidate].semantic:program.variables[candidate].name)==name){found=candidate;break;}result=fx_variable(owner,found)->root;}
                }else {
                    if(!array && !symbol.ends_with("Index")){index=UINT32_MAX;const auto name=read_ansi(memory,arg(1));if(id->effect_fields->effect_type)for(unsigned i=0;i<id->effect_fields->effect_type->members.size();++i){const auto& member=id->effect_fields->effect_type->members[i];if((symbol.ends_with("Semantic")?member.semantic:member.name)==name){index=i;break;}}}
                    const bool valid=id->effect_fields->effect_valid && id->effect_fields->effect_type && (array?index<id->effect_fields->effect_type->elements:index<id->effect_fields->effect_type->members.size());auto value=fx_handle(owner,Kind::EffectVariable10,"member:"+std::to_string(id->root)+":"+(array?"a:":"m:")+std::to_string(index));value->effect_fields->effect_valid=valid;
                    if(valid){value->effect_fields->effect_annotation=id->effect_fields->effect_annotation;value->effect_fields->effect_annotation_data=id->effect_fields->effect_annotation_data;value->effect_fields->effect_variable=id->effect_fields->effect_variable;value->effect_fields->effect_buffer=id->effect_fields->effect_buffer;value->effect_fields->effect_element=id->effect_fields->effect_element;value->effect_fields->effect_offset=id->effect_fields->effect_offset;
                        if(array){value->effect_fields->effect_type=std::make_shared<fx10::Type>(*id->effect_fields->effect_type);value->effect_fields->effect_type->elements=0;value->effect_fields->effect_type->size=std::min(value->effect_fields->effect_type->size,value->effect_fields->effect_type->stride);value->effect_fields->effect_offset+=index*id->effect_fields->effect_type->stride;value->effect_fields->effect_element+=index;}else{const auto& member=id->effect_fields->effect_type->members[index];value->effect_fields->effect_type=member.type;value->effect_fields->effect_offset+=member.offset;}}
                    result=value->root;
                }
            }else if(symbol=="FxVariableSetRawValue" || symbol=="FxVariableGetRawValue"){
                require(id->effect_fields->effect_valid && id->effect_fields->effect_type && (id->effect_fields->effect_annotation || id->effect_fields->effect_buffer<program.buffers.size()));require(!id->effect_fields->effect_annotation || symbol=="FxVariableGetRawValue");const auto offset=u32(2),size=u32(3);const auto storage=std::max(std::uint64_t{id->effect_fields->effect_type->size},std::uint64_t{id->effect_fields->effect_type->stride}*id->effect_fields->effect_type->count());require(offset<=storage && size<=storage-offset);auto& bytes=id->effect_fields->effect_annotation?id->effect_fields->effect_annotation_data:program.buffers[id->effect_fields->effect_buffer].bytes;require(id->effect_fields->effect_offset+offset<=bytes.size() && size<=bytes.size()-id->effect_fields->effect_offset-offset);auto span=std::span(bytes).subspan(id->effect_fields->effect_offset+offset,size);if(symbol=="FxVariableSetRawValue")memory.read(GuestAddress{arg(1)},span);else memory.write(GuestAddress{arg(1)},span);
            }else if(symbol.starts_with("FxScalar") || symbol.starts_with("FxVector") || symbol.starts_with("FxMatrix")){
                require(id->effect_fields->effect_valid && id->effect_fields->effect_type && id->effect_fields->effect_type->kind==1 && (id->effect_fields->effect_annotation || id->effect_fields->effect_buffer<program.buffers.size()));const auto& type=*id->effect_fields->effect_type;auto& bytes=id->effect_fields->effect_annotation?id->effect_fields->effect_annotation_data:program.buffers[id->effect_fields->effect_buffer].bytes;
                const bool set=symbol.find("Set")!=symbol.npos,array=symbol.ends_with("Array"),matrix=symbol.starts_with("FxMatrix"),vector=symbol.starts_with("FxVector"),transpose=symbol.find("Transpose")!=symbol.npos;
                const unsigned first=array?u32(2):0,count=array?u32(3):1,source_type=matrix || symbol.find("Float")!=symbol.npos?1:symbol.find("Bool")!=symbol.npos?4:2;
                require(!id->effect_fields->effect_annotation || !set);require(first<=type.count() && count<=type.count()-first);const auto rows=matrix?type.rows():1U,columns=matrix || vector?type.columns():1U;
                for(unsigned element=0;element<count;++element)for(unsigned row=0;row<rows;++row)for(unsigned column=0;column<columns;++column){
                    const auto at=id->effect_fields->effect_offset+(first+element)*type.stride+(matrix?((type.detail&0x4000)?column*16+row*4:row*16+column*4):column*4);
                    const auto data_at=arg(1)+element*(matrix?64U:vector?16U:4U)+(matrix?(transpose?column*16+row*4:row*16+column*4):column*4);
                    const auto convert=[&](std::uint32_t value,unsigned from,unsigned to){if(to==4)return (from==1?std::bit_cast<float>(value)!=0:value!=0)?UINT32_MAX:0;if(to==from)return value;if(to==1)return fx_float({from,value});const auto integer=fx_integer({from,value});return to==4?(integer?UINT32_MAX:0):integer;};
                    if(set){std::uint32_t value;if(!array && !matrix && !vector){if(source_type==1 && !x86_)std::memcpy(&value,state.xmm[1].data(),4);else value=u32(1);}else value=static_cast<std::uint32_t>(memory.load(GuestAddress{data_at},32));put_word(bytes,at,convert(value,source_type,type.scalar()));}
                    else memory.store(GuestAddress{data_at},32,convert(word(bytes,at),type.scalar(),source_type));
                }
            }else if(symbol.starts_with("FxResource") || symbol.starts_with("FxRenderTarget") || symbol.starts_with("FxDepthView")){
                require(id->effect_fields->effect_valid && id->effect_fields->effect_variable<program.variables.size());auto& values=owner->bindings.at("EffectObject:"+std::to_string(id->effect_fields->effect_variable));const bool set=symbol.find("Set")!=symbol.npos,array=symbol.ends_with("Array");const unsigned first=id->effect_fields->effect_element+(array?u32(2):0),count=array?u32(3):1;require(first<=values.size() && count<=values.size()-first);
                for(unsigned i=0;i<count;++i){if(set){const auto pointer=array?memory.load(GuestAddress{arg(1)+i*pointer_size},pointer_bits):arg(1);if(pointer){const auto resource=object(pointer).identity;require(resource->device==owner->device);hold(pointer);}const auto previous=values[first+i];values[first+i]=pointer;if(previous)release(previous);}else{const auto pointer=values[first+i];if(pointer)hold(pointer);write_pointer(arg(1)+i*pointer_size,pointer);}}
            }else if(symbol.starts_with("FxStringGetString")){
                require(id->effect_fields->effect_valid && (id->effect_fields->effect_annotation || id->effect_fields->effect_variable<program.variables.size()));const bool array=symbol.ends_with("Array");const auto first=id->effect_fields->effect_element+(array?u32(2):0),count=array?u32(3):1;const auto size=id->effect_fields->effect_annotation?id->effect_fields->effect_annotation->values.size():program.variables[id->effect_fields->effect_variable].objects.size();require(first<=size && count<=size-first);for(unsigned i=0;i<count;++i){const auto offset=id->effect_fields->effect_annotation?id->effect_fields->effect_annotation->values[first+i]:program.variables[id->effect_fields->effect_variable].objects[first+i].data;write_pointer(arg(1)+i*pointer_size,fx_string(owner,program.string(offset)));}
            }else throw std::invalid_argument("FX4 方法尚未完成："+std::string(symbol));
        }
