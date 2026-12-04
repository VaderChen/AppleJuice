        const auto getter=name.starts_with("IAccessible.")?name.substr(12):std::string_view{};
        const auto property=std::ranges::find(oleacc::properties,getter,&oleacc::Property::getter);
        if(!getter.empty() && property!=std::end(oleacc::properties)){
            const auto output=arg(2);
            if(!output)return finish(pointer_error);
            const auto type=property->type;
            if(type==8)put(output,0);else variant(output,0,0);
            const oleacc::Element leaf{menu?menu_handle:target.window,menu?0U:target.id,menu?child_id:0U,menu};
            const oleacc::Element container{menu?menu_handle:object.window,menu?0U:object.id,0,menu};
            auto annotation=bridge.annotations.find({leaf,property->id});
            auto callback_element=leaf;
            if(annotation==bridge.annotations.end() && child_id){
                callback_element=container;callback_element.child=child_id;
                annotation=bridge.annotations.find({callback_element,property->id});
                if(annotation==bridge.annotations.end()){
                    const auto inherited=bridge.annotations.find({container,property->id});
                    if(inherited!=bridge.annotations.end())
                        if(const auto* server=std::get_if<oleacc::Server>(&inherited->second);server && server->container)
                            annotation=inherited;
                }
            }
            const auto emit=[&](const oleacc::Value& value){
                if(type==8)put(output,bstr(std::get<std::u16string>(value)));
                else variant(output,3,std::get<std::uint32_t>(value));
                return finish(0);
            };
            if(annotation!=bridge.annotations.end())
                if(const auto* value=std::get_if<oleacc::Value>(&annotation->second))return emit(*value);

            std::optional<oleacc::Value> fallback;
            auto fallback_status=1U;
            const auto get=property->getter;
            const auto item=menu && child_id?&menu_items->second[child_id-1]:nullptr;
            if(get=="get_accName"){
                if(item){
                    std::u16string label;
                    const auto text=std::u16string_view(item->text).substr(0,item->text.find(u'\t'));
                    for(std::size_t i=0;i<text.size();++i){
                        if(text[i]==u'&' && ++i==text.size())break;
                        label+=text[i];
                    }
                    fallback=std::move(label);
                }else if(!menu && cls!=u"edit" && !w.title.empty())fallback=w.title;
            }else if(get=="get_accValue" && !menu){
                if(cls==u"edit"){
                    if(w.style&0x20U)fallback_status=0x80070005U;
                    else fallback=w.title;
                }else if(cls==u"msctls_trackbar32"){
                    const auto mapped=bridge.annotations.find({leaf,oleacc::value_map});
                    if(mapped!=bridge.annotations.end()){
                        const auto* raw=std::get_if<oleacc::Value>(&mapped->second);
                        if(raw)if(const auto values=oleacc::parse_value_map(std::get<std::u16string>(*raw)))
                            if(const auto found_value=values->find(w.track_position);found_value!=values->end())fallback=found_value->second;
                    }
                    if(!fallback){
                        const auto extent=static_cast<std::int64_t>(w.track_max)-w.track_min;
                        const auto percent=extent>0?(static_cast<std::int64_t>(w.track_position)-w.track_min)*100/extent:0;
                        fallback=utf8_to_utf16(std::to_string(percent));
                    }
                }
            }else if(get=="get_accDefaultAction"){
                if(const auto button=default_button()){
                    const auto& control=gui_.windows.at(button);
                    const auto style=control.style&15U;
                    const bool check=style==2U || style==3U || style==5U || style==6U;
                    fallback=check?(control.check?u"Uncheck":u"Check"):u"Press";
                }else fallback_status=0x80020003U;
            }else if(get=="get_accKeyboardShortcut"){
                const auto caption=item?std::u16string_view(item->text).substr(0,item->text.find(u'\t')):
                    (cls==u"button" || (cls==u"static" && !(w.style&0x80U)))?std::u16string_view(w.title):std::u16string_view{};
                for(std::size_t offset=0;offset+1<caption.size();++offset){
                    if(caption[offset]!=u'&')continue;
                    const auto key=caption[++offset];
                    if(key==u'&')continue;
                    std::u16string shortcut=u"Alt+";
                    shortcut+=key>=u'a' && key<=u'z'?static_cast<char16_t>(key-32):key;
                    fallback=std::move(shortcut);
                    break;
                }
            }else if(get=="get_accRole"){
                fallback=menu?(item?((item->flags&0x800U)?21U:12U):2U):target.id?client_role(cls,w.style):9U;
            }else if(get=="get_accState"){
                auto value=(!w.enabled?1U:0U)|(gui_.focus==target.window?4U:0U)|(!w.visible?0x8000U:0U)|((w.style&0x10000U)?0x100000U:0U);
                if(!menu && cls==u"edit" && (w.style&0x20U))value|=0x20000000U;
                if(item)value|=(item->flags&3U?1U:0U)|(item->flags&8U?16U:0U);
                fallback=value;
            }
            if(annotation==bridge.annotations.end())return fallback?emit(*fallback):finish(fallback_status);
            const auto server=std::get<oleacc::Server>(annotation->second).pointer;
            const auto hold=method(server,1),drop=method(server,2),query=method(server,3);
            const auto wire=oleacc::encode_identity(callback_element,process_id());
            return nested_continuation(state,memory,name,[this,service,server,hold,drop,query,wire,id=property->id,type,output,
                                   fallback=std::move(fallback),fallback_status]
                (GuestState& guest,GuestMemory& data)->service_callback::Task<std::optional<std::uint32_t>>{
                    const WindowsCall call(guest,data,service);
                    const unsigned bytes=x86_?4:8,variant_bytes=x86_?16:24;
                    const auto width=static_cast<std::uint8_t>(bytes*8);
                    const auto finish=[&](std::uint32_t code){call.return_to(guest,code);return std::optional<std::uint32_t>{};};
                    GuestScratch scratch(*this,data,guest);
                    const auto work=scratch.allocate(80);
                    if(!work)co_return finish(0x8007000eU);
                    const auto iid=work+32,payload=work+48,present=work+72;
                    data.write(GuestAddress{work},{reinterpret_cast<const std::uint8_t*>(wire.data()),sizeof(wire)});
                    data.write(GuestAddress{iid},id);
                    data.fill(GuestAddress{payload},0,28);
                    std::vector<std::uint64_t> args{server,work,sizeof(wire)};
                    if(x86_)for(unsigned i=0;i<4;++i)args.push_back(data.load(GuestAddress{iid+4U*i},32));
                    else args.push_back(iid);
                    args.push_back(payload);args.push_back(present);
                    (void)co_await service_callback::call(hold,{server});
                    const auto status=static_cast<std::uint32_t>(co_await service_callback::call_value(query,std::move(args)));
                    (void)co_await service_callback::call(drop,{server});
                    if(!(status&0x80000000U) && data.load(GuestAddress{present},32) && data.load(GuestAddress{payload},16)==type){
                        if(type==8){
                            const auto string=data.load(GuestAddress{payload+8},width);
                            data.store(GuestAddress{output},width,string); // BSTR 的擁有權移給呼叫端。
                        }else{
                            data.fill(GuestAddress{output},0,variant_bytes);data.store(GuestAddress{output},16,3);
                            data.store(GuestAddress{output+8},32,data.load(GuestAddress{payload+8},32));
                        }
                        co_return finish(0);
                    }
                    (void)co_await service_callback::call(resolve("oleaut32.dll","VariantClear").value,{payload});
                    if(!fallback)co_return finish(fallback_status);
                    if(type==8){
                        const auto& value=std::get<std::u16string>(*fallback);
                        const auto str=scratch.text(value);
                        if(!str)co_return finish(0x8007000eU);
                        const auto alloc=co_await service_callback::call(resolve("oleaut32.dll","SysAllocStringLen").value,{str,value.size()});
                        if(!alloc)co_return finish(0x8007000eU);
                        data.store(GuestAddress{output},width,alloc);
                    }else{
                        data.fill(GuestAddress{output},0,variant_bytes);data.store(GuestAddress{output},16,3);
                        data.store(GuestAddress{output+8},32,std::get<std::uint32_t>(*fallback));
                    }
                    co_return finish(0);
                });
        }
