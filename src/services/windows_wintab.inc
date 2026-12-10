// WinTab 接收與 WM_POINTER 相同的原生筆輸入。無數位筆時 WTInfo 依法回報 0。
namespace {
using Tablet = WinTabLogicalContext;
constexpr std::uint32_t tablet_default_message=0x7ff0, tablet_context_limit=256, tablet_queue_limit=4096;
constexpr std::uint32_t tablet_system=1, tablet_messages=4, tablet_cursor_messages=8;
constexpr std::uint32_t tablet_disabled=1, tablet_obscured=2, tablet_on_top=4;
constexpr std::uint32_t tablet_packet_mask=0x3fff, tablet_motion_mask=0x3fa0;
constexpr std::uint32_t tablet_cursor_slots=3, tablet_pen_slot=1, tablet_eraser_slot=2;
constexpr std::uint32_t tablet_device_limit=100/tablet_cursor_slots; // WTI_CURSORS 的 100 個分類編號。
constexpr unsigned tablet_name_units=40, tablet_saved_size=4+tablet_name_units*2+33*4;
constexpr std::uint32_t tablet_save_magic=0x42544a41; // 私有格式的識別字，WTSave 與 WTRestore 共用。

std::vector<std::uint8_t> tablet_text(std::u16string_view name,bool wide){
    if(wide)return utf16_bytes(name);
    const auto ansi=utf16_to_ansi(name);
    std::vector<std::uint8_t> bytes(ansi.begin(),ansi.end());
    bytes.push_back(0);
    return bytes;
}
std::vector<std::uint8_t> tablet_logical_bytes(const Tablet& context,bool wide){
    const unsigned header=tablet_name_units*(wide?2U:1U);
    std::vector<std::uint8_t> bytes(header+context.fields.size()*4);
    if(wide){
        auto name=std::u16string_view(context.name).substr(0,tablet_name_units-1);
        if(!name.empty() && name.back()>=0xd800 && name.back()<=0xdbff)name.remove_suffix(1);
        const auto encoded=utf16_bytes(name);
        std::ranges::copy(encoded,bytes.begin());
    }else{
        const auto encoded=utf16_to_ansi(context.name);
        std::copy_n(encoded.begin(),ansi_prefix_length(encoded,tablet_name_units-1),bytes.begin());
    }
    for(unsigned i=0;i<context.fields.size();++i)put(bytes,header+4*i,context.fields[i]);
    return bytes;
}
Tablet read_tablet_logical(GuestMemory& memory,std::uint64_t address,bool wide){
    Tablet context;
    const unsigned header=tablet_name_units*(wide?2U:1U);
    std::array<std::uint8_t,tablet_name_units*2> bytes{};
    memory.read(GuestAddress{address},std::span{bytes}.first(header));
    if(wide){
        for(unsigned i=0;i<bytes.size();i+=2){
            const auto c=static_cast<char16_t>(bytes[i]|(static_cast<unsigned>(bytes[i+1])<<8));
            if(!c)break;
            context.name+=c;
        }
    }else{
        const auto end=std::find(bytes.begin(),bytes.begin()+header,0);
        context.name=ansi_to_utf16_lossy({reinterpret_cast<const char*>(bytes.data()),static_cast<std::size_t>(end-bytes.begin())});
    }
    if(context.name.size()>=tablet_name_units)context.name.resize(tablet_name_units-1);
    for(unsigned i=0;i<context.fields.size();++i)
        context.fields[i]=static_cast<std::uint32_t>(memory.load(GuestAddress{address+header+4*i},32));
    return context;
}
bool physical_tablet(const PointerDeviceState& entry){return entry.attached && !entry.injected && entry.device.type<=2;}
Tablet default_tablet_context(const PointerDeviceState& entry,const Rect& screen,bool system,std::uint32_t index){
    Tablet result;
    result.name=utf8_to_utf16_lossy(entry.device.name);
    if(result.name.size()>=tablet_name_units)result.name.resize(tablet_name_units-1);
    result[Tablet::Options]=system?tablet_system:0;
    result[Tablet::MessageBase]=tablet_default_message;
    result[Tablet::Device]=index;
    result[Tablet::PacketRate]=100;
    result[Tablet::PacketData]=0x05c0; // 按鈕、X/Y、正向壓力。
    result[Tablet::MoveMask]=0x0580;
    result[Tablet::ButtonDownMask]=result[Tablet::ButtonUpMask]=3;
    const auto& rect=entry.device.logical_rectangle;
    result[Tablet::InputX]=static_cast<std::uint32_t>(rect[0]);
    result[Tablet::InputY]=static_cast<std::uint32_t>(rect[1]);
    result[Tablet::InputWidth]=result[Tablet::OutputWidth]=static_cast<std::uint32_t>(extent(rect,0));
    result[Tablet::InputHeight]=result[Tablet::OutputHeight]=static_cast<std::uint32_t>(extent(rect,1));
    result[Tablet::SensitivityX]=result[Tablet::SensitivityY]=result[Tablet::SensitivityZ]=0x10000;
    result[Tablet::SystemWidth]=static_cast<std::uint32_t>(extent(screen,0));
    result[Tablet::SystemHeight]=static_cast<std::uint32_t>(extent(screen,1));
    result[Tablet::SystemSensitivityX]=result[Tablet::SystemSensitivityY]=0x10000;
    return result;
}
std::uint32_t tablet_status(const PointerInputState& state,std::uint64_t handle){
    const auto& context=state.tablet_contexts.at(handle);
    if(!context.enabled)return tablet_disabled;
    bool higher=false;
    for(const auto id:state.tablet_order){
        if(id==handle)return higher?0U:tablet_on_top;
        const auto& other=state.tablet_contexts.at(id);
        if(!other.enabled || other.device!=context.device)continue;
        higher=true;
        const auto overlap=[&](Tablet::Field origin,Tablet::Field span){
            const auto left=std::bit_cast<std::int32_t>(context.settings[origin]);
            const auto right=std::bit_cast<std::int32_t>(other.settings[origin]);
            return left<std::int64_t{right}+other.settings[span] && right<std::int64_t{left}+context.settings[span];
        };
        if(overlap(Tablet::InputX,Tablet::InputWidth) && overlap(Tablet::InputY,Tablet::InputHeight))return tablet_obscured;
    }
    return 0;
}
bool validate_tablet_context(Tablet& settings){
    if(settings[Tablet::Options]&~(tablet_system|tablet_messages|tablet_cursor_messages))return false;
    if(!settings[Tablet::MessageBase])settings[Tablet::MessageBase]=tablet_default_message;
    if(settings[Tablet::MessageBase]>0xfff0 || settings[Tablet::PacketData]&~tablet_packet_mask ||
       std::bit_cast<std::int32_t>(settings[Tablet::InputWidth])<=0 || std::bit_cast<std::int32_t>(settings[Tablet::InputHeight])<=0)return false;
    settings[Tablet::PacketRate]=std::clamp(settings[Tablet::PacketRate],1U,1000U);
    settings[Tablet::PacketMode]&=settings[Tablet::PacketData];
    settings[Tablet::MoveMask]&=settings[Tablet::PacketData];
    return true;
}
std::uint32_t tablet_buttons(const PointerPacket& packet){
    return (packet.sample.in_contact?1U:0U)|(packet.sample.barrel?2U:0U);
}
std::uint32_t first_tablet_cursor(const PointerInputState& state,std::uint64_t device){
    std::uint32_t index=0;
    for(const auto& [handle,entry]:state.devices){
        if(handle==device)break;
        if(physical_tablet(entry))index+=tablet_cursor_slots;
    }
    return index;
}
std::int32_t tablet_scaled(const Tablet& context,unsigned axis,std::int32_t sample,std::int32_t prior){
    const auto signed_field=[&](Tablet::Field first){return std::bit_cast<std::int32_t>(context[static_cast<Tablet::Field>(first+axis)]);};
    std::int64_t value;
    if(context[Tablet::PacketMode]&(0x80U<<axis)){
        value=(std::int64_t{sample}-prior)*signed_field(Tablet::SensitivityX)/65536;
    }else{
        const auto width=std::int64_t{signed_field(Tablet::InputWidth)};
        const auto output=std::int64_t{signed_field(Tablet::OutputWidth)};
        const auto position=std::clamp(std::int64_t{sample}-signed_field(Tablet::InputX),std::int64_t{0},width);
        const auto transformed=output<0?(width-position)*-output:position*output;
        value=transformed/width+signed_field(Tablet::OutputX);
    }
    return static_cast<std::int32_t>(std::clamp<std::int64_t>(value,INT32_MIN,INT32_MAX));
}
std::array<std::int32_t,3> tablet_orientation(const input::PointerSample& sample){
    constexpr double radians_per_degree=0.017453292519943295;
    const auto x=std::tan(sample.tilt_x*radians_per_degree),y=std::tan(sample.tilt_y*radians_per_degree);
    const auto azimuth=(x!=0 || y!=0)?static_cast<std::int32_t>(std::lround(std::atan2(x,-y)/radians_per_degree*10)):0;
    const auto altitude=static_cast<std::int32_t>(std::lround(std::atan2(1.0,std::hypot(x,y))/radians_per_degree*10));
    const auto twist=sample.mask&2U?static_cast<std::int32_t>(sample.rotation%360)*10:0;
    return {(azimuth+3600)%3600,sample.eraser || sample.inverted?-altitude:altitude,twist};
}
std::vector<std::uint8_t> tablet_packet_bytes(std::uint64_t handle,const WinTabContext& context,
    const PointerPacket& packet,std::uint32_t cursor,std::uint32_t changed,bool overflow,bool x86){
    const auto mask=context.settings[Tablet::PacketData];
    const auto mode=context.settings[Tablet::PacketMode];
    const auto& prior=context.previous?*context.previous:packet;
    const auto buttons=tablet_buttons(packet),previous_buttons=tablet_buttons(prior);
    const auto difference=buttons^previous_buttons;
    const auto bit=difference?1U<<std::countr_zero(difference):0U;
    const auto relative_button=bit?static_cast<std::uint32_t>(std::countr_zero(bit))|((buttons&bit?2U:1U)<<16):0U;
    std::vector<std::uint8_t> bytes;
    const auto append=[&](std::uint32_t field,std::uint64_t value,unsigned size=4){
        if(mask&field){const auto start=static_cast<unsigned>(bytes.size());bytes.resize(start+size);put(bytes,start,value,size);}
    };
    const auto status=(!packet.sample.in_range?1U:0U)|(overflow?2U:0U)|((packet.sample.eraser || packet.sample.inverted)?0x10U:0U);
    append(1,handle,x86?4:8);
    append(2,status);
    append(4,mode&4U?packet.time-prior.time:packet.time);
    append(8,changed&mask);
    append(0x10,context.serial+1);
    append(0x20,cursor);
    append(0x40,mode&0x40U?relative_button:buttons);
    append(0x80,static_cast<std::uint32_t>(tablet_scaled(context.settings,0,packet.sample.x,prior.sample.x)));
    append(0x100,static_cast<std::uint32_t>(tablet_scaled(context.settings,1,packet.sample.y,prior.sample.y)));
    append(0x200,0); // WM_POINTER 的來源沒有 Z 軸與切向壓力，兩者保留封包 ABI 的欄位。
    append(0x400,mode&0x400U?packet.sample.pressure-prior.sample.pressure:packet.sample.pressure);
    append(0x800,0);
    if(mask&0x1000U)for(const auto value:tablet_orientation(packet.sample))append(0x1000,static_cast<std::uint32_t>(value));
    if(mask&0x2000U)for(const auto value:std::array{packet.sample.tilt_y,packet.sample.tilt_x,static_cast<std::int32_t>(packet.sample.rotation%360)})
        append(0x2000,static_cast<std::uint32_t>(value*10));
    if(!x86 && (mask&1U))bytes.resize((bytes.size()+7)&~std::size_t{7});
    return bytes;
}
}

void WindowsServices::deliver_wintab(const PointerPacket& packet,const PointerDeviceState& entry,bool had_range){
    auto& bridge=*pointer_input_;
    const auto cursor_base=first_tablet_cursor(bridge,packet.device);
    const auto cursor_id=[&](const PointerPacket& event){
        return cursor_base+((event.sample.eraser || event.sample.inverted) && entry.device.has_eraser?tablet_eraser_slot:tablet_pen_slot);
    };
    for(const auto handle:bridge.tablet_order){
        auto& context=bridge.tablet_contexts.at(handle);
        if(!context.enabled || context.device!=packet.device)continue;
        const auto window=gui_.windows.find(context.window);
        if(window==gui_.windows.end() || window->second.desktop_object!=gui_.input_desktop)continue;
        const auto& config=context.settings;
        const auto& before=context.previous?*context.previous:packet;
        const auto prior_buttons=context.previous?tablet_buttons(before):0U;
        const auto buttons=tablet_buttons(packet);
        const auto axis_inside=[&](Tablet::Field origin,Tablet::Field size,std::int32_t value){
            const auto start=std::bit_cast<std::int32_t>(config[origin]);
            return value>=start && std::int64_t{value}-start<=std::bit_cast<std::int32_t>(config[size]);
        };
        const bool inside=axis_inside(Tablet::InputX,Tablet::InputWidth,packet.sample.x) &&
                          axis_inside(Tablet::InputY,Tablet::InputHeight,packet.sample.y);
        if(!inside && !context.previous)continue;
        const auto cursor=cursor_id(packet);
        const bool cursor_changed=!context.previous || cursor!=cursor_id(before);
        const bool proximate=inside && packet.sample.in_range;
        const bool entered=proximate && !context.previous;
        const bool left=!proximate && context.previous.has_value();
        const auto post=[&](unsigned offset,std::uint64_t wp,std::uint64_t lp){
            if(gui_.queue.size()>=10000)return;
            GuiMessage event{context.window,wp,lp,config[Tablet::MessageBase]+offset};
            event.thread=context.thread;
            event.queued_time=packet.time;
            event.source_device=8;
            event.source_origin=1;
            enqueue_gui_message(std::move(event));
        };
        std::uint32_t changes=0x1cU; // 時間、變更遮罩、序號。
        if(entered || left || before.sample.inverted!=packet.sample.inverted)changes|=2;
        if(cursor_changed)changes|=0x20;
        if(buttons!=prior_buttons)changes|=0x40;
        if(entered || before.sample.x!=packet.sample.x)changes|=0x80;
        if(entered || before.sample.y!=packet.sample.y)changes|=0x100;
        if(entered || before.sample.pressure!=packet.sample.pressure)changes|=0x400;
        if(entered || before.sample.tilt_x!=packet.sample.tilt_x || before.sample.tilt_y!=packet.sample.tilt_y || before.sample.rotation!=packet.sample.rotation)
            changes|=0x3000;
        const bool button_event=(buttons&~prior_buttons&config[Tablet::ButtonDownMask]) ||
                                (prior_buttons&~buttons&config[Tablet::ButtonUpMask]);
        const bool selected=entered || left || button_event || (changes&tablet_motion_mask&config[Tablet::MoveMask]);
        if(context.capacity && selected){
            const bool overflow=context.packets.size()>=context.capacity;
            auto bytes=tablet_packet_bytes(handle,context,packet,cursor,changes,overflow,x86_);
            context.packets.push_back({++context.serial,std::move(bytes)});
            if(overflow)context.packets.pop_front();
        }
        if(proximate)context.previous=packet;
        else context.previous.reset();
        if(entered || left)post(5,handle,(entered?1U:0U)|(had_range!=packet.sample.in_range?0x10000U:0U));
        if(context.capacity && selected){
            if(cursor_changed && (config[Tablet::Options]&tablet_cursor_messages))post(7,context.serial,handle);
            if(config[Tablet::Options]&tablet_messages)post(0,context.serial,handle);
            break;
        }
    }
}

std::optional<std::uint32_t> WindowsServices::invoke_wintab(GuestState& state,GuestMemory& memory,const WindowsServiceDescriptor& service){
    const WindowsCall arg(state,memory,service);
    const auto name=service.symbol;
    const auto u32=[&](unsigned i){return static_cast<std::uint32_t>(arg(i));};
    const auto done=[&](std::uint64_t value){arg.return_to(state,value);return std::optional<std::uint32_t>{};};
    const auto fail=[&](std::uint32_t error){last_error_=error;return done(0);};
    const bool wide=name.ends_with('W');
    try{
        // 管理端（WTMgr*）供數位板控制台修改全系統設定、攔截封包：沙盒不提供管理控制代碼，WTMgrOpen 回 NULL，其餘以無效管理控制代碼的結果（0／FALSE）返回。
        // WTConfig 沒有設定對話方塊可顯示（設定未變更，FALSE）；沒有可用的擴充，WTExtGet／WTExtSet 回 FALSE。
        if(name.starts_with("WTMgr") || name=="WTConfig" || name=="WTExtGet" || name=="WTExtSet")return done(0);
        if(!pointer_input_)pointer_input_=std::make_shared<PointerInputState>();
        auto& bridge=*pointer_input_;
        const bool open=name.starts_with("WTOpen") || name=="WTRestore";
        const bool info=name.starts_with("WTInfo");
        prepare_input_backend();
        poll_dinput();
        std::vector<std::uint64_t> tablets;
        if(open || info || name.starts_with("WTSet")){
            for(const auto& [handle,entry]:bridge.devices){
                if(physical_tablet(entry))tablets.push_back(handle);
                if(tablets.size()==tablet_device_limit)break;
            }
        }
        if(info){
            if(tablets.empty())return done(0);
            const auto category=u32(0),index=u32(1),count=static_cast<std::uint32_t>(tablets.size());
            const unsigned name_size=tablet_name_units*(wide?2U:1U);
            if(!category){
                auto maximum=static_cast<std::size_t>(name_size+33*4);
                for(const auto handle:tablets)maximum=std::max(maximum,tablet_text(utf8_to_utf16_lossy(bridge.devices.at(handle).device.name),wide).size());
                return done(maximum);
            }
            std::vector<std::uint8_t> bytes;
            const auto number=[&](std::uint32_t value,unsigned size=4){bytes.resize(size);put(bytes,0,value,size);};
            const auto axes=[&](std::initializer_list<std::array<std::int32_t,4>> values){
                for(const auto& axis:values){const auto offset=static_cast<unsigned>(bytes.size());bytes.resize(offset+16);
                    for(unsigned i=0;i<4;++i)put(bytes,offset+i*4,static_cast<std::uint32_t>(axis[i]));}
            };
            const auto tablet_index=(category>=500 && category-500<count)?category-500:
                (category>=400 && category-400<count)?category-400:0U;
            if(category==3 || category==4 || (category>=400 && category-400<count) || (category>=500 && category-500<count)){
                const auto ctx=default_tablet_context(bridge.devices.at(tablets.at(tablet_index)),gui_virtual_screen_bounds(gui_monitors()),
                                                      category==4 || category>=500,tablet_index);
                bytes=tablet_logical_bytes(ctx,wide);
                if(index==1)bytes.resize(name_size);
                else if(index>=2 && index<=34)number(ctx.fields[index-2]);
                else if(index)bytes.clear();
            }else if(category==1){
                switch(index){
                case 1:bytes=tablet_text(utf8_to_utf16_lossy(bridge.devices.at(tablets.front()).device.name),wide);break;
                case 2:number(0x0101,2);break;
                case 3:number(0x0100,2);break;
                case 4:number(count);break;
                case 5:number(count*tablet_cursor_slots);break;
                case 6:number(tablet_context_limit);break;
                case 7:number(tablet_system|tablet_messages|tablet_cursor_messages);break;
                case 8:number(tablet_saved_size);break;
                case 9:case 10:number(0);break; // 本後端尚未公開硬體擴充與管理者資源。
                }
            }else if(category>=100 && category-100<count){
                const auto handle=tablets.at(category-100);
                const auto& entry=bridge.devices.at(handle);
                const auto& rect=entry.device.logical_rectangle;
                const auto has_axis=[&](unsigned usage){
                    const auto backend=input_backend();
                    if(!backend)return false;
                    const auto devices=backend->devices();
                    const auto hardware=std::ranges::find(devices,entry.device.device,&input::Device::instance);
                    return hardware!=devices.end() && std::ranges::any_of(hardware->objects,[&](const auto& axis){
                        return axis.usage_page==0x0d && axis.usage==usage && axis.minimum<axis.maximum;
                    });
                };
                switch(index){
                case 1:bytes=tablet_text(utf8_to_utf16_lossy(entry.device.name),wide);break;
                case 2:number(4U|(entry.device.type==1?1U:0U));break;
                case 3:number(tablet_cursor_slots);break;
                case 4:number(first_tablet_cursor(bridge,handle));break;
                case 5:number(100);break;
                case 6:number(tablet_packet_mask);break;
                case 7:case 8:case 9:case 10:case 11:number(0);break;
                case 12:case 13:{const auto axis=index-12;axes({{rect[axis],rect[axis+2],0,0}});break;}
                case 15:if(has_axis(0x30))axes({{0,1024,0,0}});break;
                case 17:if(has_axis(0x3d) && has_axis(0x3e))axes({{0,3600,3,3600*65536},{-900,900,3,3600*65536},{0,3600,3,0}});break;
                }
            }else if(category>=200 && category<300){
                const auto cursor=category-200;
                const auto index_of_tablet=cursor/tablet_cursor_slots;
                if(index_of_tablet>=count)return done(0);
                const auto& entry=bridge.devices.at(tablets.at(index_of_tablet));
                // 每個裝置預留游標、筆尖、橡皮擦三個槽，缺少的硬體角色回報未啟用。
                const auto slot=cursor%tablet_cursor_slots;
                const bool eraser=slot==tablet_eraser_slot;
                const bool pen=slot==tablet_pen_slot;
                switch(index){
                case 1:bytes=tablet_text(eraser?u"Eraser":pen?u"Pen":u"Cursor",wide);break;
                case 2:number(pen || (eraser && entry.device.has_eraser));break;
                case 3:number(tablet_packet_mask);break;
                case 4:case 5:number(2,1);break;
                case 7:bytes.assign(32,0xff);bytes[0]=0;bytes[1]=1;break;
                case 8:bytes.assign(32,0);bytes[0]=1;bytes[1]=4;break;
                case 9:number(0,1);break;
                case 15:{
                    std::uint32_t id=2166136261U;
                    for(const auto byte:entry.device.device)id=(id^byte)*16777619U;
                    number((id^slot)*16777619U);
                    break;
                }
                case 19:number(eraser?4:0);break;
                case 20:number(pen || eraser?0x0802:6);break;
                }
            }else if(category==2){
                if(index==1)number(static_cast<std::uint32_t>(bridge.tablet_contexts.size()));
                else if(index==2)number(static_cast<std::uint32_t>(std::ranges::count_if(bridge.tablet_contexts,[](const auto& pair){return pair.second.settings[Tablet::Options]&tablet_system;})));
                else if(index==3 || index==4 || index==7){
                    std::uint32_t result=0;
                    for(const auto& [handle,ctx]:bridge.tablet_contexts){(void)handle;if(ctx.enabled){
                        if(index==3)result=std::max(result,ctx.settings[Tablet::PacketRate]);
                        else if(index==4)result|=ctx.settings[Tablet::PacketData];
                        else result|=ctx.settings[Tablet::ButtonDownMask]|ctx.settings[Tablet::ButtonUpMask];}}
                    number(result);
                }else if(index==5 || index==8)number(0);
                else if(index==6)number(1);
            }
            if(arg(2) && !bytes.empty())memory.write(GuestAddress{arg(2)},bytes);
            return done(bytes.size());
        }
        const auto notify=[&](const WinTabContext& context,std::uint64_t handle,unsigned offset,std::uint32_t status){
            if(gui_.queue.size()>=10000)return;
            GuiMessage event{context.window,handle,status,context.settings[Tablet::MessageBase]+offset};
            event.thread=context.thread;
            enqueue_gui_message(std::move(event));
        };
        if(open){
            // 必須先確認實體筆存在。部分程式略過 WTInfo 失敗時的 LOGCONTEXT 初始化。
            if(tablets.empty())return fail(1167);
            const auto window=gui_.windows.find(arg(0));
            if(window==gui_.windows.end() || window->second.destroying)return fail(1400);
            if(!arg(1))return fail(87);
            if(bridge.tablet_contexts.size()>=tablet_context_limit)return fail(8);
            const bool restore=name=="WTRestore";
            if(restore && memory.load(GuestAddress{arg(1)},32)!=tablet_save_magic)return fail(13);
            auto settings=read_tablet_logical(memory,arg(1)+(restore?4U:0U),restore || wide);
            if(!validate_tablet_context(settings))return fail(87);
            const auto index=settings[Tablet::Device]==UINT32_MAX?0U:settings[Tablet::Device];
            if(index>=tablets.size())return fail(1167);
            const auto handle=runtime_.allocate_wait_handle();
            WinTabContext context;
            context.window=arg(0);
            context.thread=window->second.thread;
            context.device=tablets[index];
            context.settings=std::move(settings);
            context.enabled=u32(2)!=0;
            context.settings[Tablet::Status]=context.enabled?tablet_on_top:tablet_disabled;
            if(!restore)memory.write(GuestAddress{arg(1)},tablet_logical_bytes(context.settings,wide));
            bridge.tablet_order.reserve(bridge.tablet_order.size()+1);
            auto& inserted=bridge.tablet_contexts.emplace(handle,std::move(context)).first->second;
            bridge.tablet_order.insert(bridge.tablet_order.begin(),handle);
            notify(inserted,handle,1,inserted.settings[Tablet::Status]);
            return done(handle);
        }
        const auto handle=arg(0);
        const auto found=bridge.tablet_contexts.find(handle);
        if(found==bridge.tablet_contexts.end())return fail(6);
        auto& context=found->second;
        auto& queue=context.packets;
        if(name=="WTClose"){
            notify(context,handle,2,tablet_status(bridge,handle));
            bridge.tablet_contexts.erase(found);
            std::erase(bridge.tablet_order,handle);
        }else if(name=="WTEnable"){
            const bool enabled=u32(1)!=0;
            if(context.enabled!=enabled){
                context.enabled=enabled;
                if(!enabled){queue.clear();context.previous.reset();}
                notify(context,handle,3,tablet_status(bridge,handle));
            }
        }else if(name=="WTOverlap"){
            std::erase(bridge.tablet_order,handle);
            bridge.tablet_order.insert(u32(1)?bridge.tablet_order.begin():bridge.tablet_order.end(),handle);
            notify(context,handle,4,tablet_status(bridge,handle));
        }else if(name.starts_with("WTGet") || name=="WTSave"){
            if(!arg(1))return fail(87);
            auto settings=context.settings;
            settings[Tablet::Status]=tablet_status(bridge,handle);
            auto bytes=tablet_logical_bytes(settings,wide || name=="WTSave");
            if(name=="WTSave"){bytes.insert(bytes.begin(),4,0);put(bytes,0,tablet_save_magic);}
            memory.write(GuestAddress{arg(1)},bytes);
        }else if(name.starts_with("WTSet")){
            if(!arg(1))return fail(87);
            auto settings=read_tablet_logical(memory,arg(1),wide);
            if(!validate_tablet_context(settings))return fail(87);
            const auto index=settings[Tablet::Device]==UINT32_MAX?0U:settings[Tablet::Device];
            if(index>=tablets.size())return fail(1167);
            context.settings=std::move(settings);
            context.device=tablets[index];
            queue.clear();
            context.previous.reset();
            notify(context,handle,3,tablet_status(bridge,handle));
        }else if(name=="WTQueueSizeGet")return done(context.capacity);
        else if(name=="WTQueueSizeSet"){
            queue.clear();
            context.capacity=0;
            if(!u32(1) || u32(1)>tablet_queue_limit)return fail(87);
            context.capacity=u32(1);
        }else if(name=="WTQueuePacketsEx"){
            if(queue.empty())return done(0);
            if(!arg(1) || !arg(2))return fail(87);
            memory.check(GuestAddress{arg(1)},4,Access::Write);
            memory.check(GuestAddress{arg(2)},4,Access::Write);
            memory.store(GuestAddress{arg(1)},32,queue.front().serial);
            memory.store(GuestAddress{arg(2)},32,queue.back().serial);
        }else if(name=="WTPacket"){
            const auto packet=std::ranges::find(queue,u32(1),&WinTabPacket::serial);
            if(packet==queue.end())return done(0);
            if(arg(2) && !packet->bytes.empty())memory.write(GuestAddress{arg(2)},packet->bytes);
            queue.erase(queue.begin(),packet+1);
        }else{
            const bool range=name.starts_with("WTData");
            const auto max=std::bit_cast<std::int32_t>(u32(range?3:1));
            const auto output=arg(range?4:2);
            if(max<0 || (range && !arg(5)))return fail(87);
            if(range)memory.check(GuestAddress{arg(5)},4,Access::Write);
            const auto matches=[&](const WinTabPacket& p){return !range || p.serial-u32(1)<=u32(2)-u32(1);};
            std::vector<std::uint8_t> bytes;
            std::uint32_t total=0,copied=0;
            for(const auto& packet:queue)if(matches(packet)){
                ++total;
                if(copied>=static_cast<std::uint32_t>(max))continue;
                ++copied;
                if(output)bytes.insert(bytes.end(),packet.bytes.begin(),packet.bytes.end());
            }
            if(output && !bytes.empty())memory.write(GuestAddress{output},bytes);
            if(range)memory.store(GuestAddress{arg(5)},32,copied);
            if(name.ends_with("Get")){
                auto remaining=copied;
                auto packet=queue.begin();
                while(remaining && packet!=queue.end()){
                    if(matches(*packet)){packet=queue.erase(packet);--remaining;}
                    else ++packet;
                }
            }
            return done(range?total:copied);
        }
        return done(1);
    }catch(const MemoryFault&){return fail(998);}
    catch(const std::bad_alloc&){return fail(8);}
}
