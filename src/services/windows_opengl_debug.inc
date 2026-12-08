    if(debug_state && (symbol=="glEnable" || symbol=="glDisable" || symbol=="glIsEnabled") &&
        (d(0)==gl_debug_output || d(0)==gl_debug_synchronous)){
        auto& enabled=d(0)==gl_debug_output?debug_state->enabled:debug_state->synchronous;
        if(symbol=="glIsEnabled")return finish(enabled);
        enabled=symbol=="glEnable";
        if(!debug_state->enabled)debug_state->native_error=debug_state->service_error=0;
        return finish(0);
    }
    if(debug_state && symbol=="glGetPointerv" && (d(0)==0x8244 || d(0)==0x8245)){
        const auto bits=memory.execution_mode()==ExecutionMode::X86?std::uint8_t{32}:std::uint8_t{64};
        memory.store(GuestAddress{arg(1)},bits,d(0)==0x8244?debug_state->callback:debug_state->parameter);
        return finish(0);
    }
    if(debug_state && (symbol=="glGetIntegerv" || symbol=="glGetBooleanv" || symbol=="glGetFloatv" ||
        symbol=="glGetDoublev" || symbol=="glGetInteger64v")){
        const auto& debug=*debug_state;
        std::optional<unsigned> value;
        switch(d(0)){
        case 0x821e:value=debug.context_flag?2:0;break;
        case 0x8256:if(reset_state)value=reset_state->strategy();break; // RESET_NOTIFICATION_STRATEGY
        case 0x90f3:if(reset_state)value=0;break; // CONTEXT_ROBUST_ACCESS
        case gl_debug_output:value=debug.enabled;break;
        case gl_debug_synchronous:value=debug.synchronous;break;
        case 0x8243:value=debug.log.empty()?0:debug.log.front().text.size()+1;break;
        case 0x9143:value=gl_debug_message_limit;break;
        case 0x9144:value=gl_debug_log_limit;break;
        case 0x9145:value=debug.log.size();break;
        case 0x826c:value=gl_debug_group_limit;break;
        case 0x826d:value=debug.groups.size();break;
        case 0x82e8:value=gl_debug_label_limit;break;
        }
        if(value){
            const GuestAddress address{arg(1)};
            if(symbol=="glGetBooleanv")memory.store(address,8,*value!=0);
            else if(symbol=="glGetFloatv")memory.store(address,32,std::bit_cast<std::uint32_t>(float(*value)));
            else if(symbol=="glGetDoublev")memory.store(address,64,std::bit_cast<std::uint64_t>(double(*value)));
            else memory.store(address,symbol=="glGetInteger64v"?64:32,*value);
            return finish(0);
        }
    }
    if(operation_in({GlOperation::DebugOutput}) && symbol!="glGetPointerv"){
        const auto fail=[&](unsigned status){error(c,status);return finish(0);};
        if(!debug_state)return fail(invalid_operation);
        auto& debug=*debug_state;
        const bool arb=service.symbol.ends_with("ARB");
        const auto source_ok=[](unsigned value){return value>=0x8246 && value<=0x824b;};
        const auto external_source=[](unsigned value){return value==0x8249 || value==0x824a;};
        const auto type_ok=[&](unsigned value){
            return (value>=0x824c && value<=0x8251) || (!arb && value>=0x8268 && value<=0x826a);
        };
        const auto severity_ok=[&](unsigned value){
            return (value>=0x9146 && value<=0x9148) || (!arb && value==0x826b);
        };
        const auto read_text=[&](std::uint64_t pointer,int length,unsigned capacity)->std::optional<std::string>{
            if(!pointer || !length)return std::string{};
            if(length<0){
                try{return read_ansi(memory,pointer,capacity-1);}
                catch(const HostCallFault&){return std::nullopt;}
            }
            if(static_cast<unsigned>(length)>=capacity)return std::nullopt;
            const auto bytes=read_bytes(memory,pointer,static_cast<unsigned>(length));
            return std::string(reinterpret_cast<const char*>(bytes.data()),bytes.size());
        };
        try{
            if(symbol=="glDebugMessageControl"){
                const auto source=d(0),type=d(1),severity=d(2);
                const auto count=n(3);
                if((source!=gl_debug_wildcard && !source_ok(source)) ||
                   (type!=gl_debug_wildcard && !type_ok(type)) ||
                   (severity!=gl_debug_wildcard && !severity_ok(severity)))return fail(invalid_enum);
                if(count<0)return fail(invalid_value);
                if(count && (source==gl_debug_wildcard || type==gl_debug_wildcard || severity!=gl_debug_wildcard))
                    return fail(invalid_operation);
                const auto enabled=(d(5)&0xffU)!=0;
                auto& previous=debug.groups.back().rules;
                auto rules=previous?*previous:std::vector<OpenGlDebugRule>{};
                if(count){
                    constexpr auto max_ids=transfer_limit/sizeof(OpenGlDebugRule);
                    if(static_cast<unsigned>(count)>max_ids)return fail(out_of_memory);
                    std::vector<unsigned> ids(static_cast<unsigned>(count));
                    memory.read(GuestAddress{arg(4)},std::span(reinterpret_cast<std::uint8_t*>(ids.data()),ids.size()*sizeof(ids[0])));
                    std::ranges::sort(ids);
                    ids.erase(std::unique(ids.begin(),ids.end()),ids.end());
                    std::erase_if(rules,[&](const auto& rule){
                        return rule.id && rule.source==source && rule.type==type && std::ranges::binary_search(ids,*rule.id);
                    });
                    rules.reserve(rules.size()+ids.size());
                    for(const auto id:ids)rules.push_back({source,type,severity,id,enabled});
                }else{
                    const auto covers=[](unsigned filter,unsigned current){return filter==gl_debug_wildcard || filter==current;};
                    std::erase_if(rules,[&](const auto& rule){
                        return covers(source,rule.source) && covers(type,rule.type) && covers(severity,rule.severity);
                    });
                    rules.push_back({source,type,severity,std::nullopt,enabled});
                }
                previous=std::make_shared<const std::vector<OpenGlDebugRule>>(std::move(rules));
                return finish(0);
            }
            if(symbol=="glDebugMessageInsert"){
                if(!debug.enabled)return finish(0);
                if(!external_source(d(0)) || !type_ok(d(1)) || d(1)==0x8269 || d(1)==0x826a || !severity_ok(d(3)))
                    return fail(invalid_enum);
                auto message=read_text(arg(5),n(4),gl_debug_message_limit);
                if(!message)return fail(invalid_value);
                emit_debug({d(0),d(1),d(2),d(3),std::move(*message)});
                return finish(0);
            }
            if(symbol=="glDebugMessageCallback"){
                debug.callback=arg(0);
                debug.parameter=arg(1);
                return finish(0);
            }
            if(symbol=="glGetDebugMessageLog"){
                const auto destination=arg(7);
                if(destination && n(1)<0)return fail(invalid_value);
                auto count=std::min<std::size_t>(d(0),debug.log.size());
                std::size_t total=0;
                if(destination){
                    const auto capacity=d(1);
                    std::size_t fits=0;
                    while(fits<count && debug.log[fits].text.size()+1<=capacity-total){
                        total+=debug.log[fits].text.size()+1;
                        ++fits;
                    }
                    count=fits;
                }
                if(!count)return finish(0);
                const std::array outputs{arg(2),arg(3),arg(4),arg(5),arg(6)};
                for(const auto pointer:outputs)if(pointer)memory.check(GuestAddress{pointer},count*4,Access::Write);
                if(total)memory.check(GuestAddress{destination},total,Access::Write);
                std::size_t offset=0;
                for(std::size_t i=0;i<count;++i){
                    const auto& entry=debug.log[i];
                    const auto length=entry.text.size()+1;
                    const std::array<std::uint32_t,5> fields{entry.source,entry.type,entry.id,entry.severity,static_cast<unsigned>(length)};
                    for(std::size_t j=0;j<outputs.size();++j)
                        if(outputs[j])memory.store(GuestAddress{outputs[j]+i*4},32,fields[j]);
                    if(destination){
                        memory.write(GuestAddress{destination+offset},
                            std::span(reinterpret_cast<const std::uint8_t*>(entry.text.c_str()),length));
                        offset+=length;
                    }
                }
                for(std::size_t i=0;i<count;++i)debug.log.pop_front();
                return finish(count);
            }
            if(symbol=="glPushDebugGroup"){
                if(!external_source(d(0)))return fail(invalid_enum);
                if(debug.groups.size()>=gl_debug_group_limit-1)return fail(0x503);
                auto label=read_text(arg(3),n(2),gl_debug_message_limit);
                if(!label)return fail(invalid_value);
                auto group=OpenGlDebugGroup{d(0),d(1),std::move(*label),debug.groups.back().rules};
                debug.groups.push_back(std::move(group));
                const auto& active=debug.groups.back();
                if(debug.enabled)emit_debug({active.source,0x8269,active.id,0x826b,active.text});
                return finish(0);
            }
            if(symbol=="glPopDebugGroup"){
                if(debug.groups.size()==1)return fail(0x504);
                auto group=std::move(debug.groups.back());
                debug.groups.pop_back();
                if(debug.enabled)emit_debug({group.source,0x826a,group.id,0x826b,std::move(group.text)});
                return finish(0);
            }
            const bool pointer=symbol=="glObjectPtrLabel" || symbol=="glGetObjectPtrLabel";
            const bool get=symbol.starts_with("glGet");
            const bool ext=symbol.ends_with("EXT");
            const auto first=pointer?1U:2U;
            auto identifier=pointer?0:d(0);
            if(ext)switch(identifier){
            case 0x9151:identifier=0x82e0;break; // BUFFER_OBJECT_EXT
            case 0x8b48:identifier=0x82e1;break; // SHADER_OBJECT_EXT
            case 0x8b40:identifier=0x82e2;break; // PROGRAM_OBJECT_EXT
            case 0x9153:identifier=0x82e3;break; // QUERY_OBJECT_EXT
            case 0x8a4f:identifier=0x82e4;break; // PROGRAM_PIPELINE_OBJECT_EXT
            case 0x9154:identifier=0x8074;break; // VERTEX_ARRAY_OBJECT_EXT
            case 0x1702:case 0x8d40:case 0x8d41:case 0x82e6:case 0x8e22:break;
            default:return fail(invalid_enum);
            }
            const std::array<std::uint64_t,4> request{identifier,pointer?arg(0):d(1),unsigned(!get)|(ext?2U:0U),pointer};
            const auto amount=n(first);
            if(get){
                if(amount<0)return fail(invalid_value);
                const auto label=arg(first+2),length=arg(first+1);
                const auto bytes=c.native->execute(GlOperation::DebugObjectLabel,request);
                if(!bytes)return finish(0);
                const auto copied=label?std::min<std::uint64_t>(bytes,static_cast<unsigned>(amount)):0;
                if(length)memory.check(GuestAddress{length},4,Access::Write);
                if(copied){
                    memory.check(GuestAddress{label},copied,Access::Write);
                    std::vector<std::uint8_t> result(static_cast<std::size_t>(copied));
                    if(c.native->execute(GlOperation::DebugObjectLabel,request,{},result))
                        memory.write(GuestAddress{label},result);
                }
                if(length)memory.store(GuestAddress{length},32,label?(copied?copied-1:0):bytes-1);
            }else{
                if(ext && amount<0)return fail(invalid_value);
                const auto size=ext && !amount?-1:amount;
                const auto capacity=ext?static_cast<unsigned>(transfer_limit):gl_debug_label_limit;
                const auto label=read_text(arg(first+1),size,capacity);
                if(!label)return fail(ext?out_of_memory:invalid_value);
                c.native->execute(GlOperation::DebugObjectLabel,request,
                    std::span(reinterpret_cast<const std::uint8_t*>(label->data()),label->size()));
            }
            return finish(0);
        }catch(const std::bad_alloc&){
            return fail(out_of_memory);
        }
    }
